# macOS

Suzu for macOS 是基于 macOS 原生输入法框架开发的独立输入法，内置 Rime 输入方案、本地推理核心及设置应用，无需安装鼠须管。源码结构见下方“目录结构”，输入核心见 [input-core/README.md](../input-core/README.md)。

## 安装

系统要求：Apple 芯片，macOS 15 及以上。

从 [发布页](https://github.com/1zumiii/suzu-ime/releases/latest) 下载并安装 `suzu-macos-*.pkg`。安装包未经 Apple 公证，首次安装如遇系统拦截，在“系统设置 → 隐私与安全性”中找到安装包被阻止的提示，点按“仍要打开”并完成身份验证，或执行 `xattr -d com.apple.quarantine ~/Downloads/suzu-macos-*.pkg` 后再双击安装。

安装时可以选位置：“仅为我安装”装到 `~/Library/Input Methods`，不需要管理员密码；“为所有用户安装”装到 `/Library/Input Methods`，需要管理员授权。位置在首次安装时选定，之后升级请选同一个位置。安装包还会在“应用程序”里放一个“Suzu 设置”（`/Applications` 不可写时放在 `~/Applications`），没有输入框聚焦时也能从 Spotlight 或启动台打开设置。首次安装结束后会打开 Suzu 设置的使用引导，依次完成三步：

1. 在系统设置里添加 Suzu。macOS 不允许安装包直接添加第三方输入法。添加后引导会自动切换到 Suzu。
2. 授予辅助功能权限。可以跳过。
3. 选择推理模式并下载模型。默认是联合推理的“综合增强”组合，也可以换成其他组合或单模型。可以跳过，之后在设置的“模型”页下载。

在 Suzu 设置里更新时，“仅为我安装”的 Suzu 会直接装回原位置，不用再选；“为所有用户安装”的会打开安装器。

升级时保留当前使用的输入法。没看过联合推理介绍的用户，升级后会打开一次设置，直接停在引导的推理模式这一步。之后的升级不再打开。

## 从源码构建

依赖的 llama.cpp 等的准备方法见 [input-core/README.md](../input-core/README.md)。在仓库根目录执行：

```bash
cmake -G Ninja -S macos -B tmp/build-macos
cmake --build tmp/build-macos
ctest --test-dir tmp/build-macos          # 前端与设置应用的自检
macos/scripts/install_dev.sh              # 签名后装到 ~/Library/Input Methods，并切换一次输入源
```

`install_dev.sh` 优先使用本机的“Suzu Local Dev Signing”证书签名。签名身份不变，辅助功能授权在重装后仍然有效。打安装包用 `macos/scripts/package_release.sh --local`，产物在 `tmp/release-macos`。

## 目录结构

| 路径 | 内容 |
|---|---|
| `CMakeLists.txt` | 顶层工程，构建 Suzu.app、内嵌的 SuzuSettings.app 和前端检查 |
| `Shell/` | 输入法主程序 Suzu.app 的外壳：登记输入法、转发 IMK 回调、更换前端。`SuzuFrontendAPI.h` 是它与前端的全部约定 |
| `SuzuInput/` | 输入法前端，编成动态库。`Sources/App` 是入口、换新和辅助功能状态上报，`Sources/Core` 是 C ABI 的 Swift 封装，`Sources/Input` 是输入会话、键码转换、行内组字和宿主上文读取，`Sources/UI` 是候选窗 |
| `SuzuSettings/` | 设置应用。`Sources/App` 是入口和无窗口自检，`Sources/Bridge` 封装 `suzu_settings_*`，`Sources/Settings` 是各设置页，`Sources/Models`、`Sources/Migration`、`Sources/Setup` 分别是模型管理、鼠须管迁移和首次使用引导 |
| `SettingsLauncher/` | 放进“应用程序”的设置启动器，打开 Suzu.app 里的设置应用，并处理 `suzu://settings`、`suzu://setup` 链接 |
| `Shared/` | 两个应用共用的源码（外观设置、桥接头文件）和资源（图标、签名权限） |
| `Tests/` | 无窗口的前端检查 |
| `scripts/` | 开发安装、打包、组装内置方案、生成图标、提取设置文案 |

## 用户数据

用户数据保存在 `~/Library/Application Support/Suzu`，包括用户词库、输入习惯、模型和语法模型，与鼠须管的 `~/Library/Rime` 相互独立。

## 升级

升级时输入法进程通常不退出，在进程内换上新版，已打开的应用不用重开。

- 主程序 `Suzu` 只是外壳（`Shell/`）：向系统登记输入法，把按键等回调转给前端。前端 `SuzuFrontend_<标识>.dylib` 和输入核心都可以在进程内更换。
- 安装包的 postinstall 先为新版建好词库索引，再通知正在运行的进程。进程等组字结束后换上新版，新版启动失败时退回旧版。
- 核心和内置方案从 `~/Library/Application Support/Suzu/runtime/<版本>/` 加载。这个目录是应用包的 APFS 克隆，安装器改应用包时不影响正在运行的版本。
- 核心只依赖系统库（构建时由 `scripts/stamp_build_identity.sh` 核对）。前端的文件名、模块名和 C 类型名都带标识（见 `cmake_frontend_identity.cmake`），新旧两版在同一进程里互不影响。前端里不要用 `@objc(名字)` 写死类名。
- 以下情况改为结束进程，系统在下次使用时启动新版：
  - 外壳有改动，或从没有外壳的旧版升级。
  - 只换核心时，前端与核心或方案数据的约定有不兼容的改动。这时把 `CMakeLists.txt` 里的 `SUZU_FRONTEND_ABI` 加 1。
  - 同一进程已换过 8 次。旧的前端和核心无法卸载，换的次数有上限。
- 结束过进程后，微信等个别一直开着的应用不会连上新进程，需要重新打开。更新完成后，设置的“关于”页会给出提示。

## 设置

| 页面 | 功能 |
|---|---|
| 方寸绘境 | 编辑候选框的版式、配色、材质、描边和场景 |
| 方寸画廊 | 下载、套用和管理外观主题 |
| 输入功能 | 设置拼写方案、候选和各项输入辅助功能 |
| 快捷键与工具 | 修改快捷键 |
| AI 与排序 | 调整候选排序和生成参数，默认锁定，解锁后才能修改 |
| 模型与推理 | 选择推理模式，下载及管理 AI 排序模型和语法模型 |
| 候选映射 | 为常用拼音或词语添加自定义候选 |
| 造词工坊 | 用公式定义构词规则 |
| 词库 | 启用附加词库，导入自己的词库 |
| 同步与迁移 | 通过蓝牙与其他设备同步，从鼠须管导入数据 |
| 高级与诊断 | 查看运行状态和权限，备份设置，重建索引，选择下载线路 |
| 关于 | 查看版本、检查更新和反馈问题 |

## 辅助功能权限

AI 读取光标前的文字作为上文时，需要在“系统设置 → 隐私与安全性 → 辅助功能”中为 Suzu 授权，也可以在首次使用引导里完成授权。未授权时仍可正常输入，AI 使用已上屏的文字作为上文。

## AI 重排

候选由 input-core 的原生管线排序，三个平台共用 `core/logic` 的同一份实现：

- 开关：方案开关 `ai_rerank`，默认开启。关闭时不发模型请求，候选按 Rime 原顺序。
- 范围：只取前 `scan_limit`（默认 80）个候选重排，其余按原顺序接在后面。默认对 2 个字母及以上的输入触发（`code_pattern: [a-z]{2,}`），单个字母不重排，避开置顶词（`d`→的）。
- 上文：优先用前台应用里光标前的文字，读不到时用已上屏的文字。读到路径、代码符号、终端框线或连续 10 个以上的英文数字就截断，截完不足 2 个字也改用已上屏的文字。密码框不读。读到的文字只在内存里，不写文件、不记日志。
- 日志：用户目录里的 `rime_llm_log.txt`，只记事件名、数字与模型路径，不含输入内容，超过 1 MB 改名为 `.old`。
