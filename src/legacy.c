/* The rest of the framework's C interface: ducking, aggregate devices, the deprecated AudioDevice/Stream/Hardware
 * property calls and the server side entry points that pearOS' coreaudiod does not take from here.  BSD-2-Clause. */
#include "internal.h"

/* ---- ducking: the device's 'duck' property is {start time, level, ramp seconds} ---- */
EXPORT OSStatus
AudioDeviceDuck(AudioDeviceID device, Float32 level, const AudioTimeStamp *start, Float32 ramp)
{
	AudioObjectPropertyAddress a = { FOURCC('d', 'u', 'c', 'k'), SCOPE_OUTPUT, 0 };
	struct {
		u64 start;
		Float32 level, ramp;
	} duck = { start && (start->mFlags & kTimeHostValid) ? start->mHostTime : 0, level, ramp };

	return (AudioObjectSetPropertyData(device, &a, 0, 0, sizeof(duck), &duck));
}

/* ---- aggregate devices ---- */
EXPORT OSStatus
AudioHardwareCreateAggregateDevice(CFDictionaryRef description, AudioObjectID *device)
{
	CFDataRef d;
	OSStatus r;

	if (!description || !device)
		return (ERR_ILLEGAL);
	*device = 0;
	if (hal_connect() || !(d = CFPropertyListCreateData(0, description, 100 /* XML */, 0, 0)))
		return (ERR_ILLEGAL);
	r = wire_create_meta_device(hal_server(), CFDataGetBytePtr(d), (u32)CFDataGetLength(d), device);
	CFRelease(d);
	if (!r)
		object_get(*device);
	return (r);
}

EXPORT OSStatus
AudioHardwareDestroyAggregateDevice(AudioObjectID device)
{
	OSStatus r;

	if (hal_connect())
		return (ERR_ILLEGAL);
	io_device_gone(device);
	if (!(r = wire_destroy_meta_device(hal_server(), device)))
		object_forget(device);
	return (r);
}

/* process taps need a server that has them: pearOS' coreaudiod does not */
EXPORT OSStatus
AudioHardwareCreateProcessTap(const void *description, AudioObjectID *tap)
{
	(void)description;
	if (tap)
		*tap = 0;
	return (ERR_UNSUPPORTED);
}

EXPORT OSStatus AudioHardwareDestroyProcessTap(AudioObjectID tap) { (void)tap; return (ERR_UNSUPPORTED); }

/* ---- AudioObject odds and ends ---- */
EXPORT Boolean AudioObjectExists(AudioObjectID object) { return (object_get(object) != 0); }
EXPORT Boolean AudioObjectIsOnListenerThread(void) { return (listen_on_thread() != 0); }
EXPORT void AudioHardwareReloadServerSettings(void) { }

EXPORT OSStatus
AudioObjectAddPropertyListenerInternal(AudioObjectID id, const AudioObjectPropertyAddress *a, AudioObjectPropertyListenerProc proc, void *context)
{
	return (AudioObjectAddPropertyListener(id, a, proc, context));
}

static const char *
class_name(u32 cls)
{
	switch (cls) {
	case FOURCC('a', 's', 'y', 's'): return ("Audio System Object");
	case FOURCC('a', 'd', 'e', 'v'): return ("Audio Device");
	case FOURCC('a', 'a', 'g', 'g'): return ("Audio Aggregate Device");
	case FOURCC('a', 's', 't', 'r'): return ("Audio Stream");
	}
	return ("Audio Object");
}

EXPORT void
AudioObjectShow(AudioObjectID id)
{
	AudioObjectPropertyAddress a = { FOURCC('l', 'n', 'a', 'm'), SCOPE_GLOBAL, 0 };
	struct object *o = object_get(id);
	char name[256] = "", text[512];
	CFStringRef s = 0;
	u32 size = sizeof(s);
	int n;

	if (!o)
		return;
	if (id != SYSTEM_OBJECT && !AudioObjectGetPropertyData(id, &a, 0, 0, &size, &s) && s) {
		CFStringGetCString(s, name, sizeof(name), 0x08000100 /* UTF-8 */);
		CFRelease(s);
	}
	n = snprintf(text, sizeof(text), "AudioObjectID:\t0x%x\n\tClass:\t\t%s\n\tName:\t\t%s\n", id, class_name(o->cls),
	    id == SYSTEM_OBJECT ? "The Audio System Object" : name);
	write(1, text, n < (int)sizeof(text) ? n : (int)sizeof(text) - 1);
}

/* ---- deprecated: AudioHardware / AudioDevice / AudioStream properties ---- */
static AudioObjectPropertyAddress
device_address(u32 property, Boolean input, u32 channel)
{
	return ((AudioObjectPropertyAddress){ property, input ? SCOPE_INPUT : SCOPE_OUTPUT, channel });
}

