/* IO: the IO context of a device, the IO procs and the thread that runs them on the memory shared with coreaudiod
 * (Start_With_Shmem_SemaphoreTimeout; layout and handshake: docs/HAL-PROTOCOL.md), and the clock calls.
 * BSD-2-Clause. */
#include "internal.h"

#define PAGE 0x4000
#define STREAMS 16

struct status {
	Float64 unused, samples_per_tick, rate_scalar;
	u32 buffer_frames, pad0;
	Float64 sample0;
	u64 host0;
	unsigned char pad1[0x30];
	AudioTimeStamp now, input, output;	/* 0x60, 0xa0, 0xe0 */
	u32 cycle, client_cycle, overload, stop;	/* 0x120 */
};

struct stream {		/* one record of the context's 'grid' property */
	u32 id, is_input, channel, latency;
	AudioStreamBasicDescription format;
};

struct proc {
	struct proc *next;
	AudioDeviceIOProc function;
	void *context;
	AudioDeviceIOBlock block;
	dispatch_queue_t queue;
	int started, removed;
	Float64 not_before;			/* StartAtTime: the sample time it may run from */
	u32 in_off, out_off;			/* kAudioDevicePropertyIOProcStreamUsage: bits of the streams it does not use */
};

struct device {
	struct device *next;
	u32 id, context;
	mach_port_t control;
	pthread_mutex_t lock;			/* recursive: held while the IO procs run */
	struct proc *procs;
	u32 nil_starts;				/* AudioDeviceStart(device, NULL) */
	struct stream streams[2][STREAMS];	/* 0: output, 1: input */
	u32 stream_count[2];
	/* a running engine */
	int running, paused, stopping;
	pthread_t thread;
	mach_port_t wake, done, server_port;
	uintptr_t memory;
	u32 memory_bytes;
	struct status *status;
};

static struct device *devices;
static pthread_mutex_t devices_lock = PTHREAD_MUTEX_INITIALIZER;

static struct device *
device_find(u32 id)
{
	struct device *d;

	pthread_mutex_lock(&devices_lock);
	for (d = devices; d && d->id != id; d = d->next)
		;
	pthread_mutex_unlock(&devices_lock);
	return (d);
}

static void
streams_read(struct device *d)
{
	static const u32 scopes[] = { SCOPE_OUTPUT, SCOPE_INPUT };
	AudioObjectPropertyAddress a = { FOURCC('g', 'r', 'i', 'd'), 0, 0 };
	struct value v;
	u32 k, n;

	for (k = 0; k < 2; k++) {
		a.mScope = scopes[k];
		d->stream_count[k] = 0;
		if (server_get(d->context, &a, 0, 0, &v))
			continue;
		n = v.bytes / sizeof(struct stream);
		if (n > STREAMS)
			n = STREAMS;
		memcpy(d->streams[k], v.data, n * sizeof(struct stream));
		d->stream_count[k] = n;
		value_free(&v);
	}
}

/* which streams any IO proc uses (the context's 'guse': the number of streams, then one flag each) */
static void
usage_tell(struct device *d)
{
	static const u32 scopes[] = { SCOPE_INPUT, SCOPE_OUTPUT };
	struct object *context = object_get(d->context);
	AudioObjectPropertyAddress a = { FOURCC('g', 'u', 's', 'e'), 0, 0 };
	u32 flags[STREAMS + 1], k, i;
	struct proc *p;

	if (!context)
		return;
	for (k = 0; k < 2; k++) {
		u32 input = !k;

		if (!d->stream_count[input])
			continue;
		a.mScope = scopes[k];
		flags[0] = d->stream_count[input];
		for (i = 0; i < d->stream_count[input]; i++) {
			flags[i + 1] = 0;
			for (p = d->procs; p; p = p->next)
				if (!p->removed && !((input ? p->in_off : p->out_off) & (1u << i)))
					flags[i + 1] = 1;
		}
		/* without the permission to record the server refuses the input ('!hog'): the client goes on */
		wire_set_blob(context->port, 46 /* Set_DAI32 */, d->context, &a, flags, (flags[0] + 1) * 4, flags[0] + 1);
	}
}

