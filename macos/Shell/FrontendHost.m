#import "FrontendHost.h"

#import <dlfcn.h>
#import <os/log.h>
#import <stdatomic.h>

static os_log_t shellLog(void) {
  static os_log_t log;
  static dispatch_once_t once;
  dispatch_once(&once, ^{ log = os_log_create("izumiii.suzu.inputmethod.Suzu", "shell"); });
  return log;
}

static bool hostPrepare(const char *path, char *error, size_t size);
static void hostReplace(void);

@implementation SuzuFrontendHost {
  // SIGTERM 在别的线程处理，所以用原子指针
  _Atomic(const SuzuFrontendAPI *) _current;
  const SuzuFrontendAPI *_next;
  BOOL _replacing;
  SuzuShellHost _host;
  NSHashTable<id<SuzuFrontendClient>> *_clients;
}

+ (SuzuFrontendHost *)shared {
  static SuzuFrontendHost *host;
  static dispatch_once_t once;
  dispatch_once(&once, ^{ host = [SuzuFrontendHost new]; });
  return host;
}

- (instancetype)init {
  if ((self = [super init])) {
    _clients = [NSHashTable weakObjectsHashTable];
    _host = (SuzuShellHost){.struct_size = sizeof(SuzuShellHost), .abi_version = SUZU_SHELL_ABI, .shell_hash = SUZU_SHELL_HASH,
                            .prepare = hostPrepare, .replace = hostReplace};
    _onFatal = ^(__unused NSString *reason) { kill(getpid(), SIGTERM); };
  }
  return self;
}

- (SuzuShellHost *)shellHost { return &_host; }

- (const SuzuFrontendAPI *)current { return atomic_load(&_current); }

+ (NSString *)bundledFrontendPathIn:(NSURL *)bundle {
  NSURL *contents = [bundle URLByAppendingPathComponent:@"Contents" isDirectory:YES];
  NSDictionary *info = [NSDictionary dictionaryWithContentsOfURL:[contents URLByAppendingPathComponent:@"Info.plist"] error:nil];
  NSString *hash = info[@"SuzuFrontendHash"];
  if (![hash isKindOfClass:NSString.class] || hash.length == 0 || [hash containsString:@"/"]) return nil;
  return [contents URLByAppendingPathComponent:[NSString stringWithFormat:@"Frameworks/SuzuFrontend_%@.dylib", hash]].path;
}

- (const SuzuFrontendAPI *)open:(NSString *)path error:(NSString **)error {
  NSString *reason = nil;
  const SuzuFrontendAPI *api = NULL;
  // 不卸载：Swift 和 ObjC 的类注册后撤不掉，换下的前端只留代码映射
  void *library = dlopen(path.fileSystemRepresentation, RTLD_NOW | RTLD_LOCAL);
  if (!library) {
    const char *detail = dlerror();
    reason = detail ? @(detail) : @"dlopen failed";
  } else {
    SuzuFrontendEntry entry = (SuzuFrontendEntry)dlsym(library, SUZU_FRONTEND_ENTRY);
    api = entry ? entry() : NULL;
    if (!api) {
      reason = @"missing " SUZU_FRONTEND_ENTRY;
    } else if (api->abi_version != SUZU_SHELL_ABI || api->struct_size != sizeof(SuzuFrontendAPI)) {
      reason = [NSString stringWithFormat:@"interface mismatch: abi %u size %u, expected %u %zu", api->abi_version, api->struct_size,
                                          SUZU_SHELL_ABI, sizeof(SuzuFrontendAPI)];
      api = NULL;
    }
  }
  if (error) *error = reason;
  return api;
}

- (BOOL)start:(const SuzuFrontendAPI *)api {
  if (!api->start(&_host, false)) return NO;
  atomic_store(&_current, api);
  return YES;
}

- (BOOL)prepare:(NSString *)path error:(NSString **)error {
  if (_replacing) {
    if (error) *error = @"a replacement is already running";
    return NO;
  }
  _next = [self open:path error:error];
  return _next != NULL;
}

- (void)replace {
  const SuzuFrontendAPI *old = self.current, *next = _next;
  if (!old || !next || _replacing) return;
  _replacing = YES;
  _next = NULL;
  old->stop(^(int32_t released) {
    for (id<SuzuFrontendClient> client in self->_clients.allObjects) [client detachFrontend];
    atomic_store(&self->_current, NULL);
    self->_replacing = NO;
    if (!released) {
      os_log_error(shellLog(), "Old frontend did not let go of its core");
      old->planned_exit();
      self.onFatal(@"old frontend still busy");
      return;
    }
    if ([self start:next]) {
      self->_host.swap_count += 1;
      os_log(shellLog(), "Frontend replaced: %{public}s -> %{public}s (%d)", old->identity, next->identity, self->_host.swap_count);
    } else if (old->start(&self->_host, true)) {
      atomic_store(&self->_current, old);
      os_log_error(shellLog(), "Frontend %{public}s failed to start; back to %{public}s", next->identity, old->identity);
    } else {
      os_log_error(shellLog(), "Neither frontend starts");
      self.onFatal(@"no frontend starts");
      return;
    }
    for (id<SuzuFrontendClient> client in self->_clients.allObjects) [client attachFrontend];
  });
}

- (void)addClient:(id<SuzuFrontendClient>)client { [_clients addObject:client]; }

- (id<SuzuFrontendController>)makeController:(SuzuMarkStyle)mark {
  const SuzuFrontendAPI *api = self.current;
  return api ? api->make_controller(mark) : nil;
}

- (void)plannedExit {
  const SuzuFrontendAPI *api = self.current;
  if (api) api->planned_exit();
}
@end

static bool hostPrepare(const char *path, char *error, size_t size) {
  NSString *reason = nil;
  BOOL ok = [SuzuFrontendHost.shared prepare:@(path) error:&reason];
  if (!ok && error && size) strlcpy(error, reason.UTF8String ?: "unknown", size);
  return ok;
}

static void hostReplace(void) { [SuzuFrontendHost.shared replace]; }
