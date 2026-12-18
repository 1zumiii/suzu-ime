# 声明与致谢

## 推理核心

本仓库起步于 [rime-llm-rerank](https://github.com/zhanghaozhecn/rime-llm-rerank)（作者 zhanghaozhecn）。该项目按自定的署名许可发布：允许自由使用、修改和分发，包括商用；商用时须在分发物中注明作者、项目名称与仓库地址。

`core/` 是重写后的核心：推理、调度、守护进程、原生候选管线与统一排序公式（`core/logic/rank_unified.cpp`）为新写的代码；`match_code` 的语义、基础打分口径与四字两阶段（含其中的 `freq_beta`）沿用原项目。以下部分由原项目的代码移植而来，文件开头注明了出处：

- `core/logic/rerank_filter.cpp`、`core/logic/rerank_processor.cpp`：经本仓库早期的 Lua 脚本 `ai_rerank_filter.lua`、`ai_rerank_processor.lua`，移植自原项目的 `llm_filter.lua`、`llm_processor.lua`。

## Android 端

`android/trime/` 从 [osfans/trime](https://github.com/osfans/trime) 的上游提交 `ad5a14be` 分叉后独立维护。上游按 GPL-3.0 许可，版权归 Rime community，作者名单见 `android/trime/AUTHORS`。该目录保留上游的许可证 `android/trime/LICENSE` 与各文件的版权声明，改版源码与 APK 同样按 GPL-3.0 分发。

## 推理引擎

推理使用 [llama.cpp](https://github.com/ggml-org/llama.cpp)（MIT），以静态链接方式编入桌面端的输入核心（macOS 的 `libsuzu_input_core.dylib`、Windows 的 `rime_llm.dll`）、Android 的守护进程与应用内推理服务。

## 设备同步

设备同步的密钥交换与加密使用 [Monocypher](https://monocypher.org/) 4.0.3（CC0 或 2-clause BSD，任选其一），源码原样放在 `input-core/third_party/monocypher/`，许可证见同目录的 `LICENCE.md`。

## 输入法配置

`core/addons/` 的方案工具移植自雾凇拼音 [rime-ice](https://github.com/iDvel/rime-ice) 的 Lua 脚本（GPL-3.0），文件开头注明了出处。Rime 的配置约定也来自雾凇拼音。

## 模型

当前默认的 Suzu-UER 系列（Suzu-UER6-PG200、Suzu-UER12-PG100）基于 UER 预训练权重继续训练，因上游未明确权重许可，暂不标注许可。Pleroma · Aeon 系列（Sophia、Aletheia、Anthropos、Nous、Nous-Mix）基于 Suzu 自研差分注意力架构，权重按 CC BY-SA 4.0 发布。早期的 Suzu-2.x 系列由 Qwen3.5 蒸馏得到，已停用，权重按 CC BY-SA 4.0 发布。详细的数据来源、许可与署名见 [Suzu](https://github.com/1zumiii/Suzu) 仓库的 `NOTICE.md`。
