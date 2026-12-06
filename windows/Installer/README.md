# Installer

基于 WiX Toolset v5 SDK（`SuzuInstaller.wixproj`）的 x64 MSI 安装包工程。

## 边界与约定

- 仅消费分架构已构建产物（先由 `stage_artifacts.ps1` 汇集到 `tmp/stage-win`），不在 x86 工程中寻找 x64 核心。
- 编译 MSI 不触发安装，也不修改系统注册表或输入法配置；使用 `verify_msi.ps1` 只读核对 MSI 文件表。

## 构建与核对

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File windows/Installer/stage_artifacts.ps1 `
  -X64BuildDir tmp/build-win-x64 -X86BuildDir tmp/build-win-x86 `
  -SettingsOutDir tmp/build-settings-x64 -StageDir tmp/stage-win
dotnet build windows/Installer/SuzuInstaller.wixproj -c Release -p:SuzuStageDir=$PWD\tmp\stage-win
powershell -NoProfile -ExecutionPolicy Bypass -File windows/Installer/verify_msi.ps1 `
  -MsiPath windows/Installer/bin/x64/Release/SuzuSetup-x64.msi
```
