/* The HAL object model as a client sees it: the connection to coreaudiod, the objects and their ports, and the public
 * AudioObject calls.  What the client answers by itself and what it sends to another object (a device's volume goes to
 * its volume control, its buffer size to its IO context) follows Apple's client (docs/CLIENT.md).  BSD-2-Clause. */
#include "internal.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static mach_port_t server;
static struct object **objects;
static u32 object_count, object_space;
static CFRunLoopRef client_run_loop;

void
halog(const char *fmt, ...)
{
	static int on = -1;
	char b[256];
	va_list ap;
	int n;

	if (on < 0)
		on = getenv("PEAR_COREAUDIO_LOG") != 0;
	if (!on)
		return;
	n = snprintf(b, sizeof(b), "CoreAudio: ");
	va_start(ap, fmt);
	n += vsnprintf(b + n, sizeof(b) - n - 1, fmt, ap);
	va_end(ap);
	if (n > (int)sizeof(b) - 2)
		n = sizeof(b) - 2;
	b[n++] = '\n';
	write(2, b, n);
}

static int
watch(mach_port_t port, u32 id)
{
	AudioObjectPropertyAddress all = { WILDCARD, WILDCARD, ELEMENT_WILDCARD };

	return (wire_listener(port, id, &all, 1));
}

OSStatus
hal_connect(void)
{
	AudioObjectPropertyAddress power = { FOURCC('p', 'o', 'w', 'h'), SCOPE_GLOBAL, 0 };
	UniChar bundle[256];
	CFBundleRef main_bundle;
	CFStringRef identifier;
	mach_port_t port = 0;
	u32 length = 0, zero = 0;
	OSStatus r = 0;

	pthread_mutex_lock(&lock);
	if (server) {
		pthread_mutex_unlock(&lock);
		return (0);
	}
	if ((main_bundle = CFBundleGetMainBundle()) && (identifier = CFBundleGetIdentifier(main_bundle))) {
		length = (u32)CFStringGetLength(identifier);
		if (length > 256)
			length = 256;
		CFStringGetCharacters(identifier, (CFRange){ 0, length }, bundle);
	}
	/* 8: BOOTSTRAP_PRIVILEGED_SERVER, as Apple's client asks */
	if (bootstrap_look_up2(bootstrap_port, "com.apple.audio.audiohald", &port, 0, 8)) {
		halog("no coreaudiod");
		r = ERR_NOT_RUNNING;
	} else if (!(r = wire_open(port, listen_port(), bundle, length))) {
		server = port;
		watch(server, SYSTEM_OBJECT);
		wire_set_value(server, 30, SYSTEM_OBJECT, &power, &zero, 4);
	}
	pthread_mutex_unlock(&lock);
	return (r);
}

mach_port_t
hal_server(void)
{
	return (hal_connect() ? 0 : server);
}

static struct object *
find(u32 id)
{
	u32 i;

	for (i = 0; i < object_count; i++)
		if (objects[i]->id == id)
			return (objects[i]);
	return (0);
}

static struct object *
insert(u32 id, u32 cls, u32 base, mach_port_t port)
{
	struct object *o;

	pthread_mutex_lock(&lock);
	if (!(o = find(id))) {
		if (object_count == object_space) {
			object_space = object_space ? object_space * 2 : 64;
			objects = realloc(objects, object_space * sizeof(*objects));
		}
		o = calloc(1, sizeof(*o));
		o->id = id;
		objects[object_count++] = o;
	}
	o->cls = cls;
	o->base = base;
	o->port = port;
	pthread_mutex_unlock(&lock);
	return (o);
}

/* entries are never freed: a pointer to one stays valid after the object is gone (its id becomes 0) */
void
object_forget(u32 id)
{
	u32 i;

	pthread_mutex_lock(&lock);
	for (i = 0; i < object_count; i++)
		if (objects[i]->id == id) {
			objects[i]->id = 0;
			objects[i] = objects[--object_count];
			break;
		}
	pthread_mutex_unlock(&lock);
}

int
object_is_device(const struct object *o)
{
	return (o->cls == FOURCC('a', 'd', 'e', 'v') || o->base == FOURCC('a', 'd', 'e', 'v') || o->cls == FOURCC('a', 'a', 'g', 'g'));
}

/* the streams and controls of a device are objects the client listens to from the start: their changes are the device's */
static void
adopt(u32 device)
{
	static const u32 lists[] = { FOURCC('c', 't', 'r', 'l'), FOURCC('s', 't', 'm', '#') };
	struct object *child;
	u32 *ids, n, i, k;

	for (k = 0; k < 2; k++) {
		n = object_words(device, lists[k], SCOPE_GLOBAL, &ids);
		for (i = 0; i < n; i++)
			if (ids[i] != device && (child = object_get(ids[i])))
				child->owner = device;
		free(ids);
	}
}

struct object *
object_get(u32 id)
{
	struct object *o;
	mach_port_t port = 0;
	u32 cls = 0, base = 0;

	if (!id || hal_connect())
		return (0);
	pthread_mutex_lock(&lock);
	o = find(id);
	pthread_mutex_unlock(&lock);
	if (o)
		return (o);
	if (id == SYSTEM_OBJECT)
		return (insert(id, FOURCC('a', 's', 'y', 's'), FOURCC('a', 'o', 'b', 'j'), server));
	if (wire_object_info(server, id, &port, &cls, &base))
		return (0);
	o = insert(id, cls, base, port);
	watch(port, id);
	if (object_is_device(o))
		adopt(id);
	return (o);
}

