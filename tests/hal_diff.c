// hal_diff: what the public HAL API answers, printed so that two runs can be compared line by line: one with Apple's
// CoreAudio.framework, one with pearOS' (DYLD_FRAMEWORK_PATH), against the same coreaudiod.  Object ids are printed
// as classes and UIDs (a client numbers its objects itself).  An argument limits the run to one part.
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern OSStatus AudioDeviceDuck(AudioObjectID, Float32, const AudioTimeStamp *, Float32);
extern Boolean AudioObjectExists(AudioObjectID);

static const char *cc(UInt32 c) {
    static char b[8][12];
    static int i;
    char *s = b[i = (i + 1) % 8];
    if (!c) return "0";
    for (int k = 0; k < 4; k++) {
        int ch = (c >> (24 - 8 * k)) & 255;
        if (ch < 32 || ch > 126) { snprintf(s, 12, "%d", (int)c); return s; }
        s[k] = ch;
    }
    s[4] = 0;
    return s;
}

static void cfstring(CFTypeRef t, char *out, size_t n) {
    if (!t) { snprintf(out, n, "(null)"); return; }
    CFStringRef s = CFGetTypeID(t) == CFStringGetTypeID() ? CFRetain(t) : CFCopyDescription(t);
    if (!CFStringGetCString(s, out, n, kCFStringEncodingUTF8)) snprintf(out, n, "(long)");
    CFRelease(s);
    // the address of a CFURL's description differs from run to run
    char *brace = strncmp(out, "<CFURL ", 7) ? NULL : strchr(out, '{');
    if (brace) memmove(out, brace, strlen(brace) + 1);
}

static UInt32 get32(AudioObjectID o, UInt32 sel, UInt32 scope) {
    AudioObjectPropertyAddress a = {sel, scope, 0};
    UInt32 v = 0, size = 4;
    AudioObjectGetPropertyData(o, &a, 0, NULL, &size, &v);
    return v;
}

static const char *what(AudioObjectID o) {
    static char b[4][128];
    static int i;
    char *s = b[i = (i + 1) % 4];
    if (!o) return "none";
    UInt32 cls = get32(o, 'clas', 'glob');
    if (cls == 'adev' || cls == 'aagg') {
        CFStringRef uid = NULL;
        UInt32 size = sizeof uid;
        AudioObjectPropertyAddress a = {'uid ', 'glob', 0};
        AudioObjectGetPropertyData(o, &a, 0, NULL, &size, &uid);
        cfstring(uid, s, 128);
        if (uid) CFRelease(uid);
    } else {
        snprintf(s, 128, "<%s>", cc(cls));
    }
    return s;
}

// the selectors whose values are object ids, and those that differ from run to run
static int is_ids(UInt32 s) {
    return s == 'ownd' || s == 'ctrl' || s == 'stm#' || s == 'dev#' || s == 'akin' || s == 'stdv' || s == 'plug';
}
static int is_volatile(UInt32 s) { return s == 'ioct' || s == 'goin' || s == 'gone' || s == 'oink' || s == 'rnlp'; }
static int is_cf(UInt32 s) {
    return s == 'lnam' || s == 'lmak' || s == 'uid ' || s == 'muid' || s == 'lmod' || s == 'cuid' || s == 'snum' ||
           s == 'fwvn' || s == 'lcnn' || s == 'lccn' || s == 'lchn' || s == 'icon' || s == 'rsrc' || s == 'capp';
}

static void show(AudioObjectID o, const char *name, UInt32 sel, UInt32 scope, UInt32 element) {
    AudioObjectPropertyAddress a = {sel, scope, element};
    Boolean has = AudioObjectHasProperty(o, &a), settable = 0;
    UInt32 size = 0;
    OSStatus rs = AudioObjectIsPropertySettable(o, &a, &settable);
    OSStatus rz = AudioObjectGetPropertyDataSize(o, &a, 0, NULL, &size);
    unsigned char data[8192];
    UInt32 got = sizeof data;
    memset(data, 0, sizeof data);
    OSStatus rg = AudioObjectGetPropertyData(o, &a, 0, NULL, &got, data);
    if (!has && rz && rg) return;
    printf("%s %s %s %u: has %d settable %s/%d size %s/%u get %s", name, cc(sel), cc(scope), element, has, cc(rs), settable,
           cc(rz), rz ? 0 : size, cc(rg));
    if (!rg) {
        if (is_volatile(sel)) {
            printf(" (%u)", got);
        } else if (is_ids(sel)) {
            printf(" [");
            for (UInt32 i = 0; i < got / 4; i++) printf(" %s", what(((AudioObjectID *)data)[i]));
            printf(" ]");
        } else if (is_cf(sel)) {
            char text[1024];
            CFTypeRef t = *(CFTypeRef *)data;
            cfstring(t, text, sizeof text);
            printf(" \"%s\"", text);
            if (t) CFRelease(t);
        } else {
            printf(" %u:", got);
            for (UInt32 i = 0; i < got && i < 128; i++) printf("%02x", data[i]);
        }
    }
    printf("\n");
}

