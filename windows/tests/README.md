# Windows 客户端测试目录

- `integration/`：跨进程集成测试（x86 与 x64 测试客户端连接 x64 `SuzuServer`，验证握手、分包、截断帧、版本不合、重复启动、账号级写入锁交接及服务重启；可选验证 `SuzuSettings` 经 `SuzuControl.dll` 发起控制通道握手）。不修改系统注册表和默认输入法。
- `fixtures/`：不含个人文本的固定测试样本。
- `manual/`：需注册 TSF 后由用户授权执行的实机手工验收清单（留到后续阶段）。