static OSStatus
info(u32 object, const AudioObjectPropertyAddress *a, u32 *size, Boolean *writable)
{
	OSStatus r;

	if (!AudioObjectHasProperty(object, a))
		return (object_get(object) ? ERR_UNKNOWN_PROPERTY : ERR_BAD_OBJECT);
	if (size && (r = AudioObjectGetPropertyDataSize(object, a, 0, 0, size)))
		return (r);
	if (writable && (r = AudioObjectIsPropertySettable(object, a, writable)))
		return (r);
	return (0);
}

EXPORT OSStatus
AudioDeviceGetPropertyInfo(AudioDeviceID device, u32 channel, Boolean input, u32 property, u32 *size, Boolean *writable)
{
	AudioObjectPropertyAddress a = device_address(property, input, channel);

	return (info(device, &a, size, writable));
}

EXPORT OSStatus
AudioDeviceGetProperty(AudioDeviceID device, u32 channel, Boolean input, u32 property, u32 *size, void *data)
{
	AudioObjectPropertyAddress a = device_address(property, input, channel);

	return (AudioObjectGetPropertyData(device, &a, 0, 0, size, data));
}

EXPORT OSStatus
AudioDeviceSetProperty(AudioDeviceID device, const AudioTimeStamp *when, u32 channel, Boolean input, u32 property, u32 size, const void *data)
{
	AudioObjectPropertyAddress a = device_address(property, input, channel);

	(void)when;
	return (AudioObjectSetPropertyData(device, &a, 0, 0, size, data));
}

EXPORT OSStatus
AudioStreamGetPropertyInfo(AudioStreamID stream, u32 channel, u32 property, u32 *size, Boolean *writable)
{
	AudioObjectPropertyAddress a = { property, SCOPE_GLOBAL, channel };

	return (info(stream, &a, size, writable));
}

EXPORT OSStatus
AudioStreamGetProperty(AudioStreamID stream, u32 channel, u32 property, u32 *size, void *data)
{
	AudioObjectPropertyAddress a = { property, SCOPE_GLOBAL, channel };

	return (AudioObjectGetPropertyData(stream, &a, 0, 0, size, data));
}

EXPORT OSStatus
AudioStreamSetProperty(AudioStreamID stream, const AudioTimeStamp *when, u32 channel, u32 property, u32 size, const void *data)
{
	AudioObjectPropertyAddress a = { property, SCOPE_GLOBAL, channel };

	(void)when;
	return (AudioObjectSetPropertyData(stream, &a, 0, 0, size, data));
}

EXPORT OSStatus
AudioHardwareGetPropertyInfo(u32 property, u32 *size, Boolean *writable)
{
	AudioObjectPropertyAddress a = { property, SCOPE_GLOBAL, 0 };

	return (info(SYSTEM_OBJECT, &a, size, writable));
}

EXPORT OSStatus
AudioHardwareGetProperty(u32 property, u32 *size, void *data)
{
	AudioObjectPropertyAddress a = { property, SCOPE_GLOBAL, 0 };

	return (AudioObjectGetPropertyData(SYSTEM_OBJECT, &a, 0, 0, size, data));
}

EXPORT OSStatus
AudioHardwareSetProperty(u32 property, u32 size, const void *data)
{
	AudioObjectPropertyAddress a = { property, SCOPE_GLOBAL, 0 };

	return (AudioObjectSetPropertyData(SYSTEM_OBJECT, &a, 0, 0, size, data));
}

/* the old listeners have their own signatures: a record keeps the caller's function behind an AudioObject listener */
struct old_listener {
	struct old_listener *next;
	void *proc, *context;
	u32 object, property, channel;
	u32 kind;		/* 'd', 's' or 'h' */
	Boolean input;
};

static struct old_listener *old_listeners;
static pthread_mutex_t old_lock = PTHREAD_MUTEX_INITIALIZER;

static OSStatus
old_call(AudioObjectID object, u32 count, const AudioObjectPropertyAddress *a, void *record)
{
	struct old_listener *l = record;
	u32 i;

	for (i = 0; i < count; i++)
		if (l->kind == 'd')
			((OSStatus (*)(u32, u32, Boolean, u32, void *))l->proc)(object, a[i].mElement, a[i].mScope == SCOPE_INPUT, a[i].mSelector, l->context);
		else if (l->kind == 's')
			((OSStatus (*)(u32, u32, u32, void *))l->proc)(object, a[i].mElement, a[i].mSelector, l->context);
		else
			((OSStatus (*)(u32, void *))l->proc)(a[i].mSelector, l->context);
	return (0);
}

static AudioObjectPropertyAddress
old_address(const struct old_listener *l)
{
	u32 scope = l->kind != 'd' ? SCOPE_GLOBAL : l->input ? SCOPE_INPUT : SCOPE_OUTPUT;

	return ((AudioObjectPropertyAddress){ l->property, scope, l->channel });
}

