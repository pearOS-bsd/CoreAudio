# The protocol between HALC (CoreAudio.framework) and coreaudiod

Read from Apple's binaries of macOS 26.7.2, x86_64: `CoreAudio.framework` extracted from the dyld shared cache (it holds both sides, the client `HALC_*` and the server `HALS_*`) and `/usr/sbin/coreaudiod` (a small program that calls `AudioHardwareStartServer`).  Method: the MIG subsystem tables, the server's demux stubs, the client stubs (disassembly, Ghidra decompile of single functions).  What it says was then run: the real client of the cache plays through our `coreaudiod` (repository `d`, `darwin/coreaudiod`) on pearOS.  Nothing was compared against a running Mac yet; "not verified" marks what is inferred.

## Services and transport
* launchd job `com.apple.audio.coreaudiod` (user `_coreaudiod`), Mach services `com.apple.audio.coreaudiod`, `com.apple.audio.audiohald`, `com.apple.audio.driver-registrar`, `com.apple.BTAudioHALPluginAccessories`, `com.apple.coremedia.systemcontroller.xpc`.
* The HAL client looks up **`com.apple.audio.audiohald`** (`bootstrap_look_up2`, flags 8).
* Plain MIG over `mach_msg`.  Two subsystems: client to server `HALB_MIGServer`, ids **1010000..1010071**; server to client `HALB_MIGClient`, ids **1010500..1010506**.  A reply has the id of the request + 100.  The server reads the audit token from the trailer.
* Every HAL object has a port (returned by GetObjectInfo); coreaudiod of pearOS answers all of them on one port.

## Messages, client to server
| id | routine | notes |
|---|---|---|
| 0, 37, 53, 60, 61, 62, 66, 71 | `System_Open...` | the client tries 71 first and falls back while the reply carries an error: 71, 66, 62, 61, 60, 53, 37, 0 |
| 1 | `System_Close` | |
| 2 | `System_GetObjectInfo` | object id; answers port, class, base class |
| 3 / 4 | `System_CreateIOContext` / `DestroyIOContext` | a property list (OOL) describes the context; answers its object id |
| 5 / 6 | `CreateMetaDevice` / `Destroy` | aggregate devices |
| 7..9 | `Read / Write / DeleteSetting` | |
| 10 | `IOContext_SetClientControlPort` | a port on which the server sends PauseIO, ResumeIO, StopIO |
| 11, 54, 58, 63, 64, 65, 69, 70 | `IOContext_Start...` | see below |
| 12 | `IOContext_Stop` | |
| 13 / 14 | `Object_HasProperty` / `IsPropertySettable` | |
| 15..28, 40..45, 55, 56 | `Object_GetPropertyData[_Dxx[_Qxx]]` | the routine says the type of the data and of the qualifier, see below |
| 29..34, 46..52, 57 | `Object_SetPropertyData[...]` | |
| 35 / 36 | `Object_Add / RemovePropertyListener` | |
| 38 / 39 | `TransportManager_Create / DestroyDevice` | |
| 59 | `IOContext_Fetch_Workgroup_Port` | |
| 67 / 68 | `IOContext_WaitForTap` / `StopWaitingForTap` | |

The flags of the open that succeeded decide the IO path: 71 and 66 = shared memory by memory entry **and** client timeout (semaphores), 62 = memory entry only, older ones = POSIX shared memory `AudioIO<context id in hex>` and Mach messages per cycle.

## Layouts (offsets from the message header; `NDR` = `NDR_record`, 8 bytes)
**Property requests**, no qualifier block: `NDR` 0x18, object 0x20, selector 0x24, scope 0x28, element 0x2c (size 0x30; a 32-bit qualifier at 0x30, size 0x34; a Set of a number has the value at 0x30).
**With blocks** (`GetPropertyData` generic and `..._QCFString/QPList/QRaw`): descriptor count 0x18, OOL descriptor of the qualifier 0x1c (address, flags, size 0x28), `NDR` 0x2c, object 0x34, selector, scope 0x38, element 0x40, qualifier size 0x44.
**Replies**:
* simple: `NDR` 0x18, return code 0x20, value 0x24 (`DI32`, `DF32`: 4 bytes; `DF64`: 8; `HasProperty`: a 32-bit boolean).  An error is the 0x24 byte form.
* array, string, plist, raw bytes: complex, one OOL descriptor 0x1c, `NDR` 0x2c, **count** 0x34, size 0x38.  The count is in elements: 32-bit words (`DAI32`), 64-bit (`DAI64`, `DAF64`), UTF-16 units (`DCFString`), bytes (plist, raw).
* `GetObjectInfo`: complex, port descriptor 0x1c (make-send), `NDR` 0x28, class 0x30, base class 0x34, size 0x38.
* `CreateIOContext`: return code 0x20, object id 0x24.

There is no `GetPropertyDataSize` message: the client fetches the data.

