# Suzu IME

<p align="center">
  <img src="assets/branding/source/app-icon.svg" width="112" alt="Suzu IME 图标">
</p>

<p align="center">
  <img src="docs/slogan-dark.svg#gh-dark-mode-only" width="720" alt="让输入法理解语境，而不只是识别拼音。">
  <img src="docs/slogan-light.svg#gh-light-mode-only" width="720" alt="让输入法理解语境，而不只是识别拼音。">
</p>

<p align="center">
  <img src="docs/fangcun-hero.gif" width="395" alt="方寸绘境：樱下小憩、奶油画室与星夜初雪外观预览">
</p>

Suzu 是基于 Rime 的开源本地 AI 拼音输入法，支持 Android、macOS 与 Windows。通过语言模型理解输入语境，让简拼、整句输入和候选排序更加智能。

模型专为输入法场景设计，兼顾准确率、推理延迟与资源占用。所有 AI 推理均在设备本地完成，无需云端服务。

<p align="center">
  <b><a href="https://github.com/1zumiii/suzu-ime/releases/latest">下载最新版</a></b> · <a href="#快速开始">快速开始</a> · <a href="#功能详情">功能详情</a> · <a href="https://github.com/1zumiii/suzu-ime/releases">更新日志</a> · <a href="https://github.com/1zumiii/Suzu">模型与训练</a>
</p>

## 方寸绘境

从字体、配色到动态背景、自定义边框与挂件，自由设计属于你的候选框。

桌面端支持实时预览、自定义素材与外观包分享，官方外观可从“方寸画廊”下载。个性装饰可随时开启或关闭，在简洁与个性之间自由切换。

<p align="center">
  <a href="docs/fangcun-macos.png"><img src="docs/fangcun-macos.png" width="80%" alt="macOS 版方寸绘境设置界面，实时预览奶油画室候选框外观"></a>
</p>

<p align="center">
  <sub>macOS 版方寸绘境：实时预览外观，一键开关个性装饰。</sub>
</p>

## Syzygy 联合推理与 Pleroma 系列

