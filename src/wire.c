/* The messages of the HAL to coreaudiod: the client side of Apple's MIG subsystem HALB_MIGServer, written by hand from
 * the layouts seen on the wire between Apple's client and Apple's coreaudiod (tools/hal-trace, docs/HAL-PROTOCOL.md).
 * BSD-2-Clause. */
#include "internal.h"

#define BASE 1010000
#define ROUND4(n) (((n) + 3) & ~3u)

union message {
	mach_header h;
	u32 w[128];
};

static void
ndr(u32 *w)
{
	w[0] = 0;
	w[1] = 1;	/* NDR_record: little endian */
}

static void
address(u32 *w, u32 object, const AudioObjectPropertyAddress *a)
{
	w[0] = object;
	w[1] = a->mSelector;
	w[2] = a->mScope;
	w[3] = a->mElement;
}

static void
port_descriptor(u32 *w, mach_port_t name, u32 disposition)
{
	w[0] = name;
	w[1] = 0;
	w[2] = disposition << 16;	/* {u16 pad, u8 disposition, u8 type = port} */
}

static void
ool_descriptor(u32 *w, const void *data, u32 bytes)
{
	u64 p = (u64)(uintptr_t)data;

	memcpy(w, &p, 8);
	w[2] = 0x01000100;	/* virtual copy, not deallocated: type OOL (1) in the top byte, copy (1) in the second */
	w[3] = bytes;
}

/* send the request and wait for its reply in the same buffer.  A reply that does not hold what the caller expects is an
 * unspecified error; the return code of the server is passed on. */
static OSStatus
call(mach_port_t port, union message *m, int number, u32 size, int complex)
{
	mach_port_t reply = mig_get_reply_port();
	int kr;

	m->h.bits = COPY_SEND | (MAKE_SEND_ONCE << 8) | (complex ? COMPLEX : 0);
	m->h.size = size;
	m->h.remote = port;
	m->h.local = reply;
	m->h.voucher = 0;
	m->h.id = BASE + number;
	kr = mach_msg(&m->h, SEND_MSG | RCV_MSG, size, sizeof(*m), reply, 0, 0);
	if (kr) {
		mig_dealloc_reply_port(reply);
		halog("message %d: mach_msg 0x%x", BASE + number, kr);
		return (ERR_UNSPECIFIED);
	}
	mig_put_reply_port(reply);
	if (m->h.id != BASE + 100 + number)
		return (ERR_UNSPECIFIED);
	if (!(m->h.bits & COMPLEX))	/* {header, NDR, return code, values} */
		return (m->h.size >= 0x24 ? (OSStatus)m->w[8] : ERR_UNSPECIFIED);
	return (0);
}

static OSStatus
call_oneway(mach_port_t port, union message *m, int number, u32 size)
{
	int kr;

	m->h.bits = COPY_SEND;
	m->h.size = size;
	m->h.remote = port;
	m->h.local = 0;
	m->h.voucher = 0;
	m->h.id = BASE + number;
	kr = mach_msg(&m->h, SEND_MSG, size, 0, 0, 0, 0);
	return (kr ? ERR_UNSPECIFIED : 0);
}

void
blob_free(struct blob *b)
{
	if (b->data)
		vm_deallocate(mach_task_self_, (uintptr_t)b->data, b->bytes);
	b->data = 0;
	b->bytes = b->count = 0;
}

/* a complex reply with one block: {header, 1, OOL descriptor, NDR, count} */
static OSStatus
reply_blob(union message *m, struct blob *out)
{
	u64 p;

	if (!(m->h.bits & COMPLEX) || m->h.size < 0x38)
		return (ERR_UNSPECIFIED);
	memcpy(&p, m->w + 7, 8);
	out->data = (void *)(uintptr_t)p;
	out->bytes = m->w[10];
	out->count = m->w[13];
	return (0);
}

/* The arguments of System_Open in its latest form: the client's port for notifications and control, its bundle
 * identifier, then five numbers as a program linked against the macOS 26 SDK sends them. */