## Start and the IO cycle (`Start_With_Shmem_SemaphoreTimeout`, 69)
Request: three port descriptors, 0x1c the client's port, 0x28 the **wake** semaphore, 0x34 the **done** semaphore; `NDR` 0x40, context id 0x48; size 0x4c.
Reply: two port descriptors (0x1c the server's port, make-send; 0x28 the memory entry, copy-send), `NDR` 0x34, **size** of the memory 0x3c, size 0x40.
Variants: `Start` (11: port only), `Start_Shmem` (63: the reply as above), `Start...AtTime` (with a start time).

The client maps the memory entry.  Layout (the page is 16 KiB from Darwin 20 on):
| offset | content |
|---|---|
| 0 | status of the engine (below) |
| 16384 | table of the buffers: number of output streams, size in bytes of each, number of input streams, size of each (32-bit words) |
| then | the buffers, in the same order, each rounded up to a page; the table is rounded up too |

Status page:
| offset | type | content |
|---|---|---|
| 0x00 | f64 | (read and not used by `GetCurrentTime`; we write the nominal rate: not verified) |
| 0x08 | f64 | samples per tick of the host clock |
| 0x10 | f64 | rate scalar |
| 0x18 | u32 | IO buffer size in frames |
| 0x20 | f64 | sample time of the clock anchor |
| 0x28 | u64 | host time of the clock anchor |
| 0x60 | AudioTimeStamp | `inNow` of the IO proc |
| 0xa0 | AudioTimeStamp | `inInputTime` |
| 0xe0 | AudioTimeStamp | `inOutputTime` |
| 0x120 | u32 | the server's count of the cycle (1, 2, ...); the client expects its last + 1 |
| 0x124 | u32 | written by the client: the cycle it is doing |
| 0x128 | u32 | overload |
| 0x12c | u32 | 1: stop the IO thread |

One cycle: the server fills the status page, sets the counter and signals the wake semaphore; the client's thread runs the IO procs straight into the mapped buffers and calls `semaphore_wait_signal` again, which signals done and waits for the next wake.

### The message mode
When the client does not use semaphores (the open did not give "client timeout", or the feature flag `AudioHAL/AMCP_Allow_Client_IO_Timeout_macOS` is off; on a Mac it is on) it uses `Start_Shmem` (63: request with one port descriptor 0x1c, the client's port, and the context id at 0x30; size 0x34; the reply as above).  Per cycle:
* client to the server's port: a bare 0x18 byte message (bits `copy send`), **id = the number of the last cycle done** (0 first), then it receives on its own port;
* server to the client's port: a bare message, **id = the number of the next cycle** (last + 1), after the status page is filled.  The server holds the answer until the cycle is due.  An id of 0 means: start again.

### What must answer before the first cycle
* `'vers'` on the system object (settable no, UInt32): without it the client does not ask the server for the default devices.
* `'ioct'` on a device (a property list): `{uid, master, subdevices: [{uid}], "device id": integer}`; the client changes it and sends it back as the IO context's description.
* `IOContext_Fetch_Workgroup_Port` (59): reply complex, one port descriptor at 0x1c (copy send), size 0x28.  The client makes an `os_workgroup` from it and joins it on the IO thread; an error reply ends in an uncaught `CAException 'what'`.  The port must be one `work_interval_ctl` answers flags for.
* `thread_policy_get` on the IO thread (a kernel call): when it fails the client's error path recurses until the stack overflows (darwinator needed it).
* `Object_AddPropertyListener` (35) has no reply port (a one-way message).

### Race at the start (semaphores)
The client's IO thread zeroes the words 0x120, 0x124, 0x128 and 0x12c when it starts.  A cycle published before that is lost: the client logs "skipping cycle due to overload" and never does it.  The server therefore treats a done signal that arrives with its number gone from 0x120 as "not taken" and wakes the client again with the next number.

## Property changes (server to client)
`System_Open` carries the client's notification port (port descriptor at 0x1c).  `AddPropertyListener` / `RemovePropertyListener` are one-way; the client adds a wildcard listener (`'****'`, element -1) for each object it knows.  A change is message **1010500** to that port: bits complex + copy-send, size 0x3c, one OOL descriptor (virtual copy) with the addresses (12 bytes each), `NDR`, object id at 0x34, number of addresses at 0x38.  No reply port.  The HAL computes a device's volume from its volume control, so a change is told for both (`'volm'/'vmvc'/'vold'` of the device, `'lcsv'/'lcdv'` of the control; `'mute'` and `'bcvl'`).

## What AudioToolbox needs besides the HAL
`AudioQueue` (so `afplay`, `AVAudioPlayer`) needs the audio components: the `Info.plist` files of `/System/Library/Components` and the Mac's `AudioComponentRegistrar` (`com.apple.audio.AudioComponentRegistrar`); without them `AudioQueueStart` fails.  `AudioServicesPlaySystemSound` talks to `systemsoundserverd` (`com.apple.audio.SystemSoundServer-OSX`).  Both Apple programs run unchanged on pearOS.

The frameworks also ask the kernel which vector unit the CPU has (`CAVectorUnit_Examine`: `sysctlbyname("hw.optional.avx2_0")`, `sse2` ...).  With no answer the sample rate converter (`Resampler2::SetConverterFunction`) takes its scalar kernel, which does not keep the integer phase that `PreFlight` uses, and the player aborts on any file whose rate differs from the device's (`AUMultiChannelMixer3.cpp: outputFrames == nFrames`).  darwinator answers these names from CPUID.

## Who changes the volume (not coreaudiod)

The volume and mute keys: `BezelServices.loginPlugin` of `loginwindow` (`d/darwin/bezelservices` here), through `'vmvc'` and `'mute'` on the default output.

## The IO context's properties
The client reads the streams of its context with selector `'grid'`, scope `'outp'` then `'inpt'`: an array of 56-byte records `{u32 stream id, u32 is input, u32 starting channel, u32 (latency: not verified), AudioStreamBasicDescription}`.

## Not yet established
* The other server to client messages (1010501..1010506: pause / resume / stop, group listeners).
* What the client and server do with the rest of the IO context description (aggregate and tap keys).
* The status page field at 0x00.
* Anything about aggregate devices, taps, workgroups, hog mode, the input path.
* A check against the real coreaudiod: our client on the Mac, the messages of a real Mac traced, `tools/audio-probe` run against ours.
