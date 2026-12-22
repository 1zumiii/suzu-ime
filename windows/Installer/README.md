# Installer

x64 安装程序：NSIS（`suzu.nsi`）加安装助手 `SuzuSetup.exe`（`windows/SuzuSetup`）。做法参照小狼毫的 NSIS + WeaselSetup.exe。0.1.28 及以前用 WiX MSI，从 0.1.29 起停用。停用的原因是 MSI 的生命周期跟输入法冲突：
- 输入法 DLL 会被每个打过字的程序加载。MSI 在执行任何自定义动作之前就检查文件占用。
- 检查到占用时，MSI 要么弹窗要求关闭微信、QQ 等程序，要么在静默安装时直接关掉它们。
- 升级时旧版本也会被嵌套卸载一次，再检查一次占用。

## 分工

| 步骤 | 负责 |
| --- | --- |
| 界面（只有一个进度条）、解压、申请管理员权限、“应用和功能”注册项、开始菜单、开机自启 | NSIS |
| 停止 Suzu 服务并暂停其自启 | `SuzuSetup stop` |
| 卸载 0.1.28 及以前的 MSI 版 | `SuzuSetup migrate` |
| 替换被占用的 TIP 并注册 | `SuzuSetup install` |
| 加入当前用户的输入法列表、恢复服务自启 | `SuzuSetup finish` |
| 卸载：停服务、移出输入法列表、注销并删除 TIP、删除 TSF 注册项 | `SuzuSetup uninstall` |
| 以当前登录用户（不提权）启动模型下载 | `SuzuSetup run-as-user` |
| 下载安装前勾选的模型 | `SuzuSettings.exe --installer-downloads` |

## 约定