Suzu 通过 **Syzygy 联合推理**，将通用模型与基于自研 DiffLM V2 架构的 [**Pleroma · Aeon**](https://huggingface.co/IzumiThe3rd/Suzu-Pleroma) 系列模型组合使用，为日常交流、正式表达、游戏与技术讨论等场景提供针对性增强。

支持自由搭配不同架构的模型并调整组合权重。五款 Aeon 模型每款仅约 55.1 MB，兼顾输入准确率与运行效率。

<p align="center">
  <a href="docs/syzygy-macos.png"><img src="docs/syzygy-macos.png" width="80%" alt="Suzu 联合推理设置"></a>
</p>

<p align="center">
  <sub>五套场景预设，也可自由搭配模型与权重。</sub><br>
  <sub><i>另有一位未被列入名册的 Aeon，名为 Sige。祂本为言语而生，最终却归于沉默。</i></sub>
</p>

## 本地 AI 输入

结合上下文理解你的输入意图，在简拼与长句输入中主动补全候选，并提供误触纠错、光标换词等智能输入辅助，让输入更准确、更流畅。

<p align="center">
  <img src="docs/preview.png" alt="Suzu Android：选错修正、光标换词与智能简拼" width="900"><br>
  <sub>选错修正 · 光标换词 · 智能简拼</sub>
</p>

<p align="center">
  <img src="docs/preview-sentence.gif" alt="Suzu for macOS 整句输入" width="600"><br>
  <sub>macOS 版 AI 整句输入</sub>
</p>

## 跨平台协同

Android、macOS 与 Windows 共用同一套 AI 推理核心，并提供各自的原生交互体验。

通过局域网同步，在不同设备之间共享词频、输入习惯与配置。数据加密传输，无需云端服务。

## 快速开始

从 [GitHub Releases](https://github.com/1zumiii/suzu-ime/releases/latest) 下载对应平台的安装包。首次使用可先跳过模型下载，直接以 Rime 正常输入拼音。启用 AI 时，选择默认的联合推理“综合增强”组合即可。

| 平台 | 系统要求 | 安装包说明 |
|---|---|---|
| [Android](#android) | Android 11 及以上，arm64 | 骁龙 8 Gen 1 及后续支持 i8mm 设备选 `i8mm` 版，其余选通用 `arm64` 版 |
| [macOS](#macos) | macOS 15 及以上，Apple 芯片 | `suzu-macos-*.pkg` |
| [Windows](#windows) | Windows 10 或 11，x64 | `suzu-windows-*-x64.exe` |

### Android

支持 arm64 设备，Android 11 及以上。

1. 从 [Releases](https://github.com/1zumiii/suzu-ime/releases/latest) 下载并安装 APK。骁龙 8 Gen 1 及后续支持 i8mm 指令集的设备推荐 `i8mm` 版本，其余设备选择通用 `arm64` 版本。
2. 按引导启用并选择 Suzu 输入法，此时即可正常输入。
3. 在引导页或“设置 → 模型与推理”中选择推理模式并下载模型。默认是联合推理（Syzygy）的“综合增强”组合。
4. 下载完成后，AI 服务随输入法自动启动。键盘工具栏中的 AI 徽标为红色时，点击即可重新启动。

模型下载和 AI 服务均为可选项，不启用 AI 也可正常使用输入法。

AI 推理默认在应用内运行，手机重启后无需手动启动。也可在“设置 → 模型与推理 → 推理方式”中改用 Shizuku 守护进程。词库可在“设置 → 词库”中管理。

更多信息见 [Android 使用与技术说明](android/README.md)。从旧包名升级请参考 [迁移步骤](android/README.md#从旧包名迁移)。

### macOS

支持 Apple 芯片，macOS 15 及以上。

1. 从 [Releases](https://github.com/1zumiii/suzu-ime/releases/latest) 下载并双击 `suzu-macos-*.pkg` 完成安装（如遇系统拦截，见下方放行步骤）。安装包将输入法安装到当前用户目录，无需管理员密码。
2. 首次安装完成后会自动打开 Suzu 设置的使用引导。按引导在“系统设置 → 键盘 → 输入法”中添加 Suzu，添加后自动切换到 Suzu。
3. 按引导完成辅助功能授权，并选择推理模式、下载模型。两步均可跳过，之后在设置中完成。未授予辅助功能权限时仍可正常输入，AI 使用已上屏的文字作为上文。

安装包未经 Apple 公证，首次安装如遇系统拦截，打开“系统设置 → 隐私与安全性”，找到安装包被阻止的提示，点按“仍要打开”并完成身份验证。也可在终端移除安装包的隔离标记，再双击安装：

```sh
xattr -d com.apple.quarantine ~/Downloads/suzu-macos-*.pkg
```

从旧版升级时直接安装新安装包即可，用户词库、模型与设置均会保留。

如需继续使用鼠须管，见 [rime-suzu 的安装说明](https://github.com/1zumiii/rime-suzu#安装)。该集成方案已不再与原生客户端同步更新，部分新功能及性能优化仅在原生客户端中提供，推荐优先使用 Suzu 原生客户端。更多信息见 [macOS 说明](macos/README.md)。

### Windows

支持 64 位 Windows（x64），需要 Windows 10 或 Windows 11。

1. 从 [Releases](https://github.com/1zumiii/suzu-ime/releases/latest) 下载并运行 `suzu-windows-*-x64.exe`。安装包尚未签名，运行时若触发 Windows SmartScreen 拦截，点按“更多信息 → 仍要运行”即可继续安装。
2. 在安装界面按需勾选要下载的模型并开始安装，也可跳过，稍后在设置的“模型”页下载。
3. 安装后 Suzu 会自动加入系统输入法列表，不修改系统默认输入法。按 `Win + 空格` 或通过系统语言栏切换到 Suzu。

从旧版升级时直接运行新安装包即可，用户词库、模型与设置均会保留。如需卸载，可在设置的“状态与诊断”页点击“卸载 Suzu”。

如需继续使用小狼毫，见 [rime-suzu 的安装说明](https://github.com/1zumiii/rime-suzu#安装)。该集成方案已不再与原生客户端同步更新，部分新功能及性能优化仅在原生客户端中提供，推荐优先使用 Suzu 原生客户端。更多信息见 [Windows 说明](windows/README.md)。

### 选择模型

#### 联合推理（Syzygy，默认推荐）

在“模型与推理”页使用联合推理（Syzygy）时，可直接选择以下五套预设，也可自由搭配两个模型与权重：

| 组合 | 模型与权重 | 适合 |
|---|---|---|
| 综合增强（默认） | PG200 40% + Sophia 60% | 日常聊天与书面表达兼顾 |
| 正式表达 | PG200 70% + Aletheia 30% | 常写公文、新闻、方案 |
| 游戏交流 | PG200 55% + Anthropos 45% | 游戏讨论，兼顾书面语 |
| 技术增强 | PG200 50% + Nous-Mix 50% | 技术交流，日常表达不受影响 |
| 高精度技术增强 | PG100 45% + Nous 55% | 桌面端技术写作 |

Sophia（新一代通用模型）与 Aletheia、Anthropos、Nous、Nous-Mix（领域专家）属于 [Pleroma · Aeon 系列](https://huggingface.co/IzumiThe3rd/Suzu-Pleroma)，基于 Suzu 自研差分注意力（DiffLM V2）架构，每个模型仅 55.1 MB。选择组合时自动按需下载，已下载的 PG200 与 PG100 通用模型直接复用，无需重复占用存储。双 6 层组合采用并行推理，实测打分速度比 12 层单模型 PG100 更快。

#### 单模型推理

如需更轻的存储占用或单一模型运行，可切换至单模型推理，按设备性能在两款 UER 通用模型中选择：

| 模型 | 定位 | 层数 | 权重大小 | 适用设备 |
|---|---|---:|---:|---|
| [Suzu-UER6-PG200](https://huggingface.co/IzumiThe3rd/Suzu-UER6-PG200) | 轻量通用模型 | 6 | 52.8 MB | 移动端及看重长句实时搜索的用户 |
| [Suzu-UER12-PG100](https://huggingface.co/IzumiThe3rd/Suzu-UER12-PG100) | 高精度通用模型 | 12 | 98.2 MB | 桌面端及支持 i8mm 的主流移动设备 |

PG200 资源占用更低，PG100 在**简拼**与固定候选集排序场景下首选准确率更高。单模型模式下，Android 端会按芯片指令集自动推荐默认模型。已下载的模型均保留在本地，随时可直接切换。

## 功能详情

### AI 输入辅助

- **联合推理（Syzygy）**：支持两个不同架构与字表的本地模型并行协同打分，将通用模型与 Pleroma · Aeon 系列组合。在正式、游戏、技术等领域首选准确率提升 **3.7～6.5 个百分点**，日常通用表现保持稳定，且双 6 层并行打分速度与内存占用均优于 12 层单模型 PG100。
- **上下文重排**：结合光标前的文字为同音候选打分，优先展示更符合语境的候选词。
- **智能简拼**：在**简拼**及混合输入时，根据语境补充 Rime 未给出的候选词，减少完整拼音输入的需要。
- **AI 键盘误触纠错**：自动识别相邻按键误触及字母顺序错误（如 `zhnog` → `zhong`），结合语境提供纠错候选，减少反复删除重打。
- **AI 整句输入**：在长句场景下，用语言模型在词图上搜索更符合语境的整句候选，补充 Rime 原有的造句能力。
- **AI 模糊音增强**：结合上下文判断相近读音的候选词，支持平翘舌、前后鼻音及 n/l、r/l、f/h 等常见模糊音组合，支持自定义模糊音排序优先级。
- **中英混输**：可在拼音中直接输入英文单词，预编辑按音节和单词切分显示。设置中的“混输模式”可选“关闭”“仅大写开头”（如 Claude）和“大小写”（如 bug）。桌面端默认仅大写开头，Android 不启用。
- **个人化排序**：综合 Rime 原始排序、语言模型评分与个人输入习惯，让候选词更贴近日常表达。

### 方寸绘境定制项

- **独立可控的基础样式**：分别设置四条边框的粗细，把另外三边设为零即可得到极简底边。字体、配色、透明度与阴影均可单独调整。
- **动态背景与蒙版**：导入背景图，选择对齐方式或重复拼接，开启缓慢滚动，并用蒙版调节背景与文字的对比度。
- **动态挂件**：导入 GIF 或 APNG，在预览画布中拖拽定位，支持调整大小与水平翻转。
- **自定义边框花边**：将整张图按九宫格切分，或为四条边和四个角分别导入素材，逐块微调缩放与位置。
- **专注与装饰双态记忆**：分别保存“个性装饰”开启和关闭时的基础样式。工作时切回简洁候选框，再次开启后原有布置完整保留。
- **跨平台分享外观包**：设计完成后可将样式与图片打包导出为 ZIP 外观包。使用 Suzu 2.0 及以上版本，可在 macOS 与 Windows 之间直接导入分享。

### 跨平台与各端特性

#### 跨平台功能

- **局域网同步**：支持 Android、macOS 与 Windows 通过配对码安全配对，按需双向合并词频、最近用词及小黑屋记录，也可将主机配置同步至另一台设备。数据仅在局域网内加密传输，无需云端服务。
- **造词工坊**：通过自定义构词公式、词集模板与固定读音创造个性化词语，支持整句输入与 AI 语境理解。
- **误删词恢复**：在小黑屋中搜索并恢复已删除的词条。

#### Android 特性

Android 版基于同文输入法（Trime）开发，在共用的 AI 推理核心之外，提供移动端专属交互：

- **选错修正**：在输入停顿后结合整句语境检查刚选过的词，发现更合适的同音候选时主动提供修正建议，经确认后才替换。
- **光标换词**：将光标移至已输入的文字处，候选栏会根据整句语境提供同音替换候选，无需删除重打。
- **联想输入（实验性）**：根据已输入的内容在候选栏推荐后续词语，点按即可上屏。
- **开箱即用**：AI 服务随输入法自动启动，无需 Shizuku 或 adb 等额外工具。
- **动态配色**：支持跟随系统或当前应用切换深浅色配色（跟随应用配色需要 Android 14 及以上）。

#### macOS 特性

Suzu for macOS 是围绕本地 AI 设计的原生输入法，采用统一的单进程架构，兼顾准确率与跟手度：

- **原生语境感知**：直接读取光标前文字作为上文，输入跟手流畅，不阻塞按键响应。
- **光标换词**：将光标移至已输入的文字处，候选窗结合整句语境列出同音替换候选，按数字键即可就地替换。
- **原生交互与方寸绘境**：独立设计的候选面板与行内组字，支持方寸绘境外观定制，中英文与标点状态跨输入框全局同步。
- **应用专属输入模式**：支持为不同应用设置默认输入语言，例如在终端中默认使用英文。

#### Windows 特性

Suzu for Windows 是基于 TSF 框架开发的原生输入法，内置 Rime 输入方案、本地 AI 推理核心与独立 WinUI 3 设置应用，无需安装小狼毫：

- **隔离稳定运行**：输入核心与 AI 推理独立运行，不侵入宿主应用进程，兼顾响应速度与稳定性。
- **统一 AI 核心与 GPU 加速**：与 Android、macOS 共用推理核心，支持联合推理（Syzygy）、误触纠错与光标换词。配备独立显卡的设备可开启 Vulkan GPU 加速，进一步降低输入延迟。
- **原生候选窗与方寸绘境**：自绘候选面板支持高 DPI 缩放、深浅色模式及方寸绘境外观定制，支持系统托盘快捷切换与快捷键自定义。

选错修正和应用专属输入模式将在后续版本补齐。

## 效果与性能

以下数据基于 **2026-12-15** 实测（Android 1.8.0 / macOS 0.5.0 / Windows 0.4.0）。完整测试条件、多场景压测及内存口径拆解见 [技术报告](docs/technical-report.md)。

### 联合推理（Syzygy）收益

在独立冻结评测集上，各组合相对单模型基准的首选准确率变化（48 候选两字母简拼，纯模型评分）：

| 组合 | 本领域 | 通用 |
|---|---|---:|
| 综合增强（PG200 + Sophia） | 聊天 **+2.58 pp** | **+2.32 pp** |
| 正式表达（PG200 + Aletheia） | 正式 **+6.46 pp** | +0.48 pp |
| 游戏交流（PG200 + Anthropos） | 游戏 **+3.65 pp** | +0.08 pp |
| 技术增强（PG200 + Nous-Mix） | 技术 **+4.50 pp** | **+1.36 pp** |
| 高精度技术增强（PG100 + Nous） | 技术 **+4.24 pp** | 保持 |

前四组以 PG200 为基准，高精度技术增强以 PG100 为基准。完整统计区间见 [Suzu-Pleroma 模型卡](https://huggingface.co/IzumiThe3rd/Suzu-Pleroma)。

### 端到端输入准确率

在 Suzu 输入法核心中逐键输入，统计首选与原文完全一致的比例（三端共用同一套核心，正确性核对一致）：

| 评测场景 | 关闭 AI | PG200 | PG100 |
|---|---:|---:|---:|
| 两字母简拼（论坛与问答，1,196 题） | 28.5% | **53.7%** | **55.9%** |
| 聊天长句（Neutral v4，203 题） | 49.3% | **80.3%** | **80.3%** |
| 困难长句（Neutral v5，593 题） | 18.4% | **61.9%** | **61.0%** |

两字母简拼场景下，PG200 与 PG100 分别改对 530 题与 551 题，首位改错仅 7 题与 9 题。

### 三端打分速度与内存

推理核心在输入间隙异步预解码上文并缓存 KV 状态，权重经本地 R8 重排加速，超时后直接回退已有候选，不阻塞键盘响应。

下表为三端连续打分实测延迟（1,293 题，ms）：

| 平台与设备 | PG200（P50 / P99） | PG100（P50 / P99） | Syzygy 综合增强（P50 / P99） |
|---|---:|---:|---:|
| macOS（Apple M1 Pro） | **2.3 ms** / 5.1 ms | **4.1 ms** / 7.5 ms | **3.2 ms** / 4.6 ms |
| Windows CPU（Ryzen 7 9700X） | **1.8 ms** / 2.8 ms | **4.0 ms** / 5.7 ms | **3.8 ms** / 5.4 ms |
| Windows GPU（RTX 5070，Vulkan） | **1.6 ms** / 3.5 ms | **2.6 ms** / 4.8 ms | **2.3 ms** / 4.6 ms |
| Android（骁龙 8 Gen 2，i8mm） | **4.1 ms** / 9.0 ms | **7.6 ms** / 14.8 ms | **7.4 ms** / 14.8 ms |

内存占用方面（各系统统计口径不同，模型权重以文件映射加载，不作跨平台横比）：

- **Windows**：完整服务进程私有工作集约 **65～83 MiB**（CPU 模式，PG200 至 Syzygy），开启 GPU 加速后约占 **206～336 MiB** 显存。
- **macOS**：推理探针私有内存约 **12～21 MB**（不含映射的权重与缓存文件）。
- **Android**：推理探针私有匿名内存约 **9～17 MB**（另含系统可回收的映射权重页约 99～201 MB）。

更多端到端按键延迟、Android 全场景压测与内存明细，请参阅 [技术报告](docs/technical-report.md)。

## 隐私

Suzu 将输入数据的处理与语言模型推理保留在设备本地。

- **本地推理**：候选排序、候选生成及 AI 输入辅助不依赖云端推理服务。
- **本地个人化**：个人输入习惯与学习记录默认仅保存在本机。
- **可选设备同步**：开启局域网同步后，所选数据（词频、最近用词、小黑屋记录及可选配置）仅在已配对的设备之间加密传输，不经过云端服务。词对和纠错记忆不参与同步，始终保留在本机。
- **敏感输入保护**：三端在密码框、无痕模式等受限输入场景下均暂停学习个人输入习惯，Android 版同时不读取输入框上文、不执行选错修正，诊断记录也不记录这些输入框里的选词。
- **可选输入记录**：输入事件流默认关闭。启用后，选词、上屏及删除等记录仅保存在本机，用于参数校准。
- **个人训练数据**：用于个人化微调的语料及权重不包含在公开发布的模型中。公开模型仅使用公开语料训练。

模型、词库等资源的在线下载与本地推理相互独立。

Android AI 服务通过本地回环地址与输入法通信，并使用令牌认证。

个人化语料的记录方式、存储内容及清除方法见 [个人化说明](docs/personalization.md)。

## 工作原理

### 平台支持

Android、macOS 和 Windows 共用 `core/` 中的推理、调度、业务层与原生候选管线。Rime 负责拼音切分与词典查询，Suzu 的重排、候选生成和方案工具都由 C++ 实现，不经 Lua。

| 平台 | 输入法前端 | 运行方式 |
|---|---|---|
| Android | 改版同文输入法（Trime） | 默认在应用内的独立推理进程中运行，也可改用 Shizuku 或 adb 启动的守护进程 `rimellmd` |
| macOS | Suzu for macOS | 通过 `input-core` 在进程内运行 librime 和推理核心 |
| Windows | Suzu for Windows | 独立服务进程 `SuzuServer.exe` 运行 `input-core`，TSF 前端经本地命名管道通信 |

macOS 版直接在输入法进程中运行推理核心。Android 版仅将 AI 推理放在独立进程中，推理进程退出后由系统重建，期间仍可用 Rime 原有候选继续输入中文。Windows 原生客户端由 `SuzuServer.exe` 统一承担输入核心与推理，服务不可用或响应超时时，TSF 前端会自动尝试重启服务，并在连接恢复前清空当前组字、将按键直接透传给宿主应用。

没有模型文件或 AI 服务不可用时，输入法仍可使用原有候选完成输入。

### 排序机制

Suzu 将语言模型作为 Rime 原有排序机制的补充，同时保留用户输入习惯。

统一排序由以下三部分组成：

```text
总分 = Rime 名次先验 + 上文权重 × 模型分 + 个人习惯
```

关闭 AI 时，上文权重设为 0，其余排序项保持不变。

候选生成与重排共用排序机制，使 Rime 原有候选和模型补充的候选能够在同一候选栏中排序。

推理核心的架构、调度机制、缓存策略及默认排序参数见 [推理核心设计说明](docs/design/core-design.md) 及 `core/logic/`。

## 技术文档

| 文档 | 内容 |
|---|---|
| [技术报告](docs/technical-report.md) | 各平台推理延迟、内存占用和候选生成评测 |
| [推理核心设计](docs/design/core-design.md) | 核心架构、调度机制及设计取舍 |
| [推理核心测量](docs/design/core-measurements.md) | 新旧核心对照、各项优化的测量结果及故障注入测试 |
| [个人化](docs/personalization.md) | 个人输入习惯、语料记录与模型微调 |
| [多模型设计](docs/multi-model.md) | 早期的多模型设计草案（未采用，已由 Syzygy 取代） |
| [Android](android/README.md) | Android 前端、应用内推理服务、守护进程、部署与构建 |
| [macOS](macos/README.md) | 原生输入法的安装、构建与设置 |
| [Windows](windows/README.md) | Windows 原生输入法的架构、构建与安装包 |
| [推理核心](core/README.md) | 推理核心的构建与接口 |

## 仓库结构

| 目录 | 内容 |
|---|---|
| `core/` | 推理层、调度层、业务层、原生候选管线与方案工具、守护进程、应用内推理入口及客户端 |
| `android/` | Android 前端源码、APK 构建及守护进程部署脚本 |
| `macos/` | macOS 原生输入法（SuzuInput、SuzuSettings） |
| `input-core/` | 桌面原生输入法的跨平台输入核心 |
| `windows/` | Windows 原生输入法（SuzuTIP、SuzuServer、SuzuSettings、安装程序） |
| `docs/` | 技术报告、设计说明及测量结果 |
| `tests/` | 测试用例，可通过 `tests/run_all.sh` 一键运行 |
| `tools/` | 语料分析、离线回放、链路审计及性能基准工具 |

## 相关仓库

Suzu 由三个仓库组成，分别维护输入法与推理核心、输入方案与词库，以及语言模型。

| 仓库 | 内容 |
|---|---|
| **[suzu-ime](https://github.com/1zumiii/suzu-ime)** | Android、macOS 与 Windows 输入法、跨平台推理核心及 Rime 集成 |
| [rime-suzu](https://github.com/1zumiii/rime-suzu) | Rime 输入方案、词库及鼠须管/小狼毫集成 |
| [Suzu](https://github.com/1zumiii/Suzu) | 语言模型、训练代码及模型评测 |

rime-suzu 的 AI 重排 Lua 与推理核心停在本仓库的 `1febd46`，此后不再同步。

## 致谢

Suzu 最初基于 [rime-llm-rerank](https://github.com/zhanghaozhecn/rime-llm-rerank) 开发。目前推理核心、接入代码与主重排规则已重写，部分早期模块与设计思路仍源自该项目。

Android 前端独立分叉自 [Trime（同文输入法）](https://github.com/osfans/trime)。

感谢 Rime、同文输入法及相关开源项目的开发者与贡献者。

完整署名及来源说明见 [NOTICE.md](NOTICE.md)。

## 许可证

本仓库代码采用 [GPL-3.0](LICENSE) 许可证。

语言模型权重的许可证见 [Suzu](https://github.com/1zumiii/Suzu) 仓库及对应模型卡。