const struct selector_info *
selector_find(u32 selector)
{
	u32 lo = 0, hi = sizeof(selector_table) / sizeof(selector_table[0]), mid;

	while (lo < hi) {
		mid = (lo + hi) / 2;
		if (selector_table[mid].selector == selector)
			return (&selector_table[mid]);
		if (selector_table[mid].selector < selector)
			lo = mid + 1;
		else
			hi = mid;
	}
	return (0);
}

/* the types of a property: the ones the HAL defines, else the ones the object lists for its custom properties */
static void
types_of(struct object *o, u32 selector, u32 *type, u32 *qualifier)
{
	const struct selector_info *s = selector_find(selector);
	AudioObjectPropertyAddress custom = { FOURCC('c', 'u', 's', 't'), SCOPE_GLOBAL, 0 };
	struct blob b;
	u32 i, *w;

	*type = *qualifier = 0;
	if (s && s->type) {
		*type = s->type;
		*qualifier = s->qualifier;
		return;
	}
	if (selector == custom.mSelector || wire_get_blob(o->port, 19, o->id, &custom, 0, 0, 0, &b))
		return;
	for (w = b.data, i = 0; i + 12 <= b.bytes; i += 12, w += 3)
		if (w[0] == selector) {
			*type = w[1];
			*qualifier = w[2];
		}
	blob_free(&b);
}

/* ---- the forms of the values ---- */
static UniChar *
string_units(CFStringRef s, u32 *units)
{
	CFIndex n = s ? CFStringGetLength(s) : 0;
	UniChar *u = malloc(n * 2 + 2);

	if (n)
		CFStringGetCharacters(s, (CFRange){ 0, n }, u);
	*units = (u32)n;
	return (u);
}

static CFDataRef
plist_data(CFTypeRef plist)
{
	return (plist ? CFPropertyListCreateData(0, plist, 100 /* XML */, 0, 0) : 0);
}

/* the qualifier a caller passes, as it goes on the wire: `*bytes` of `*out` */
struct qualifier {
	const void *data;
	u32 bytes;
	int block;
	UniChar *units;
	CFDataRef plist;
};

static int
qualifier_make(struct qualifier *q, u32 type, u32 bytes, const void *data)
{
	u32 units;

	memset(q, 0, sizeof(*q));
	if (type == FOURCC('c', 'f', 's', 't')) {
		if (bytes < sizeof(CFStringRef) || !data)
			return (ERR_BAD_SIZE);
		q->units = string_units(*(const CFStringRef *)data, &units);
		q->data = q->units;
		q->bytes = units * 2;
		q->block = 1;
	} else if (type == FOURCC('p', 'l', 's', 't')) {
		if (bytes < sizeof(CFTypeRef) || !data || !(q->plist = plist_data(*(const CFTypeRef *)data)))
			return (ERR_BAD_SIZE);
		q->data = CFDataGetBytePtr(q->plist);
		q->bytes = (u32)CFDataGetLength(q->plist);
		q->block = 1;
	} else {
		q->data = data;
		q->bytes = bytes;
		q->block = !(type == FOURCC('u', 'i', '3', '2') || type == FOURCC('f', 'l', '3', '2')) && bytes;
	}
	return (0);
}

static void
qualifier_free(struct qualifier *q)
{
	free(q->units);
	if (q->plist)
		CFRelease(q->plist);
}

void
value_free(struct value *v)
{
	if (v->cf && v->data && *(CFTypeRef *)v->data)
		CFRelease(*(CFTypeRef *)v->data);
	free(v->data);
	memset(v, 0, sizeof(*v));
}

static void
value_put(struct value *v, const void *data, u32 bytes)
{
	v->data = malloc(bytes ? bytes : 1);
	if (bytes)
		memcpy(v->data, data, bytes);
	v->bytes = bytes;
}

static void
value_ref(struct value *v, CFTypeRef ref)
{
	value_put(v, &ref, sizeof(ref));
	v->cf = 1;
}

/* the message that reads a property of `type` with a qualifier of `qtype` */
static int
get_number(u32 type, u32 qtype)
{
	int raw = qtype == FOURCC('r', 'a', 'w', 'w'), str = qtype == FOURCC('c', 'f', 's', 't'), pl = qtype == FOURCC('p', 'l', 's', 't');

	switch (type) {
	case FOURCC('u', 'i', '3', '2'): return (!qtype ? 16 : qtype == FOURCC('u', 'i', '3', '2') ? 17 : str ? 18 : 15);
	case FOURCC('a', 'i', '3', '2'): return (!qtype ? 19 : qtype == FOURCC('a', 'i', '3', '2') ? 20 : 15);
	case FOURCC('c', 'f', 's', 't'): return (!qtype ? 21 : qtype == FOURCC('u', 'i', '3', '2') ? 22 : raw ? 40 : str ? 41 : pl ? 42 : 15);
	case FOURCC('f', 'l', '3', '2'): return (!qtype ? 23 : qtype == FOURCC('f', 'l', '3', '2') ? 24 : 15);
	case FOURCC('f', 'l', '6', '4'): return (!qtype ? 25 : 15);
	case FOURCC('a', 'f', '6', '4'): return (!qtype ? 26 : 15);
	case FOURCC('p', 'l', 's', 't'): return (!qtype ? 27 : raw ? 43 : str ? 44 : pl ? 45 : 15);
	case FOURCC('c', 'u', 'r', 'l'): return (!qtype ? 28 : 15);
	case FOURCC('a', 'i', '6', '4'): return (!qtype ? 55 : qtype == FOURCC('a', 'i', '6', '4') ? 56 : 15);
	}
	return (15);
}

