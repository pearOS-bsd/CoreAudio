/* The pieces of CoreAudio.framework of pearOS: the messages (wire.c), the object model on the client (object.c), the
 * notifications (listen.c) and the IO (io.c).  BSD-2-Clause. */
#ifndef PEAR_COREAUDIO_INTERNAL_H
#define PEAR_COREAUDIO_INTERNAL_H
#include "os.h"
#include "selectors.h"

void halog(const char *fmt, ...);

/* the public calls used by other files of the framework */
Boolean AudioObjectHasProperty(AudioObjectID, const AudioObjectPropertyAddress *);
OSStatus AudioObjectIsPropertySettable(AudioObjectID, const AudioObjectPropertyAddress *, Boolean *);
OSStatus AudioObjectGetPropertyDataSize(AudioObjectID, const AudioObjectPropertyAddress *, u32, const void *, u32 *);
OSStatus AudioObjectGetPropertyData(AudioObjectID, const AudioObjectPropertyAddress *, u32, const void *, u32 *, void *);
OSStatus AudioObjectSetPropertyData(AudioObjectID, const AudioObjectPropertyAddress *, u32, const void *, u32, const void *);
OSStatus AudioObjectAddPropertyListener(AudioObjectID, const AudioObjectPropertyAddress *, AudioObjectPropertyListenerProc, void *);
OSStatus AudioObjectRemovePropertyListener(AudioObjectID, const AudioObjectPropertyAddress *, AudioObjectPropertyListenerProc, void *);
OSStatus AudioDeviceCreateIOProcID(AudioDeviceID, AudioDeviceIOProc, void *, AudioDeviceIOProcID *);
OSStatus AudioDeviceDestroyIOProcID(AudioDeviceID, AudioDeviceIOProcID);

/* ---- wire.c: the MIG messages of the HAL (ids 1010000..), see docs/HAL-PROTOCOL.md ---- */
struct blob {		/* data that came out of line: release with blob_free */
	void *data;
	u32 bytes, count;
};
void blob_free(struct blob *b);

OSStatus wire_open(mach_port_t server, mach_port_t notify_port, const UniChar *bundle_id, u32 bundle_length);
OSStatus wire_object_info(mach_port_t port, u32 object, mach_port_t *object_port, u32 *cls, u32 *base);
OSStatus wire_has(mach_port_t port, u32 object, const AudioObjectPropertyAddress *a, u32 *has);
OSStatus wire_settable(mach_port_t port, u32 object, const AudioObjectPropertyAddress *a, u32 *settable);
/* a property of a fixed size that comes back inline (4 or 8 bytes); the qualifier, if any, is one 32 bit word */
OSStatus wire_get_value(mach_port_t port, int id, u32 object, const AudioObjectPropertyAddress *a, const void *qual,
    u32 qual_bytes, int qual_block, void *value, u32 bytes);
/* a property that comes back out of line; the qualifier goes out of line too when `qual_block` */
OSStatus wire_get_blob(mach_port_t port, int id, u32 object, const AudioObjectPropertyAddress *a, const void *qual,
    u32 qual_bytes, int qual_block, struct blob *out);
OSStatus wire_set_value(mach_port_t port, int id, u32 object, const AudioObjectPropertyAddress *a, const void *value, u32 bytes);
OSStatus wire_set_blob(mach_port_t port, int id, u32 object, const AudioObjectPropertyAddress *a, const void *data, u32 bytes, u32 count);
OSStatus wire_set_generic(mach_port_t port, int id, u32 object, const AudioObjectPropertyAddress *a, const void *qual,
    u32 qual_bytes, u32 qual_count, const void *data, u32 bytes, u32 count);
OSStatus wire_listener(mach_port_t port, u32 object, const AudioObjectPropertyAddress *a, int add);
OSStatus wire_create_io_context(mach_port_t port, const void *plist, u32 bytes, u32 *context);
OSStatus wire_destroy_io_context(mach_port_t port, u32 context);
OSStatus wire_create_meta_device(mach_port_t port, const void *plist, u32 bytes, u32 *device);
OSStatus wire_destroy_meta_device(mach_port_t port, u32 device);
OSStatus wire_set_control_port(mach_port_t port, u32 context, mach_port_t control);
OSStatus wire_start(mach_port_t port, u32 context, mach_port_t client, mach_port_t wake, mach_port_t done,
    mach_port_t *server_port, mach_port_t *memory, u32 *bytes);
OSStatus wire_stop(mach_port_t port, u32 context);
OSStatus wire_workgroup(mach_port_t port, u32 context, mach_port_t *workgroup);

/* ---- object.c ---- */
struct object {
	u32 id, cls, base;
	mach_port_t port;
	u32 owner;		/* the device a control or stream was found on */
};
OSStatus hal_connect(void);
mach_port_t hal_server(void);
struct object *object_get(u32 id);		/* asks the server once; NULL: no such object */
void object_forget(u32 id);
int object_is_device(const struct object *o);
/* an array property of an object straight from the server: returns the number of 32 bit words, the caller frees *words */
u32 object_words(u32 id, u32 selector, u32 scope, u32 **words);
u32 object_word(u32 id, u32 selector, u32 scope, u32 fallback);
const struct selector_info *selector_find(u32 selector);
/* a property as the server has it, in the form a caller of the public API gets it: malloc'ed bytes (release with
 * value_free); `cf`: they are one CoreFoundation reference, owned by the value */
struct value {
	void *data;
	u32 bytes;
	int cf, array;
	u32 least;		/* the smallest buffer a cut value goes into */
	u32 told;		/* when not 0: the size GetPropertyDataSize says */
};
void value_free(struct value *v);
OSStatus server_get(u32 object, const AudioObjectPropertyAddress *a, u32 qual_bytes, const void *qual, struct value *v);
OSStatus server_set(u32 object, const AudioObjectPropertyAddress *a, u32 qual_bytes, const void *qual, u32 bytes, const void *data);

/* ---- listen.c ---- */
mach_port_t listen_port(void);
void listen_watch_port(mach_port_t port);	/* a control port: its messages arrive on the same thread */
OSStatus listen_add(u32 object, const AudioObjectPropertyAddress *a, AudioObjectPropertyListenerProc proc, void *context,
    dispatch_queue_t queue, AudioObjectPropertyListenerBlock block);
OSStatus listen_remove(u32 object, const AudioObjectPropertyAddress *a, AudioObjectPropertyListenerProc proc, void *context,
    dispatch_queue_t queue, AudioObjectPropertyListenerBlock block);
void listen_notify(u32 object, u32 count, const AudioObjectPropertyAddress *addresses);
int listen_on_thread(void);

/* ---- io.c ---- */
/* the object that holds the IO context properties of a device (made on first use) */
u32 io_context_of(u32 device, int create);
void io_control_message(mach_port_t port, int id, u32 context);
void io_device_gone(u32 device);
OSStatus io_stream_usage(u32 device, u32 scope, void *data, u32 size, int set);
/* the current time of a running device in the fields `time->mFlags` asks for */
void AudioDeviceGetCurrentTime_fill(u32 device, AudioTimeStamp *time);
#endif