static struct device *
device_make(u32 id)
{
	AudioObjectPropertyAddress description = { FOURCC('i', 'o', 'c', 't'), SCOPE_GLOBAL, 0 };
	pthread_mutexattr_t attribute;
	struct object *o = object_get(id);
	struct device *d;
	struct blob b;
	u32 context = 0;

	if (!o || !object_is_device(o))
		return (0);
	/* the description of the context comes from the device and goes back to the server as it is */
	if (wire_get_blob(o->port, 27, id, &description, 0, 0, 0, &b))
		return (0);
	if (wire_create_io_context(hal_server(), b.data, b.bytes, &context)) {
		blob_free(&b);
		return (0);
	}
	blob_free(&b);
	if (!(o = object_get(context)))
		return (0);
	d = calloc(1, sizeof(*d));
	d->id = id;
	d->context = context;
	pthread_mutexattr_init(&attribute);
	pthread_mutexattr_settype(&attribute, PTHREAD_MUTEX_RECURSIVE);
	pthread_mutex_init(&d->lock, &attribute);
	streams_read(d);
	if (!mach_port_allocate(mach_task_self_, 1, &d->control)) {
		listen_watch_port(d->control);
		wire_set_control_port(o->port, context, d->control);
	}
	d->next = devices;
	devices = d;
	return (d);
}

static struct device *
device_of(u32 id, int create)
{
	static pthread_mutex_t making = PTHREAD_MUTEX_INITIALIZER;
	struct device *d;

	if ((d = device_find(id)) || !create)
		return (d);
	pthread_mutex_lock(&making);
	if (!(d = device_find(id)))
		d = device_make(id);
	pthread_mutex_unlock(&making);
	return (d);
}

u32
io_context_of(u32 device, int create)
{
	struct device *d = device_of(device, create);

	return (d ? d->context : 0);
}

/* ---- the engine ---- */
struct lists {
	AudioBufferList *list[2];
	unsigned char storage[2][sizeof(AudioBufferList) + (STREAMS - 1) * sizeof(AudioBuffer)];
};

/* the table after the status page: the number of output buffers and their sizes, then the same for input */
static void
buffers(struct device *d, struct lists *l)
{
	const u32 *table = (const u32 *)(d->memory + PAGE);
	uintptr_t at;
	u32 k, i, n, words = 0, total[2], size, frame, frames;

	total[0] = table[0] > STREAMS ? STREAMS : table[0];
	total[1] = table[total[0] + 1] > STREAMS ? STREAMS : table[total[0] + 1];
	words = total[0] + total[1] + 2;
	at = d->memory + PAGE + ((words * 4 + PAGE - 1) & ~(uintptr_t)(PAGE - 1));
	words = 0;
	for (k = 0; k < 2; k++) {
		l->list[k] = (AudioBufferList *)l->storage[k];
		n = table[words++];
		l->list[k]->mNumberBuffers = total[k];
		for (i = 0; i < n; i++) {
			size = table[words++];
			if (i < total[k]) {
				l->list[k]->mBuffers[i].mNumberChannels = i < d->stream_count[k] ? d->streams[k][i].format.mChannelsPerFrame : 2;
				/* the table has the room of each buffer; a cycle uses the frames the status page says */
				frame = i < d->stream_count[k] ? d->streams[k][i].format.mBytesPerFrame : 8;
				frames = d->status ? d->status->buffer_frames : 0;
				l->list[k]->mBuffers[i].mDataByteSize = frames && frames * frame < size ? frames * frame : size;
				l->list[k]->mBuffers[i].mData = (void *)at;
			}
			at += (size + PAGE - 1) & ~(uintptr_t)(PAGE - 1);
		}
	}
}

static void
call_proc(struct device *d, struct proc *p, struct status *s, AudioBufferList *in, AudioBufferList *out)
{
	__block AudioTimeStamp now = s->now, in_time = s->input, out_time = s->output;
	u32 id = d->id;

	if (p->function) {
		p->function(id, &now, in, &in_time, out, &out_time, p->context);
	} else if (p->queue) {
		AudioDeviceIOBlock block = p->block;

		dispatch_sync(p->queue, ^{ block(&now, in, &in_time, out, &out_time); });
	} else {
		p->block(&now, in, &in_time, out, &out_time);
	}
}

