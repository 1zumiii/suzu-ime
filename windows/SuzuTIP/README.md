# SuzuTIP

TSF 进程内 COM 组件（`SuzuTIP.dll`），按 x86 与 x64 分别构建，负责宿主线程与 TSF 对象生命周期。

## 边界与依赖

- 仅链接 Windows 系统库、`suzu_win_pipe` 与 `suzu_win_protocol`。
- 禁止导入 `rime_llm.dll`、`suzu_input_core`、Rime、Lua 或 WinUI。
- 骨架阶段导出标准 COM 入口并预留宿主能力探测扩展点（`host_adapter.h`），`DllRegisterServer` / `DllUnregisterServer` 暂返回 `E_NOTIMPL`，不修改系统注册表。

## 构建

由顶层 `windows/CMakeLists.txt` 分别以 x86 和 x64 工具链配置构建。