OSStatus
server_get(u32 object, const AudioObjectPropertyAddress *a, u32 qual_bytes, const void *qual, struct value *v)
{
	struct object *o = object_get(object);
	struct qualifier q;
	struct blob b;
	u32 type, qtype, number, word;
	Float64 wide;
	OSStatus r;

	memset(v, 0, sizeof(*v));
	if (!o)
		return (ERR_BAD_OBJECT);
	types_of(o, a->mSelector, &type, &qtype);
	/* a qualifier the property takes is optional: without one the plain message goes */
	if (!qual || !qual_bytes)
		qtype = 0;
	number = get_number(type, qtype);
	if (number == 15 && qtype == 0 && qual_bytes)
		qtype = FOURCC('r', 'a', 'w', 'w');
	if ((r = qualifier_make(&q, qtype, qual ? qual_bytes : 0, qual)))
		return (r);
	switch (number) {
	case 16: case 17: case 18: case 23: case 24:
		if (!(r = wire_get_value(o->port, number, object, a, q.bytes ? q.data : 0, q.bytes, q.block, &word, 4)))
			value_put(v, &word, 4);
		break;
	case 25:
		if (!(r = wire_get_value(o->port, number, object, a, 0, 0, 0, &wide, 8)))
			value_put(v, &wide, 8);
		break;
	default:
		if ((r = wire_get_blob(o->port, number, object, a, q.bytes ? q.data : 0, q.bytes, q.block || number == 15, &b)))
			break;
		switch (number) {
		case 21: case 22: case 40: case 41: case 42:
			value_ref(v, CFStringCreateWithCharacters(0, b.data, b.bytes / 2));
			break;
		case 27: case 43: case 44: case 45: {
			CFDataRef d = CFDataCreate(0, b.data, b.bytes);
			CFTypeRef p = d && b.bytes ? CFPropertyListCreateWithData(0, d, 1 /* mutable containers */, 0, 0) : 0;

			value_ref(v, p);
			if (d)
				CFRelease(d);
			break;
		}
		case 28: {
			CFStringRef s = CFStringCreateWithCharacters(0, b.data, b.bytes / 2);

			value_ref(v, s && b.bytes ? CFURLCreateWithString(0, s, 0) : 0);
			if (s)
				CFRelease(s);
			break;
		}
		default:
			value_put(v, b.data, b.bytes);
			v->array = number != 15;
		}
		blob_free(&b);
	}
	qualifier_free(&q);
	if (r == ERR_BAD_OBJECT && object != SYSTEM_OBJECT)
		object_forget(object);
	return (r);
}

OSStatus
server_set(u32 object, const AudioObjectPropertyAddress *a, u32 qual_bytes, const void *qual, u32 bytes, const void *data)
{
	struct object *o = object_get(object);
	struct qualifier q;
	u32 type, qtype, units, qcount;
	UniChar *u = 0;
	CFDataRef p = 0;
	OSStatus r;

	if (!o)
		return (ERR_BAD_OBJECT);
	types_of(o, a->mSelector, &type, &qtype);
	if (!qual || !qual_bytes)
		qtype = 0;
	if ((r = qualifier_make(&q, qtype, qual ? qual_bytes : 0, qual)))
		return (r);
	qcount = qtype == FOURCC('c', 'f', 's', 't') ? q.bytes / 2 : q.bytes;
	if (type == FOURCC('c', 'f', 's', 't')) {
		int number = !qtype ? 33 : qtype == FOURCC('r', 'a', 'w', 'w') ? 47 : qtype == FOURCC('c', 'f', 's', 't') ? 48 : 49;

		if (bytes < sizeof(CFStringRef)) {
			r = ERR_BAD_SIZE;
		} else {
			u = string_units(*(const CFStringRef *)data, &units);
			r = number == 33 ? wire_set_blob(o->port, number, object, a, u, units * 2, units) :
			    wire_set_generic(o->port, number, object, a, q.data, q.bytes, qcount, u, units * 2, units);
			free(u);
		}
	} else if (type == FOURCC('p', 'l', 's', 't')) {
		int number = !qtype ? 34 : qtype == FOURCC('r', 'a', 'w', 'w') ? 50 : qtype == FOURCC('c', 'f', 's', 't') ? 51 : 52;

		if (bytes < sizeof(CFTypeRef) || !(p = plist_data(*(const CFTypeRef *)data))) {
			r = ERR_BAD_SIZE;
		} else {
			u32 n = (u32)CFDataGetLength(p);

			r = number == 34 ? wire_set_blob(o->port, number, object, a, CFDataGetBytePtr(p), n, n) :
			    wire_set_generic(o->port, number, object, a, q.data, q.bytes, qcount, CFDataGetBytePtr(p), n, n);
			CFRelease(p);
		}
	} else if (!qtype && (type == FOURCC('u', 'i', '3', '2') || type == FOURCC('f', 'l', '3', '2')) && bytes >= 4) {
		r = wire_set_value(o->port, type == FOURCC('u', 'i', '3', '2') ? 30 : 31, object, a, data, 4);
	} else if (!qtype && type == FOURCC('f', 'l', '6', '4') && bytes >= 8) {
		r = wire_set_value(o->port, 32, object, a, data, 8);
	} else if (!qtype && type == FOURCC('a', 'i', '3', '2')) {
		r = wire_set_blob(o->port, 46, object, a, data, bytes, bytes / 4);
	} else if (!qtype && type == FOURCC('a', 'i', '6', '4')) {
		r = wire_set_blob(o->port, 57, object, a, data, bytes, bytes / 8);
	} else {
		r = wire_set_generic(o->port, 29, object, a, q.data, q.bytes, q.bytes, data, bytes, bytes);
	}
	qualifier_free(&q);
	return (r);
}

