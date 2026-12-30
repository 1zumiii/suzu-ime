// 向 PasswordKeeper 读一个不存在的账号：0 为答应，1 为拒绝。不写钥匙串
#import <Foundation/Foundation.h>

@protocol SuzuPasswordKeeper
- (void)read:(NSString *)account reply:(void (^)(int status, NSString *value))reply;
@end

int main(void) {
    NSXPCConnection *c = [[NSXPCConnection alloc] initWithServiceName:@"izumiii.suzu.password-keeper"];
    c.remoteObjectInterface = [NSXPCInterface interfaceWithProtocol:@protocol(SuzuPasswordKeeper)];
    [c resume];
    __block int result = 1;
    id<SuzuPasswordKeeper> p = [c synchronousRemoteObjectProxyWithErrorHandler:^(NSError *e) { result = 1; }];
    [p read:@"suzu-test-no-such-account" reply:^(int status, NSString *value) { result = status == -25300 ? 0 : 2; }];
    return result;
}