- **不关闭其他程序，不重启电脑。** SuzuSetup 只结束安装目录里的 `SuzuServer.exe`、`SuzuSettings.exe`，按完整路径判断。有文件要等重启才能删时，安装和卸载都不提示重启。
- **暂停自启。** 服务停掉后，打字的程序里的输入法会在一秒内把它重新拉起来。`stop` 写下 3 分钟期限的标记 `%LOCALAPPDATA%\Suzu\install.hold`，期间被拉起的服务直接退出；`finish` 删除标记。实现在 `SuzuServer/src/server_lifecycle.cpp`。
- **替换被占用的 TIP。** 安装包只放 TIP 的副本 `payload\<arch>\SuzuTIP.dll`，宿主实际加载的是 `tip\<arch>\SuzuTIP.dll`。替换方法遵循微软 [Dynamic-Link Library Updates](https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-updates) 和小狼毫 `WeaselSetup/imesetup.cpp` 的 `copy_file`：被占用的文件改名为 `.old.N`，登记重启后删除，再复制新文件。内容没变的 DLL 不替换。注册用 `regsvr32` 调用 `DllRegisterServer`，写入 COM CLSID、TSF Profile（`bEnabledByDefault = TRUE`）与完整 TSF Category。实现在 `SuzuSetup/src/tip_install.cpp`。
- **兼容旧 TIP。** 已打开的程序继续用旧 TIP，之后打开的程序用新 TIP，两者都连新版 SuzuServer。因此 **SuzuServer 必须继续接受旧 TIP 的协议版本**：目前 TIP 请求 minor 1，服务端接受 0–2。
- **迁移 MSI 版。** `migrate` 用 `MsiEnumRelatedProducts` 按旧 UpgradeCode 找到已装的 MSI 版：
  1. 把 0.1.25 及以前直接安装、可能正被加载的 `x64\`、`x86\SuzuTIP.dll` 挪开。
  2. 用 `msiexec /x … /qn` 在后台卸载，不出第二个窗口。命令行带上：
     - `UPGRADINGPRODUCTCODE`：旧 MSI 因此把这次卸载当作升级，不注销 TIP，也不把 Suzu 移出输入法列表。
     - `MSIRESTARTMANAGERCONTROL=DisableShutdown`：照常按完整路径检查占用，但不关闭任何程序。不能用 `Disable`，那会退回按文件名匹配的旧式检测，把加载了同名 `vcruntime140_1.dll` 的其他程序误报进来。
  3. 卸载期间，旧版服务端不认暂停标记，被拉起时立刻结束它。
- **设备同步的防火墙规则。** 安装时用 `netsh advfirewall` 加一条入站规则 `Suzu Device Sync`：只放行本地子网连进 `SuzuServer.exe` 的 TCP，卸载时删除。没有它，服务首次监听时 Windows 会弹防火墙提示，普通用户无法允许，局域网里的设备就连不进来。服务只在用户用过设备同步后才监听。
- **不碰用户数据。** 词库、模型、设置都在用户目录，卸载也保留。
- **卸载入口与清理。** 设置的“状态与诊断”页有“卸载 Suzu”，启动安装目录里的 `uninstall.exe`，“应用和功能”里也能卸载。TSF 的 `UnregisterCategory`、`UnregisterProfile` 只删最里层子项，`DllUnregisterServer` 再调用 `ITfInputProcessorProfiles::Unregister` 删掉整个 `CTF\TIP\{CLSID}`；当前用户的 `HKCU\…\CTF\TIP\{CLSID}` 由 `SuzuSetup uninstall` 删除。被占用的 TIP 和安装目录登记在重启后删除。
- **安装时下载模型。** 安装前的“下载模型”页列出 AI 排序模型 PG100（12 层，约 94 MB）和语法模型（约 380 MB），默认勾选。用户目录里已有的模型显示为已安装，两个都有时（通常是升级）不显示这一页。静默安装（`/S`）不下载。
  1. 装完并启动服务后，`SuzuSetup run-as-user` 借桌面 explorer 的 Shell 对象（`IShellDispatch2::ShellExecute`）启动 `SuzuSettings.exe --installer-downloads [--model PG100] [--grammar] --progress-file <文件>`。下载程序因此以普通用户身份运行，文件写进该用户的目录，没有窗口。
  2. 下载复用设置程序的下载器（分段并行、选源、校验），装好后启用模型并重新部署。
  3. 下载程序把进度写成一行文字，例如 `run|已下载字节|总字节|说明`，结束时写 `done|…` 或 `error|原因`。安装程序每 250 ms 读一次，只把说明显示在进度条下方，进度条只管安装步骤。
  4. 失败或两分钟没有进度时，提示“重试”或“取消”。取消即跳过，安装照样算成功，以后可在设置的“模型”页下载。
- **运行库随包。** `SuzuSettings.exe` 是 `.NET 10 + WinAppSDK` 双自包含发布。`rime_llm.dll`、`rime.dll` 所需的 x64 VC++ CRT DLL 放在安装目录。这些 CRT 不随 Windows Update 打补丁，安全更新随 Suzu 新版安装包分发。
- **日志。** SuzuSetup 写 `%TEMP%\SuzuSetup.log`，迁移时 msiexec 写 `%TEMP%\SuzuSetup-msi-{产品代码}.log`。
## 构建与核对

`-CoreDir` 指向 `input-core` 的真依赖构建目录。推理核心须用 clang-cl 编译（MSVC 编出的模型打分约慢一倍，见 [core/README.md](../../core/README.md#windows)）。

核心由 input-core 直接调用方案工具和 AI 排序，不经 librime-lua。编译需要 librime 1.18.0 源码的头文件和 boost 1.92.0 头文件，先运行 `fetch_native_headers_win.ps1` 取齐。boost 放在 `<DepsRoot>\boost-1.92.0`，本机默认是 `E:\Suzu\cache\boost-1.92.0`，所有工作区共用这一份。

发布构建加 `-DSUZU_VULKAN=ON`，设置里的“GPU 加速”才可用（ime-188）。这一项需要 Vulkan SDK（本机装在 `C:\VulkanSDK\1.4.363.0`，构建前把它的 `Bin` 加进 `PATH`，并设 `VULKAN_SDK`）。`vulkan-1.dll` 是延迟加载的，没有显卡驱动的机器照常加载核心，只是 GPU 加速置灰。不加这一项时设置里没有“GPU 加速”。

```bat
powershell -NoProfile -ExecutionPolicy Bypass -File input-core/scripts/fetch_native_headers_win.ps1
cmake -G Ninja -S input-core -B tmp/build-core-real-x64 -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DSUZU_INPUT_CORE_WITH_RIME=ON -DSUZU_INPUT_CORE_WITH_AI=ON -DSUZU_VULKAN=ON -DSUZU_BOOST_SOURCE_DIR=E:/Suzu/cache/boost-1.92.0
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
powershell -NoProfile -ExecutionPolicy Bypass -File windows/Installer/build_installer.ps1 `
  -StageDir tmp/stage-win -OutDir tmp/build-installer
```

`build_installer.ps1` 需要 NSIS 3（`makensis.exe` 在 PATH 里或装在默认位置，也可以用 `-Makensis` 指定）。版本号取 `version.txt`，输出 `suzu-windows-v<版本>-x64.exe` 和同名 `.sha256`。设置程序的应用内更新按这个文件名找安装包。
