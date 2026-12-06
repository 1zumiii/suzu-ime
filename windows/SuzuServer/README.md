# SuzuServer

每登录会话单实例的 x64 后台服务进程（`SuzuServer.exe`），负责持有核心队列、数据目录锁、命名管道监听以及输入/管理连接处理。

## 边界与依赖

- 骨架阶段依赖 `suzu_win_pipe`、`suzu_win_protocol` 与 Win32 系统库（`shell32`、`ole32`）；第二阶段接入 `suzu_input_core`。
- 启动时先获取按用户 SID 与登录会话区分的 `Local\` 互斥量（同会话重复启动直接退出），再初始化 `LocalAppData\Suzu` 目录并尝试获取账号级写入锁（`state\writer.lock`）。
- 连接线程不直接操作核心，经有界串行队列（`CoreQueue`）派发请求；日志不记录按键、候选、上文及模型输入。
