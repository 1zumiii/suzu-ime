// 外壳测试用的假前端。同一份源码按编译选项编成几种：正常、启动失败、接口不符、停不下来
#import "SuzuFrontendAPI.h"

#ifndef FAKE_ABI
#define FAKE_ABI SUZU_SHELL_ABI
#endif
#ifndef FAKE_SIZE_DELTA
#define FAKE_SIZE_DELTA 0
#endif
#ifndef FAKE_STARTS
#define FAKE_STARTS true
#endif
#ifndef FAKE_RELEASES
#define FAKE_RELEASES 1
#endif

static void record(NSString *what) {
  [NSNotificationCenter.defaultCenter postNotificationName:@"fake" object:[NSString stringWithFormat:@"%s %@", FAKE_NAME, what]];
}

// 类名每种都不同，与真实前端靠模块名区分相同
#define PASTE(a, b) a##b
#define CLASS_NAME(id) PASTE(FakeSession_, id)
#define FakeSession CLASS_NAME(FAKE_ID)
@interface FakeSession : NSObject <SuzuFrontendController>
@end
@implementation FakeSession
- (void)activateWithClient:(id)client { record([@"activate " stringByAppendingString:client]); }
- (void)deactivate { record(@"deactivate"); }
- (void)close { record(@"close"); }
- (void)hidePalettes {}
- (NSUInteger)recognizedEvents { return 1; }
- (BOOL)processEvent:(__unused NSEvent *)event client:(__unused id)client { return YES; }
- (void)commitComposition {}
- (NSMenu *)menu { return nil; }
@end

static bool start(__unused SuzuShellHost *host, bool rollback) { record(rollback ? @"rollback" : @"start"); return FAKE_STARTS || rollback; }
static void stop(void (^done)(int32_t)) {
  record(@"stop");
  dispatch_async(dispatch_get_main_queue(), ^{ done(FAKE_RELEASES); });
}
static id<SuzuFrontendController> make(__unused SuzuMarkStyle mark) { return [FakeSession new]; }
static void update(void) {}
static void planned(void) { record(@"planned exit"); }
static int32_t command(void) { return -1; }

__attribute__((visibility("default"))) const SuzuFrontendAPI *suzu_frontend_api(void) {
  static const SuzuFrontendAPI api = {sizeof(SuzuFrontendAPI) + FAKE_SIZE_DELTA, FAKE_ABI, FAKE_NAME, start, stop, make, update, planned, command};
  return &api;
}