u32
object_words(u32 id, u32 selector, u32 scope, u32 **words)
{
	AudioObjectPropertyAddress a = { selector, scope, 0 };
	struct value v;

	*words = 0;
	if (server_get(id, &a, 0, 0, &v))
		return (0);
	*words = v.data;
	return (v.bytes / 4);
}

u32
object_word(u32 id, u32 selector, u32 scope, u32 fallback)
{
	u32 *w, n = object_words(id, selector, scope, &w), r;

	r = n ? w[0] : fallback;
	free(w);
	return (r);
}

/* ---- where a property of a device really lives ---- */
static u32
find_control(u32 device, u32 cls, u32 scope, u32 element)
{
	u32 *ids, n, i, found = 0;
	struct object *o;

	n = object_words(device, FOURCC('c', 't', 'r', 'l'), SCOPE_GLOBAL, &ids);
	for (i = 0; i < n && !found; i++) {
		o = object_get(ids[i]);
		if (o && o->cls == cls && object_word(ids[i], FOURCC('c', 's', 'c', 'p'), SCOPE_GLOBAL, 0) == scope &&
		    object_word(ids[i], FOURCC('c', 'e', 'l', 'm'), SCOPE_GLOBAL, 0) == element)
			found = ids[i];
	}
	free(ids);
	return (found);
}

/* the stream of `device` that carries channel `element` (0: the first) in the scope */
static u32
find_stream(u32 device, u32 scope, u32 element)
{
	u32 *ids, n, i, found = 0, start;

	n = object_words(device, FOURCC('s', 't', 'm', '#'), scope == SCOPE_INPUT ? SCOPE_INPUT : SCOPE_OUTPUT, &ids);
	for (i = 0; i < n; i++) {
		start = object_word(ids[i], FOURCC('s', 'c', 'h', 'n'), SCOPE_GLOBAL, 1);
		if (!found || (element && start <= element))
			found = ids[i];
	}
	free(ids);
	return (found);
}

static int
is_stream_selector(u32 s)
{
	static const u32 list[] = { FOURCC('s', 'f', 'm', 't'), FOURCC('s', 'f', 'm', '#'), FOURCC('s', 'f', 'm', '?'), FOURCC('s', 'f', 'm', 'a'),
	    FOURCC('s', 'f', 'm', 'm'), FOURCC('p', 'f', 't', ' '), FOURCC('p', 'f', 't', '#'), FOURCC('p', 'f', 't', '?'), FOURCC('p', 'f', 't', 'a'), FOURCC('p', 'f', 't', 'm') };
	u32 i;

	for (i = 0; i < sizeof(list) / sizeof(list[0]); i++)
		if (list[i] == s)
			return (1);
	return (0);
}

/* the properties with a C string, which the client makes from the CFString one */
static u32
string_form(u32 s)
{
	switch (s) {
	case FOURCC('n', 'a', 'm', 'e'): return (FOURCC('l', 'n', 'a', 'm'));
	case FOURCC('m', 'a', 'k', 'r'): return (FOURCC('l', 'm', 'a', 'k'));
	case FOURCC('c', 'n', 'n', 'm'): return (FOURCC('l', 'c', 'n', 'n'));
	case FOURCC('c', 'c', 'n', 'm'): return (FOURCC('l', 'c', 'c', 'n'));
	case FOURCC('c', 'h', 'n', 'm'): return (FOURCC('l', 'c', 'h', 'n'));
	}
	return (0);
}

/* the object and address that answer `a` asked of `id` */
static OSStatus
route(u32 id, const AudioObjectPropertyAddress *a, u32 *target, AudioObjectPropertyAddress *out)
{
	const struct selector_info *s = selector_find(a->mSelector);
	struct object *o = object_get(id);
	u32 other = 0;

	if (!o)
		return (ERR_BAD_OBJECT);
	*target = id;
	*out = *a;
	/* the system object has no base class */
	if (id == SYSTEM_OBJECT && a->mSelector == FOURCC('b', 'c', 'l', 's'))
		return (ERR_UNKNOWN_PROPERTY);
	if (string_form(a->mSelector) && object_is_device(o))
		out->mSelector = string_form(a->mSelector);
	if (!object_is_device(o))
		return (0);
	/* a device's virtual main volume is its volume control */
	if (a->mSelector == FOURCC('v', 'm', 'v', 'c') && !a->mElement && (other = find_control(id, FOURCC('v', 'l', 'm', 'e'), a->mScope, 0))) {
		*target = other;
		*out = (AudioObjectPropertyAddress){ FOURCC('l', 'c', 's', 'v'), SCOPE_GLOBAL, 0 };
	} else if (s && s->io_context) {
		if (!(other = io_context_of(id, 1)))
			return (ERR_BAD_DEVICE);
		*target = other;
	} else if (s && s->control_class) {
		/* a device has one clock: its control answers on every side */
		other = find_control(id, s->control_class, s->control_play_through ? SCOPE_PLAYTHROUGH :
		    s->control_class == FOURCC('c', 'l', 'c', 'k') ? SCOPE_GLOBAL : a->mScope, a->mElement);
		if (other) {
			*target = other;
			*out = (AudioObjectPropertyAddress){ s->control_selector, SCOPE_GLOBAL, 0 };
		}
	} else if (is_stream_selector(a->mSelector)) {
		if (!(other = find_stream(id, a->mScope, a->mElement)))
			return (ERR_UNKNOWN_PROPERTY);
		*target = other;
		*out = (AudioObjectPropertyAddress){ a->mSelector, SCOPE_GLOBAL, 0 };
	}
	return (0);
}