/* one cycle: every started proc gets the input and a clean output buffer of its own; the outputs are summed */
static void
cycle(struct device *d, float **scratch, u32 *scratch_bytes)
{
	struct status *s = d->status;
	struct lists l, mine[2];
	struct proc *p;
	u32 i, j, n, active = 0, ran = 0, total = 0;

	buffers(d, &l);
	for (i = 0; i < l.list[0]->mNumberBuffers; i++) {
		memset(l.list[0]->mBuffers[i].mData, 0, l.list[0]->mBuffers[i].mDataByteSize);
		total += l.list[0]->mBuffers[i].mDataByteSize;
	}
	for (p = d->procs; p; p = p->next)
		active += p->started && !p->removed;
	if (active > 1 && total > *scratch_bytes) {
		free(*scratch);
		*scratch = malloc(total);
		*scratch_bytes = total;
	}
	for (p = d->procs; p; p = p->next) {
		float *next = *scratch;

		if (!p->started || p->removed)
			continue;
		if (p->not_before && s->output.mSampleTime < p->not_before)
			continue;
		/* copies of the lists: the streams this proc does not use have no data */
		buffers(d, &mine[0]);
		for (i = 0; i < mine[0].list[1]->mNumberBuffers; i++)
			if (p->in_off & (1u << i))
				mine[0].list[1]->mBuffers[i].mData = 0;
		for (i = 0; i < mine[0].list[0]->mNumberBuffers; i++) {
			u32 bytes = mine[0].list[0]->mBuffers[i].mDataByteSize;

			if (p->out_off & (1u << i))
				mine[0].list[0]->mBuffers[i].mData = 0;
			else if (active > 1) {
				memset(next, 0, bytes);
				mine[0].list[0]->mBuffers[i].mData = next;
				next += bytes / 4;
			}
		}
		call_proc(d, p, s, mine[0].list[1], mine[0].list[0]);
		ran++;
		if (active > 1)
			for (i = 0; i < l.list[0]->mNumberBuffers; i++) {
				float *sum = l.list[0]->mBuffers[i].mData, *one = mine[0].list[0]->mBuffers[i].mData;

				if (!one)
					continue;
				for (j = 0, n = l.list[0]->mBuffers[i].mDataByteSize / 4; j < n; j++)
					sum[j] += one[j];
			}
	}
	(void)ran;
}

/* time constraint scheduling, as the HAL's IO thread asks: {period, computation, constraint, preemptible} in host ticks */
static void
real_time(struct device *d)
{
	Float64 rate = d->stream_count[0] ? d->streams[0][0].format.mSampleRate : d->stream_count[1] ? d->streams[1][0].format.mSampleRate : 48000;
	u32 frames = d->status->buffer_frames ? d->status->buffer_frames : 512, policy[4];
	mach_timebase t;

	mach_timebase_info(&t);
	policy[0] = (u32)(frames / (rate > 0 ? rate : 48000) * 1e9 * t.denom / t.numer);
	policy[1] = policy[0] / 4;
	policy[2] = policy[0];
	policy[3] = 1;
	thread_policy_set(pthread_mach_thread_np(pthread_self()), 2 /* THREAD_TIME_CONSTRAINT_POLICY */, policy, 4);
}

static void
engine_free(struct device *d, mach_port_t wake, mach_port_t done, mach_port_t port, uintptr_t memory, u32 bytes)
{
	semaphore_destroy(mach_task_self_, wake);
	semaphore_destroy(mach_task_self_, done);
	if (port)
		mach_port_deallocate(mach_task_self_, port);
	vm_deallocate(mach_task_self_, memory, bytes);
	(void)d;
}

