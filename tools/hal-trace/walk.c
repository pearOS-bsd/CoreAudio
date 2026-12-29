// walk: a few public HAL calls in a fixed order, each announced, so that the trace shows which messages a call costs.
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <stdio.h>
#include <unistd.h>

static OSStatus listener(AudioObjectID o, UInt32 n, const AudioObjectPropertyAddress *a, void *ctx) {
    fprintf(stderr, "== listener object %u count %u selector %x\n", o, n, a[0].mSelector);
    return 0;
}

static OSStatus ioproc(AudioObjectID d, const AudioTimeStamp *now, const AudioBufferList *in,
                       const AudioTimeStamp *inTime, AudioBufferList *out, const AudioTimeStamp *outTime, void *ctx) {
    static int n;
    if (n++ < 3) fprintf(stderr, "== ioproc %d\n", n);
    return 0;
}

#define SAY(s) do { fprintf(stderr, "== %s\n", s); fflush(stderr); usleep(100000); } while (0)

static void get(AudioObjectID o, UInt32 sel, UInt32 scope) {
    AudioObjectPropertyAddress a = {sel, scope, 0};
    UInt32 size = 0;
    fprintf(stderr, "== get %u %.4s\n", o, (char[]){sel >> 24, sel >> 16, sel >> 8, sel});
    OSStatus r = AudioObjectGetPropertyDataSize(o, &a, 0, NULL, &size);
    unsigned char buf[4096];
    if (!r && size <= sizeof buf) r = AudioObjectGetPropertyData(o, &a, 0, NULL, &size, buf);
    fprintf(stderr, "== got %d size %u\n", (int)r, size);
}

int main(void) {
    SAY("first call");
    AudioObjectPropertyAddress devs = {kAudioHardwarePropertyDevices, 'glob', 0};
    AudioObjectID list[32];
    UInt32 size = sizeof list;
    AudioObjectGetPropertyData(1, &devs, 0, NULL, &size, list);
    if (size < 4) return 1;
    AudioObjectID d = list[0];
    get(1, kAudioHardwarePropertyDefaultOutputDevice, 'glob');
    get(1, 'dev#', 'glob');
    get(d, 'lnam', 'glob');
    get(d, 'uid ', 'glob');
    get(d, 'name', 'glob');
    get(d, 'nsrt', 'glob');
    get(d, 'nsr#', 'glob');
    get(d, 'stm#', 'outp');
    get(d, 'slay', 'outp');
    get(d, 'fsiz', 'glob');
    get(d, 'volm', 'outp');
    SAY("has");
    AudioObjectPropertyAddress vol = {'volm', 'outp', 0};
    AudioObjectHasProperty(d, &vol);
    Boolean settable;
    SAY("settable");
    AudioObjectIsPropertySettable(d, &vol, &settable);
    SAY("add listener");
    AudioObjectAddPropertyListener(d, &vol, listener, NULL);
    SAY("set volume");
    Float32 v = 0.5;
    AudioObjectSetPropertyData(d, &vol, 0, NULL, 4, &v);
    sleep(1);
    SAY("remove listener");
    AudioObjectRemovePropertyListener(d, &vol, listener, NULL);
    SAY("translate uid");
    CFStringRef uid = CFSTR("BlackHole2ch_UID");
    AudioObjectPropertyAddress tr = {'uidd', 'glob', 0};
    AudioObjectID found = 0;
    size = 4;
    AudioObjectGetPropertyData(1, &tr, sizeof uid, &uid, &size, &found);
    SAY("set buffer size");
    UInt32 frames = 256;
    AudioObjectPropertyAddress bs = {'fsiz', 'glob', 0};
    AudioObjectSetPropertyData(d, &bs, 0, NULL, 4, &frames);
    SAY("create ioproc");
    AudioDeviceIOProcID pid;
    AudioDeviceCreateIOProcID(d, ioproc, NULL, &pid);
    SAY("start");
    AudioDeviceStart(d, pid);
    usleep(100000);
    AudioTimeStamp now = {.mFlags = kAudioTimeStampSampleTimeValid | kAudioTimeStampHostTimeValid};
    SAY("time");
    AudioDeviceGetCurrentTime(d, &now);
    SAY("stop");
    AudioDeviceStop(d, pid);
    SAY("destroy");
    AudioDeviceDestroyIOProcID(d, pid);
    SAY("end");
    return 0;
}
