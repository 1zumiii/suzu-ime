# Windows

本目录包含两套 Windows 工程：

- **Suzu 原生 Windows 客户端**（本目录各组件，按 `ime-131` 架构分阶段实现）
- **小狼毫（Weasel）外挂模块与部署脚本**：已迁移至 [weasel/](weasel/README.md)

## 组件总览

| 目录 | 产物 | 说明 |
| --- | --- | --- |
| [SuzuProtocol/](SuzuProtocol/README.md) | `suzu_win_protocol` | 纯 C++17 跨平台帧编解码、版本与能力协商及单测（可在 macOS/Linux 独立跑 CTest） |
| [SuzuTransport/](SuzuTransport/README.md) | `suzu_win_pipe` | Win32 命名管道、ACL、同会话校验与超时收发 |
| [SuzuTIP/](SuzuTIP/README.md) | `SuzuTIP.dll`（x86 / x64） | TSF COM 组件，仅链接系统库、transport 与 protocol，不导入推理核心 |
| [SuzuServer/](SuzuServer/README.md) | `SuzuServer.exe`（x64） | 每登录会话单实例服务，管理会话互斥量、账号级写入锁与有界核心队列 |
| [SuzuControl/](SuzuControl/README.md) | `SuzuControl.dll`（x64） | 供 WinUI 3 设置端 P/Invoke 的 C ABI 控制桥接库 |
| [SuzuSettings/](SuzuSettings/README.md) | `SuzuSettings.exe`（x64） | C# / WinUI 3 设置应用（骨架阶段为空壳 + 控制通道探针） |
| [Installer/](Installer/README.md) | `SuzuSetup-x64.msi` | WiX v5 安装包，汇集双位数 TIP、服务、控制桥接与设置应用（编译不触发安装） |
| [tests/](tests/README.md) | `win_ipc_client` 与集成脚本 | x86/x64 跨进程集成测试、脱敏样本与手工实机验收清单 |
| [weasel/](weasel/README.md) | `rime_llm.dll`（旧版小狼毫） | 现有小狼毫核心构建、部署与回滚脚本 |

## 从干净 checkout 到生成 MSI 的构建顺序

1. **构建 x64 原生目标并跑单测**（在 x64 Native Tools 环境）：
   ```powershell
   cmake -G Ninja -S windows -B tmp/build-win-x64 -DCMAKE_BUILD_TYPE=Release
   cmake --build tmp/build-win-x64
   ctest --test-dir tmp/build-win-x64 --output-on-failure
   ```
2. **构建 x86 原生目标并跑单测**（在 x64_x86 / x86 Native Tools 环境，仅生成协议、管道、x86 TIP 与测试客户端）：
   ```powershell
   cmake -G Ninja -S windows -B tmp/build-win-x86 -DCMAKE_BUILD_TYPE=Release
   cmake --build tmp/build-win-x86
   ctest --test-dir tmp/build-win-x86 --output-on-failure
   ```
3. **构建 WinUI 3 设置应用（x64）**：
   ```powershell
   dotnet build windows/SuzuSettings/SuzuSettings.csproj -c Release -p:Platform=x64 -o tmp/build-settings-x64
   ```
4. **汇集产物并运行跨进程与控制通道集成测试**（不注册、不改动默认输入法）：
   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File windows/Installer/stage_artifacts.ps1 `
     -X64BuildDir tmp/build-win-x64 -X86BuildDir tmp/build-win-x86 `
     -SettingsOutDir tmp/build-settings-x64 -StageDir tmp/stage-win
   powershell -NoProfile -ExecutionPolicy Bypass -File windows/tests/integration/run_integration_tests.ps1 `
     -X64BuildDir tmp/build-win-x64 -X86BuildDir tmp/build-win-x86 `
     -SettingsExe tmp/stage-win/settings/SuzuSettings.exe
   ```
5. **编译 WiX 安装包并只读核对文件表**：
   ```powershell
   dotnet build windows/Installer/SuzuInstaller.wixproj -c Release `
     -p:SuzuStageDir=$PWD\tmp\stage-win -o tmp/build-installer
   powershell -NoProfile -ExecutionPolicy Bypass -File windows/Installer/verify_msi.ps1 `
     -MsiPath tmp/build-installer/SuzuSetup-x64.msi
   ```