static void *
engine(void *argument)
{
	struct device *d = argument;
	struct status *s = d->status;
	mach_port_t wake = d->wake, done = d->done, port = d->server_port, group = 0;
	uintptr_t memory = d->memory;
	u32 bytes = d->memory_bytes, scratch_bytes = 0;
	float *scratch = 0;
	os_workgroup_t workgroup = 0;
	os_workgroup_join_token token;
	pthread_t self = pthread_self();
	u32 done_cycle = 0;
	int joined = 0, detached;

	pthread_setname_np("com.apple.audio.IOThread.client");
	real_time(d);
	s->cycle = s->client_cycle = s->overload = s->stop = 0;
	if (!wire_workgroup(object_get(d->context) ? object_get(d->context)->port : 0, d->context, &group) &&
	    (workgroup = os_workgroup_create_with_port("com.apple.audio.HALC", group)))
		joined = !os_workgroup_join(workgroup, &token);
	/* the first wait signals done too: the server gives no cycle before it */
	semaphore_wait_signal(wake, done);
	while (d->running && pthread_equal(d->thread, self) && !s->stop) {
		s->client_cycle = s->cycle;
		pthread_mutex_lock(&d->lock);
		/* a wake with the number already done (the server woke twice) is not another cycle */
		if (d->running && pthread_equal(d->thread, self) && s->client_cycle != done_cycle) {
			done_cycle = s->client_cycle;
			cycle(d, &scratch, &scratch_bytes);
		}
		pthread_mutex_unlock(&d->lock);
		if (!d->running || !pthread_equal(d->thread, self))
			break;
		semaphore_wait_signal(wake, done);
	}
	if (joined)
		os_workgroup_leave(workgroup, &token);
	if (workgroup)
		os_release(workgroup);
	free(scratch);
	/* stopped from one of its own IO procs: nobody waits for this thread, it gives its memory back itself */
	pthread_mutex_lock(&d->lock);
	detached = d->stopping == 2 || !pthread_equal(d->thread, self);
	pthread_mutex_unlock(&d->lock);
	if (detached)
		engine_free(d, wake, done, port, memory, bytes);
	return (0);
}

/* with d->lock */
static OSStatus
engine_start(struct device *d)
{
	struct object *context = object_get(d->context);
	mach_port_t memory = 0;
	uintptr_t at = 0;
	OSStatus r;

	if (d->running)
		return (0);
	if (!context)
		return (ERR_BAD_DEVICE);
	if (semaphore_create(mach_task_self_, &d->wake, 0, 0) || semaphore_create(mach_task_self_, &d->done, 0, 0))
		return (ERR_UNSPECIFIED);
	r = wire_start(context->port, d->context, d->control, d->wake, d->done, &d->server_port, &memory, &d->memory_bytes);
	if (!r && vm_map(mach_task_self_, &at, d->memory_bytes, 0, 1 /* anywhere */, memory, 0, 0, 3, 3, 2 /* not inherited */)) {
		wire_stop(context->port, d->context);
		r = ERR_UNSPECIFIED;
	}
	if (memory)
		mach_port_deallocate(mach_task_self_, memory);
	if (r) {
		semaphore_destroy(mach_task_self_, d->wake);
		semaphore_destroy(mach_task_self_, d->done);
		return (r);
	}
	d->memory = at;
	d->status = (struct status *)at;
	d->running = 1;
	d->stopping = 0;
	if (pthread_create(&d->thread, 0, engine, d)) {
		d->running = 0;
		wire_stop(context->port, d->context);
		engine_free(d, d->wake, d->done, d->server_port, d->memory, d->memory_bytes);
		return (ERR_UNSPECIFIED);
	}
	return (0);
}

/* without d->lock unless called on the engine's thread */
static void
engine_stop(struct device *d)
{
	struct object *context = object_get(d->context);
	pthread_t thread;
	mach_port_t wake, done, port;
	uintptr_t memory;
	u32 bytes;
	int own;

	pthread_mutex_lock(&d->lock);
	if (!d->running) {
		pthread_mutex_unlock(&d->lock);
		return;
	}
	thread = d->thread;
	wake = d->wake;
	done = d->done;
	port = d->server_port;
	memory = d->memory;
	bytes = d->memory_bytes;
	own = pthread_equal(thread, pthread_self());
	d->running = 0;
	d->stopping = own ? 2 : 1;
	d->status = 0;
	if (context)
		wire_stop(context->port, d->context);
	semaphore_signal(wake);
	if (own)
		pthread_detach(thread);
	pthread_mutex_unlock(&d->lock);
	if (!own) {
		pthread_join(thread, 0);
		engine_free(d, wake, done, port, memory, bytes);
	}
}

static int
wanted(struct device *d)
{
	struct proc *p;

	for (p = d->procs; p; p = p->next)
		if (p->started && !p->removed)
			return (1);
	return (d->nil_starts != 0);
}