OSStatus
wire_open(mach_port_t server, mach_port_t notify_port, const UniChar *bundle_id, u32 bundle_length)
{
	union message m;
	u32 *w;

	memset(&m, 0, sizeof(m));
	m.w[6] = 2;
	port_descriptor(m.w + 7, notify_port, MAKE_SEND);
	ool_descriptor(m.w + 10, bundle_id, bundle_length * 2);
	w = m.w + 14;
	ndr(w);
	w[2] = 1;
	w[3] = 0;
	w[4] = 20;
	w[5] = 0;
	w[6] = bundle_length;
	w[7] = 4;
	return (call(server, &m, 71, 0x58, 1));
}

OSStatus
wire_object_info(mach_port_t port, u32 object, mach_port_t *object_port, u32 *cls, u32 *base)
{
	union message m;
	OSStatus r;

	ndr(m.w + 6);
	m.w[8] = object;
	if ((r = call(port, &m, 2, 0x24, 0)))
		return (r);
	/* {header, 1, port descriptor, NDR, class, base class} */
	if (!(m.h.bits & COMPLEX) || m.h.size < 0x38)
		return (ERR_UNSPECIFIED);
	*object_port = m.w[7];
	*cls = m.w[12];
	*base = m.w[13];
	return (0);
}

static OSStatus
ask(mach_port_t port, int number, u32 object, const AudioObjectPropertyAddress *a, u32 *answer)
{
	union message m;
	OSStatus r;

	ndr(m.w + 6);
	address(m.w + 8, object, a);
	if ((r = call(port, &m, number, 0x30, 0)))
		return (r);
	*answer = m.w[9] != 0;
	return (0);
}

OSStatus wire_has(mach_port_t port, u32 object, const AudioObjectPropertyAddress *a, u32 *has) { return ask(port, 13, object, a, has); }
OSStatus wire_settable(mach_port_t port, u32 object, const AudioObjectPropertyAddress *a, u32 *settable) { return ask(port, 14, object, a, settable); }

/* a Get request: the qualifier out of line ({header, 1, descriptor, NDR, address, count}) or as one word after the
 * address.  A string is counted in UTF-16 units, an array of numbers in numbers. */
static OSStatus
get_request(mach_port_t port, union message *m, int number, u32 object, const AudioObjectPropertyAddress *a,
    const void *qual, u32 qual_bytes, int qual_block)
{
	if (qual_block) {
		m->w[6] = 1;
		ool_descriptor(m->w + 7, qual, qual_bytes);
		ndr(m->w + 11);
		address(m->w + 13, object, a);
		m->w[17] = (number == 18 || number == 41 || number == 44) ? qual_bytes / 2 : number == 20 ? qual_bytes / 4 : qual_bytes;
		return (call(port, m, number, 0x48, 1));
	}
	ndr(m->w + 6);
	address(m->w + 8, object, a);
	m->w[12] = 0;
	if (qual && qual_bytes >= 4)
		memcpy(m->w + 12, qual, 4);
	return (call(port, m, number, qual ? 0x34 : 0x30, 0));
}

OSStatus
wire_get_value(mach_port_t port, int number, u32 object, const AudioObjectPropertyAddress *a, const void *qual,
    u32 qual_bytes, int qual_block, void *value, u32 bytes)
{
	union message m;
	OSStatus r;

	if ((r = get_request(port, &m, number, object, a, qual, qual_bytes, qual_block)))
		return (r);
	if ((m.h.bits & COMPLEX) || m.h.size < 0x24 + bytes)
		return (ERR_UNSPECIFIED);
	memcpy(value, m.w + 9, bytes);
	return (0);
}

OSStatus
wire_get_blob(mach_port_t port, int number, u32 object, const AudioObjectPropertyAddress *a, const void *qual,
    u32 qual_bytes, int qual_block, struct blob *out)
{
	union message m;
	OSStatus r;

	memset(out, 0, sizeof(*out));
	if ((r = get_request(port, &m, number, object, a, qual, qual_bytes, qual_block)))
		return (r);
	return (reply_blob(&m, out));
}

OSStatus
wire_set_value(mach_port_t port, int number, u32 object, const AudioObjectPropertyAddress *a, const void *value, u32 bytes)
{
	union message m;

	ndr(m.w + 6);
	address(m.w + 8, object, a);
	m.w[12] = m.w[13] = 0;
	memcpy(m.w + 12, value, bytes);
	return (call(port, &m, number, 0x30 + ROUND4(bytes), 0));
}

