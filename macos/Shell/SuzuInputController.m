// IMK 控制器。系统只认识这个类（Info.plist 的 InputMethodServerControllerClass），它把回调原样转给当前前端的会话。
#import <InputMethodKit/InputMethodKit.h>

#import "FrontendHost.h"

@interface SuzuInputController : IMKInputController <SuzuFrontendClient>
@end

@implementation SuzuInputController {
  id<SuzuFrontendController> _session;
  id _activeClient;   // 已激活、还没停用时的客户端
}

- (instancetype)initWithServer:(IMKServer *)server delegate:(id)delegate client:(id)client {
  if ((self = [super initWithServer:server delegate:delegate client:client])) {
    [SuzuFrontendHost.shared addClient:self];
    _session = [self makeSession];
  }
  return self;
}

- (id<SuzuFrontendController>)makeSession {
  __weak SuzuInputController *weakSelf = self;
  return [SuzuFrontendHost.shared makeController:^NSDictionary *(NSInteger style, NSRange range) {
    return [weakSelf markForStyle:style atRange:range];
  }];
}

- (void)detachFrontend { _session = nil; }

- (void)attachFrontend {
  _session = [self makeSession];
  // 宿主不知道换过前端，不会再激活一次
  if (_activeClient) [_session activateWithClient:_activeClient];
}

- (void)activateServer:(id)sender {
  [super activateServer:sender];
  _activeClient = sender;
  [_session activateWithClient:sender];
}

- (void)deactivateServer:(id)sender {
  [_session deactivate];
  _activeClient = nil;
  [super deactivateServer:sender];
}

- (void)inputControllerWillClose {
  [_session close];
  _activeClient = nil;
  [super inputControllerWillClose];
}

- (void)hidePalettes { [_session hidePalettes]; }

- (NSUInteger)recognizedEvents:(id)sender {
  return _session ? [_session recognizedEvents] : NSEventMaskKeyDown | NSEventMaskFlagsChanged | NSEventMaskLeftMouseDown;
}

/// 换前端的几十毫秒里没有会话，按键照常交给应用
- (BOOL)handleEvent:(NSEvent *)event client:(id)sender { return [_session processEvent:event client:sender]; }

- (void)commitComposition:(id)sender { [_session commitComposition]; }

- (NSMenu *)menu { return [_session menu]; }

// IMK 把菜单动作发给控制器，这里不认识的都转给会话
- (BOOL)respondsToSelector:(SEL)selector {
  return [super respondsToSelector:selector] || [_session respondsToSelector:selector];
}

- (id)forwardingTargetForSelector:(SEL)selector {
  return [_session respondsToSelector:selector] ? _session : [super forwardingTargetForSelector:selector];
}
@end
