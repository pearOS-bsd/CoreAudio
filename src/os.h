/* The declarations of libSystem and CoreFoundation that CoreAudio.framework of pearOS needs, and the public types of the
 * HAL API.  Like the daemons of pearOS it is built with no header of Apple's, so that it builds on any host with clang
 * and ld64.lld.  Names, layouts and values are those of the macOS SDK.  BSD-2-Clause. */
#ifndef PEAR_COREAUDIO_OS_H
#define PEAR_COREAUDIO_OS_H
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint32_t u32;
typedef uint64_t u64;

/* ---- Mach ---- */
typedef u32 mach_port_t;
typedef int kern_return_t;
typedef struct {
	u32 bits, size;
	mach_port_t remote, local, voucher;
	int id;
} mach_header;

extern mach_port_t bootstrap_port, mach_task_self_;
extern kern_return_t bootstrap_look_up2(mach_port_t bp, const char *name, mach_port_t *port, int pid, u64 flags);
extern kern_return_t mach_msg(mach_header *msg, int option, u32 send_size, u32 rcv_size, mach_port_t rcv_name, u32 timeout, mach_port_t notify);
extern mach_port_t mig_get_reply_port(void);
extern void mig_put_reply_port(mach_port_t port);
extern void mig_dealloc_reply_port(mach_port_t port);
extern kern_return_t mach_port_allocate(mach_port_t task, u32 right, mach_port_t *name);
extern kern_return_t mach_port_insert_right(mach_port_t task, mach_port_t name, mach_port_t poly, u32 type);
extern kern_return_t mach_port_insert_member(mach_port_t task, mach_port_t name, mach_port_t set);
extern kern_return_t mach_port_mod_refs(mach_port_t task, mach_port_t name, u32 right, int delta);
extern kern_return_t mach_port_deallocate(mach_port_t task, mach_port_t name);
extern kern_return_t vm_deallocate(mach_port_t task, uintptr_t address, uintptr_t size);
extern kern_return_t vm_map(mach_port_t task, uintptr_t *address, uintptr_t size, uintptr_t mask, int flags, mach_port_t object,
    uintptr_t offset, int copy, int cur, int max, int inheritance);
extern kern_return_t semaphore_create(mach_port_t task, mach_port_t *sem, int policy, int value);
extern kern_return_t semaphore_destroy(mach_port_t task, mach_port_t sem);
extern kern_return_t semaphore_wait(mach_port_t sem);
extern kern_return_t semaphore_wait_signal(mach_port_t wait, mach_port_t signal);
extern kern_return_t semaphore_signal(mach_port_t sem);
extern u64 mach_absolute_time(void);
typedef struct { u32 numer, denom; } mach_timebase;
extern kern_return_t mach_timebase_info(mach_timebase *info);
extern kern_return_t thread_policy_set(mach_port_t thread, u32 flavor, u32 *info, u32 count);

#define SEND_MSG 1
#define RCV_MSG 2
#define MOVE_SEND_ONCE 18
#define COPY_SEND 19
#define MAKE_SEND 20
#define MAKE_SEND_ONCE 21
#define COMPLEX 0x80000000u

/* ---- libc, pthread ---- */
extern void *malloc(size_t n), *calloc(size_t n, size_t size), *realloc(void *p, size_t n);
extern void free(void *p);
extern void *memcpy(void *d, const void *s, size_t n), *memset(void *d, int c, size_t n), *memmove(void *d, const void *s, size_t n);
extern int memcmp(const void *a, const void *b, size_t n);
extern size_t strlen(const char *s);
extern int snprintf(char *s, size_t n, const char *fmt, ...);
extern int vsnprintf(char *s, size_t n, const char *fmt, va_list ap);
extern long write(int fd, const void *buf, size_t n);
extern char *getenv(const char *name);