static const UInt32 selectors[] = {
    'bcls', 'clas', 'stdv', 'lnam', 'name', 'lmak', 'makr', 'lmod', 'ownd', 'iden', 'snum', 'fwvn', 'uid ', 'muid', 'tran',
    'akin', 'clkd', 'livn', 'goin', 'gone', 'dflt', 'sflt', 'ltnc', 'stm#', 'ctrl', 'saft', 'nsrt', 'nsr#', 'icon', 'hidn',
    'dch2', 'srnd', 'fsiz', 'fsz#', 'vfsz', 'bsiz', 'bsz#', 'slay', 'slsz', 'ncyc', 'oink', 'mxio', 'sfmt', 'sfm#', 'sfma',
    'pft ', 'pft#', 'pfta', 'ioct', 'aagg', 'cuid', 'capp', 'hog ', 'jack', 'volm', 'vold', 'vdb#', 'v2db', 'db2v', 'mute',
    'solo', 'phan', 'phsi', 'ssrc', 'ssc#', 'lscn', 'csrc', 'thru', 'mvsc', 'isub', 'span', 'vmvc', 'sact', 'sdir', 'term', 'csc#', 'lcsn', 'clkk', 'scci', 'scai',
    'schn', 'bcvl', 'lcsv', 'lcdv', 'lcdr', 'lcsd', 'lcds', 'cscp', 'celm', 'rsrc', 'over', 'asrt'};

static void object_all(AudioObjectID o, const char *name) {
    static const UInt32 scopes[] = {'glob', 'inpt', 'outp'};
    for (size_t i = 0; i < sizeof selectors / sizeof selectors[0]; i++)
        for (int s = 0; s < 3; s++)
            for (UInt32 e = 0; e < 2; e++) show(o, name, selectors[i], scopes[s], e);
}

static AudioObjectID devices[32];
static int device_count;

static void part_system(void) {
    static const UInt32 sys[] = {'clas', 'bcls', 'stdv', 'lnam', 'lmak', 'ownd', 'dev#', 'dOut', 'dIn ', 'sOut', 'mlkf',
                                 'rest', 'hogm', 'unld', 'srvr', 'powh', 'pmut', 'amst', 'ctrl', 'zzzz'};
    for (size_t i = 0; i < sizeof sys / sizeof sys[0]; i++) {
        UInt32 s = sys[i];
        AudioObjectPropertyAddress a = {s, 'glob', 0};
        AudioObjectID v[64];
        UInt32 size = sizeof v;
        OSStatus r = AudioObjectGetPropertyData(1, &a, 0, NULL, &size, v);
        printf("system %s: has %d get %s size %u", cc(s), AudioObjectHasProperty(1, &a), cc(r), r ? 0 : size);
        if (!r && (s == 'dev#' || s == 'dOut' || s == 'dIn ' || s == 'sOut'))
            for (UInt32 k = 0; k < size / 4; k++) printf(" %s", what(v[k]));
        printf("\n");
    }
    for (int i = 0; i < 2; i++) {
        CFStringRef uid = i ? CFSTR("no-such-device") : CFSTR("BlackHole2ch_UID");
        AudioObjectPropertyAddress a = {'uidd', 'glob', 0};
        AudioObjectID found = 99;
        UInt32 size = 4;
        OSStatus r = AudioObjectGetPropertyData(1, &a, sizeof uid, &uid, &size, &found);
        printf("uid to device %d: %s %s\n", i, cc(r), what(found));
    }
    AudioObjectPropertyAddress a = {'lnam', 'glob', 0};
    UInt32 size = 4, v = 0;
    printf("bad object: has %d get %s\n", AudioObjectHasProperty(9999, &a), cc(AudioObjectGetPropertyData(9999, &a, 0, NULL, &size, &v)));
    printf("exists: %d %d %d\n", AudioObjectExists(1), devices[0] && AudioObjectExists(devices[0]), AudioObjectExists(9999));
    a.mSelector = 'nsrt';
    size = 4;
    printf("short buffer: %s\n", cc(AudioObjectGetPropertyData(devices[0], &a, 0, NULL, &size, &v)));
    a.mSelector = 'nsr#';
    double range[2];
    size = sizeof range;
    OSStatus r = AudioObjectGetPropertyData(devices[0], &a, 0, NULL, &size, range);
    printf("short array: %s %u %g\n", cc(r), size, range[0]);
}

