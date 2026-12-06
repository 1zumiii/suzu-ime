# SuzuProtocol

纯 C++17 跨平台协议库（`suzu_win_protocol` 静态库），负责 Windows 客户端各进程之间的显式小端帧编解码、版本与能力协商以及错误码定义。

## 边界与依赖

- 不依赖 Windows SDK、`input-core`、Rime 或 Lua，可单独作为 CMake 源目录在 Windows、macOS 和 Linux 上构建并运行 CTest。
- 固定 16 字节小端帧头：`magic("SZP1")` + `frame_version(u16)` + `message_type(u16)` + `payload_size(u32)` + `request_id(u32)`。单帧载荷上限 `1 MiB`，先验长度再分配。

## 独立构建与测试

```bash
cmake -S windows/SuzuProtocol -B tmp/build-protocol
cmake --build tmp/build-protocol
ctest --test-dir tmp/build-protocol --output-on-failure
```