/* the server pauses the IO while it changes the device (a new rate or buffer size) and resumes it */
void
io_control_message(mach_port_t port, int id, u32 context)
{
	struct device *d;

	pthread_mutex_lock(&devices_lock);
	for (d = devices; d && d->control != port && d->context != context; d = d->next)
		;
	pthread_mutex_unlock(&devices_lock);
	if (!d)
		return;
	if (id == 1010501 && d->running) {
		d->paused = 1;
		engine_stop(d);
	} else if (id == 1010502 && d->paused) {
		d->paused = 0;
		streams_read(d);
		pthread_mutex_lock(&d->lock);
		if (wanted(d))
			engine_start(d);
		pthread_mutex_unlock(&d->lock);
	} else if (id >= 1010503) {
		engine_stop(d);
	}
}

void
io_device_gone(u32 device)
{
	struct device *d = device_find(device);

	if (d)
		engine_stop(d);
}

/* ---- the IO procs ---- */
/* an IOProcID is the record; AudioDeviceStart and friends also take the function of an AudioDeviceAddIOProc */
static struct proc *
proc_find(struct device *d, AudioDeviceIOProcID id)
{
	struct proc *p;

	for (p = d->procs; p; p = p->next)
		if (!p->removed && ((void *)p == (void *)id || (p->function && p->function == id)))
			return (p);
	return (0);
}

static OSStatus
proc_add(u32 device, AudioDeviceIOProc function, void *context, dispatch_queue_t queue, AudioDeviceIOBlock block, AudioDeviceIOProcID *id)
{
	struct device *d;
	struct proc *p;

	if (!id || (!function && !block))
		return (ERR_ILLEGAL);
	if (!(d = device_of(device, 1)))
		return (ERR_BAD_DEVICE);
	p = calloc(1, sizeof(*p));
	p->function = function;
	p->context = context;
	if (block) {
		p->block = _Block_copy(block);
		if ((p->queue = queue))
			dispatch_retain(queue);
	}
	pthread_mutex_lock(&d->lock);
	p->next = d->procs;
	d->procs = p;
	usage_tell(d);
	pthread_mutex_unlock(&d->lock);
	*id = (AudioDeviceIOProcID)(void *)p;
	return (0);
}

EXPORT OSStatus
AudioDeviceCreateIOProcID(AudioDeviceID device, AudioDeviceIOProc function, void *context, AudioDeviceIOProcID *id)
{
	return (proc_add(device, function, context, 0, 0, id));
}

EXPORT OSStatus
AudioDeviceCreateIOProcIDWithBlock(AudioDeviceIOProcID *id, AudioDeviceID device, dispatch_queue_t queue, AudioDeviceIOBlock block)
{
	return (proc_add(device, 0, 0, queue, block, id));
}

EXPORT OSStatus
AudioDeviceDestroyIOProcID(AudioDeviceID device, AudioDeviceIOProcID id)
{
	struct device *d = device_of(device, 0);
	struct proc **at, *p;
	int stop;

	/* as Apple's: a proc that is not (or no longer) there is no error, a device that is not there is */
	if (!d)
		return (object_get(device) ? 0 : ERR_BAD_DEVICE);
	pthread_mutex_lock(&d->lock);
	if (!(p = proc_find(d, id))) {
		pthread_mutex_unlock(&d->lock);
		return (0);
	}
	p->removed = 1;
	p->started = 0;
	stop = !wanted(d);
	pthread_mutex_unlock(&d->lock);
	if (stop)
		engine_stop(d);
	pthread_mutex_lock(&d->lock);
	/* a proc that removes itself is still on the engine's stack: the record stays until the next removal */
	for (at = &d->procs; (p = *at);) {
		if (p->removed && !(d->running && pthread_equal(d->thread, pthread_self()))) {
			*at = p->next;
			if (p->block)
				_Block_release(p->block);
			if (p->queue)
				dispatch_release(p->queue);
			free(p);
		} else
			at = &p->next;
	}
	usage_tell(d);
	pthread_mutex_unlock(&d->lock);
	return (0);
}

static OSStatus
start_proc(u32 device, AudioDeviceIOProcID id, Float64 not_before)
{
	struct device *d = device_of(device, 1);
	struct proc *p = 0;
	OSStatus r;

	if (!d)
		return (ERR_BAD_DEVICE);
	pthread_mutex_lock(&d->lock);
	if (id && !(p = proc_find(d, id))) {
		pthread_mutex_unlock(&d->lock);
		return (ERR_ILLEGAL);
	}
	if (p) {
		p->started = 1;
		p->not_before = not_before;
	} else
		d->nil_starts++;
	r = engine_start(d);
	if (r) {
		if (p)
			p->started = 0;
		else
			d->nil_starts--;
	}
	pthread_mutex_unlock(&d->lock);
	return (r);
}