typedef struct pthread_opaque *pthread_t;
typedef struct { long sig; char opaque[56]; } pthread_mutex_t;
typedef struct { long sig; char opaque[8]; } pthread_mutexattr_t;
typedef struct { long sig; char opaque[8]; } pthread_once_t;
#define PTHREAD_MUTEX_INITIALIZER { 0x32AAABA7, { 0 } }
#define PTHREAD_ONCE_INIT { 0x30B1BCBA, { 0 } }
#define PTHREAD_MUTEX_RECURSIVE 2
extern int pthread_create(pthread_t *t, const void *attr, void *(*fn)(void *), void *arg);
extern int pthread_join(pthread_t t, void **value);
extern int pthread_detach(pthread_t t);
extern pthread_t pthread_self(void);
extern int pthread_equal(pthread_t a, pthread_t b);
extern mach_port_t pthread_mach_thread_np(pthread_t t);
extern int pthread_setname_np(const char *name);
extern int pthread_once(pthread_once_t *once, void (*fn)(void));
extern int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *attr);
extern int pthread_mutex_lock(pthread_mutex_t *m);
extern int pthread_mutex_unlock(pthread_mutex_t *m);
extern int pthread_mutexattr_init(pthread_mutexattr_t *a);
extern int pthread_mutexattr_settype(pthread_mutexattr_t *a, int type);
extern int usleep(u32 us);

/* ---- os_workgroup ---- */
typedef struct os_workgroup_opaque *os_workgroup_t;
typedef struct { u32 sig; char opaque[36]; } os_workgroup_join_token;
extern os_workgroup_t os_workgroup_create_with_port(const char *name, mach_port_t port);
extern int os_workgroup_join(os_workgroup_t wg, os_workgroup_join_token *token);
extern void os_workgroup_leave(os_workgroup_t wg, os_workgroup_join_token *token);
extern void os_release(void *object);

/* ---- dispatch and blocks ---- */
typedef struct dispatch_queue_opaque *dispatch_queue_t;
extern dispatch_queue_t dispatch_queue_create(const char *label, const void *attr);
extern void dispatch_async(dispatch_queue_t q, void (^block)(void));
extern void dispatch_sync(dispatch_queue_t q, void (^block)(void));
extern void dispatch_retain(void *object);
extern void dispatch_release(void *object);
extern void *_Block_copy(const void *block);
extern void _Block_release(const void *block);

/* ---- CoreFoundation ---- */
typedef const void *CFTypeRef;
typedef const struct __CFString *CFStringRef;
typedef const struct __CFData *CFDataRef;
typedef const struct __CFDictionary *CFDictionaryRef;
typedef const struct __CFURL *CFURLRef;
typedef const struct __CFAllocator *CFAllocatorRef;
typedef struct __CFBundle *CFBundleRef;
typedef struct __CFRunLoop *CFRunLoopRef;
typedef long CFIndex;
typedef struct { CFIndex location, length; } CFRange;
typedef unsigned short UniChar;
extern CFTypeRef CFRetain(CFTypeRef cf);
extern void CFRelease(CFTypeRef cf);
extern unsigned long CFGetTypeID(CFTypeRef cf);
extern unsigned long CFStringGetTypeID(void);
extern CFStringRef CFStringCreateWithCharacters(CFAllocatorRef a, const UniChar *chars, CFIndex n);
extern CFIndex CFStringGetLength(CFStringRef s);
extern void CFStringGetCharacters(CFStringRef s, CFRange range, UniChar *buffer);
extern unsigned char CFStringGetCString(CFStringRef s, char *buffer, CFIndex size, u32 encoding);
extern unsigned char CFEqual(CFTypeRef a, CFTypeRef b);
extern CFDataRef CFDataCreate(CFAllocatorRef a, const unsigned char *bytes, CFIndex n);
extern const unsigned char *CFDataGetBytePtr(CFDataRef d);
extern CFIndex CFDataGetLength(CFDataRef d);
extern CFTypeRef CFPropertyListCreateWithData(CFAllocatorRef a, CFDataRef data, unsigned long options, long *format, CFTypeRef *error);
extern CFDataRef CFPropertyListCreateData(CFAllocatorRef a, CFTypeRef plist, long format, unsigned long options, CFTypeRef *error);
extern CFURLRef CFURLCreateWithString(CFAllocatorRef a, CFStringRef s, CFURLRef base);
extern CFStringRef CFURLGetString(CFURLRef url);
extern CFBundleRef CFBundleGetMainBundle(void);
extern CFBundleRef CFBundleCreate(CFAllocatorRef a, CFURLRef url);
extern CFStringRef CFBundleCopyLocalizedString(CFBundleRef b, CFStringRef key, CFStringRef value, CFStringRef table);
extern CFURLRef CFURLCreateWithFileSystemPath(CFAllocatorRef a, CFStringRef path, CFIndex style, unsigned char directory);
extern CFStringRef CFBundleGetIdentifier(CFBundleRef b);