static OSStatus
old_add(u32 kind, u32 object, u32 channel, Boolean input, u32 property, void *proc, void *context)
{
	struct old_listener *l;
	AudioObjectPropertyAddress a;
	OSStatus r;

	if (!proc)
		return (ERR_ILLEGAL);
	l = calloc(1, sizeof(*l));
	*l = (struct old_listener){ 0, proc, context, object, property, channel, kind, input };
	a = old_address(l);
	if ((r = AudioObjectAddPropertyListener(object, &a, old_call, l))) {
		free(l);
		return (r);
	}
	pthread_mutex_lock(&old_lock);
	l->next = old_listeners;
	old_listeners = l;
	pthread_mutex_unlock(&old_lock);
	return (0);
}

static OSStatus
old_remove(u32 kind, u32 object, u32 channel, Boolean input, u32 property, void *proc)
{
	struct old_listener **p, *l;
	AudioObjectPropertyAddress a;

	pthread_mutex_lock(&old_lock);
	for (p = &old_listeners; (l = *p); p = &l->next)
		if (l->kind == kind && l->object == object && l->channel == channel && !l->input == !input && l->property == property && l->proc == proc) {
			*p = l->next;
			break;
		}
	pthread_mutex_unlock(&old_lock);
	if (!l)
		return (ERR_ILLEGAL);
	a = old_address(l);
	AudioObjectRemovePropertyListener(object, &a, old_call, l);
	/* a notification already on its way may still hold the record: it is not freed */
	return (0);
}

EXPORT OSStatus
AudioDeviceAddPropertyListener(AudioDeviceID device, u32 channel, Boolean input, u32 property, void *proc, void *context)
{
	return (old_add('d', device, channel, input, property, proc, context));
}

EXPORT OSStatus
AudioDeviceRemovePropertyListener(AudioDeviceID device, u32 channel, Boolean input, u32 property, void *proc)
{
	return (old_remove('d', device, channel, input, property, proc));
}

EXPORT OSStatus
AudioStreamAddPropertyListener(AudioStreamID stream, u32 channel, u32 property, void *proc, void *context)
{
	return (old_add('s', stream, channel, 0, property, proc, context));
}

EXPORT OSStatus
AudioStreamRemovePropertyListener(AudioStreamID stream, u32 channel, u32 property, void *proc)
{
	return (old_remove('s', stream, channel, 0, property, proc));
}

EXPORT OSStatus
AudioHardwareAddPropertyListener(u32 property, void *proc, void *context)
{
	return (old_add('h', SYSTEM_OBJECT, 0, 0, property, proc, context));
}

EXPORT OSStatus
AudioHardwareRemovePropertyListener(u32 property, void *proc)
{
	return (old_remove('h', SYSTEM_OBJECT, 0, 0, property, proc));
}

EXPORT OSStatus
AudioDeviceAddIOProc(AudioDeviceID device, AudioDeviceIOProc proc, void *context)
{
	AudioDeviceIOProcID id;

	return (AudioDeviceCreateIOProcID(device, proc, context, &id));
}

EXPORT OSStatus
AudioDeviceRemoveIOProc(AudioDeviceID device, AudioDeviceIOProc proc)
{
	return (AudioDeviceDestroyIOProcID(device, proc));
}

/* the HAL runs its own threads: a run loop source has nothing to do */
EXPORT OSStatus AudioHardwareAddRunLoopSource(void *source) { (void)source; return (0); }
EXPORT OSStatus AudioHardwareRemoveRunLoopSource(void *source) { (void)source; return (0); }
EXPORT OSStatus AudioHardwareUnload(void) { return (0); }

/* ---- what only a server or a test harness of Apple's does ---- */
#define UNSUPPORTED(name) EXPORT OSStatus name(void) { return (ERR_UNSUPPORTED); }
UNSUPPORTED(AudioDeviceRead)
UNSUPPORTED(AudioDeviceEnterMode)
UNSUPPORTED(AudioDeviceExitMode)
UNSUPPORTED(AudioHardwareBeMaster)
UNSUPPORTED(AudioHardwareStartServer)
UNSUPPORTED(AudioServerPlugInRegisterRemote)
UNSUPPORTED(AudioServerPlugInMain)
UNSUPPORTED(AudioDriverPlugInOpen)
UNSUPPORTED(AudioDriverPlugInClose)
UNSUPPORTED(AudioDriverPlugInDeviceGetPropertyInfo)
UNSUPPORTED(AudioDriverPlugInDeviceGetProperty)
UNSUPPORTED(AudioDriverPlugInDeviceSetProperty)
UNSUPPORTED(AudioDriverPlugInStreamGetPropertyInfo)
UNSUPPORTED(AudioDriverPlugInStreamGetProperty)
UNSUPPORTED(AudioDriverPlugInStreamSetProperty)

UNSUPPORTED(AudioDeviceCreateIOProcIDWithClockedBlock)
UNSUPPORTED(AudioDeviceCreateIOProcIDWithClockedProc)
UNSUPPORTED(AudioDeviceRun)
UNSUPPORTED(AudioDeviceWrite)
UNSUPPORTED(AudioHardwareDisposeForTesting)
UNSUPPORTED(AudioHardwareInitializeForTesting)
UNSUPPORTED(AudioHardwareInitializeHALForTesting)
