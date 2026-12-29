# Our CoreAudio.framework (the client side of the HAL)

`sh build.sh OUTDIR` builds `CoreAudio.framework` (x86_64, install name of Apple's) with clang and `ld64.lld` on FreeBSD, Linux or a Mac, with no header or library of Apple's.  It talks to `coreaudiod` (ours, or a Mac's) with the messages of Apple's client ([HAL-PROTOCOL.md](HAL-PROTOCOL.md)).

| file | what |
|---|---|
| `src/wire.c` | the MIG messages, client to server |
| `src/object.c` | connection, objects, the properties: which message, which object answers, what size a buffer must have |
| `src/selectors.h` | per selector: data type, qualifier type, control class and selector, IO context (generated, see below) |
| `src/listen.c` | notifications from the server, property listeners |
| `src/io.c` | IO procs, the IO thread, shared memory, semaphores, time |
| `src/legacy.c` | duck, aggregate devices, the deprecated property and IOProc calls |
| `src/tap.m` | `CATapDescription` |

## What imports it (macOS 26.7.2, `tools/imports.py CoreAudio`)
20 of 1729 programs and 50 of 2530 frameworks import CoreAudio, about 40 symbols; the C ones are all defined here.  The 643 exports of Apple's framework are mostly its private C++ classes: 77 are not C++, and those are defined.

## Behaviour read from Apple's client, and how it was measured
* `selectors.h`: the functions of `HALB_Info` in the framework of the cache (`AudioObjectGetPropertyData` leads to `GetPropertyDataType`, `Qualifier`, `TranslateDeviceAddressToControlAddress`, `IsIOContextProperty`) were located with a decompiler and **called** in a test process on the Mac VM for every selector.
* Messages: `tools/hal-trace` logs what Apple's client sends to the real `coreaudiod` (`trace.c`, `walk.c`, `decode.py`).
* **The first wait of the IO thread is `semaphore_wait_signal(wake, done)`**: with a plain `semaphore_wait(wake)` the real server never gives a cycle.
* Stream usage (`'guse'` of the IO context) goes as `Set_DAI32` (46), input first; the input answers `'!hog'` without permission to record and the client goes on.
* Buffer sizes: scalars need the exact size on the system object and at least the size on a device; `'clas'`, `'stdv'`, `'livn'`, `'vmvc'` always the exact size; lists of objects are cut to whole ids; formats and ranges are cut.
* The client answers some properties itself: `'ownd'` of the system object, `'bsiz'`/`'bsz#'` (from the frames), `'mxio'`, `'unld'`, `'uidd'`, `'rnlp'`.  It hides hidden devices from `'dev#'`.
* Object names are keys of the driver bundle's `Localizable.strings` (the device's `'rsrc'`): the client translates them (`"DeviceName"` of the Null Audio driver becomes `Null Audio Device`), while the size of the C string `'name'` stays the key's.
* Destroying or stopping an IOProc that is not there is no error; starting one is `'nope'`.

## Differential test
`tests/run-mac.sh FRAMEWORK OUT` runs `tests/hal_diff.c` with Apple's framework and with ours (`DYLD_FRAMEWORK_PATH`), same daemon, loopback device BlackHole, and loads the 50 importing frameworks (`tests/importers.txt`) with every symbol bound.  CI job `same-as-apple`.

## On pearOS (FreeBSD, our `coreaudiod`)
`tests/pearos/run.sh` (2026-12-29, the FreeBSD build VM, the Mac's cache disk of macOS 26.7.2): our framework runs every part, IO included (two clients, a stop from the IO proc, a rate change while running).  The cache's client runs the property parts against the same daemon, so the protocol is checked both ways there; its IO part ends in `CAException 0xe00002c7` on that VM (ours does not; not investigated).  Where the two answer differently the cache's client knows a property of the system object itself and our daemon does not answer as a Mac's (to do in `d/darwin/coreaudiod`): `HasProperty` of the system object for `'lnam'`, `'lmak'`, `'amst'` (no on a Mac) and `'powh'` (yes); `AudioObjectExists` of an id that is not there; a set of an unknown property succeeds; `'slay'` answers less than the client reads.

## Not in the image yet
`iso` still ships no switch for this framework: nothing was run with `AudioToolbox`, `AVFoundation` or a real app over it on a booted image.

## Known differences and what is missing
* Apple's client has a plug-in object of its own (`com.apple.audio.CoreAudio`): its system object owns one object more.
* The deprecated clock source selector `'csrc'` is not answered.
* Listeners are delivered on the framework's own queue also when the program set a run loop (`'rnlp'`).
* Process taps (`AudioHardwareCreateProcessTap`), server side plug-in calls and the testing entry points answer `'unop'`.
* The clocked variants of `AudioDeviceCreateIOProcID`, `AudioDeviceRead/Write`-like calls: `'unop'`.
* The signal itself was not compared on the Mac (a test program has no permission to record there).
* arm64 is not built.