EXPORT OSStatus
AudioDeviceStart(AudioDeviceID device, AudioDeviceIOProcID id)
{
	return (start_proc(device, id, 0));
}

/* the engine starts now; the proc is first called in the cycle that reaches the sample time asked for */
EXPORT OSStatus
AudioDeviceStartAtTime(AudioDeviceID device, AudioDeviceIOProcID id, AudioTimeStamp *time, u32 flags)
{
	Float64 at = time && (time->mFlags & kTimeSampleValid) ? time->mSampleTime : 0;
	OSStatus r;

	(void)flags;
	r = start_proc(device, id, at);
	if (!r && time)
		AudioDeviceGetCurrentTime_fill(device, time);
	return (r);
}

EXPORT OSStatus
AudioDeviceStop(AudioDeviceID device, AudioDeviceIOProcID id)
{
	struct device *d = device_of(device, 0);
	struct proc *p;
	int stop;

	if (!d)
		return (object_get(device) ? 0 : ERR_BAD_DEVICE);
	pthread_mutex_lock(&d->lock);
	if (id) {
		if (!(p = proc_find(d, id))) {
			pthread_mutex_unlock(&d->lock);
			return (0);
		}
		p->started = 0;
	} else if (d->nil_starts)
		d->nil_starts--;
	stop = !wanted(d);
	pthread_mutex_unlock(&d->lock);
	if (stop)
		engine_stop(d);
	return (0);
}

/* kAudioDevicePropertyIOProcStreamUsage: {the IO proc, the number of streams, one flag each} */
struct usage {
	void *proc;
	u32 count, on[1];
};

OSStatus
io_stream_usage(u32 device, u32 scope, void *data, u32 size, int set)
{
	struct device *d = device_of(device, 1);
	struct usage *u = data;
	struct proc *p;
	u32 k = scope == SCOPE_INPUT, i, *off;

	if (!d)
		return (ERR_BAD_DEVICE);
	if (size < offsetof(struct usage, on) || size < offsetof(struct usage, on) + 4ul * d->stream_count[k])
		return (ERR_BAD_SIZE);
	pthread_mutex_lock(&d->lock);
	if (!(p = proc_find(d, (AudioDeviceIOProcID)u->proc))) {
		pthread_mutex_unlock(&d->lock);
		return (ERR_ILLEGAL);
	}
	off = k ? &p->in_off : &p->out_off;
	if (set) {
		for (i = 0; i < d->stream_count[k] && i < u->count; i++)
			*off = u->on[i] ? *off & ~(1u << i) : *off | (1u << i);
		usage_tell(d);
	} else {
		u->count = d->stream_count[k];
		for (i = 0; i < u->count; i++)
			u->on[i] = !(*off & (1u << i));
	}
	pthread_mutex_unlock(&d->lock);
	return (0);
}

/* ---- time ---- */
static Float64
host_frequency(void)
{
	mach_timebase t;

	mach_timebase_info(&t);
	return (1e9 * t.denom / t.numer);
}

/* the latest cycle's time stamp and the sample rate, or an error when the device is not running */
static OSStatus
clock_of(u32 device, AudioTimeStamp *anchor, Float64 *rate)
{
	struct device *d = device_of(device, 0);
	OSStatus r = ERR_NOT_RUNNING;
	int tries;

	if (!d)
		return (object_get(device) ? ERR_NOT_RUNNING : ERR_BAD_DEVICE);
	*rate = d->stream_count[0] ? d->streams[0][0].format.mSampleRate : d->stream_count[1] ? d->streams[1][0].format.mSampleRate : 0;
	/* right after a start the first cycle has not come yet */
	for (tries = 0; tries < 100 && d->running; tries++) {
		pthread_mutex_lock(&d->lock);
		if (d->running && d->status->now.mHostTime) {
			*anchor = d->status->now;
			r = 0;
		}
		pthread_mutex_unlock(&d->lock);
		if (!r || pthread_equal(d->thread, pthread_self()))
			break;
		usleep(1000);
	}
	return (r);
}