// the names of clock and data sources go through an AudioValueTranslation
static void item_names(AudioObjectID o) {
    static const UInt32 sels[][2] = {{'csc#', 'lcsn'}, {'ssc#', 'lscn'}}, scopes[] = {'inpt', 'outp'};
    for (int k = 0; k < 2; k++)
        for (int s = 0; s < 2; s++) {
            AudioObjectPropertyAddress list = {sels[k][0], scopes[s], 0}, name = {sels[k][1], scopes[s], 0};
            UInt32 ids[16], size = sizeof ids;
            if (!AudioObjectHasProperty(o, &list) || AudioObjectGetPropertyData(o, &list, 0, NULL, &size, ids)) continue;
            for (UInt32 i = 0; i < size / 4; i++) {
                CFStringRef string = NULL;
                AudioValueTranslation t = {&ids[i], 4, &string, sizeof string};
                UInt32 need = sizeof t;
                OSStatus r = AudioObjectGetPropertyData(o, &name, 0, NULL, &need, &t);
                char text[256] = "";
                if (!r && string) { cfstring(string, text, sizeof text); CFRelease(string); }
                printf("item %s %s %u: %s \"%s\"\n", cc(name.mSelector), cc(name.mScope), ids[i], cc(r), text);
            }
        }
}

static void part_objects(void) {
    for (int d = 0; d < device_count; d++) {
        char name[160];
        snprintf(name, sizeof name, "device%d", d);
        object_all(devices[d], name);
        item_names(devices[d]);
        AudioObjectPropertyAddress a = {'ownd', 'glob', 0};
        AudioObjectID owned[64];
        UInt32 size = sizeof owned;
        if (AudioObjectGetPropertyData(devices[d], &a, 0, NULL, &size, owned)) continue;
        for (UInt32 i = 0; i < size / 4; i++) {
            snprintf(name, sizeof name, "device%d.%u%s", d, i, what(owned[i]));
            object_all(owned[i], name);
        }
    }
}

static OSStatus listener(AudioObjectID o, UInt32 n, const AudioObjectPropertyAddress *a, void *ctx) {
    for (UInt32 i = 0; i < n; i++) printf("  listener %s: %s %s %s %u\n", (char *)ctx, what(o), cc(a[i].mSelector), cc(a[i].mScope), a[i].mElement);
    return 0;
}

static void set_and_show(AudioObjectID d, UInt32 sel, UInt32 scope, const void *value, UInt32 size) {
    AudioObjectPropertyAddress a = {sel, scope, 0};
    OSStatus r = AudioObjectSetPropertyData(d, &a, 0, NULL, size, value);
    usleep(300000);     // the listeners speak first: they run on their own threads
    printf("set %s %s: %s\n", cc(sel), cc(scope), cc(r));
    show(d, "now", sel, scope, 0);
}

