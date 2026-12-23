// 外壳（Suzu 主程序）与前端（SuzuFrontend_<标识>.dylib）之间的全部约定。
// 外壳在进程退出前不会更换，前端每次升级都可能换，所以这里要小而稳定：
// - 改动本文件或外壳的任何源码，外壳标识（SuzuShellHash）随之改变，升级时改为重启进程。
// - 前端打开后先核对 abi_version 和 struct_size，对不上就不换。
#pragma once
#import <AppKit/AppKit.h>
#include <stdbool.h>
#include <stdint.h>

#define SUZU_SHELL_ABI 1

NS_ASSUME_NONNULL_BEGIN

/// 一个输入会话。外壳的 IMK 控制器把回调转给它；菜单动作也直接发给它。都在主线程调用
NS_SWIFT_UI_ACTOR
@protocol SuzuFrontendController <NSObject>
- (void)activateWithClient:(id)client;
- (void)deactivate;
- (void)close;
- (void)hidePalettes;
- (NSUInteger)recognizedEvents;
- (BOOL)processEvent:(NSEvent *)event client:(id)client;
- (void)commitComposition;
- (nullable NSMenu *)menu;
@end

/// 问系统组字文字该用什么样式（-[IMKInputController markForStyle:atRange:]），只有外壳的控制器能答
typedef NSDictionary *_Nullable (^SuzuMarkStyle)(NSInteger style, NSRange range);

/// 外壳交给前端的部分
typedef struct SuzuShellHost {
  uint32_t struct_size;
  uint32_t abi_version;
  const char *shell_hash;
  /// 本进程已换过几次，核心和前端合计。换下的代码卸不掉，由前端按上限改为重启
  int32_t swap_count;
  /// 打开新前端并核对接口，不影响正在用的前端。失败时写明原因
  bool (*prepare)(const char *path, char *_Nullable error, size_t error_size);
  /// 换上刚才 prepare 好的前端：停掉当前前端，启动新的；启动失败就启动回原来的
  void (*replace)(void);
} SuzuShellHost;

/// 前端交给外壳的部分
typedef struct SuzuFrontendAPI {
  uint32_t struct_size;
  uint32_t abi_version;
  /// 编译输入的摘要，与文件名、模块名里的相同
  const char *identity;
  /// 启动。rollback：新前端没启动成功，换回本前端，按原来的版本恢复。返回 false 时不留下任何资源
  bool (*start)(SuzuShellHost *host, bool rollback);
  /// 停止并放下所有资源（窗口、线程、监听、核心），完成后在主线程回调。released 为 0 表示旧核心还有人在用
  void (*stop)(void (^done)(int32_t released));
  id<SuzuFrontendController> _Nonnull (*_Nonnull make_controller)(SuzuMarkStyle mark);
  /// 安装程序发来 SIGUSR1：磁盘上有新版，由前端判断怎么换
  void (*update_requested)(void);
  /// 收到 SIGTERM，进程即将退出。可能在任何线程调用
  void (*planned_exit)(void);
  /// 命令行参数（--handshake 等）。返回退出码；不是命令时返回 -1
  int32_t (*run_command)(void);
} SuzuFrontendAPI;

/// 前端唯一导出的符号
#define SUZU_FRONTEND_ENTRY "suzu_frontend_api"
typedef const SuzuFrontendAPI *_Nullable (*SuzuFrontendEntry)(void);

NS_ASSUME_NONNULL_END
