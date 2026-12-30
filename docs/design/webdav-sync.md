# WebDAV 同步接口

**Suzu 不提供云端服务器。** 同步文件存放在用户自行选择的 WebDAV 服务中，例如 Nextcloud 或自建的 OpenList。文件在本机加密后才上传，Suzu 的开发者无法接触这些文件。该功能默认关闭。

本文说明 WebDAV 同步的分层、接口和约束，供两类开发使用：在新的平台上接入 WebDAV 同步，以及为 WebDAV 之外的存储服务编写适配器。

截至 2026-12-30，各平台的现状如下：

| 部分 | macOS | Windows | Android |
|---|---|---|---|
| 核心：加密、合并、同步包 | 已接入 | 已接入 | 已接入 |
| 搬运流程与 WebDAV 适配器 | 已接入 | 已接入 | 已接入 |
| HTTP、密码存储、自动同步、界面 | 已实现 | 已实现 | 已实现 |

## 1. 工作方式

每台设备在远端只写自己的一个加密文件，称为同步包。同步时读取其他设备的包，在本机合并，再按需上传本机的包。设备之间无需同时在线，远端也无需支持锁或条件写入。

同步内容为词频、小黑屋、最近用词和候选映射，每类可单独关闭。输入记录、上下文、个人语料和设置不参与同步。

远端的文件都放在用户目录下的 `Suzu/` 文件夹，不再分子目录：

| 文件名 | 内容 |
|---|---|
| `<空间 id>-<槽位 id>.szsync` | 一台设备的同步包，上限 64 MB |
| `<空间 id>.moved` | 同步码已更换的标记 |

- 同步码是 25 个字符，由程序生成。前 24 个字符是 120 位随机数，最后一个是校验字符。
- 空间 id 和加密密钥都由同步码派生。空间 id 是 16 位十六进制，由它无法推回同步码。
- 槽位 id 对应一台设备，由核心分配。停用后再加入同一个同步，沿用原来的槽位。
- 同步包先压缩，再用 XChaCha20-Poly1305 加密。文件名参与校验，改名或改动过的包无法解开。
- `.moved` 标记用旧同步码派生的密钥加密，写有更换同步码的设备名，不含新同步码。解不开的标记会被忽略，因此没有旧同步码的人无法伪造。

## 2. 分层

```text
界面、密码存储、自动同步      平台代码
        │
搬运流程 remote::run          共用  input-core/src/sync/remote/transfer.h
   │            │
   │            └─ 适配器 Store        共用  remote/store.h、remote/webdav.cpp
   │                    │
   │                    └─ Http        平台代码
   │
   └─ CorePort ─ 核心                  共用  input-core/include/suzu_core.h
```

- 核心只读写本机的同步目录，不联网。
- 搬运流程只在同步目录与远端之间传文件，不接触同步码和包的内容。
- 适配器只把四个操作翻译成 HTTP 请求，不接触地址、账号和密码。
- 平台代码实现 `Http` 和 `CorePort`，并提供界面。

`suzu_input_core` 和 `suzu_sync_remote` 是两个独立的 CMake 目标。macOS 上，核心在输入法进程里运行，搬运流程在设置程序里运行，输入法进程不联网。Windows 相同，核心在 `SuzuServer` 里运行。

## 3. 适配器接口

适配器用 C++ 编写，一份代码供各平台使用。接口定义在 `input-core/src/sync/remote/store.h`：

```cpp
class Store {
public:
    virtual Result list(std::vector<Entry> * out) = 0;
    virtual Result get(const std::string & name, std::string * data) = 0;
    virtual Result put(const std::string & name, const std::string & data) = 0;
    virtual Result remove(const std::string & name) = 0;
};
```

| 操作 | 要求 |
|---|---|
| `list` | 列出同步目录的直接子文件，不含目录自身。目录不存在时返回空列表。只取到一部分时返回错误 |
| `get` | 读取整个文件，按原始字节返回。文件不存在时返回 `NotFound` |
| `put` | 新建文件或整份覆盖。目录不存在时先建目录 |
| `remove` | 删除文件。文件本来就不存在也算成功 |

四个操作都会阻塞，在后台线程上依次执行。适配器不重试、不缓存、不写本机文件。