static u32
device_with_uid(CFStringRef uid)
{
	AudioObjectPropertyAddress a = { FOURCC('u', 'i', 'd', ' '), SCOPE_GLOBAL, 0 };
	u32 *ids, n, i, found = 0;
	struct value v;

	n = object_words(SYSTEM_OBJECT, FOURCC('d', 'e', 'v', '#'), SCOPE_GLOBAL, &ids);
	for (i = 0; i < n && !found; i++)
		if (!server_get(ids[i], &a, 0, 0, &v)) {
			if (v.cf && *(CFTypeRef *)v.data && uid && CFEqual(*(CFTypeRef *)v.data, uid))
				found = ids[i];
			value_free(&v);
		}
	free(ids);
	return (found);
}

static void drop_hidden(struct value *v);
static void buffer_sizes(u32 id, u32 scope, struct value *v);
static int is_name(u32 s);
static void localize(u32 id, u32 selector, struct value *v);
static void system_owned(struct value *v);
static int client_answers(u32 id, const AudioObjectPropertyAddress *a, struct value *v);

static OSStatus
client_get(u32 id, const AudioObjectPropertyAddress *a, u32 qual_bytes, const void *qual, struct value *v)
{
	AudioObjectPropertyAddress to;
	u32 target, found;
	OSStatus r;

	memset(v, 0, sizeof(*v));
	if (id == SYSTEM_OBJECT && a->mSelector == FOURCC('r', 'n', 'l', 'p')) {
		value_put(v, &client_run_loop, sizeof(client_run_loop));
		return (0);
	}
	if (id == SYSTEM_OBJECT && a->mSelector == FOURCC('u', 'i', 'd', 'd')) {
		if (qual_bytes < sizeof(CFStringRef) || !qual)
			return (ERR_BAD_SIZE);
		found = device_with_uid(*(const CFStringRef *)qual);
		value_put(v, &found, 4);
		return (0);
	}
	if (client_answers(id, a, v))
		return (0);
	if ((r = route(id, a, &target, &to)))
		return (r);
	if ((r = server_get(target, &to, qual_bytes, qual, v)))
		return (r);
	if (id == SYSTEM_OBJECT && a->mSelector == FOURCC('d', 'e', 'v', '#'))
		drop_hidden(v);
	if (id == SYSTEM_OBJECT && a->mSelector == FOURCC('o', 'w', 'n', 'd'))
		system_owned(v);
	if (a->mSelector == FOURCC('s', 'l', 'a', 'y') && id != SYSTEM_OBJECT)
		buffer_sizes(id, a->mScope, v);
	if (is_name(a->mSelector) && v->cf && id != SYSTEM_OBJECT)
		localize(id, a->mSelector, v);
	if (string_form(a->mSelector) && v->cf) {
		CFStringRef s = *(CFStringRef *)v->data;
		char text[512] = "";
		u32 told;

		if (s)
			CFStringGetCString(s, text, sizeof(text), 0 /* Mac Roman */);
		told = v->told;
		value_free(v);
		value_put(v, text, (u32)strlen(text) + 1);
		v->array = 1;
		v->least = sizeof(CFStringRef);
		v->told = told;
	}
	return (0);
}

#define VALUE_TRANSLATION 32		/* sizeof(AudioValueTranslation) */

/* a device's names of its clock sources and data sources: AudioValueTranslation in the data, the item's id in and its name out */
static int
is_item_name(u32 selector)
{
	return (selector == FOURCC('l', 'c', 's', 'n') || selector == FOURCC('l', 's', 'c', 'n'));
}

static OSStatus
item_name(u32 id, const AudioObjectPropertyAddress *a, void *data)
{
	struct translation { void *in; u32 in_bytes; void *out; u32 out_bytes; } *t = data;
	struct value v;
	OSStatus r;

	if (!t->in || !t->out || t->in_bytes != 4 || t->out_bytes != sizeof(CFStringRef))
		return (ERR_BAD_SIZE);
	/* the control answers 'scin' with the item's id as the qualifier */
	if ((r = client_get(id, a, 4, t->in, &v)))
		return (r);
	if (v.bytes == sizeof(CFStringRef)) {
		*(CFStringRef *)t->out = *(CFStringRef *)v.data;
		v.cf = 0;	/* the caller's now */
	} else
		r = ERR_UNKNOWN_PROPERTY;
	value_free(&v);
	return (r);
}

