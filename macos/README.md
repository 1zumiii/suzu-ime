# macOS

Suzu for macOS 是基于 macOS 原生输入法框架开发的独立输入法，内置 Rime 输入方案、本地推理核心及设置应用，无需安装鼠须管。目前处于预览阶段。源码结构见下方“目录结构”，输入核心见 [input-core/README.md](../input-core/README.md)。

## 安装

系统要求：Apple 芯片，macOS 15 及以上。

1. 从 [发布页](https://github.com/1zumiii/suzu-ime/releases/latest) 下载并安装 `suzu-macos-*.pkg`。
2. 在“系统设置 → 键盘 → 输入法”中添加 Suzu。
3. 打开 Suzu 设置，按首次使用引导完成授权并下载模型。

安装包尚未经过 Apple 公证，首次安装时需要手动放行，具体步骤见发布说明。安装包把输入法装到 `/Library/Input Methods`。

## 从源码构建

依赖的 librime、llama.cpp 等的准备方法见 [input-core/README.md](../input-core/README.md)。在仓库根目录执行：

```bash
cmake -G Ninja -S macos -B tmp/build-macos
cmake --build tmp/build-macos
ctest --test-dir tmp/build-macos          # 前端与设置应用的自检
macos/scripts/install_dev.sh              # 签名后装到 ~/Library/Input Methods，并切换一次输入源
```

`install_dev.sh` 优先使用本机的“Suzu Local Dev Signing”证书签名。签名身份不变，辅助功能授权在重装后仍然有效。打安装包用 `macos/scripts/package_release.sh --local --scope system`，产物在 `tmp/release-macos`。

## 目录结构

| 路径 | 内容 |
|---|---|
| `CMakeLists.txt` | 顶层工程，构建 Suzu.app、内嵌的 SuzuSettings.app 和前端检查 |
| `SuzuInput/` | 输入法 Suzu.app。`Sources/App` 是入口和辅助功能状态上报，`Sources/Core` 是 C ABI 的 Swift 封装，`Sources/Input` 是 IMK 控制器、键码转换、行内组字和宿主上文读取，`Sources/UI` 是候选窗 |
| `SuzuSettings/` | 设置应用。`Sources/App` 是入口和无窗口自检，`Sources/Bridge` 封装 `suzu_settings_*`，`Sources/Settings` 是各设置页，`Sources/Models`、`Sources/Migration`、`Sources/Setup` 分别是模型管理、鼠须管迁移和首次使用引导 |
| `Shared/` | 两个应用共用的源码（外观设置、桥接头文件）和资源（图标、签名权限） |
| `Tests/` | 无窗口的前端检查 |
| `scripts/` | 开发安装、打包、组装内置方案、生成图标、提取设置文案 |
| `squirrel/` | 鼠须管方案用的安装脚本和字形扫描，与独立客户端无关 |

## 用户数据

用户数据保存在 `~/Library/Application Support/Suzu`，包括用户词库、输入习惯、模型和语法模型，与鼠须管的 `~/Library/Rime` 相互独立。

## 设置

| 页面 | 功能 |
|---|---|
| 外观 | 调整候选栏的配色、字体和间距，改动即时生效 |
| AI 与排序 | 调整候选排序和生成参数，默认锁定，解锁后才能修改 |
| 模型 | 下载及管理 AI 排序模型和语法模型 |
| 候选映射 | 为常用拼音或词语添加自定义候选 |
| 迁移 | 从鼠须管导入用户词库、输入习惯和模型 |
| 状态与诊断 | 查看数据、部署、辅助功能权限和 AI 熔断状态，可重新打开首次使用引导 |

## 辅助功能权限

AI 读取光标前的文字作为上文时，需要在“系统设置 → 隐私与安全性 → 辅助功能”中为 Suzu 授权，也可以在首次使用引导里完成授权。未授权时仍可正常输入，AI 使用已上屏的文字作为上文。

## 鼠须管

鼠须管在进程内加载推理核心 `rime_llm.so`，由 Lua 处理器 `ai_rerank_processor.lua` 与过滤器 `ai_rerank_filter.lua` 调用，用 Suzu 模型按上文重排候选。核心的源码、接口与构建见 [core/README.md](../core/README.md)。

### 安装

先按 core/README.md 的 macOS 一节构建 `rime_llm.so`，再执行：

```bash
macos/squirrel/install_llm.sh core/build/rime_llm.so <suzu.gguf> <suzu.vocab.txt>
```

脚本将 `rime_llm.so` 安装到 `~/Library/Rime/lua/`，将模型与词表分别以 `suzu.gguf`、`suzu.vocab.txt` 命名，放入 `~/Library/Rime/`。处理器检测到这两个文件后即启用 Suzu；文件缺失时不重排，输入不受影响。

也可用 `llm_rerank/student_model`、`llm_rerank/student_vocab` 指定路径。Lua 脚本与方案配置由配置仓库的 `install.sh` 安装。

重启鼠须管后生效。AI 重排默认开启，`Control+Shift+5` 在当前输入框临时开关，也可在方案菜单（F4 或 ``Control+` ``）中选择“AI 关/开”。

### 不要原地覆盖 `rime_llm.so`

替换已存在的 `rime_llm.so` 时，须先删除再复制，`install_llm.sh` 已按此处理。原地覆盖会使 macOS 缓存的旧代码签名与新内容不符，加载时内核以 `SIGKILL (Code Signature Invalid)` 终止进程，输入法一启动即崩溃，反复崩溃后系统会把它从“已启用的输入法”中移除。

恢复方法：删除并重新复制 `.so`，然后运行 `Squirrel --disable-input-source im.rime.inputmethod.Squirrel.Hans`、`--enable-input-source …`、`--select-input-source …`；必要时在“系统设置 → 键盘 → 输入法”中重新添加。

### 为什么能直接加载

鼠须管的签名带 `disable-library-validation`，其 `librime-lua.dylib` 导出全部 `lua_*` 符号（内嵌 Lua 5.4.6），因此自行编译的 Lua C 模块可以直接加载，无需相同的开发者签名。核心以 `-undefined dynamic_lookup` 链接，运行时解析这些符号。

### 退出时的清理

核心首次加载模型后，会注册进程退出时的清理函数：先停止工作线程、释放模型，再析构 ggml 的静态对象。模块回收（`__gc`）时也按此顺序停止线程并释放模型。若退出时工作线程仍在解码，便可能在 ggml 析构后访问已释放的对象，导致崩溃。

### 排查

- 核心状态：在 Lua 里调用 `_G.ai_rerank_llm.status()`，返回 JSON，含加载状态、打分次数、跳过原因与等待时间分布。
- 日志：`~/Library/Rime/rime_llm_log.txt`，只记事件名、数字与模型路径，不含输入内容，超过 1 MB 改名为 `.old`。
- 过滤器的 `llm_rerank/debug_latency: true` 另写 `llm_latency.txt`，只含输入长度、毫秒数与原因码。

### Lua 层

`rime/lua/ai_rerank_filter.lua`、`ai_rerank_processor.lua` 移植自原项目的 `llm_filter.lua`、`llm_processor.lua`，含针对全拼的适配（按覆盖长度分组、四字两阶段）。与原项目相比的主要改动：

- 开关：方案开关 `ai_rerank`，默认开启（鼠须管的每个输入框为独立会话，默认关闭会使新输入框看起来未生效）。关闭时处理器直接放行，过滤器惰性透传，不加载模型。
- 不取尽候选：只取前 `scan_limit`（80）个候选重排，其余惰性透传。雾凇词库很大，输入单个字母时候选数以万计。
- 触发范围：默认对 2 个字母及以上的输入触发（`code_pattern: [a-z]{2,}`），两个字母的简拼（如 `zm`）也重排；单个字母不重排，避开置顶词（`d`→的）。
- 上文：优先读前台应用里光标前的文字（辅助功能接口，`core/platform/macos/ctxlink_mac.cpp`，由 Lua 的 `ai_rerank_app_ctx.lua` 接入），读不到时用 Rime 的 `commit_history`。读应用文字需要在“系统设置 → 隐私与安全性 → 辅助功能”里给鼠须管授权，第一次使用时系统会弹出申请；重新安装 `rime_llm.so` 后若读不到，在该页把鼠须管关掉再打开。密码框不读。读到框线字符（终端界面的边框）就停，读到的文字里少于 2 个汉字时也回落到 `commit_history`：终端（如 Claude Code）里读到的“光标前文字”常是界面边框和英文提示，而不是正在打的那句话。已在 TextEdit 验证；浏览器网页、Electron 应用能否读到未验证，读不到时自动回落。
- 隐私：重排本身不写入任何含输入内容的文件。读到的应用文字只在内存里，不写文件、不记日志。
- 第二阶段（四字 = 两个两字词）：退格时（输入串变短）不执行；剩余拼音少于 4 个字母时不执行；只用最后 8 个字作为上文；第一阶段按“上文 + 候选”缓存。第二阶段使用的翻译器存放在各引擎自己的 `env` 中，不在输入框之间共享（共享曾在引擎销毁后引发段错误）。