static void part_set(void) {
    AudioObjectID d = devices[0];
    AudioObjectPropertyAddress vol = {'volm', 'outp', 0}, mute = {'mute', 'outp', 0};
    Float32 v = 1.0;
    UInt32 m = 0;
    AudioObjectSetPropertyData(d, &vol, 0, NULL, 4, &v);
    AudioObjectSetPropertyData(d, &mute, 0, NULL, 4, &m);
    usleep(300000);
    printf("add %s\n", cc(AudioObjectAddPropertyListener(d, &vol, listener, "volume")));
    printf("add %s\n", cc(AudioObjectAddPropertyListener(d, &mute, listener, "mute")));
    dispatch_queue_t q = dispatch_queue_create("blocks", NULL);
    AudioObjectPropertyListenerBlock block = ^(UInt32 n, const AudioObjectPropertyAddress *a) {
        printf("  block: %u %s\n", n, cc(a[0].mSelector));
    };
    printf("add block %s\n", cc(AudioObjectAddPropertyListenerBlock(d, &mute, q, block)));
    v = 0.25;
    set_and_show(d, 'volm', 'outp', &v, 4);
    show(d, "now", 'vold', 'outp', 0);
    m = 1;
    set_and_show(d, 'mute', 'outp', &m, 4);
    printf("remove %s\n", cc(AudioObjectRemovePropertyListener(d, &vol, listener, "volume")));
    printf("remove block %s\n", cc(AudioObjectRemovePropertyListenerBlock(d, &mute, q, block)));
    v = 1.0;
    set_and_show(d, 'volm', 'outp', &v, 4);
    m = 0;
    set_and_show(d, 'mute', 'outp', &m, 4);
    AudioObjectRemovePropertyListener(d, &mute, listener, "mute");
    UInt32 frames = 256;
    set_and_show(d, 'fsiz', 'glob', &frames, 4);
    show(d, "now", 'slay', 'outp', 0);
    Float64 bad = 12345;
    set_and_show(d, 'nsrt', 'glob', &bad, 8);
    UInt32 sel = 'zzzz';
    set_and_show(d, sel, 'glob', &m, 4);
    printf("duck %s\n", cc(AudioDeviceDuck(d, 0.5, NULL, 0.01)));
    printf("unduck %s\n", cc(AudioDeviceDuck(d, 1.0, NULL, 0.01)));
}

struct run {
    double phase, frequency, sum2, in_peak;
    long calls, frames_in, zero_crossings, bad_step;
    double last_sample, last_in;
    UInt32 frames;
};

static OSStatus play(AudioObjectID d, const AudioTimeStamp *now, const AudioBufferList *in, const AudioTimeStamp *inTime,
                     AudioBufferList *out, const AudioTimeStamp *outTime, void *ctx) {
    struct run *r = ctx;
    r->calls++;
    if (out && out->mNumberBuffers && out->mBuffers[0].mData) {
        float *f = out->mBuffers[0].mData;
        UInt32 ch = out->mBuffers[0].mNumberChannels, n = out->mBuffers[0].mDataByteSize / 4 / ch;
        r->frames = n;
        for (UInt32 i = 0; i < n; i++, r->phase += 2 * M_PI * r->frequency / 48000)
            for (UInt32 c = 0; c < ch; c++) f[i * ch + c] = 0.25 * sin(r->phase);
    }
    if (in && in->mNumberBuffers && in->mBuffers[0].mData && r->calls > 20) {
        const float *f = in->mBuffers[0].mData;
        UInt32 ch = in->mBuffers[0].mNumberChannels, n = in->mBuffers[0].mDataByteSize / 4 / ch;
        for (UInt32 i = 0; i < n; i++) {
            double s = f[i * ch];
            if (fabs(s) > r->in_peak) r->in_peak = fabs(s);
            if (r->last_in < 0 && s >= 0) r->zero_crossings++;
            r->last_in = s;
            r->sum2 += s * s;
            r->frames_in++;
        }
    }
    if (r->calls > 2 && fabs(outTime->mSampleTime - r->last_sample - r->frames) > 0.5) {
        if (getenv("HAL_DIFF_STEPS")) fprintf(stderr, "call %ld: step %.0f\n", r->calls, outTime->mSampleTime - r->last_sample);
        r->bad_step++;
    }
    r->last_sample = outTime->mSampleTime;
    return 0;
}

static void report(const char *name, struct run *r, double seconds) {
    double expected = seconds * 48000 / (r->frames ? r->frames : 1);
    printf("%s: frames %u cycles %s input rms %.2f peak %.2f frequency %.0f steps %s\n", name, r->frames,
           r->calls > expected * 0.8 && r->calls < expected * 1.2 ? "ok" : "BAD", r->frames_in ? sqrt(r->sum2 / r->frames_in) : 0,
           r->in_peak, // to 10 Hz: the estimate counts zero crossings, and one buffer of silence at an end moves it a few Hz
           r->frames_in ? 10 * round(r->zero_crossings * 4800.0 / r->frames_in) : 0, r->bad_step <= 2 ? "ok" : "BAD");
    if (r->calls <= expected * 0.8 || r->calls >= expected * 1.2 || r->bad_step > 2)
        fprintf(stderr, "%s: calls %ld of %.0f, bad steps %ld\n", name, r->calls, expected, r->bad_step);
}