/* what room a caller's buffer must have, as Apple's client has it (measured, tests/hal_diff.c) */
enum { EXACT, AT_LEAST, WHOLE_IDS, CUT };
static int
size_rule(u32 id, u32 selector, const struct value *v)
{
	switch (selector) {
	case FOURCC('c', 'l', 'a', 's'): case FOURCC('s', 't', 'd', 'v'): case FOURCC('l', 'i', 'v', 'n'): case FOURCC('v', 'm', 'v', 'c'):
		return (EXACT);
	case FOURCC('o', 'w', 'n', 'd'): case FOURCC('d', 'e', 'v', '#'): case FOURCC('s', 't', 'm', '#'): case FOURCC('b', 'o', 'x', '#'):
	case FOURCC('p', 'l', 'g', '#'): case FOURCC('c', 'l', 'k', '#'): case FOURCC('p', 'r', 's', '#'): case FOURCC('t', 'p', 's', '#'):
		return (WHOLE_IDS);
	case FOURCC('s', 'f', 'm', 't'): case FOURCC('s', 'f', 'm', '#'): case FOURCC('s', 'f', 'm', 'a'): case FOURCC('p', 'f', 't', ' '):
	case FOURCC('p', 'f', 't', '#'): case FOURCC('p', 'f', 't', 'a'): case FOURCC('f', 's', 'i', 'z'): case FOURCC('f', 's', 'z', '#'):
	case FOURCC('m', 'x', 'i', 'o'):
		return (CUT);
	}
	if (v->array)
		return (CUT);
	return (id == SYSTEM_OBJECT ? EXACT : AT_LEAST);
}

/* the system object owns everything its lists name, hidden devices too */
static void
system_owned(struct value *v)
{
	static const u32 lists[] = { FOURCC('p', 'l', 'g', '#'), FOURCC('b', 'o', 'x', '#'), FOURCC('c', 'l', 'k', '#'),
	    FOURCC('d', 'e', 'v', '#'), FOURCC('p', 'r', 's', '#') };
	AudioObjectPropertyAddress a = { 0, SCOPE_GLOBAL, 0 };
	struct object *o = object_get(SYSTEM_OBJECT);
	struct value part;
	u32 i, ids[512], n = 0;

	for (i = 0; o && i < sizeof(lists) / sizeof(lists[0]); i++) {
		a.mSelector = lists[i];
		if (server_get(SYSTEM_OBJECT, &a, 0, 0, &part))
			continue;
		if (n + part.bytes / 4 <= 512) {
			memcpy(ids + n, part.data, part.bytes);
			n += part.bytes / 4;
		}
		value_free(&part);
	}
	if (!n)
		return;
	value_free(v);
	value_put(v, ids, n * 4);
	v->array = 1;
}

/* what the client works out itself: the buffer size in bytes from the one in frames, and two of its own settings */
static u32 unload_allowed = 1;
static int
client_answers(u32 id, const AudioObjectPropertyAddress *a, struct value *v)
{
	AudioObjectPropertyAddress frames = { a->mSelector == FOURCC('b', 's', 'i', 'z') ? FOURCC('f', 's', 'i', 'z') : FOURCC('f', 's', 'z', '#'),
	    SCOPE_GLOBAL, 0 };
	AudioObjectPropertyAddress format = { FOURCC('s', 'f', 'm', 't'), a->mScope == SCOPE_INPUT ? SCOPE_INPUT : SCOPE_OUTPUT, 1 };
	AudioStreamBasicDescription d;
	struct object *o = object_get(id);
	u32 size, n, zero = 0, bytes;
	Float64 range[2];

	if (id == SYSTEM_OBJECT && a->mSelector == FOURCC('u', 'n', 'l', 'd')) {
		value_put(v, &unload_allowed, 4);
		return (1);
	}
	if (!o || !object_is_device(o))
		return (0);
	if (a->mSelector == FOURCC('m', 'x', 'i', 'o')) {
		value_put(v, &zero, 4);
		return (1);
	}
	if (a->mSelector != FOURCC('b', 's', 'i', 'z') && a->mSelector != FOURCC('b', 's', 'z', '#'))
		return (0);
	/* global: the output's frames, the input's of a device that only records; a scope with no stream counts a byte a frame */
	size = sizeof(d);
	if (AudioObjectGetPropertyData(id, &format, 0, 0, &size, &d)) {
		format.mScope = SCOPE_INPUT;
		size = sizeof(d);
		if (a->mScope != SCOPE_GLOBAL || AudioObjectGetPropertyData(id, &format, 0, 0, &size, &d))
			d.mBytesPerFrame = 1;
	}
	if (a->mSelector == FOURCC('b', 's', 'i', 'z')) {
		size = 4;
		if (AudioObjectGetPropertyData(id, &frames, 0, 0, &size, &n))
			return (0);
		bytes = n * d.mBytesPerFrame;
		value_put(v, &bytes, 4);
	} else {
		size = sizeof(range);
		if (AudioObjectGetPropertyData(id, &frames, 0, 0, &size, range))
			return (0);
		range[0] *= d.mBytesPerFrame;
		range[1] *= d.mBytesPerFrame;
		value_put(v, range, sizeof(range));
	}
	return (1);
}

/* the names of a driver's objects are keys of its bundle's Localizable.strings: the host translates them (AudioServerPlugIn.h) */
static int
is_name(u32 s)
{
	return (s == FOURCC('l', 'n', 'a', 'm') || s == FOURCC('l', 'm', 'a', 'k') || s == FOURCC('l', 'c', 'n', 'n') || s == FOURCC('l', 'c', 'c', 'n') ||
	    s == FOURCC('l', 'c', 'h', 'n') || string_form(s) != 0);
}

