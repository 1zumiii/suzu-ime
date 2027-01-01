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
- **更新 TIP 内核。** 安装包把外壳 `SuzuTIP.dll`、内核 `SuzuTipCore-<哈希>.dll` 和 `current.txt` 放在 `payload\<arch>`，宿主实际加载的是 `tip\<arch>` 里的文件。内核每次用新文件名，不碰正在使用的文件。放好后用改名的方式换上 `current.txt`，其中记下上一版供回退，更早的内核没被占用就删掉。`stage_artifacts.ps1 -HotSwitch` 让已打开的软件也换上新内核，只给本机试装的开发包用。说明见 [SuzuTIP/README.md](../SuzuTIP/README.md)。
- **替换被占用的外壳。** 外壳只在编号变大时替换，3.0 及以前的 `SuzuTIP.dll` 没有编号，按 0 处理。替换方法遵循微软 [Dynamic-Link Library Updates](https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-updates) 和小狼毫 `WeaselSetup/imesetup.cpp` 的 `copy_file`：被占用的文件改名为 `.old.N`，登记重启后删除，再复制新文件。注册用 `regsvr32` 调用 `DllRegisterServer`，写入 COM CLSID、TSF Profile（`bEnabledByDefault = TRUE`）与完整 TSF Category。实现在 `SuzuSetup/src/tip_install.cpp`。
- **兼容旧 TIP。** 已打开的程序可能继续用旧 TIP，之后打开的程序用新 TIP，两者都连新版 SuzuServer。因此 **SuzuServer 必须继续接受旧 TIP 的协议版本**：目前 TIP 请求 minor 1，服务端接受 0–2。
- **迁移 MSI 版。** `migrate` 用 `MsiEnumRelatedProducts` 按旧 UpgradeCode 找到已装的 MSI 版：
  1. 把 0.1.25 及以前直接安装、可能正被加载的 `x64\`、`x86\SuzuTIP.dll` 挪开。
  2. 用 `msiexec /x … /qn` 在后台卸载，不出第二个窗口。命令行带上：
     - `UPGRADINGPRODUCTCODE`：旧 MSI 因此把这次卸载当作升级，不注销 TIP，也不把 Suzu 移出输入法列表。
     - `MSIRESTARTMANAGERCONTROL=DisableShutdown`：照常按完整路径检查占用，但不关闭任何程序。不能用 `Disable`，那会退回按文件名匹配的旧式检测，把加载了同名 `vcruntime140_1.dll` 的其他程序误报进来。
  3. 卸载期间，旧版服务端不认暂停标记，被拉起时立刻结束它。
- **旧版的防火墙规则。** 设备同步改走蓝牙，不再监听端口。安装和卸载时删掉旧版留下的入站规则 `Suzu Device Sync`。
- **不碰用户数据。** 词库、模型、设置都在用户目录，卸载也保留。
- **卸载入口与清理。** 设置的“高级与诊断”页有“卸载 Suzu”，启动安装目录里的 `uninstall.exe`，“应用和功能”里也能卸载。TSF 的 `UnregisterCategory`、`UnregisterProfile` 只删最里层子项，`DllUnregisterServer` 再调用 `ITfInputProcessorProfiles::Unregister` 删掉整个 `CTF\TIP\{CLSID}`；当前用户的 `HKCU\…\CTF\TIP\{CLSID}` 由 `SuzuSetup uninstall` 删除。被占用的 TIP 和安装目录登记在重启后删除。
- **安装时下载模型。** 安装前的“下载模型”页列出组合推理的“综合增强”（PG200、Sophia 与精排模型 Ennoia，共约 155 MB），默认勾选。“模型与推理”页的下载目录或模型库 `rime\pleroma` 里已有模型时（通常是升级）不显示这一页。静默安装（`/S`）不下载。
  1. 装完并启动服务后，`SuzuSetup run-as-user` 借桌面 explorer 的 Shell 对象（`IShellDispatch2::ShellExecute`）启动 `SuzuSettings.exe --installer-downloads [--preset general] --progress-file <文件>`。下载程序因此以普通用户身份运行，文件写进该用户的目录，没有窗口。
  2. 下载复用设置程序的下载器（分段并行、选源、校验），已有的模型不重复下载，全部装好后启用汇流，下一次按键生效。
  3. 下载程序把进度写成一行文字，例如 `run|已下载字节|总字节|说明`，结束时写 `done|…` 或 `error|原因`。安装程序每 250 ms 读一次，只把说明显示在进度条下方，进度条只管安装步骤。
  4. 失败或两分钟没有进度时，提示“重试”或“取消”。取消即跳过，安装照样算成功，以后可在设置的“模型与推理”页下载。
- **运行库随包。** `SuzuSettings.exe` 是 `.NET 10 + WinAppSDK` 双自包含发布。`rime_llm.dll` 所需的 x64 VC++ CRT DLL 放在安装目录。这些 CRT 不随 Windows Update 打补丁，安全更新随 Suzu 新版安装包分发。
- **日志。** SuzuSetup 写 `%TEMP%\SuzuSetup.log`，迁移时 msiexec 写 `%TEMP%\SuzuSetup-msi-{产品代码}.log`。
## 构建与核对

`-CoreDir` 指向 `input-core` 的真依赖构建目录。推理核心须用 clang-cl 编译（见 [core/README.md](../../core/README.md#windows)）。

核心不需要第三方源码。发布构建加 `-DSUZU_VULKAN=ON`，设置里的“GPU 加速”才会出现。这一项需要 Vulkan SDK，构建前设好环境变量 `VULKAN_SDK`。Vulkan 在运行时加载，没有显卡驱动的机器照常使用 CPU。

升级安装时会删掉旧版随包的 `rime.dll`。

```bat
cmake -G Ninja -S input-core -B tmp/build-core-real-x64 -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DSUZU_VULKAN=ON
cmake --build tmp/build-core-real-x64
```

语音输入的识别进程 `suzu-voice.exe` 需要 Rust（rustup，MSVC 工具链）。先在 Git Bash 里编出识别引擎，再带上它构建核心。没有这一步也能打包，只是设置里不显示语音输入。

```bash
core/voice/tinyasr/build.sh tmp x86_64-pc-windows-msvc
```

```bat
cmake -S input-core -B tmp/build-core-real-x64 -DSUZU_TINYASR_LIB=%CD:\=/%/tmp/tinyasr/target/x86_64-pc-windows-msvc/release/tinyasr.lib
cmake --build tmp/build-core-real-x64 --target suzu_voice_service
```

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
