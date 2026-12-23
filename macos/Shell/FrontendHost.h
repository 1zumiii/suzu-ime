// 打开、启动和更换前端。不含输入逻辑，也不判断该不该换（由前端的 CoreSwap 判断）
#pragma once
#import "SuzuFrontendAPI.h"

NS_ASSUME_NONNULL_BEGIN

/// 外壳的 IMK 控制器实现它，换前端时放下旧会话、接上新会话
@protocol SuzuFrontendClient <NSObject>
- (void)detachFrontend;
- (void)attachFrontend;
@end

@interface SuzuFrontendHost : NSObject
@property(class, readonly) SuzuFrontendHost *shared;
/// 换前端途中为 nil
@property(readonly, nullable) const SuzuFrontendAPI *current;
/// 交给前端的函数表
@property(readonly) SuzuShellHost *shellHost;
/// 前端停不下来或两版都启动不了时调用，默认按计划退出，由系统重新拉起
@property(copy) void (^onFatal)(NSString *reason);

/// 应用包里自带的前端，按磁盘上的 Info.plist 查找
+ (nullable NSString *)bundledFrontendPathIn:(NSURL *)bundle;

/// 打开并核对接口
- (nullable const SuzuFrontendAPI *)open:(NSString *)path error:(NSString *_Nullable *_Nullable)error;
- (BOOL)start:(const SuzuFrontendAPI *)api;
- (void)addClient:(id<SuzuFrontendClient>)client;
- (nullable id<SuzuFrontendController>)makeController:(SuzuMarkStyle)mark;
- (void)plannedExit;
@end

NS_ASSUME_NONNULL_END