static void
localize(u32 id, u32 selector, struct value *v)
{
	AudioObjectPropertyAddress a = { FOURCC('r', 's', 'r', 'c'), SCOPE_GLOBAL, 0 };
	struct object *o = object_get(id);
	CFStringRef *name = v->data, path = 0, found = 0;
	CFBundleRef bundle = 0;
	CFURLRef url = 0;
	struct value r;
	char text[512] = "";

	if (!o || !*name)
		return;
	if (o->owner)
		o = object_get(o->owner);
	if (!o || server_get(o->id, &a, 0, 0, &r))
		return;
	if (r.cf && (path = *(CFStringRef *)r.data) && (url = CFURLCreateWithFileSystemPath(0, path, 0 /* POSIX */, 1)) &&
	    (bundle = CFBundleCreate(0, url)))
		found = CFBundleCopyLocalizedString(bundle, *name, *name, 0);
	value_free(&r);
	if (found) {
		/* 'name' still says the size of the key */
		CFStringGetCString(*name, text, sizeof(text), 0);
		if (string_form(selector))
			v->told = (u32)strlen(text) + 1;
		CFRelease(*name);
		*name = found;
	}
	if (bundle)
		CFRelease(bundle);
	if (url)
		CFRelease(url);
}

/* 'slay' says the bytes of each buffer for this program's buffer size, which only the client knows for sure */
static void
buffer_sizes(u32 id, u32 scope, struct value *v)
{
	AudioObjectPropertyAddress frames = { FOURCC('f', 's', 'i', 'z'), SCOPE_GLOBAL, 0 };
	AudioBufferList *l = v->data;
	u32 i, n = 0, size = 4;

	if (v->bytes < sizeof(AudioBufferList) || AudioObjectGetPropertyData(id, &frames, 0, 0, &size, &n))
		return;
	for (i = 0; i < l->mNumberBuffers && (void *)&l->mBuffers[i + 1] <= (void *)((char *)v->data + v->bytes); i++)
		l->mBuffers[i].mDataByteSize = n * l->mBuffers[i].mNumberChannels * 4 /* the HAL's samples are 32 bit floats */;
}

/* the devices a program is shown: the hidden ones are not among them (they can still be asked for by UID) */
static void
drop_hidden(struct value *v)
{
	u32 *ids = v->data, n = v->bytes / 4, i, k = 0;

	for (i = 0; i < n; i++)
		if (!object_word(ids[i], FOURCC('h', 'i', 'd', 'n'), SCOPE_GLOBAL, 0))
			ids[k++] = ids[i];
	v->bytes = k * 4;
}

EXPORT Boolean
AudioObjectHasProperty(AudioObjectID id, const AudioObjectPropertyAddress *a)
{
	AudioObjectPropertyAddress to;
	struct object *o;
	u32 target, has = 0;

	if (!a)
		return (0);
	if (id == SYSTEM_OBJECT && (a->mSelector == FOURCC('r', 'n', 'l', 'p') || a->mSelector == FOURCC('u', 'i', 'd', 'd')))
		return (!hal_connect());
	{
		struct value v;

		memset(&v, 0, sizeof(v));
		if (client_answers(id, a, &v)) {
			value_free(&v);
			return (1);
		}
	}
	if (route(id, a, &target, &to) || !(o = object_get(target)) || wire_has(o->port, target, &to, &has))
		return (0);
	return (has != 0);
}

EXPORT OSStatus
AudioObjectIsPropertySettable(AudioObjectID id, const AudioObjectPropertyAddress *a, Boolean *settable)
{
	AudioObjectPropertyAddress to;
	struct object *o;
	u32 target, yes = 0;
	OSStatus r;

	if (!a || !settable)
		return (ERR_ILLEGAL);
	if (id == SYSTEM_OBJECT && a->mSelector == FOURCC('r', 'n', 'l', 'p')) {
		*settable = 1;
		return (0);
	}
	{
		struct value v;

		memset(&v, 0, sizeof(v));
		if (client_answers(id, a, &v)) {
			value_free(&v);
			*settable = a->mSelector != FOURCC('b', 's', 'z', '#');
			return (0);
		}
	}
	if ((r = route(id, a, &target, &to)))
		return (r);
	/* a stream's available formats are set through the same message as its format */
	if (target != id && (a->mSelector == FOURCC('s', 'f', 'm', 'a') || a->mSelector == FOURCC('p', 'f', 't', 'a')))
		to.mSelector = a->mSelector == FOURCC('s', 'f', 'm', 'a') ? FOURCC('s', 'f', 'm', 't') : FOURCC('p', 'f', 't', ' ');
	if (!(o = object_get(target)))
		return (ERR_BAD_OBJECT);
	if (!(r = wire_settable(o->port, target, &to, &yes)))
		*settable = yes != 0;
	return (r);
}

EXPORT OSStatus
AudioObjectGetPropertyDataSize(AudioObjectID id, const AudioObjectPropertyAddress *a, u32 qual_bytes, const void *qual, u32 *size)
{
	struct value v;
	OSStatus r;

	if (!a || !size)
		return (ERR_ILLEGAL);
	if (is_item_name(a->mSelector) && AudioObjectHasProperty(id, a)) {
		*size = VALUE_TRANSLATION;
		return (0);
	}
	if (!(r = client_get(id, a, qual_bytes, qual, &v))) {
		*size = v.told ? v.told : v.bytes;
		value_free(&v);
	} else if (AudioObjectHasProperty(id, a)) {
		/* a property that only answers with something handed in still says how big its answer is */
		const struct selector_info *s = selector_find(a->mSelector);

		if (s && s->type == FOURCC('f', 'l', '3', '2') && s->qualifier == FOURCC('f', 'l', '3', '2'))
			*size = 4, r = 0;
		else if (s && s->type == FOURCC('c', 'u', 'r', 'l'))
			*size = sizeof(CFStringRef), r = 0;
		else if (a->mSelector == FOURCC('c', 'l', 'k', 'k'))
			*size = 4, r = 0;
	}
	return (r);
}