OSStatus
wire_set_blob(mach_port_t port, int number, u32 object, const AudioObjectPropertyAddress *a, const void *data, u32 bytes, u32 count)
{
	union message m;

	m.w[6] = 1;
	ool_descriptor(m.w + 7, data, bytes);
	ndr(m.w + 11);
	address(m.w + 13, object, a);
	m.w[17] = count;
	return (call(port, &m, number, 0x48, 1));
}

OSStatus
wire_set_generic(mach_port_t port, int number, u32 object, const AudioObjectPropertyAddress *a, const void *qual,
    u32 qual_bytes, u32 qual_count, const void *data, u32 bytes, u32 count)
{
	union message m;

	m.w[6] = 2;
	ool_descriptor(m.w + 7, qual, qual_bytes);
	ool_descriptor(m.w + 11, data, bytes);
	ndr(m.w + 15);
	address(m.w + 17, object, a);
	m.w[21] = qual_count;
	m.w[22] = count;
	return (call(port, &m, number, 0x5c, 1));
}

OSStatus
wire_listener(mach_port_t port, u32 object, const AudioObjectPropertyAddress *a, int add)
{
	union message m;

	ndr(m.w + 6);
	address(m.w + 8, object, a);
	return (call_oneway(port, &m, add ? 35 : 36, 0x30));
}

static OSStatus
create_from_plist(mach_port_t port, int number, const void *plist, u32 bytes, u32 *id)
{
	union message m;
	OSStatus r;

	m.w[6] = 1;
	ool_descriptor(m.w + 7, plist, bytes);
	ndr(m.w + 11);
	m.w[13] = bytes;
	if ((r = call(port, &m, number, 0x38, 1)))
		return (r);
	if ((m.h.bits & COMPLEX) || m.h.size < 0x28)
		return (ERR_UNSPECIFIED);
	*id = m.w[9];
	return (0);
}

static OSStatus
tell(mach_port_t port, int number, u32 object)
{
	union message m;

	ndr(m.w + 6);
	m.w[8] = object;
	return (call(port, &m, number, 0x24, 0));
}

OSStatus wire_create_io_context(mach_port_t port, const void *p, u32 n, u32 *context) { return create_from_plist(port, 3, p, n, context); }
OSStatus wire_destroy_io_context(mach_port_t port, u32 context) { return tell(port, 4, context); }
OSStatus wire_create_meta_device(mach_port_t port, const void *p, u32 n, u32 *device) { return create_from_plist(port, 5, p, n, device); }
OSStatus wire_destroy_meta_device(mach_port_t port, u32 device) { return tell(port, 6, device); }
OSStatus wire_stop(mach_port_t port, u32 context) { return tell(port, 12, context); }

OSStatus
wire_set_control_port(mach_port_t port, u32 context, mach_port_t control)
{
	union message m;

	m.w[6] = 1;
	port_descriptor(m.w + 7, control, MAKE_SEND);
	ndr(m.w + 10);
	m.w[12] = context;
	return (call(port, &m, 10, 0x34, 1));
}

/* Start_With_Shmem_SemaphoreTimeout */
OSStatus
wire_start(mach_port_t port, u32 context, mach_port_t client, mach_port_t wake, mach_port_t done,
    mach_port_t *server_port, mach_port_t *memory, u32 *bytes)
{
	union message m;
	OSStatus r;

	m.w[6] = 3;
	port_descriptor(m.w + 7, client, MAKE_SEND);
	port_descriptor(m.w + 10, wake, COPY_SEND);
	port_descriptor(m.w + 13, done, COPY_SEND);
	ndr(m.w + 16);
	m.w[18] = context;
	if ((r = call(port, &m, 69, 0x4c, 1)))
		return (r);
	if (!(m.h.bits & COMPLEX) || m.h.size < 0x40)
		return (ERR_UNSPECIFIED);
	*server_port = m.w[7];
	*memory = m.w[10];
	*bytes = m.w[15];
	return (0);
}

OSStatus
wire_workgroup(mach_port_t port, u32 context, mach_port_t *workgroup)
{
	union message m;
	OSStatus r;

	ndr(m.w + 6);
	m.w[8] = context;
	if ((r = call(port, &m, 59, 0x24, 0)))
		return (r);
	if (!(m.h.bits & COMPLEX) || m.h.size < 0x28)
		return (ERR_UNSPECIFIED);
	*workgroup = m.w[7];
	return (0);
}
