/* Notifications of coreaudiod (the client side of HALB_MIGClient, ids 1010500..) and the property listeners.
 * A change of a control or of the IO context is told to the listeners of its device under the device's selector.
 * BSD-2-Clause. */
#include "internal.h"

struct listener {
	struct listener *next;
	u32 object;
	AudioObjectPropertyAddress address;
	AudioObjectPropertyListenerProc proc;
	void *context;
	dispatch_queue_t queue;
	const void *block_given;
	AudioObjectPropertyListenerBlock block;
};

static struct listener *listeners;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static mach_port_t notify_port, port_set;
static dispatch_queue_t delivery;
static pthread_t delivering;

union message {
	mach_header h;
	u32 w[256];
};

static void *
ool_data(const u32 *w, u32 *bytes)
{
	u64 p;

	memcpy(&p, w, 8);
	*bytes = w[3];
	return ((void *)(uintptr_t)p);
}

static void
ool_release(void *p, u32 bytes)
{
	if (p)
		vm_deallocate(mach_task_self_, (uintptr_t)p, bytes);
}

static void
answer(union message *m)
{
	mach_port_t reply = m->h.remote;
	int id = m->h.id;

	if (!reply)
		return;
	m->h.bits = MOVE_SEND_ONCE;
	m->h.size = 0x24;
	m->h.remote = reply;
	m->h.local = 0;
	m->h.voucher = 0;
	m->h.id = id + 100;
	m->w[6] = 0;
	m->w[7] = 1;
	m->w[8] = 0;
	mach_msg(&m->h, SEND_MSG, 0x24, 0, 0, 0, 0);
}

static void
receive_message(union message *m)
{
	if (m->h.id == 1010500 && (m->h.bits & COMPLEX)) {
		/* {header, 1, OOL addresses, NDR, object, count} */
		u32 bytes, count = m->w[14];
		AudioObjectPropertyAddress *a = ool_data(m->w + 7, &bytes);

		if (count > bytes / sizeof(*a))
			count = bytes / sizeof(*a);
		listen_notify(m->w[13], count, a);
		ool_release(a, bytes);
	} else if (m->h.id == 1010505 && (m->h.bits & COMPLEX)) {
		/* a group: the objects, the number of addresses of each, all the addresses */
		u32 ob, cb, ab, i, at = 0;
		u32 *ids = ool_data(m->w + 7, &ob), *counts = ool_data(m->w + 11, &cb);
		AudioObjectPropertyAddress *a = ool_data(m->w + 15, &ab);

		for (i = 0; i < ob / 4 && i < cb / 4 && at + counts[i] <= ab / sizeof(*a); i++) {
			listen_notify(ids[i], counts[i], a + at);
			at += counts[i];
		}
		ool_release(ids, ob);
		ool_release(counts, cb);
		ool_release(a, ab);
	} else if (m->h.id >= 1010501 && m->h.id <= 1010504 && !(m->h.bits & COMPLEX)) {
		io_control_message(m->h.local, m->h.id, m->w[8]);
	}
	answer(m);
}

static void *
receive(void *unused)
{
	union message m;

	pthread_setname_np("com.apple.audio.HALC notifications");
	for (;;)
		if (!mach_msg(&m.h, RCV_MSG, 0, sizeof(m), port_set, 0, 0))
			receive_message(&m);
	return (unused);
}

static void
start(void)
{
	pthread_t t;

	delivery = dispatch_queue_create("com.apple.audio.HAL.listeners", 0);
	mach_port_allocate(mach_task_self_, 3 /* port set */, &port_set);
	mach_port_allocate(mach_task_self_, 1 /* receive */, &notify_port);
	mach_port_insert_member(mach_task_self_, notify_port, port_set);
	if (!pthread_create(&t, 0, receive, 0))
		pthread_detach(t);
}

mach_port_t
listen_port(void)
{
	pthread_once(&once, start);
	return (notify_port);
}

void
listen_watch_port(mach_port_t port)
{
	pthread_once(&once, start);
	mach_port_insert_member(mach_task_self_, port, port_set);
}

int
listen_on_thread(void)
{
	return (delivering && pthread_equal(delivering, pthread_self()));
}

static void
listener_free(struct listener *l)
{
	if (l->block)
		_Block_release(l->block);
	if (l->queue)
		dispatch_release(l->queue);
	free(l);
}

static int
matches(const AudioObjectPropertyAddress *want, const AudioObjectPropertyAddress *got)
{
	return ((want->mSelector == WILDCARD || got->mSelector == WILDCARD || want->mSelector == got->mSelector) &&
	    (want->mScope == WILDCARD || got->mScope == WILDCARD || want->mScope == got->mScope) &&
	    (want->mElement == ELEMENT_WILDCARD || got->mElement == ELEMENT_WILDCARD || want->mElement == got->mElement));
}