`Entry::version` 是文件的版本标识，用来避免重复下载。文件变化时它必须变化。服务没有提供可用的标识时留空，此时每次都会重新下载。

### 3.1 错误

`Result::error` 决定界面提示和自动重试的方式：

| 错误 | 代号 | 含义 | 自动重试 |
|---|---|---|---|
| `Auth` | `auth` | 账号或密码不对 | 否 |
| `Forbidden` | `forbidden` | 没有该目录的权限 | 否 |
| `Unsupported` | `unsupported` | 不支持服务器要求的登录方式 | 否 |
| `BadAddress` | `bad_address` | 能连接，但不是这种服务 | 否 |
| `Untrusted` | `untrusted` | 证书不可信，或跳转到不允许的地址 | 否 |
| `Cancelled` | `cancelled` | 用户取消 | 否 |
| `Busy` | `busy` | 请求过于频繁 | 按服务器给出的时间。没有给出时从 30 分钟起加倍，最长 24 小时 |
| `Full` | `full` | 空间不足 | 从 1 小时起加倍，最长 24 小时 |
| `NotFound` | `not_found` | 文件不存在 | 从 5 分钟起加倍，最长 2 小时 |
| `Network` | `network` | 无法连接、超时或中途断开 | 同上 |
| `Other` | `other` | 其他错误 | 同上 |

上表的重试规则只在整次任务以该错误结束时适用。读取尚不存在的标记或已删除的包时，`NotFound` 属于正常情况，由搬运流程处理。

`Result::detail` 只写自定的诊断代号，例如 `http_500`，不得包含地址、请求内容或服务器返回的原文。`Busy` 时，把服务器给出的等待秒数写入 `retry_after_s`。

### 3.2 登记与测试

适配器写好后，在 `input-core/src/sync/remote/adapters.cpp` 登记。`fields` 声明需要用户填写的项目，界面按它生成表单。

`input-core/tests/remote/` 提供模拟的 WebDAV 服务和通用测试，运行时不联网，也不需要账号。在 `input-core/tests/remote_store_test.cpp` 的 `main` 中，参照 WebDAV 适配器的写法接入 `check_store`，再运行 `suzu_remote_store_test`。

模拟服务只接受 WebDAV 请求。适配其他协议时，须另写对应的模拟服务。需要用密钥给请求签名的服务，例如 S3，目前的接口不支持。

## 4. 平台需要实现的部分

### 4.1 HTTP

`Http` 是一个函数，接收 `HttpRequest`，返回 `HttpResponse`，均定义在 `store.h`：

```cpp
struct HttpRequest {
    std::string method;
    std::vector<std::string> path;   // 相对同步目录的路径段，未编码
    bool directory = false;          // 目录请求，网址以 / 结尾
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
};
struct HttpResponse {
    int status = 0;                  // 0 表示没有收到响应，原因见 error
    Error error = Error::None;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
};
```

适配器只给出方法、相对路径、请求头和正文，由平台代码完成其余工作：

- 拼接网址：用户填写的地址，加上 `Suzu/`，再加上逐段编码的 `path`。`directory` 为真时，网址以 `/` 结尾。
- 添加 Basic 登录信息。忽略适配器给出的 `Authorization`、`Cookie` 和 `Host`。
- 支持 `PROPFIND` 和 `MKCOL` 方法。Android 的 `HttpURLConnection` 不支持这两种方法，应使用 OkHttp。
- 限制大小：`GET` 的响应不超过 64 MB，其他响应不超过 8 MB。
- 不使用缓存和 Cookie，不自动重试，不把地址和账号写入日志。

收到响应时填写 `status`，`error` 保持 `None`。没有收到响应时 `status` 为 0，`error` 取 `Network`、`Untrusted` 或 `Cancelled`。服务器返回 401 后，不得自动重新发送登录信息，部分服务器会因此锁定来源地址。

证书按系统是否信任处理，不提供忽略证书错误的选项。

取消由平台代码实现，分为两部分：

- `remote::run` 和 `remote::probe` 接受回调 `cancelled`，每次发出请求前调用一次。返回真时，不再发出新的请求。
- 请求正在进行时，平台代码须自行中断连接，并让 `Http` 返回 `Cancelled`。例如，OkHttp 可调用 `Call.cancel()`。