EXPORT OSStatus
AudioObjectGetPropertyData(AudioObjectID id, const AudioObjectPropertyAddress *a, u32 qual_bytes, const void *qual, u32 *size, void *data)
{
	struct value v;
	u32 n;
	OSStatus r;

	if (!a || !size || (!data && *size))
		return (ERR_ILLEGAL);
	if (a->mSelector == FOURCC('s', 'u', 's', 'e'))
		return (io_stream_usage(id, a->mScope, data, *size, 0));
	if (is_item_name(a->mSelector) && AudioObjectHasProperty(id, a)) {
		if (*size == VALUE_TRANSLATION)
			return (item_name(id, a, data));
		*size = 0;
		return (ERR_BAD_SIZE);
	}
	if ((r = client_get(id, a, qual_bytes, qual, &v))) {
		if (r == FOURCC('w', 'h', 'a', 't'))
			*size = 0;	/* as a Mac's */
		return (r);
	}
	n = v.bytes;
	switch (size_rule(id, a->mSelector, &v)) {
	case EXACT:
		if (*size != n)
			goto bad_size;
		break;
	case AT_LEAST:
		if (*size < n)
			goto bad_size;
		break;
	case WHOLE_IDS:
		if (n > *size)
			n = *size & ~3u;
		break;
	default:
		if (*size < v.least)
			goto bad_size;
		if (n > *size)
			n = *size;
	}
	if (n)
		memcpy(data, v.data, n);
	*size = n;
	v.cf = 0;	/* the reference is the caller's now */
	value_free(&v);
	return (0);
bad_size:
	value_free(&v);
	*size = 0;
	return (ERR_BAD_SIZE);
}

EXPORT OSStatus
AudioObjectSetPropertyData(AudioObjectID id, const AudioObjectPropertyAddress *a, u32 qual_bytes, const void *qual, u32 size, const void *data)
{
	AudioObjectPropertyAddress to;
	u32 target;
	OSStatus r;

	if (a && data && size == 4 && id == SYSTEM_OBJECT && a->mSelector == FOURCC('u', 'n', 'l', 'd')) {
		unload_allowed = *(const u32 *)data;
		return (0);
	}
	if (a && data && size == 4 && a->mSelector == FOURCC('b', 's', 'i', 'z')) {
		/* bytes: asked for in frames */
		AudioObjectPropertyAddress format = { FOURCC('s', 'f', 'm', 't'), a->mScope == SCOPE_INPUT ? SCOPE_INPUT : SCOPE_OUTPUT, 1 };
		AudioObjectPropertyAddress frames = { FOURCC('f', 's', 'i', 'z'), SCOPE_GLOBAL, 0 };
		AudioStreamBasicDescription d;
		u32 size = sizeof(d), n;

		if (!AudioObjectGetPropertyData(id, &format, 0, 0, &size, &d) && d.mBytesPerFrame) {
			n = *(const u32 *)data / d.mBytesPerFrame;
			return (AudioObjectSetPropertyData(id, &frames, 0, 0, 4, &n));
		}
	}
	if (!a || (!data && size))
		return (ERR_ILLEGAL);
	if (a->mSelector == FOURCC('s', 'u', 's', 'e'))
		return (io_stream_usage(id, a->mScope, (void *)data, size, 1));
	if (id == SYSTEM_OBJECT && a->mSelector == FOURCC('r', 'n', 'l', 'p')) {
		if (size < sizeof(client_run_loop))
			return (ERR_BAD_SIZE);
		client_run_loop = *(const CFRunLoopRef *)data;
		return (0);
	}
	if ((r = route(id, a, &target, &to)))
		return (r);
	return (server_set(target, &to, qual_bytes, qual, size, data));
}

EXPORT OSStatus
AudioObjectAddPropertyListener(AudioObjectID id, const AudioObjectPropertyAddress *a, AudioObjectPropertyListenerProc proc, void *context)
{
	if (!a || !proc)
		return (ERR_ILLEGAL);
	return (listen_add(id, a, proc, context, 0, 0));
}

EXPORT OSStatus
AudioObjectRemovePropertyListener(AudioObjectID id, const AudioObjectPropertyAddress *a, AudioObjectPropertyListenerProc proc, void *context)
{
	if (!a || !proc)
		return (ERR_ILLEGAL);
	return (listen_remove(id, a, proc, context, 0, 0));
}

EXPORT OSStatus
AudioObjectAddPropertyListenerBlock(AudioObjectID id, const AudioObjectPropertyAddress *a, dispatch_queue_t queue, AudioObjectPropertyListenerBlock block)
{
	if (!a || !block)
		return (ERR_ILLEGAL);
	return (listen_add(id, a, 0, 0, queue, block));
}

EXPORT OSStatus
AudioObjectRemovePropertyListenerBlock(AudioObjectID id, const AudioObjectPropertyAddress *a, dispatch_queue_t queue, AudioObjectPropertyListenerBlock block)
{
	if (!a || !block)
		return (ERR_ILLEGAL);
	return (listen_remove(id, a, 0, 0, queue, block));
}
