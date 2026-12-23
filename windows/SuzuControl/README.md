# SuzuControl

供 WinUI 3 设置应用（C#）通过 P/Invoke 调用的 x64 C ABI 桥接动态库（`SuzuControl.dll`）。

## 边界与依赖

- 内部链接 `suzu_win_pipe` 与 `suzu_win_protocol`，与 `SuzuTIP` / `SuzuServer` 共用同一套帧编解码。
- 对 C# 仅暴露定宽状态码、`struct_size` 校验和显式释放函数（`suzu_win_control_free_string`），ABI 版本与 `suzu_core.h` 分开演进。
- `suzu_win_control_appearance` 转发共享外观配置（`core/render/include/suzu/appearance`）的调用，不连接服务：键表、整理、外观包转换和场景编辑规则都在那里，C# 只传 JSON。
- 所有 C++ 异常在 C 边界捕获并转为状态码。
