// 外壳更换前端的无窗口检查。用假前端，不注册输入法，不碰用户数据。
#import "FrontendHost.h"

static NSString *directory;
static NSMutableArray<NSString *> *events;
static int failures;

static void check(BOOL ok, NSString *what) {
  if (ok) return;
  failures++;
  fprintf(stderr, "FAILED: %s\n  events: %s\n", what.UTF8String, [events componentsJoinedByString:@", "].UTF8String);
}

static NSString *fake(NSString *name) { return [directory stringByAppendingFormat:@"/FakeFrontend_%@.dylib", name]; }

/// 外壳控制器的替身：换前端时放下旧会话、接上新会话并重新激活
@interface Client : NSObject <SuzuFrontendClient>
@property id<SuzuFrontendController> session;
@property NSString *active;
@end
@implementation Client
- (void)detachFrontend { self.session = nil; }
- (void)attachFrontend {
  self.session = [SuzuFrontendHost.shared makeController:^NSDictionary *(__unused NSInteger s, __unused NSRange r) { return nil; }];
  if (self.active) [self.session activateWithClient:self.active];
}
@end

static void settle(void) { [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]]; }

static SuzuShellHost *shell;
static BOOL replaceWith(NSString *name) {
  char error[256] = "";
  [events removeAllObjects];
  if (!shell->prepare(fake(name).UTF8String, error, sizeof error)) return NO;
  shell->replace();
  settle();
  return YES;
}

static BOOL current(NSString *name) {
  const SuzuFrontendAPI *api = SuzuFrontendHost.shared.current;
  return api && [@(api->identity) isEqualToString:name];
}

int main(int argc, const char *argv[]) {
  @autoreleasepool {
    if (argc != 2) return 2;
    directory = @(argv[1]);
    events = [NSMutableArray array];
    [NSNotificationCenter.defaultCenter addObserverForName:@"fake" object:nil queue:nil
                                                usingBlock:^(NSNotification *n) { [events addObject:n.object]; }];
    SuzuFrontendHost *host = SuzuFrontendHost.shared;
    __block NSString *fatal = nil;
    host.onFatal = ^(NSString *reason) { fatal = reason; };
    shell = host.shellHost;

    NSString *reason = nil;
    const SuzuFrontendAPI *a = [host open:fake(@"a") error:&reason];
    check(a && [host start:a] && current(@"a"), @"Start the first frontend");
    Client *typing = [Client new], *idle = [Client new];
    typing.active = @"wechat";
    for (Client *c in @[typing, idle]) { [host addClient:c]; [c attachFrontend]; }

    // 正常更换：先停旧、再启新，只重新激活正在用的那个
    check(replaceWith(@"b") && current(@"b") && shell->swap_count == 1, @"Replace a with b");
    check([events isEqualToArray:@[@"a stop", @"b start", @"b activate wechat"]], @"Stop, start, then activate the focused client");
    check([NSStringFromClass(typing.session.class) isEqualToString:@"FakeSession_b"]
          && [NSStringFromClass(idle.session.class) isEqualToString:@"FakeSession_b"], @"Every client moves to the new frontend");

    // 接口不符或打不开：旧前端不受影响
    for (NSString *name in @[@"abi", @"size", @"missing"]) {
      check(!replaceWith(name) && current(@"b") && events.count == 0, [@"Refuse without touching b: " stringByAppendingString:name]);
    }

    // 新前端启动失败：换回原来的，次数不增加
    check(replaceWith(@"fails") && current(@"b") && shell->swap_count == 1, @"Roll back to b");
    check([events isEqualToArray:@[@"b stop", @"fails start", @"b rollback", @"b activate wechat"]], @"Roll back in order");

    // 换回以前用过的版本
    check(replaceWith(@"a") && current(@"a") && shell->swap_count == 2 && !fatal, @"Return to an earlier frontend");

    // 更换途中再次请求：拒绝，不影响进行中的这次
    check(shell->prepare(fake(@"stuck").UTF8String, NULL, 0), @"Prepare the next frontend");
    shell->replace();
    check(!shell->prepare(fake(@"b").UTF8String, NULL, 0), @"Refuse a second replacement while one is running");
    settle();
    check(current(@"stuck"), @"The running replacement completes");

    // 旧前端放不下核心：标记按计划退出，交给系统重新拉起
    check(replaceWith(@"b") && fatal && !host.current && [events isEqualToArray:@[@"stuck stop", @"stuck planned exit"]],
          @"Exit when the old frontend cannot let go");
    if (!failures) puts("Passed: replacing, refusing, rolling back and reusing frontends");
  }
  return failures ? 1 : 0;
}