static AudioDeviceIOProcID c;   // a global: a __block variable moves while the block is being registered

static void part_io(void) {
    AudioObjectID d = devices[0];
    UInt32 frames = 512;
    AudioObjectPropertyAddress fsiz = {'fsiz', 'glob', 0}, running = {'goin', 'glob', 0}, rate = {'nsrt', 'glob', 0};
    AudioObjectSetPropertyData(d, &fsiz, 0, NULL, 4, &frames);
    AudioDeviceIOProcID a = NULL, b = NULL;
    static struct run one = {.frequency = 500}, two = {.frequency = 1500};
    AudioTimeStamp t = {0}, u = {0};
    printf("time before create %s\n", cc(AudioDeviceGetCurrentTime(d, &t)));
    printf("create %s\n", cc(AudioDeviceCreateIOProcID(d, play, &one, &a)));
    printf("time before start %s\n", cc(AudioDeviceGetCurrentTime(d, &t)));
    printf("start %s\n", cc(AudioDeviceStart(d, a)));
    printf("start again %s\n", cc(AudioDeviceStart(d, a)));
    sleep(2);
    printf("running %u\n", get32(d, running.mSelector, 'glob'));
    t.mFlags = 0;
    OSStatus r = AudioDeviceGetCurrentTime(d, &t);
    printf("time %s flags %u near %s\n", cc(r), t.mFlags,
           !r && fabs(t.mSampleTime - one.last_sample) < 4 * 512 ? "ok" : "BAD");
    AudioTimeStamp h = {.mFlags = kAudioTimeStampHostTimeValid, .mHostTime = t.mHostTime + 100000000};
    u.mFlags = kAudioTimeStampSampleTimeValid;
    r = AudioDeviceTranslateTime(d, &h, &u);
    printf("translate %s 100 ms = %s\n", cc(r), !r && fabs(u.mSampleTime - t.mSampleTime - 4800) < 200 ? "4800 frames" : "BAD");
    printf("stop %s\n", cc(AudioDeviceStop(d, a)));
    usleep(300000);
    printf("running %u\n", get32(d, running.mSelector, 'glob'));
    report("one proc", &one, 2);
    // two procs at once: their outputs are mixed (the loopback device gives the sum back)
    memset(&one, 0, sizeof one);
    one.frequency = 500;
    printf("create %s\n", cc(AudioDeviceCreateIOProcID(d, play, &two, &b)));
    AudioDeviceStart(d, a);
    AudioDeviceStart(d, b);
    sleep(2);
    AudioDeviceStop(d, b);
    AudioDeviceStop(d, a);
    printf("two procs: called %d %d input rms %.2f\n", one.calls > 50, two.calls > 50,
           one.frames_in ? sqrt(one.sum2 / one.frames_in) : 0);
    printf("destroy %s\n", cc(AudioDeviceDestroyIOProcID(d, b)));
    printf("destroy %s\n", cc(AudioDeviceDestroyIOProcID(d, a)));
    // a block on a queue, and a stop from inside the IO proc
    __block int calls = 0, after = 0;
    dispatch_queue_t q = dispatch_queue_create("io", NULL);
    printf("create block %s\n", cc(AudioDeviceCreateIOProcIDWithBlock(&c, d, q, ^(const AudioTimeStamp *now, const AudioBufferList *in,
                                const AudioTimeStamp *it, AudioBufferList *out, const AudioTimeStamp *ot) {
        if (++calls == 10) AudioDeviceStop(d, c);
        if (calls > 11) after++;
    })));
    AudioDeviceStart(d, c);
    sleep(1);
    printf("block stopped itself: calls %s\n", calls >= 10 && !after ? "ok" : "BAD");
    printf("running %u\n", get32(d, running.mSelector, 'glob'));
    AudioDeviceStart(d, c);
    calls = 100;
    after = 0;
    usleep(500000);
    printf("restarted %s\n", after > 5 ? "ok" : "BAD");
    // a new rate while running: the server pauses and resumes the IO
    Float64 hz = 44100;
    printf("rate %s\n", cc(AudioObjectSetPropertyData(d, &rate, 0, NULL, 8, &hz)));
    sleep(1);
    int before = after;
    usleep(500000);
    printf("after the rate change %s\n", after > before + 5 ? "ok" : "BAD");
    hz = 48000;
    AudioObjectSetPropertyData(d, &rate, 0, NULL, 8, &hz);
    sleep(1);
    AudioDeviceStop(d, c);
    printf("destroy %s\n", cc(AudioDeviceDestroyIOProcID(d, c)));
    printf("destroy again %s\n", cc(AudioDeviceDestroyIOProcID(d, c)));
    printf("start destroyed %s\n", cc(AudioDeviceStart(d, c)));
    printf("start on nothing %s\n", cc(AudioDeviceStart(9999, a)));
    // no proc: the hardware runs
    printf("start without proc %s\n", cc(AudioDeviceStart(d, NULL)));
    usleep(500000);
    printf("running %u\n", get32(d, running.mSelector, 'glob'));
    printf("stop without proc %s\n", cc(AudioDeviceStop(d, NULL)));
}

