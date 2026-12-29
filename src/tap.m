/* CATapDescription (public, CATapDescription.h): the description of a process tap.  It only holds what the caller put
 * in it; creating a tap is AudioHardwareCreateProcessTap, which pearOS' coreaudiod does not serve.  BSD-2-Clause. */
typedef signed char BOOL;
typedef long NSInteger;
#define YES ((BOOL)1)

__attribute__((objc_root_class))
@interface NSObject {
	Class isa;
}
- (id)init;
- (id)copy;
- (id)retain;
- (void)release;
- (void)dealloc;
@end

@interface NSUUID : NSObject
+ (id)UUID;
@end

__attribute__((visibility("default")))
@interface CATapDescription : NSObject
@property (atomic, copy) id name, UUID, processes, bundleIDs, deviceUID, stream;
@property (atomic, readwrite, getter=isMono) BOOL mono;
@property (atomic, readwrite, getter=isExclusive) BOOL exclusive;
@property (atomic, readwrite, getter=isMixdown) BOOL mixdown;
@property (atomic, readwrite, getter=isPrivate, setter=setPrivate:) BOOL privateTap;
@property (atomic, readwrite, getter=isProcessRestoreEnabled) BOOL processRestoreEnabled;
@property (atomic, readwrite, getter=isMuted) NSInteger muteBehavior;
@end

@implementation CATapDescription
- (id)pearSetUp:(id)list exclusive:(BOOL)exclusive mono:(BOOL)mono mixdown:(BOOL)mixdown
{
	if ((self = [super init])) {
		self.UUID = [NSUUID UUID];
		self.processes = list;
		self.exclusive = exclusive;
		self.mono = mono;
		self.mixdown = mixdown;
	}
	return (self);
}
- (id)init { return ([self pearSetUp:0 exclusive:0 mono:0 mixdown:0]); }
- (id)initStereoMixdownOfProcesses:(id)list { return ([self pearSetUp:list exclusive:0 mono:0 mixdown:YES]); }
- (id)initStereoGlobalTapButExcludeProcesses:(id)list { return ([self pearSetUp:list exclusive:YES mono:0 mixdown:YES]); }
- (id)initMonoMixdownOfProcesses:(id)list { return ([self pearSetUp:list exclusive:0 mono:YES mixdown:YES]); }
- (id)initMonoGlobalTapButExcludeProcesses:(id)list { return ([self pearSetUp:list exclusive:YES mono:YES mixdown:YES]); }
- (id)initWithProcesses:(id)list andDeviceUID:(id)uid withStream:(NSInteger)stream
{
	if ((self = [self pearSetUp:list exclusive:0 mono:0 mixdown:0]))
		self.deviceUID = uid;
	return (self);
}
- (id)initExcludingProcesses:(id)list andDeviceUID:(id)uid withStream:(NSInteger)stream
{
	if ((self = [self pearSetUp:list exclusive:YES mono:0 mixdown:0]))
		self.deviceUID = uid;
	return (self);
}
- (void)dealloc
{
	[(id)self.name release];
	[(id)self.UUID release];
	[(id)self.processes release];
	[(id)self.bundleIDs release];
	[(id)self.deviceUID release];
	[(id)self.stream release];
	[super dealloc];
}
@end