/* one call of one listener, with copies: the listener may remove itself */
static void
deliver(struct listener *l, u32 count, AudioObjectPropertyAddress *a)
{
	u32 object = l->object;
	AudioObjectPropertyListenerProc proc = l->proc;
	void *context = l->context;
	AudioObjectPropertyListenerBlock block = l->block ? _Block_copy(l->block) : 0;
	dispatch_queue_t queue = l->queue;

	if (queue)
		dispatch_retain(queue);
	dispatch_async(delivery, ^{
		delivering = pthread_self();
		if (proc) {
			proc(object, count, a, context);
			free(a);
		} else if (queue) {
			dispatch_async(queue, ^{
				block(count, a);
				free(a);
				_Block_release(block);
			});
			dispatch_release(queue);
		} else {
			block(count, a);
			free(a);
			_Block_release(block);
		}
		delivering = 0;
	});
}

static void
dispatch_change(u32 object, u32 count, const AudioObjectPropertyAddress *changed)
{
	struct listener *l;
	AudioObjectPropertyAddress *a;
	u32 i, n;

	pthread_mutex_lock(&lock);
	for (l = listeners; l; l = l->next) {
		if (l->object != object)
			continue;
		a = malloc(count * sizeof(*a));
		for (i = n = 0; i < count; i++)
			if (matches(&l->address, &changed[i]))
				a[n++] = changed[i];
		if (n)
			deliver(l, n, a);
		else
			free(a);
	}
	pthread_mutex_unlock(&lock);
}

static int
listening(u32 object)
{
	struct listener *l;

	pthread_mutex_lock(&lock);
	for (l = listeners; l && l->object != object; l = l->next)
		;
	pthread_mutex_unlock(&lock);
	return (l != 0);
}

/* the object is asked about its owner only when somebody listens: a notification arrives on the receiving thread */
void
listen_notify(u32 object, u32 count, const AudioObjectPropertyAddress *a)
{
	struct object *o;
	AudioObjectPropertyAddress *mapped;
	u32 i, k, n = 0, scope, element;
	const u32 entries = sizeof(selector_table) / sizeof(selector_table[0]);

	if (!count)
		return;
	dispatch_change(object, count, a);
	if (object == SYSTEM_OBJECT || !(o = object_get(object)) || !o->owner || !listening(o->owner))
		return;
	scope = object_word(object, FOURCC('c', 's', 'c', 'p'), SCOPE_GLOBAL, 0);
	if (!scope) {		/* a stream: its format is the device's too */
		dispatch_change(o->owner, count, a);
		return;
	}
	element = object_word(object, FOURCC('c', 'e', 'l', 'm'), SCOPE_GLOBAL, 0);
	mapped = malloc(count * 4 * sizeof(*mapped));
	for (i = 0; i < count; i++)
		for (k = 0; k < entries && n < count * 4; k++)
			if (selector_table[k].control_class == o->cls && selector_table[k].control_selector == a[i].mSelector)
				mapped[n++] = (AudioObjectPropertyAddress){ selector_table[k].selector, scope, element };
	if (n)
		dispatch_change(o->owner, n, mapped);
	free(mapped);
}

OSStatus
listen_add(u32 object, const AudioObjectPropertyAddress *a, AudioObjectPropertyListenerProc proc, void *context,
    dispatch_queue_t queue, AudioObjectPropertyListenerBlock block)
{
	const struct selector_info *s = selector_find(a->mSelector);
	struct object *o = object_get(object);
	struct listener *l;

	if (!o)
		return (ERR_BAD_OBJECT);
	if (s && s->io_context && object_is_device(o))
		io_context_of(object, 1);
	l = calloc(1, sizeof(*l));
	l->object = object;
	l->address = *a;
	l->proc = proc;
	l->context = context;
	if (block) {
		l->block_given = block;
		l->block = _Block_copy(block);
		if ((l->queue = queue))
			dispatch_retain(queue);
	}
	pthread_mutex_lock(&lock);
	/* told in the order they were added */
	{
		struct listener **end;

		for (end = &listeners; *end; end = &(*end)->next)
			;
		*end = l;
	}
	pthread_mutex_unlock(&lock);
	return (0);
}

OSStatus
listen_remove(u32 object, const AudioObjectPropertyAddress *a, AudioObjectPropertyListenerProc proc, void *context,
    dispatch_queue_t queue, AudioObjectPropertyListenerBlock block)
{
	struct listener **p, *l;

	if (!object_get(object))
		return (ERR_BAD_OBJECT);
	pthread_mutex_lock(&lock);
	for (p = &listeners; (l = *p); p = &l->next) {
		if (l->object != object || l->address.mSelector != a->mSelector || l->address.mScope != a->mScope || l->address.mElement != a->mElement)
			continue;
		if (proc ? (l->proc == proc && l->context == context) : (l->queue == queue && (l->block_given == block || l->block == block))) {
			*p = l->next;
			listener_free(l);
			break;
		}
	}
	pthread_mutex_unlock(&lock);
	return (0);
}
