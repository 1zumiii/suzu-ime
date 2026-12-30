// 替 Suzu 设置保管 WebDAV 密码（ime-303）。
// Suzu 是自签名的，系统按每个版本的指纹授权钥匙串，更新一次就要用户再授权一次。所以把存取放进这个不随 Suzu 改动的小程序。
// 改了这里、Info.plist 或编译结果，用户都要重填一次密码，见 build.sh
#import <CommonCrypto/CommonDigest.h>
#import <Foundation/Foundation.h>
#import <Security/Security.h>

@protocol SuzuPasswordKeeper
- (void)read:(NSString *)account reply:(void (^)(int status, NSString *value))reply;
- (void)write:(NSString *)account value:(NSString *)value reply:(void (^)(int status))reply;
- (void)remove:(NSString *)account reply:(void (^)(int status))reply;
@end

@interface Keeper : NSObject <SuzuPasswordKeeper, NSXPCListenerDelegate>
@end

@implementation Keeper

static NSMutableDictionary *query(NSString *account) {
    return [@{(id)kSecClass : (id)kSecClassGenericPassword, (id)kSecAttrService : @"izumiii.suzu.password-keeper", (id)kSecAttrAccount : account} mutableCopy];
}

- (void)read:(NSString *)account reply:(void (^)(int, NSString *))reply {
    NSMutableDictionary *q = query(account);
    q[(id)kSecReturnData] = @YES;
    CFTypeRef out = NULL;
    const OSStatus s = SecItemCopyMatching((CFDictionaryRef)q, &out);
    NSData *data = CFBridgingRelease(out);
    reply(s, data ? [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] : nil);
}

- (void)write:(NSString *)account value:(NSString *)value reply:(void (^)(int))reply {
    // 换成新的条目，不改旧的：旧的可能是另一个版本存的，没有权限改
    SecItemDelete((CFDictionaryRef)query(account));
    NSMutableDictionary *q = query(account);
    q[(id)kSecAttrLabel] = @"Suzu WebDAV";
    q[(id)kSecValueData] = [value dataUsingEncoding:NSUTF8StringEncoding];
    reply(SecItemAdd((CFDictionaryRef)q, NULL));
}

- (void)remove:(NSString *)account reply:(void (^)(int))reply { reply(SecItemDelete((CFDictionaryRef)query(account))); }

/// 只答应和自己用同一张证书签名的 Suzu 设置。没有证书的开发构建只核对标识
static NSString *callerRequirement(void) {
    NSString *base = @"identifier \"izumiii.suzu.settings\"";
    SecCodeRef code = NULL;
    SecStaticCodeRef file = NULL;
    CFDictionaryRef info = NULL;
    if (SecCodeCopySelf(kSecCSDefaultFlags, &code) || SecCodeCopyStaticCode(code, kSecCSDefaultFlags, &file) ||
        SecCodeCopySigningInformation(file, kSecCSSigningInformation, &info))
        return nil;
    NSArray *chain = ((__bridge NSDictionary *)info)[(id)kSecCodeInfoCertificates];
    if (!chain.count) return base;
    NSData *leaf = CFBridgingRelease(SecCertificateCopyData((__bridge SecCertificateRef)chain[0]));
    unsigned char digest[CC_SHA1_DIGEST_LENGTH];
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    CC_SHA1(leaf.bytes, (CC_LONG)leaf.length, digest);              // 签名要求的语法用的就是 SHA-1
    NSMutableString *hex = [NSMutableString string];
    for (int i = 0; i < CC_SHA1_DIGEST_LENGTH; ++i) [hex appendFormat:@"%02x", digest[i]];
    return [NSString stringWithFormat:@"%@ and certificate leaf = H\"%@\"", base, hex];
}

- (BOOL)listener:(NSXPCListener *)listener shouldAcceptNewConnection:(NSXPCConnection *)c {
    NSString *requirement = callerRequirement();
    if (!requirement) return NO;
    [c setCodeSigningRequirement:requirement];                       // 由系统核对，不满足的消息收不到
    c.exportedInterface = [NSXPCInterface interfaceWithProtocol:@protocol(SuzuPasswordKeeper)];
    c.exportedObject = self;
    [c resume];
    return YES;
}

@end

int main(void) {
    SecKeychainSetUserInteractionAllowed(false);                     // 没有权限时返回错误，不弹窗
    Keeper *keeper = [Keeper new];
    NSXPCListener *listener = [NSXPCListener serviceListener];
    listener.delegate = keeper;
    [listener resume];
    return 0;
}
