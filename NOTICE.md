# 声明与致谢

## 推理核心

本仓库起步于 [rime-llm-rerank](https://github.com/zhanghaozhecn/rime-llm-rerank)（作者 zhanghaozhecn）。该项目按自定的署名许可发布：允许自由使用、修改和分发，包括商用；商用时须在分发物中注明作者、项目名称与仓库地址。

`core/` 是重写后的核心：推理、调度与守护进程为新写的代码，Lua 接口、`match_code` 的语义与打分口径沿用原项目。以下部分直接取自原项目，文件开头注明了出处：

- `core/platform/windows/ctxlink_win.cpp`：Windows 的光标上文读取（COM 与 UIA）、前台切换与点击检测。
- `rime/lua/ai_rerank_filter.lua`、`rime/lua/ai_rerank_processor.lua`：移植自原项目的 `llm_filter.lua`、`llm_processor.lua`。
- `windows/weasel/rime-llm-rerank-windows.patch`：对原项目 Lua 脚本的补丁。

## Android 端

`android/trime/` 从 [osfans/trime](https://github.com/osfans/trime) 的上游提交 `ad5a14be` 分叉后独立维护。上游按 GPL-3.0 许可，版权归 Rime community，作者名单见 `android/trime/AUTHORS`。该目录保留上游的许可证 `android/trime/LICENSE` 与各文件的版权声明，改版源码与 APK 同样按 GPL-3.0 分发。

## 推理引擎

推理使用 [llama.cpp](https://github.com/ggml-org/llama.cpp)（MIT），以静态链接方式编入 `rime_llm.so`、守护进程与 Windows 的 DLL。

## 输入法配置

Lua 过滤器与 Rime 的配置约定来自雾凇拼音 [rime-ice](https://github.com/iDvel/rime-ice)（GPL-3.0）。

## 模型

当前默认的 Suzu-UER 系列（Suzu-UER6-PG200、Suzu-UER12-PG100）基于 UER 预训练权重继续训练，因上游未明确权重许可，暂不标注许可。早期的 Suzu-2.x 系列由 Qwen3.5 蒸馏得到，权重按 CC BY-SA 4.0 发布。详细的数据来源、许可与署名见 [Suzu](https://github.com/1zumiii/Suzu) 仓库的 `NOTICE.md`。