取消后，任务以 `cancelled` 结束，已经合并的内容保留。取消不会中断核心正在执行的合并。使用 4.6 节的 C 接口时，回调是 `SuzuRemoteHttp` 的 `cancelled`。

### 4.2 跳转

跳转须由平台代码逐次检查，最多 5 次。“同步目录以内”指协议、主机和端口都与同步目录相同，且路径位于同步目录之下。路径按段比较，含有 `..` 或编码后的斜杠时，视为在目录以外。规则如下：

| 目标 | 处理 |
|---|---|
| 同步目录以内 | 继续携带登录信息。`GET` 接受 301、302、303、307 和 308，其他方法只接受 307 和 308 |
| 同步目录以外 | 只允许 `GET`，不携带登录信息。此后跳回同步目录也不再携带 |
| 从 HTTPS 跳到 HTTP | 拒绝 |
| 从公网地址跳到本机或局域网 | 拒绝 |

第二条用于支持 OpenList 等服务：下载时，它们可能跳转到网盘的直链。

### 4.3 不加密的 HTTP

默认只允许 HTTPS。用户在本机打开“允许不加密的连接”后，可以用 HTTP 连接以下主机：

- 直接写成 IP 的本机或局域网地址
- `localhost`
- 以 `.local` 结尾的名称

连接 `localhost` 和 `.local` 名称前，先解析出地址，确认全部属于本机或局域网，再连接到这个地址。请求的 `Host` 头须保留原来的主机名和端口，否则按主机名区分站点的服务器可能返回 404。使用 OkHttp 时，可通过自定义 `Dns` 返回已检查的地址，无需改写网址。HTTP 请求不经过代理。该选项按设备保存，不写入加入信息。

### 4.4 密码

WebDAV 密码存入系统的安全存储，不写入设置文件、日志和加入信息。密码按协议、主机、端口和账号区分，其中任何一项变化时，要求用户重新填写。

### 4.5 核心接口

桌面端使用 `input-core/include/suzu_core.h` 中以 `suzu_sync_offline_` 开头的函数：

| 函数 | 用途 |
|---|---|
| `create`、`join`、`leave` | 新建同步、用同步码加入、退出 |
| `code`、`invite`、`parse_invite` | 读取同步码，生成和解析加入信息 |
| `status_json`、`set` | 读取状态，开关各类内容 |
| `begin`、`advance`、`end` | 执行一次任务，对应 `CorePort` 的三个方法 |

`advance` 立即返回，结果通过事件 `offline_step` 送达。`CorePort::advance` 须等到这个事件后再返回。

Android 使用 `SyncNative` 中以 `offline` 开头的方法，并先用 `offlineOpen` 指定一个位于 `noBackupFilesDir` 下的目录。其中返回 `Int` 的方法使用 `FolderSync::Status` 的数值，定义在 `input-core/src/sync/folder_sync.h`，与 `SuzuStatus` 不同。

核心与搬运流程之间传递的 JSON 见 `input-core/src/sync/folder_protocol.h`。其中的文件名列表是一个字符串，每行一个文件名。

### 4.6 C 接口

Swift 和 C# 无法直接调用 C++ 接口。macOS 和 Windows 都使用 `macos/SuzuSettings/Sources/Sync/RemoteBridge.h` 包装搬运流程：

| 函数 | 用途 |
|---|---|
| `suzu_remote_adapters` | 列出可用的服务和需要填写的项目 |
| `suzu_remote_probe` | 保存设置前检查读写是否正常 |
| `suzu_remote_run` | 执行一次任务 |
| `suzu_remote_retry` | 计算下次自动重试前的等待时间 |

实现文件 `RemoteBridge.cpp` 不依赖 macOS。Windows 把它编入 `SuzuControl.dll`，C# 一侧见 `windows/SuzuSettings/Services/Offline/`。

## 5. 一次同步的流程

以下步骤由 `remote::run` 完成，平台代码无需实现：

1. 调用 `begin`，取得同步目录、本机的包名和需要读取的空间。
2. 读取 `.moved` 标记，再列出远端目录。
3. 下载有变化的包，存入同步目录的 `in/`。以前见过但不在列表里的包，按文件名直接读取。
4. 调用 `advance`，由核心校验并合并。
5. 按返回的结果重新下载、上传 `out/` 中的文件或删除远端文件。
6. 重复第 4 步和第 5 步，直到没有需要处理的文件。

