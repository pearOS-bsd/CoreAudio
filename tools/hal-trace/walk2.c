// walk2: the less common calls (ducking, settings, aggregate devices, default device, rate change while running).
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <stdio.h>
#include <unistd.h>

#define SAY(s) do { fprintf(stderr, "== %s\n", s); fflush(stderr); usleep(200000); } while (0)

static OSStatus ioproc(AudioObjectID d, const AudioTimeStamp *now, const AudioBufferList *in,
                       const AudioTimeStamp *inTime, AudioBufferList *out, const AudioTimeStamp *outTime, void *ctx) {
    return 0;
}

static UInt32 get32(AudioObjectID o, UInt32 sel) {
    AudioObjectPropertyAddress a = {sel, 'glob', 0};
    UInt32 v = 0, size = 4;
    OSStatus r = AudioObjectGetPropertyData(o, &a, 0, NULL, &size, &v);
    fprintf(stderr, "== value %d %u\n", (int)r, v);
    return v;
}

int main(void) {
    AudioObjectID d = get32(1, 'dOut');
    int (*duck)(AudioObjectID, float, const AudioTimeStamp *, float) = dlsym(RTLD_DEFAULT, "AudioDeviceDuck");
    int (*reload)(void) = dlsym(RTLD_DEFAULT, "AudioHardwareReloadServerSettings");
    int (*exists)(AudioObjectID) = dlsym(RTLD_DEFAULT, "AudioObjectExists");
    int (*thread)(AudioObjectID) = dlsym(RTLD_DEFAULT, "AudioObjectIsOnListenerThread");
    SAY("exists");
    fprintf(stderr, "== exists %d %d %d thread %d\n", exists(1), exists(d), exists(9999), thread(1));
    SAY("duck");
    fprintf(stderr, "== duck %d\n", duck(d, 0.5f, NULL, 0.1f));
    sleep(1);
    fprintf(stderr, "== unduck %d\n", duck(d, 1.0f, NULL, 0.1f));
    SAY("reload skipped");
    SAY("set default");
    AudioObjectPropertyAddress out = {'dOut', 'glob', 0};
    fprintf(stderr, "== set %d\n", (int)AudioObjectSetPropertyData(1, &out, 0, NULL, 4, &d));
    SAY("aggregate");
    AudioDeviceIOProcID pid;
    AudioDeviceCreateIOProcID(d, ioproc, NULL, &pid);
    AudioDeviceStart(d, pid);
    SAY("rate");
    Float64 rate = 44100;
    AudioObjectPropertyAddress sr = {'nsrt', 'glob', 0};
    fprintf(stderr, "== set %d\n", (int)AudioObjectSetPropertyData(d, &sr, 0, NULL, 8, &rate));
    sleep(1);
    SAY("stop");
    AudioDeviceStop(d, pid);
    rate = 48000;
    AudioObjectSetPropertyData(d, &sr, 0, NULL, 8, &rate);
    sleep(1);
    SAY("aggregate create");
    const void *keys[] = {CFSTR("uid"), CFSTR("name")};
    const void *vals[] = {CFSTR("org.pearos.agg"), CFSTR("agg")};
    CFDictionaryRef desc = CFDictionaryCreate(NULL, keys, vals, 2, &kCFTypeDictionaryKeyCallBacks,
                                              &kCFTypeDictionaryValueCallBacks);
    AudioObjectID agg = 0;
    fprintf(stderr, "== create %d %u\n", (int)AudioHardwareCreateAggregateDevice(desc, &agg), agg);
    sleep(1);
    fprintf(stderr, "== destroy %d\n", (int)AudioHardwareDestroyAggregateDevice(agg));
    SAY("end");
    return 0;
}
