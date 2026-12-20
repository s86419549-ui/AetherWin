#import <Foundation/Foundation.h>
#import <MetalKit/MetalKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface AetherWinRunner : NSObject

@property (nonatomic, readonly) double currentFPS;
@property (nonatomic, readonly) NSString *architectureName;
@property (nonatomic, copy, nullable) void (^onLogMessage)(NSString *line);
@property (nonatomic, copy, nullable) void (^onProcessExited)(uint32_t exitCode);

- (BOOL)loadExecutableAtPath:(NSString *)exePath error:(NSError **)error;
- (void)attachMetalView:(MTKView *)mtkView;
- (void)start;
- (void)pause;
- (void)stop;

- (void)applyInputProfileJSON:(NSString *)jsonString;
- (void)sendVirtualKey:(uint8_t)dikCode pressed:(BOOL)pressed;
- (void)sendTouchDeltaX:(float)dx deltaY:(float)dy;
- (void)sendVirtualMouseButton:(uint32_t)buttonIndex pressed:(BOOL)pressed;
- (void)sendVirtualGamepadButton:(uint32_t)xinputMask pressed:(BOOL)pressed;
- (void)sendVirtualGamepadLeftStickX:(float)x y:(float)y;
- (void)releaseAllInputs;
- (void)requestD3DFrameDump;
- (NSArray<NSString *> *)recentLogLines;

+ (BOOL)isJITEnabled;
+ (BOOL)isJITPoolPrepared;
+ (BOOL)prepareJITPool;
+ (NSString *)jitStatusDetail;
+ (int32_t)currentProcessID;
+ (void)installCrashHandlersWithLatestLogPath:(NSString *)latestLogPath;
+ (void)setActiveSessionLogPath:(nullable NSString *)sessionLogPath latestLogPath:(NSString *)latestLogPath;
+ (void)appendLogLineToActiveFiles:(NSString *)line;
+ (nullable NSString *)detectPEArchitectureAtPath:(NSString *)exePath;
+ (NSArray<NSString *> *)connectedControllerNames;
+ (BOOL)isPhysicalKeyboardConnected;
+ (BOOL)isPhysicalMouseConnected;

@end

NS_ASSUME_NONNULL_END
