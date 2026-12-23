// Suzu 主程序：只负责向系统登记输入法、接收信号和加载前端。输入逻辑、候选窗、同步等都在前端动态库里（SuzuInput/），
// 升级时在本进程里换成新版，已打开的应用不用重开。
#import <InputMethodKit/InputMethodKit.h>
#import <os/log.h>

#import "FrontendHost.h"

static dispatch_source_t onSignal(int number, dispatch_queue_t queue, dispatch_block_t handler) {
  signal(number, SIG_IGN);
  dispatch_source_t source = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, (uintptr_t)number, 0, queue);
  dispatch_source_set_event_handler(source, handler);
  dispatch_activate(source);
  return source;
}

int main(int argc, __unused const char *argv[]) {
  @autoreleasepool {
    os_log_t log = os_log_create("izumiii.suzu.inputmethod.Suzu", "startup");
    SuzuFrontendHost *host = SuzuFrontendHost.shared;
    NSString *path = [SuzuFrontendHost bundledFrontendPathIn:NSBundle.mainBundle.bundleURL], *reason = nil;
    const SuzuFrontendAPI *frontend = path ? [host open:path error:&reason] : NULL;
    if (!frontend) {
      os_log_error(log, "Could not load the frontend: %{public}@", reason ?: @"not found in the bundle");
      fprintf(stderr, "Could not load the frontend: %s\n", (reason ?: @"not found in the bundle").UTF8String);
      return EXIT_FAILURE;
    }
    if (argc > 1) {
      int32_t code = frontend->run_command();
      if (code >= 0) return code;
    }

    // 等宿主回复时主线程可能卡住，SIGTERM 不能排在主队列
    dispatch_source_t term = onSignal(SIGTERM, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      [host plannedExit];
      _exit(EXIT_SUCCESS);
    });
    dispatch_source_t update = onSignal(SIGUSR1, dispatch_get_main_queue(), ^{
      if (host.current) host.current->update_requested();
    });

    [NSApplication sharedApplication];
    if (![host start:frontend]) {
      os_log_error(log, "Could not start the frontend");
      return EXIT_FAILURE;
    }
    NSString *name = [NSBundle.mainBundle objectForInfoDictionaryKey:@"InputMethodConnectionName"];
    IMKServer *server = [[IMKServer alloc] initWithName:name bundleIdentifier:NSBundle.mainBundle.bundleIdentifier];
    if (!server) {
      os_log_error(log, "Could not create IMKServer");
      return EXIT_FAILURE;
    }
    [NSApp run];
    (void)term, (void)update, (void)server;
  }
  return EXIT_SUCCESS;
}