/* ---- the public HAL types ---- */
typedef int32_t OSStatus;
typedef unsigned char Boolean;
typedef float Float32;
typedef double Float64;
typedef u32 AudioObjectID, AudioDeviceID, AudioStreamID, AudioObjectPropertySelector, AudioObjectPropertyScope, AudioObjectPropertyElement;

typedef struct { u32 mSelector, mScope, mElement; } AudioObjectPropertyAddress;
typedef struct { u32 mNumberChannels, mDataByteSize; void *mData; } AudioBuffer;
typedef struct { u32 mNumberBuffers; AudioBuffer mBuffers[1]; } AudioBufferList;
typedef struct {
	Float64 mSampleRate;
	u32 mFormatID, mFormatFlags, mBytesPerPacket, mFramesPerPacket, mBytesPerFrame, mChannelsPerFrame, mBitsPerChannel, mReserved;
} AudioStreamBasicDescription;
typedef struct {
	Float64 mSampleTime;
	u64 mHostTime;
	Float64 mRateScalar;
	u64 mWordClockTime;
	unsigned char mSMPTETime[24];
	u32 mFlags, mReserved;
} AudioTimeStamp;
enum { kTimeSampleValid = 1, kTimeHostValid = 2, kTimeRateValid = 4, kTimeWordClockValid = 8 };

typedef OSStatus (*AudioObjectPropertyListenerProc)(AudioObjectID, u32, const AudioObjectPropertyAddress *, void *);
typedef void (^AudioObjectPropertyListenerBlock)(u32, const AudioObjectPropertyAddress *);
typedef OSStatus (*AudioDeviceIOProc)(AudioObjectID, const AudioTimeStamp *, const AudioBufferList *, const AudioTimeStamp *,
    AudioBufferList *, const AudioTimeStamp *, void *);
typedef void (^AudioDeviceIOBlock)(const AudioTimeStamp *, const AudioBufferList *, const AudioTimeStamp *, AudioBufferList *,
    const AudioTimeStamp *);
typedef AudioDeviceIOProc AudioDeviceIOProcID;

#define FOURCC(a, b, c, d) ((u32)(a) << 24 | (u32)(b) << 16 | (u32)(c) << 8 | (u32)(d))
#define SCOPE_GLOBAL FOURCC('g', 'l', 'o', 'b')
#define SCOPE_INPUT FOURCC('i', 'n', 'p', 't')
#define SCOPE_OUTPUT FOURCC('o', 'u', 't', 'p')
#define SCOPE_PLAYTHROUGH FOURCC('p', 't', 'r', 'u')
#define WILDCARD FOURCC('*', '*', '*', '*')
#define ELEMENT_WILDCARD 0xffffffffu
#define SYSTEM_OBJECT 1u

#define ERR_NOT_RUNNING FOURCC('s', 't', 'o', 'p')
#define ERR_UNSPECIFIED FOURCC('w', 'h', 'a', 't')
#define ERR_UNKNOWN_PROPERTY FOURCC('w', 'h', 'o', '?')
#define ERR_BAD_SIZE FOURCC('!', 's', 'i', 'z')
#define ERR_ILLEGAL FOURCC('n', 'o', 'p', 'e')
#define ERR_BAD_OBJECT FOURCC('!', 'o', 'b', 'j')
#define ERR_BAD_DEVICE FOURCC('!', 'd', 'e', 'v')
#define ERR_BAD_STREAM FOURCC('!', 's', 't', 'r')
#define ERR_UNSUPPORTED FOURCC('u', 'n', 'o', 'p')

#define EXPORT __attribute__((visibility("default")))
#endif
