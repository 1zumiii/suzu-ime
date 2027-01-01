# 声明与致谢

## 推理核心

本仓库起步于 [rime-llm-rerank](https://github.com/zhanghaozhecn/rime-llm-rerank)（作者 zhanghaozhecn）。该项目按自定的署名许可发布：允许自由使用、修改和分发，包括商用；商用时须在分发物中注明作者、项目名称与仓库地址。

`core/` 是重写后的核心：推理、调度、守护进程、原生候选管线与统一排序公式（`core/logic/rank_unified.cpp`）为新写的代码；`match_code` 的语义、基础打分口径与四字两阶段（含其中的 `freq_beta`）沿用原项目。以下部分由原项目的代码移植而来，文件开头注明了出处：

- `core/logic/rerank_filter.cpp`、`core/logic/rerank_processor.cpp`：经本仓库早期的 Lua 脚本 `ai_rerank_filter.lua`、`ai_rerank_processor.lua`，移植自原项目的 `llm_filter.lua`、`llm_processor.lua`。

## Android 端

`android/trime/` 从 [osfans/trime](https://github.com/osfans/trime) 的上游提交 `ad5a14be` 分叉后独立维护。上游按 GPL-3.0 许可，版权归 Rime community，作者名单见 `android/trime/AUTHORS`。该目录保留上游的许可证 `android/trime/LICENSE` 与各文件的版权声明，改版源码与 APK 同样按 GPL-3.0 分发。

## 推理引擎

推理引擎 `core/infer/native/` 为 Suzu 自研，编入三端。其中 AVX2 与 ARM 内核改编自 [ik_llama.cpp](https://github.com/ikawrakow/ik_llama.cpp)（MIT），激活值量化规则与 [ggml](https://github.com/ggml-org/ggml)（MIT）的 Q8_0 相同，许可证见 `core/infer/native/LICENSE.ggml`。指数函数的多项式来自 [Arm Optimized Routines](https://github.com/ARM-software/optimized-routines)（MIT）。

## 语音输入

语音识别使用 [TinyASR](https://github.com/dkaraush/tinyasr)（Apache-2.0），构建时取固定提交并打上 `core/voice/tinyasr/suzu.patch`。中文识别模型来自 [TelegramMessenger/TinyASR](https://huggingface.co/TelegramMessenger/TinyASR)（Apache-2.0），语音检测使用 [Silero VAD](https://github.com/snakers4/silero-vad)（MIT），两者都在第一次使用时下载，不随安装包分发。

## 设备同步

设备同步的密钥交换与加密使用 [Monocypher](https://monocypher.org/) 4.0.3（CC0 或 2-clause BSD，任选其一），源码原样放在 `input-core/third_party/monocypher/`，许可证见同目录的 `LICENCE.md`。

## 输入方案与工具

拼音切分、词典查询与配置合并由 Suzu 自研的输入引擎完成，输入方案与词典格式沿用 [Rime](https://rime.im) 的约定。

- 内置输入方案、英文词库与 Emoji 词表来自雾凇拼音 [rime-ice](https://github.com/iDvel/rime-ice)（GPL-3.0），经改动后随安装包分发。
- `core/addons/` 的方案工具主要移植自雾凇拼音的 Lua 脚本（GPL-3.0），文件开头注明了出处。
- 部件拆字的方案、词典与辅码过滤来自 [rime-radical-pinyin](https://github.com/mirtlecn/rime-radical-pinyin)（GPL-3.0）。
- `shared/tables/` 的五笔 86 码表来自极点五笔 [rime-wubi86-jidian](https://github.com/KyleBing/rime-wubi86-jidian)（MIT），去掉了表情、英文词等条目；其中缺的规范汉字取自 [rime-wubi](https://github.com/rime/rime-wubi)（LGPL-3.0），单独放在 `wubi86_rare.dict.yaml`。拆字 `wubi86_parts.txt` 由 [cjkvi-ids](https://github.com/cjkvi/cjkvi-ids)（源自 [CHISE](https://www.chise.org/)，GPL-2.0-or-later）的汉字结构数据推出。键帽字根 `wubi86_keys.txt` 由本项目整理，并与码表和拆字核对。
- `shared/opencc/` 的简繁转换词表来自 [OpenCC](https://github.com/BYVoid/OpenCC)（Apache-2.0）。

## 词库与语法模型

- 默认词库来自白霜拼音 [rime-frost](https://github.com/gaboolic/rime-frost)（GPL-3.0），随安装包分发。
- 可选下载的词库，来源与许可证见 [dicts.json](dicts.json)。
- `shared/en_gloss.txt` 里英文词的常用程度，由 [wordfreq](https://github.com/rspeer/wordfreq) 的中文词频数据算出（作者 Robyn Speer 等，CC BY-SA 4.0）。
- 3.1.0 及更早版本可选下载的万象语法模型（现已不再提供）来自 [rime-wanxiang-data](https://github.com/amzxyz/rime-wanxiang-data)（作者 amzxyz，CC BY 4.0），未作修改。

## 模型

当前默认的 Suzu-UER 系列（Suzu-UER6-PG200、Suzu-UER12-PG100）基于 UER 预训练权重继续训练，因上游未明确权重许可，暂不标注许可。Pleroma · Aeon 系列（Sophia、Aletheia、Anthropos、Nous、Nous-Mix）基于 Suzu 自研差分注意力架构，权重按 CC BY-SA 4.0 发布。早期的 Suzu-2.x 系列由 Qwen3.5 蒸馏得到，已停用，权重按 CC BY-SA 4.0 发布。详细的数据来源、许可与署名见 [Suzu](https://github.com/1zumiii/Suzu) 仓库的 `NOTICE.md`。