static void
translate(const AudioTimeStamp *anchor, Float64 rate, const AudioTimeStamp *in, AudioTimeStamp *out, u32 want)
{
	Float64 scalar = anchor->mRateScalar > 0 ? anchor->mRateScalar : 1, per_tick = rate / host_frequency() / scalar, sample;
	u64 host;

	if (in->mFlags & kTimeHostValid) {
		host = in->mHostTime;
		sample = anchor->mSampleTime + ((Float64)host - (Float64)anchor->mHostTime) * per_tick;
	} else {
		sample = in->mSampleTime;
		host = (u64)((Float64)anchor->mHostTime + (sample - anchor->mSampleTime) / per_tick);
	}
	memset(out, 0, sizeof(*out));
	out->mFlags = want & (kTimeSampleValid | kTimeHostValid | kTimeRateValid);
	out->mSampleTime = sample;
	out->mHostTime = host;
	out->mRateScalar = scalar;
}

void
AudioDeviceGetCurrentTime_fill(u32 device, AudioTimeStamp *time)
{
	AudioTimeStamp anchor, now;
	Float64 rate;

	if (clock_of(device, &anchor, &rate))
		return;
	now.mFlags = kTimeHostValid;
	now.mHostTime = mach_absolute_time();
	translate(&anchor, rate, &now, time, time->mFlags ? time->mFlags : 7);
}

EXPORT OSStatus
AudioDeviceGetCurrentTime(AudioDeviceID device, AudioTimeStamp *time)
{
	AudioTimeStamp anchor;
	Float64 rate;
	OSStatus r;

	if (!time)
		return (ERR_ILLEGAL);
	if ((r = clock_of(device, &anchor, &rate)))
		return (r);
	AudioDeviceGetCurrentTime_fill(device, time);
	return (0);
}

EXPORT OSStatus
AudioDeviceTranslateTime(AudioDeviceID device, const AudioTimeStamp *in, AudioTimeStamp *out)
{
	AudioTimeStamp anchor;
	Float64 rate;
	OSStatus r;

	if (!in || !out || !(in->mFlags & (kTimeSampleValid | kTimeHostValid)))
		return (ERR_ILLEGAL);
	if ((r = clock_of(device, &anchor, &rate)))
		return (r);
	translate(&anchor, rate, in, out, out->mFlags);
	return (0);
}

/* the start of the first IO cycle at or after the time given */
EXPORT OSStatus
AudioDeviceGetNearestStartTime(AudioDeviceID device, AudioTimeStamp *time, u32 flags)
{
	AudioTimeStamp anchor, asked, out;
	Float64 rate, frames, k;
	struct device *d;
	OSStatus r;

	(void)flags;
	if (!time)
		return (ERR_ILLEGAL);
	if ((r = clock_of(device, &anchor, &rate)))
		return (r);
	d = device_of(device, 0);
	frames = d && d->running && d->status->buffer_frames ? d->status->buffer_frames : 512;
	translate(&anchor, rate, time, &out, 7);
	k = (Float64)(long)((out.mSampleTime - anchor.mSampleTime) / frames);
	if (anchor.mSampleTime + k * frames < out.mSampleTime)
		k++;
	asked.mFlags = kTimeSampleValid;
	asked.mSampleTime = anchor.mSampleTime + k * frames;
	translate(&anchor, rate, &asked, time, time->mFlags ? time->mFlags : 7);
	return (0);
}

EXPORT u64 AudioGetCurrentHostTime(void) { return (mach_absolute_time()); }
EXPORT Float64 AudioGetHostClockFrequency(void) { return (host_frequency()); }
EXPORT u32 AudioGetHostClockMinimumTimeDelta(void) { return (1); }

EXPORT u64
AudioConvertHostTimeToNanos(u64 host)
{
	mach_timebase t;

	mach_timebase_info(&t);
	return (t.numer == t.denom ? host : (u64)((__uint128_t)host * t.numer / t.denom));
}

EXPORT u64
AudioConvertNanosToHostTime(u64 nanos)
{
	mach_timebase t;

	mach_timebase_info(&t);
	return (t.numer == t.denom ? nanos : (u64)((__uint128_t)nanos * t.denom / t.numer));
}
