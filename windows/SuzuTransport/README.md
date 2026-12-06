# SuzuTransport

Win32 命名管道传输静态库（`suzu_win_pipe`），负责端点命名、ACL 约束、同会话校验、超时控制和帧收发。

## 边界与依赖

- 依赖：`suzu_win_protocol`、Win32 系统库（`advapi32`、`kernel32`）。
- 仅搬运帧字节并返回本地传输状态（超时、断连、拒绝访问等），不解释输入状态，也不伪造远端业务响应。
- 同时支持 x86 与 x64 构建，由顶层 `windows/CMakeLists.txt` 统一编译。
