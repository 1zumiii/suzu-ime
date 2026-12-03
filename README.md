# Suzu IME

**让输入法理解语境，而不只是识别拼音。**

Suzu 是基于 Rime 的本地 AI 拼音输入法，通过语言模型理解输入语境，优化候选词排序、补全简拼，并辅助修正选错的同音词。

模型专为输入法场景设计，兼顾准确率、推理延迟与资源占用。所有推理均在设备本地完成，无需云端服务，输入内容不离开设备。

<p align="center">
  <img src="docs/preview.png" alt="Suzu Android：选错修正、光标换词与 AI 简拼重排" width="900">
</p>

<p align="center">
  <sub>Android 版预览：选错修正、光标换词及 AI 简拼重排。候选栏中的 ◇ 表示模型参与了本次排序。</sub>
</p>

**[Android 下载](https://github.com/1zumiii/suzu-ime/releases/latest) · [macOS / Windows 安装](https://github.com/1zumiii/rime-suzu#安装) · [模型与训练](https://github.com/1zumiii/Suzu)**

## 核心功能

### AI 输入辅助

- **上下文重排**：结合光标前的文字为同音候选打分，优先展示更符合语境的候选词。
- **智能简拼**：在简拼及混合输入时，根据语境补充 Rime 未给出的候选词，减少完整拼音输入的需要。
- **个人化排序**：综合 Rime 原始排序、语言模型评分与个人输入习惯，让候选词更贴近自己的表达方式。
- **本地推理**：使用专为输入法训练的轻量语言模型，无需联网推理。模型未加载、服务不可用或推理超时时，仍可正常输入。

AI 与 Rime 原有的排序机制协同工作。关闭 AI 后，仍保留 Rime 原始排序和个人习惯。

### Android 特性

Android 版基于同文输入法（Trime）开发，在共用的 AI 推理核心之外，提供独立的键盘交互、输入辅助及管理功能。

- **选错修正**：在输入停顿后结合整句语境检查刚选过的词，发现更合适的同音候选时主动提供修正建议，经确认后才替换。
- **光标换词**：将光标移至已输入的文字处，候选栏会根据整句语境提供同音替换候选，无需删除并重新输入整段文字。
- **应用内推理**：AI 推理在应用自己的独立进程中运行，随输入法自动启动，无需 Shizuku 或 adb。
- **动态配色**：支持跟随系统或当前应用切换深浅色配色。跟随应用配色需要 Android 14 及以上，并取决于应用提供的外观信息。
- **模型与词库管理**：在应用内下载、切换和管理语言模型、语法模型、词库包及附加词库。
- **配置与迁移**：支持备份与恢复应用设置、用户词典及 Rime 数据，也可将词库与模型一同导出。
- **AI 功能管理**：独立控制各项 AI 输入辅助功能，查看服务状态、排序方式及相关记录。

## 快速开始

### Android

支持 arm64 设备，Android 11 及以上。

1. 从 [Releases](https://github.com/1zumiii/suzu-ime/releases/latest) 下载并安装 APK。
2. 按引导启用并选择 Suzu 输入法，此时即可正常输入。
3. 在引导页或“设置 → 模型”中下载语言模型。
4. 下载完成后，AI 服务随输入法自动启动。键盘工具栏中的 AI 徽标为红色时，点击即可重新启动。

模型下载和 AI 服务均为可选项，不启用 AI 也可正常使用输入法。

AI 推理默认在应用内运行，手机重启后无需手动启动。也可在“设置 → 模型 → 推理方式”中改用 Shizuku 守护进程。词库可在“设置 → 词库”中管理。

更多信息见 [Android 使用与技术说明](android/README.md)。

#### 从旧版迁移

当前 Android 应用名为 `suzu-ime`，包名为 `izumiii.suzu.ime`。

从旧包名的 Suzu 迁移时，请先覆盖安装 v0.5.2 过渡版，再安装并打开新版进行迁移。应用设置、用户词典及已下载的词库与模型均可保留。

详见 [迁移步骤](android/README.md#从旧包名迁移)。

### macOS 与 Windows

桌面端可通过 [rime-suzu](https://github.com/1zumiii/rime-suzu#安装) 提供的一行安装命令安装完整输入方案，包含 Rime 配置、词库、语言模型及推理核心，无需自行编译。

已有自己的 Rime 配置时，也可以仅安装推理核心，将 AI 输入辅助接入现有拼音方案，详见下文“接入已有 Rime 方案”。

## 效果与性能

Suzu 使用专为拼音候选排序训练的语言模型，在有限的计算资源下尽可能提高候选首选准确率。

当前提供两款模型，按设备性能和内存预算选择：

| 模型 | 定位 | 层数 | 权重大小 | 适用设备 |
|---|---|---:|---:|---|
| [Suzu-UER6-PG200](https://huggingface.co/IzumiThe3rd/Suzu-UER6-PG200) | 轻量模型 | 6 | 52.8 MB | 中低端或内存受限的移动设备 |
| [Suzu-UER12-PG100](https://huggingface.co/IzumiThe3rd/Suzu-UER12-PG100) | 高精度模型 | 12 | 98.2 MB | 桌面端及支持 i8mm 的主流移动设备 |

PG200 资源占用更低，PG100 首选准确率更高。Android 端按芯片指令集自动推荐默认模型，已下载的模型保留在本地，随时可直接切换，无需重新下载。

### 实际输入链路评测

在 macOS 鼠须管的 librime 中逐键输入两字母简拼，比较启用模型前后的首选准确率。

首选准确率指正确答案排在候选栏第一位的题目占比。

| 排序方式 | 题数 | 首选准确率 |
|---|---:|---:|
| Rime 原始排序 | 1,195 | 28.5% |
| Suzu-UER6-KD500（上一版） | 1,190 | 54.0% |
| Suzu-UER6-PG200 | 1,195 | **56.4%** |
| Suzu-UER12-PG100 | 1,190 | **58.2%** |

评测使用按帖子划分的验证集，首位门控为 1.5。Rime 原始排序使用相同候选集的原始名次，不计入模型评分。

各模型的验证集按相同规则划分，但题目数量略有差异，并非逐题配对。

### 固定候选集评测

在相同的固定候选集上，仅使用模型评分排序，以评估模型自身的候选区分能力。

| 评测 | 题数 | KD500 | PG200 | PG100 |
|---|---:|---:|---:|---:|
| 两字母简拼，每题 48 个候选 | 2,400 | 59.5% | 61.9% | **63.7%** |
| 全拼同音词，每题最多 5 个候选 | 1,293 | 92.81% | 93.43% | **93.50%** |

完整评测条件及模型说明见 [PG200 模型卡](https://huggingface.co/IzumiThe3rd/Suzu-UER6-PG200) 和 [PG100 模型卡](https://huggingface.co/IzumiThe3rd/Suzu-UER12-PG100)。

### 推理延迟与内存

推理核心在输入间隙异步预解码上文并缓存 KV 状态，按键时直接复用缓存为候选打分，缩短实际等待耗时。推理请求设有等待时限，超时后当次输入继续使用已有候选，不阻塞键盘响应。

**Android**

测试设备：ASUS Zenfone 10（骁龙 8 Gen 2，i8mm 版），推理进程使用 2 线程，每组 10 个候选（同结构 6 层与 12 层实测）。

| 指标 | PG200（轻量） | PG100（高精度） |
|---|---:|---:|
| 缓存命中只打分（P50 / P99） | 10.8 / 14.6 ms | 19.7 / 25.7 ms |
| 缓存命中打分加生成（P50 / P99） | 17.9 / 23.0 ms | 32.2 / 40.0 ms |
| 缓存命中 45 ms 超时率 | 0% | 0% |
| 常驻内存 | 约 157 MB | 约 296 MB |

Android 端支持 i8mm 的设备默认推荐 PG100，其余设备默认推荐 PG200。应用内推理与 Shizuku 守护进程的打分耗时基本一致：同一设备上两者的中位耗时相同，较慢请求相差 1～2 ms。

**Windows**

测试条件：桌面 CPU，4 线程，每组 10 个候选。

| 推理条件 | PG200 P50 / P99 | PG100 P50 / P99 |
|---|---:|---:|
| 上文已缓存 | 5.6 / 7.7 ms | 10.5 / 14.4 ms |
| 现场解码上文 | 9.6 / 22.7 ms | 19.0 / 46.2 ms |

各平台的完整按键仿真、极限连续输入压测、内存测量及测试条件见 [技术报告](docs/technical-report.md)。

### 推理核心优化

以下为同一台 ASUS Zenfone 10 在不同阶段真实使用时记录的打分耗时。

| 指标 | 旧核心 | 新核心（优化前） | 新核心（优化后） |
|---|---:|---:|---:|
| P50 | 17～30 ms | 8.5 ms | 6.6 ms |
| P99 | 未统计 | 35.9 ms | 31.1 ms |
| 最大值 | 105 ms | 62.6 ms | 41.4 ms |

优化后的记录使用 KD500，其余两组使用 Suzu 字符级模型。由于模型及运行条件存在差异，以上数据仅用于展示各阶段的实际使用表现。

完整测试条件及优化内容见 [Android 真实使用对比](docs/technical-report.md#android-真实使用对比)。

## 隐私

Suzu 将输入数据的处理与语言模型推理保留在设备本地。

- **本地推理**：候选排序、候选生成及 AI 输入辅助不依赖云端推理服务。
- **本地个人化**：最近使用、词对及纠错记忆仅保存在本机。
- **敏感输入保护**：Android 版在密码框及无痕模式下不读取输入框上文，不执行选错修正，诊断记录也不记录这些输入框里的选词。
- **可选输入记录**：输入事件流默认关闭。启用后，选词、上屏及删除等记录仅保存在本机，用于参数校准。
- **个人训练数据**：用于个人化微调的语料及权重不包含在公开发布的模型中。公开模型仅使用公开语料训练。

模型、词库等资源的在线下载与本地推理相互独立。

Android AI 服务通过本地回环地址与输入法通信，并使用令牌认证。

个人化语料的记录方式、存储内容及清除方法见 [个人化说明](docs/personalization.md)。

## 推理核心与平台支持

Android、macOS 和 Windows 共用 `core/` 中的推理及调度代码，并通过统一的 Lua 接口接入 Rime。

| 平台 | 输入法前端 | 运行方式 |
|---|---|---|
| Android | 改版同文输入法（Trime） | 默认在应用内的独立推理进程中运行，也可改用 Shizuku 或 adb 启动的守护进程 `rimellmd` |
| macOS | 鼠须管 | 进程内加载 `rime_llm.so` |
| Windows | 小狼毫 0.17 | 进程内加载 `rime_llm.dll` |

桌面端直接在输入法进程中运行推理核心。Android 版将推理放在独立进程中，输入法侧仅保留轻量客户端。推理进程退出后由系统重建，期间仍可正常输入。

没有模型文件或 AI 服务不可用时，输入法仍可使用原有候选完成输入。

### 排序机制

Suzu 将语言模型作为 Rime 原有排序机制的补充，同时保留用户输入习惯。

统一排序由以下三部分组成：

```text
总分 = Rime 名次先验 + 上文权重 × 模型分 + 个人习惯
```

关闭 AI 时，上文权重设为 0，其余排序项保持不变。

候选生成与重排共用排序机制，使 Rime 原有候选和模型补充的候选能够在同一候选栏中排序。

推理核心的架构、调度机制、缓存策略及接口设计见 [推理核心设计说明](docs/design/core-design.md)。

## 接入已有 Rime 方案

Suzu 的推理核心不绑定特定拼音方案，可通过 Lua 和方案补丁接入已有的 Rime 配置。

如果已经通过 rime-suzu 安装完整输入方案，无需重复执行以下步骤。

### 1. 安装推理核心

下载以下任一模型的 GGUF 权重及配套词表：

- [Suzu-UER6-PG200](https://huggingface.co/IzumiThe3rd/Suzu-UER6-PG200)
- [Suzu-UER12-PG100](https://huggingface.co/IzumiThe3rd/Suzu-UER12-PG100)

将权重及词表分别保存为：

```text
suzu.gguf
suzu.vocab.txt
```

**模型权重与词表必须成对使用，更换模型时需同时替换两个文件。**

macOS 安装命令：

```bash
macos/install_llm.sh core/build/rime_llm.so suzu.gguf suzu.vocab.txt
```

各平台的安装及构建说明：

- [macOS](macos/README.md)
- [Windows](windows/README.md)
- [Android](android/README.md)
- [推理核心构建与接口](core/README.md)

### 2. 接入拼音方案

将 `rime/lua/` 中的 Lua 文件复制至 Rime 用户目录下的 `lua/`，再将 `rime/suzu_ime.yaml` 复制至 Rime 用户目录。

在目标方案的 `<方案名>.custom.yaml` 中添加：

```yaml
patch:
  __include: suzu_ime:/patch
```

重新部署后，即可接入 Suzu 的处理器、过滤器、AI 开关及快捷键 `Control+Shift+5`。

引用必须位于 `patch` 下，并使用 `__include`。

使用 `__patch` 会替换方案原有的整个处理器及过滤器列表。将引用写在文件顶层则不会生效。

### 3. 排序参数

默认配置：

| 参数 | 默认值 |
|---|---:|
| 开始重排的拼音字母数 | 2 |
| 每组打分候选数 | 10 |
| Rime 名次先验系数 | 0.05 |
| Suzu-UER 系列首位门控 | 1.5 |

每组候选数默认为 10，以控制推理延迟。

早期使用 Suzu-2.4 的测试中，开启候选生成后，将每组候选数设为 10、20 和 30，在 1,600 道两字母简拼题上的首选准确率分别为 34.7%、34.6% 和 34.6%。手机上每增加一个候选，推理耗时约增加 0.5 ms。

继续使用 Suzu-2.4 时，可将首位门控设为 2.5：

```yaml
patch:
  __include: suzu_ime:/patch
  llm_rerank/unified/top_gate: 2.5
```

其他配置参数见 `rime/lua/ai_rerank_filter.lua` 和 `rime/lua/rank_unified.lua`。

## 技术文档

| 文档 | 内容 |
|---|---|
| [技术报告](docs/technical-report.md) | 各平台推理延迟、内存占用和候选生成评测 |
| [推理核心设计](docs/design/core-design.md) | 核心架构、调度机制及设计取舍 |
| [推理核心测量](docs/design/core-measurements.md) | 新旧核心对照、各项优化的测量结果及故障注入测试 |
| [个人化](docs/personalization.md) | 个人输入习惯、语料记录与模型微调 |
| [多模型设计](docs/multi-model.md) | 多模型支持的设计草案 |
| [Android](android/README.md) | Android 前端、应用内推理服务、守护进程、部署与构建 |
| [macOS](macos/README.md) | macOS 推理核心的安装与部署 |
| [Windows](windows/README.md) | Windows 推理核心的安装与部署 |
| [推理核心](core/README.md) | 推理核心的构建与接口 |

## 仓库结构

| 目录 | 内容 |
|---|---|
| `core/` | 推理层、调度层、Lua 模块、守护进程、应用内推理入口及客户端 |
| `android/` | Android 前端源码、APK 构建及守护进程部署脚本 |
| `macos/` | macOS 安装、部署及回滚脚本 |
| `windows/` | Windows 安装、部署及回滚脚本 |
| `rime/lua/` | Rime Lua 处理器及过滤器 |
| `rime/suzu_ime.yaml` | AI 输入辅助的 Rime 方案补丁 |
| `docs/` | 技术报告、设计说明及测量结果 |
| `tests/` | 测试用例，可通过 `tests/run_all.sh` 一键运行 |
| `tools/` | 按键仿真、语料分析、离线回放、链路审计及性能基准工具 |

## 相关仓库

Suzu 由三个仓库组成，分别维护输入法与推理核心、输入方案与词库，以及语言模型。

| 仓库 | 内容 |
|---|---|
| **[suzu-ime](https://github.com/1zumiii/suzu-ime)** | Android 输入法、跨平台推理核心及 Rime 集成 |
| [rime-suzu](https://github.com/1zumiii/rime-suzu) | Rime 输入方案、词库及桌面端安装包 |
| [Suzu](https://github.com/1zumiii/Suzu) | 语言模型、训练代码及模型评测 |

rime-suzu 中的 AI 重排 Lua 由本仓库的 `rime/lua/` 同步维护。

## 致谢

Suzu 最初基于 [rime-llm-rerank](https://github.com/zhanghaozhecn/rime-llm-rerank) 开发。目前推理核心已重写，Windows 光标上文读取及部分 Lua 代码仍源自该项目。

Android 前端独立分叉自 [Trime（同文输入法）](https://github.com/osfans/trime)。

感谢 Rime、同文输入法及相关开源项目的开发者与贡献者。

完整署名及来源说明见 [NOTICE.md](NOTICE.md)。

## 许可证

本仓库代码采用 [GPL-3.0](LICENSE) 许可证。

语言模型权重的许可证见 [Suzu](https://github.com/1zumiii/Suzu) 仓库及对应模型卡。
