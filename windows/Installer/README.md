# Installer

基于 WiX Toolset v5 SDK（`SuzuInstaller.wixproj`）的 x64 MSI 安装包工程。

## 边界与约定

- 仅消费分架构已构建产物（先由 `stage_artifacts.ps1` 汇集到 `tmp/stage-win`），不在 x86 工程中寻找 x64 核心。
- 编译 MSI 不触发安装，也不修改系统注册表或输入法配置；使用 `verify_msi.ps1` 只读核对 MSI File/CustomAction/Registry 表。
- 安装时通过 `regsvr32.exe` 调用 `x64\SuzuTIP.dll` 与 `x86\SuzuTIP.dll` 的 `DllRegisterServer` 注册 COM CLSID、TSF Profile（`bEnabledByDefault = FALSE`，只注册不自动启用，不修改用户默认输入法）与完整 TSF Category。
- **运行库随包策略**：`SuzuSettings.exe` 采用 `.NET 8 + WinAppSDK` 双自包含发布；`rime_llm.dll` / `rime.dll` 所需的 x64 VC++ CRT DLL（`vcruntime140*.dll`、`msvcp140*.dll` 等）由安装器随包放置在 `INSTALLFOLDER` 同目录。应用本地 CRT 不随 Windows Update 自动打补丁，后续安全更新随 Suzu 新版安装包一起分发。

## 构建与核对

`-CoreDir` 指向 `input-core` 的真依赖构建目录。推理核心须用 clang-cl 编译（MSVC 编出的模型打分约慢一倍，见 [core/README.md](../../core/README.md#windows小狼毫)）。

核心按原生候选流水线编译（`SUZU_NATIVE_PIPELINE`，ime-137）：由 input-core 直接调用方案工具和 AI 排序，不经 librime-lua。这需要 librime 1.18.0 源码的头文件和 boost 1.92.0 头文件，先运行 `fetch_native_headers_win.ps1` 取齐。boost 放在 `<DepsRoot>\boost-1.92.0`，本机默认是 `E:\Suzu\cache\boost-1.92.0`，所有工作区共用这一份。

```bat
powershell -NoProfile -ExecutionPolicy Bypass -File input-core/scripts/fetch_native_headers_win.ps1
cmake -G Ninja -S input-core -B tmp/build-core-real-x64 -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DSUZU_INPUT_CORE_WITH_RIME=ON -DSUZU_INPUT_CORE_WITH_AI=ON -DSUZU_NATIVE_PIPELINE=ON -DSUZU_BOOST_SOURCE_DIR=E:/Suzu/cache/boost-1.92.0
cmake --build tmp/build-core-real-x64
```

官方 Windows 版 `rime.dll` 只导出一部分 C++ 方法。`input-core/src/native/rime_win_compat.cpp` 照 librime 1.18.0 源码补上其余用到的方法，升级 librime 时要对照新源码重新核对。

下面的命令不打方案和词库，用于 CI 和集成测试。发布包另加两个参数：

- `-RimeSuzuRepo <rime-suzu 仓库>`：脚本从该仓库导出 `android/trime/rime-suzu.ref` 固定的提交（与安卓相同），核对其中有 Suzu 核心所需的配置项，并把来源写入 `share/rime_config.source`。
- `-NativePipeline`：把方案里 Suzu 的 Lua 组件和方案工具换成原生占位组件 `suzu_native_*`，规则与 `macos/scripts/stage_shared_data.sh` 相同。不加时方案仍走 Lua。

`-RimeConfigDir` 只用于开发试验，须同时加 `-AllowUnpinnedRimeConfig`。

```powershell
dotnet publish windows/SuzuSettings/SuzuSettings.csproj -c Release -r win-x64 --self-contained true -p:Platform=x64 -o tmp/build-settings-x64
powershell -NoProfile -ExecutionPolicy Bypass -File windows/Installer/stage_artifacts.ps1 `
  -X64BuildDir tmp/build-win-x64 -X86BuildDir tmp/build-win-x86 `
  -SettingsOutDir tmp/build-settings-x64 -CoreDir tmp/build-core-real-x64 -StageDir tmp/stage-win
dotnet build windows/Installer/SuzuInstaller.wixproj -c Release --no-incremental -p:SuzuStageDir=$PWD\tmp\stage-win -o tmp/build-installer
powershell -NoProfile -ExecutionPolicy Bypass -File windows/Installer/verify_msi.ps1 `
  -MsiPath tmp/build-installer/SuzuSetup-x64.msi -RequireCoreDlls
```

打包要带 `--no-incremental`。WiX 的增量构建不跟踪 stage 目录里文件的变化，同一个工作区第二次打包时会原样拿出上一次的 MSI。
