# Installer

基于 WiX Toolset v5 SDK（`SuzuInstaller.wixproj`）的 x64 MSI 安装包工程。

## 边界与约定

- 仅消费分架构已构建产物（先由 `stage_artifacts.ps1` 汇集到 `tmp/stage-win`），不在 x86 工程中寻找 x64 核心。
- 编译 MSI 不触发安装，也不修改系统注册表或输入法配置；使用 `verify_msi.ps1` 只读核对 MSI File/CustomAction/Registry 表。
- MSI 只安装 TIP 的副本 `payload\x64\SuzuTIP.dll` 与 `payload\x86\SuzuTIP.dll`。延迟自定义动作 `InstallTip` 以 SYSTEM 身份运行 `SuzuServer.exe --install-tip`，把它们复制到 `tip\x64\`、`tip\x86\`，再用 `regsvr32.exe` 调用 `DllRegisterServer` 注册 COM CLSID、TSF Profile（`bEnabledByDefault = TRUE`）与完整 TSF Category。
- **升级和卸载不要求关闭其他程序，也不重启**。输入法 DLL 会被每个打过字的程序加载。如果 MSI 直接拥有它，InstallValidate 会发现它被占用，弹窗要求关闭微信、QQ 等程序；静默安装时还会自动关掉这些程序。这个检查早于任何自定义动作。现在的做法如下：
  - MSI 不拥有 `tip\` 下的文件。替换时按微软 [Dynamic-Link Library Updates](https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-updates) 和小狼毫 `WeaselSetup/imesetup.cpp` 的 `copy_file` 处理：被占用的文件改名为 `.old.N`，登记重启后删除，再复制新文件。内容没变的 DLL 不替换。卸载时被占用的文件同样改名后登记重启后删除。实现在 `SuzuServer/src/tip_install.cpp`。
  - 已打开的程序继续用旧 TIP，之后打开的程序用新 TIP，两者都连新版 SuzuServer。因此 **SuzuServer 必须继续接受旧 TIP 的协议版本**（目前 TIP 请求 minor 1，服务端接受 0–2）。
  - 0.1.25 及以前由 MSI 直接安装 `x64\`、`x86\` 下的 TIP。`MajorUpgrade` 排在 `InstallExecute` 之后（afterInstallExecute）：先装新文件、执行 `InstallTip`，后者把旧位置的 TIP 挪开，然后才卸载旧版本，旧版本的 InstallValidate 就查不到占用。`REINSTALLMODE=emus` 让版本号相同的文件也被覆盖。
  - 升级失败回滚时，`RollbackTip` 把挪开的旧 TIP 放回原处并重新注册。新结构之间升级失败时，`tip\` 下保留新版 TIP，旧版服务端仍兼容它。
  - 验证：`suzu_win_server_unit_tests` 在测试中用真实加载的 DLL 检查替换、删除和清理；另用只含这套机制的空壳 per-user MSI 测过四种情况：旧结构升级、新结构升级、加载中卸载、升级失败回滚。四种情况都没有 Restart Manager 占用检测，宿主进程存活，退出码为 0（回滚情况为 1603）。
- 安装完成后以当前用户身份运行 `SuzuServer.exe --enable-ime`，把 Suzu 加入当前用户的输入法列表，装完按 Win+空格 就能切到。只添加，不设为默认输入法。升级时也会执行，已在列表里则不变。彻底卸载时运行 `--disable-ime` 移出，升级过程中旧版的卸载步骤不移出。
- **运行库随包策略**：`SuzuSettings.exe` 采用 `.NET 8 + WinAppSDK` 双自包含发布；`rime_llm.dll` / `rime.dll` 所需的 x64 VC++ CRT DLL（`vcruntime140*.dll`、`msvcp140*.dll` 等）由安装器随包放置在 `INSTALLFOLDER` 同目录。应用本地 CRT 不随 Windows Update 自动打补丁，后续安全更新随 Suzu 新版安装包一起分发。

## 构建与核对

`-CoreDir` 指向 `input-core` 的真依赖构建目录。推理核心须用 clang-cl 编译（MSVC 编出的模型打分约慢一倍，见 [core/README.md](../../core/README.md#windows)）。

核心由 input-core 直接调用方案工具和 AI 排序，不经 librime-lua。编译需要 librime 1.18.0 源码的头文件和 boost 1.92.0 头文件，先运行 `fetch_native_headers_win.ps1` 取齐。boost 放在 `<DepsRoot>\boost-1.92.0`，本机默认是 `E:\Suzu\cache\boost-1.92.0`，所有工作区共用这一份。

```bat
powershell -NoProfile -ExecutionPolicy Bypass -File input-core/scripts/fetch_native_headers_win.ps1
cmake -G Ninja -S input-core -B tmp/build-core-real-x64 -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DSUZU_INPUT_CORE_WITH_RIME=ON -DSUZU_INPUT_CORE_WITH_AI=ON -DSUZU_BOOST_SOURCE_DIR=E:/Suzu/cache/boost-1.92.0
cmake --build tmp/build-core-real-x64
```

官方 Windows 版 `rime.dll` 只导出一部分 C++ 方法。`input-core/src/native/rime_win_compat.cpp` 照 librime 1.18.0 源码补上其余用到的方法，升级 librime 时要对照新源码重新核对。

下面的命令不打方案和词库，用于 CI 和集成测试。发布包另加一个参数：

- `-RimeSuzuRepo <rime-suzu 仓库>`：脚本从该仓库导出 `android/trime/rime-suzu.ref` 固定的提交（与安卓相同），核对其中有 Suzu 核心所需的配置项，并把来源写入 `share/rime_config.source`。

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