static OSStatus old_listener(AudioObjectID d, UInt32 ch, Boolean input, UInt32 sel, void *ctx) {
    printf("  old listener %u %d %s\n", ch, input, cc(sel));
    return 0;
}

static void part_misc(void) {
    AudioObjectID d = devices[0];
    UInt32 size = 0, v = 0;
    Boolean w = 0;
    OSStatus r = AudioDeviceGetPropertyInfo(d, 0, false, 'fsiz', &size, &w);
    printf("old info %s %u %d\n", cc(r), size, w);
    r = AudioDeviceGetProperty(d, 0, false, 'fsiz', &size, &v);
    printf("old get %s %u\n", cc(r), v);
    printf("old set %s\n", cc(AudioDeviceSetProperty(d, NULL, 0, false, 'fsiz', 4, &v)));
    size = 4;
    printf("old system %s\n", cc(AudioHardwareGetProperty('dOut', &size, &v)));
    printf("old add %s\n", cc(AudioDeviceAddPropertyListener(d, 0, false, 'mute', old_listener, NULL)));
    UInt32 m = 1;
    AudioDeviceSetProperty(d, NULL, 0, false, 'mute', 4, &m);
    usleep(300000);
    printf("old remove %s\n", cc(AudioDeviceRemovePropertyListener(d, 0, false, 'mute', old_listener)));
    m = 0;
    AudioDeviceSetProperty(d, NULL, 0, false, 'mute', 4, &m);
    printf("host clock %.0f delta %u\n", AudioGetHostClockFrequency(), AudioGetHostClockMinimumTimeDelta());
    printf("nanos %llu %llu\n", AudioConvertHostTimeToNanos(123456789), AudioConvertNanosToHostTime(123456789));
    const void *keys[] = {CFSTR("uid"), CFSTR("name")};
    const void *vals[] = {CFSTR("org.pearos.hal_diff"), CFSTR("hal_diff aggregate")};
    CFDictionaryRef desc = CFDictionaryCreate(NULL, keys, vals, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    AudioObjectID agg = 0;
    r = AudioHardwareCreateAggregateDevice(desc, &agg);
    printf("aggregate create %s %s\n", cc(r), r ? "" : what(agg));
    if (!r) {
        usleep(500000);
        printf("aggregate destroy %s\n", cc(AudioHardwareDestroyAggregateDevice(agg)));
    }
    printf("unload %s\n", cc(AudioHardwareUnload()));
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    AudioObjectPropertyAddress a = {'dev#', 'glob', 0};
    UInt32 size = sizeof devices;
    OSStatus r = AudioObjectGetPropertyData(1, &a, 0, NULL, &size, devices);
    device_count = r ? 0 : size / 4;
    printf("devices %s %d\n", cc(r), device_count);
    if (!device_count) return 1;
    const char *only = argc > 1 ? argv[1] : NULL;
#define PART(n) if (!only || !strcmp(only, #n)) { printf("=== " #n "\n"); part_##n(); }
    PART(system)
    PART(objects)
    PART(set)
    PART(io)
    PART(misc)
    printf("end\n");
    return 0;
}