任务中断后，下次从第 1 步重新开始，已经合并的内容不受影响。只有本机的内容有变化时才上传，合并其他设备的内容不会触发上传。

除普通同步外，`begin` 还支持三种任务：`rotate` 更换同步码，`clean_old` 清理换码后留下的旧文件，`remove_device` 清理一台旧设备的包。后两种会删除远端文件，只能由用户发起。结果中的 `blocked` 不为空时，表示有设备的内容尚未合并，应先让用户确认，再以 `force` 重新执行。

同一台设备上，同一时间只能有一个任务。新的 `begin` 会使之前的任务失效，因此平台代码须在整个任务期间持有互斥锁。

## 6. 界面与自动同步

各平台的操作方式应保持一致：

- 第一台设备：选择服务，填写账号和密码，通过检查后开始同步。目录中已有其他同步时，先询问用户是否加入。
- 其他设备：粘贴加入信息，再填写一次密码。加入信息包含服务、地址、账号和同步码。
- 同步码默认隐藏，用户主动查看或复制时才显示。

自动同步只提供一个开关，不提供间隔选项：

| 时机 | 行为 |
|---|---|
| 离开设备：锁屏，或 10 分钟没有操作 | 有新内容时同步 |
| 回到设备：启动、唤醒、解锁或恢复网络 | 等待 15 秒后同步 |
| 持续使用 | 每小时同步一次，另加 0～10 分钟的随机延迟 |

- 两次自动同步至少间隔 10 分钟。一天内自动上传满 24 次后，间隔改为 1 小时。
- 用户正在输入时不开始同步。
- 手动同步优先。后台任务正在执行时，应停下让出，这种情况不算失败。
- 遇到不自动重试的错误时，停止自动同步并提示一次，用户修改设置后恢复。

macOS 的判断规则在 `macos/Shared/Sources/OfflineAuto.swift` 的 `due` 函数中，不依赖系统接口，可作为其他平台的参考。Windows 的对应实现是 `windows/SuzuServer/src/offline_auto.h`。

## 7. 经蓝牙发送设置

两台设备已经蓝牙配对时，可以把 WebDAV 设置直接发给对方，不必手动填写。双方须打开同步页面。

| 接口 | 用途 |
|---|---|
| `suzu_sync_accept_offers` | 声明本机能处理收到的设置，默认关闭 |
| `suzu_sync_send_offer` | 发给一台已配对的设备，未连接时返回 `SUZU_E_NOT_FOUND` |
| 事件 `offer` | 收到设置，含 `peer`、`name` 和 `text` |
| 事件 `offered` | 发送结果，含 `peer`、`ok` 和 `error`。`ok` 只表示已送达 |

`text` 是 JSON，最多 8 KB，各平台字段相同：`service`、`address`、`account`、`password`、`code`、`allows_http`。核心不解析，也不写入文件。

- `text` 含密码和同步码，不能写入日志，也不能放进定时查询的状态里。
- 收到后显示已填好的加入界面，用户确认后才保存。
- 本机正在使用另一个同步时不加入，提示先停用。
- 地址指向本机（`localhost`、`127.0.0.1`、`::1`）时不能发送，提示换成局域网地址。
- 对方未声明支持时，核心返回失败，并说明对方需要更新。

## 8. 接入检查

平台接入后，至少验证以下内容：

- 两台设备可以互相同步，关闭某类内容后，该类内容不再上传。
- 更换同步码后，旧设备停止同步，并提示重新加入。
- 上传中断网、磁盘空间不足和密码错误时，本机词库不受影响，错误提示正确。
- 跳转、证书和不加密连接符合第 4 节的规则。macOS 的用例在 `macos/Tests/RemoteChecks.swift`，Windows 的用例在 `windows/SuzuSettings.Tests/OfflineTests.cs`，可参照编写。
- 日志中没有同步码、密码、地址、账号和词条。

OpenList 已实际同步过。坚果云和 Nextcloud 只有目录列表的测试样例，尚未实际验证。
