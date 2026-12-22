# Suzu Input Core

Suzu 独立客户端的跨平台输入核心。平台前端（macOS 的 IMK、Windows 的 TSF 服务）只通过 [`include/suzu_core.h`](include/suzu_core.h) 的窄 C ABI 调用它。核心封装输入引擎、候选管线、进程内推理、AI 熔断和设置读写。

输入引擎自己合并配置、读词典，不需要 librime，macOS 与 Windows 客户端只用它。基于 librime 的旧引擎默认不编译（`SUZU_INPUT_CORE_WITH_RIME`），只留作对照。`src/native/` 与 `src/dicts/deploy.*` 仍由 Android 编译。

## 构成

产物是一个动态库，macOS 上是 `libsuzu_input_core.dylib`，Windows 上沿用旧文件名 `rime_llm.dll`，包含：

- C ABI 的实现（`src/`）。
- 新引擎的接入层（`src/hollow/`）：会话在 `core/session`，配置合并在 `core/config`，词图搜索在 `core/input`。用过的配置与词库变了会在后台重新准备，没有组字时换上。用户目录里的方案或词典用不了时，改用安装包自带的，修好后自动换回来。
- 旧引擎的候选管线（`src/native/`）：按键先经 Suzu 的处理器，再交给 Rime。候选由 Rime 的菜单经方案工具（`core/addons`）、最近使用和 AI 重排（`core/logic`）得出。方案里 Suzu 的组件与方案工具是占位组件 `suzu_native_*`，由打包脚本从 rime-suzu 的 `lua_*` 组件换成，列表下标不变。
- 进程内推理核心 `core/runtime`，静态链入，含 llama.cpp。

编译旧引擎时，本库直接链接 librime 和 librime-octagram，不加载 librime-lua。旧引擎的管线用到 librime 的 C++ 接口，编译时要 librime 1.18.0 源码与 boost 1.92.0 的头文件。

## 目录结构

| 路径 | 内容 |
|---|---|
| `include/suzu_core.h` | 对前端公开的 C ABI，唯一的公开头文件 |
| `src/api/` | C ABI 的实现（`c_api.cpp`）、核心与会话的内部结构（`core_internal.h`）和事件投递队列 |
| `src/hollow/` | 新引擎的接入层：后台准备与换上（`backend.cpp`）、不带 librime 时的入口（`entry.cpp`）、旧用户词库的导入（`legacy_db.cpp`，用只读的 `level_db.cpp` 读取，不改动原文件） |
| `src/rime/` | 旧引擎的后端：会话与按键（`rime_backend.cpp`）、配置转 JSON、候选异常诊断；以及两个引擎共用的快照组装、误删词列表与内部状态（`rime_state.h`） |
| `src/native/` | 旧引擎的候选管线：会话（`session.cpp`）、librime C++ 接口的适配（`rime_cxx.cpp`），Windows 上补 `rime.dll` 没导出的方法（`rime_win_compat.cpp`） |
| `src/ai/` | AI 熔断（`ai_breaker.cpp`）、推理后端（`inproc_backend.cpp`）和宿主上文推入（`ctxlink_host.cpp`，实现 `core/platform/ctxlink.h`） |
| `src/settings/` | 设置读写（`suzu_settings_*`） |
| `src/util/` | 最小 JSON 读写 |
| `tests/` | ABI 冒烟、单元测试、熔断故障注入、端到端输入测试 |
| `tests/replay/` | 无界面回放工具 `suzu_replay` 与对照脚本，见其 README |
| `cmake/`、`scripts/` | librime 的查找与下载，原生管线头文件的下载 |

源码里的 `#include` 一律从 `src/` 写起，如 `#include "rime/rime_backend.h"`。推理核心的头文件从 `core/` 写起，如 `runtime/engine.h`。

## 依赖

只构建新引擎时只需要 llama.cpp，其余三项编译旧引擎才用到。

| 依赖 | 版本 | 位置 |
|---|---|---|
| librime | 1.18.0（`1c0a468`），与 Android 端一致，支持多条整句候选 | `~/Dev/ime-deps/librime-1.18.0/dist` |
| librime-octagram | 随 librime 发布包提供 | 同上，`lib/rime-plugins/` |
| librime 源码与 boost 头文件 | librime 1.18.0 源码（Android 的 librime 子模块）、boost 1.92.0 | 默认用 `android/trime/app/src/main/jni/` 下的子模块，可用 `-DSUZU_RIME_SOURCE_DIR`、`-DSUZU_BOOST_SOURCE_DIR` 指定 |
| llama.cpp | 与 `core/` 相同 | 见 `core/cmake/deps.cmake` |

依赖根目录默认取环境变量 `IME_DEPS`，其次 `~/Dev/ime-deps`。编译旧引擎时，librime 用脚本下载官方发布包并校验 sha256：

```bash
input-core/scripts/fetch_librime.sh
```

没有初始化 Android 子模块时，用脚本取原生管线要的头文件（Windows 用 `fetch_native_headers_win.ps1`），构建时加 `-DSUZU_BOOST_SOURCE_DIR=<依赖目录>/boost-1.92.0`：

```bash
input-core/scripts/fetch_native_headers.sh
```

## 构建与测试

```bash
cmake -G Ninja -S input-core -B tmp/build-input-core
cmake --build tmp/build-input-core
ctest --test-dir tmp/build-input-core
```

`tests/abi_smoke.c` 以 C99、`-Wpedantic -Werror` 编译，头文件里出现 C++ 语法时编译失败。测试会调用全部生命周期函数。

构建选项：

| 选项 | 默认 | 说明 |
|---|---|---|
| `SUZU_INPUT_CORE_WITH_AI` | `ON` | 链入新引擎与推理核心 |
| `SUZU_INPUT_CORE_WITH_RIME` | `OFF` | 另外编译旧引擎并链接 librime，只用于对照 |
| `SUZU_ENGINE_HOLLOW` | `OFF` | 编译了旧引擎时，默认用新引擎 |
| `SUZU_INPUT_CORE_TESTS` | `ON` | 构建 ABI 冒烟测试、单元测试、熔断故障注入与端到端输入测试 |

macOS 前端工程见 [`macos/`](../macos/README.md)，它用 `add_subdirectory` 引入本目录。

## ABI 约定

完整说明在头文件里，要点如下：

- 纯 C：不透明句柄、平坦结构体、定宽整数、`bool` 和 UTF-8 字符串。预编辑里的位置按 UTF-16 码元计。
- 调用方传入的结构体首个字段是 `struct_size`。以后只在结构体末尾追加字段，主版本 `SUZU_CORE_ABI_VERSION` 不变。
- 每次按键跨一次边界，返回一份不可变快照 `SuzuSnapshot`。快照是一整块内存，含上屏文字、预编辑、当前页候选和状态，用 `suzu_snapshot_release` 释放。`changed` 标出相对上一份快照变了哪几部分。
- `SuzuCore` 的函数可在任意线程调用。同一个 `SuzuSession` 同一时刻只能有一个线程调用，`suzu_session_set_host_context` 例外，前端可以在读取宿主上文的后台线程上调用它。
- 按键路径上只有 AI 重排的同步等待，受 40/70 ms 时限约束。模型加载、下载和读取宿主上文都不在按键路径上。
- 设置函数 `suzu_settings_*` 只读写用户目录里的覆盖文件，不需要核心实例。设置 App 可以直接调用，不必启动 Rime。

## AI 熔断

AI 出问题时，核心少发或停发模型请求，按纯 Rime 输入，打字不受影响。实现在 `src/ai/ai_breaker.cpp`。机器忙只暂停，不当作故障，编译等任务占满 CPU 时不会长时间关掉 AI。四种情况分开处理：

| 情况 | 判断方法 | 处理 | 恢复 |
|---|---|---|---|
| 单次超时 | 一次打分或生成等满时限（40/70 ms） | 这次按键按 Rime 原序，只计数 | 下一次拿到结果就清零 |
| 机器忙 | 连续 6 次超时，工作线程仍有进展 | 暂停模型请求与预解码，模型留在内存里。状态为 `SUZU_AI_BUSY` | 暂停 5 秒起，连续再忙就翻倍，最长 60 秒。暂停结束后的下一次请求是试探，拿到结果就恢复，又超时就进入下一档 |
| 疑似停滞 | 超时时，正在算的任务已经 10 秒没有进展 | 关闭故障闸门，新请求立即返回，并取消该任务 | 任务退出后，下一次请求或输入框激活时解除闸门，先按最长一档暂停再试探。任务一直不退出就保持纯 Rime |
| 崩溃（设置项 `suzu_ai/crash_breaker`，默认关） | 状态目录里的运行标记：AI 开着时写 `A`，关着写 `R`，`suzu_core_destroy` 写 `C`，`suzu_core_mark_planned_exit` 写 `P`。下次启动读到 `A` 记一次崩溃 | 连续 3 次后熔断，状态为 `SUZU_AI_TRIPPED` | 手动恢复，或换了新构建 |

- 恢复靠下一次有效输入触发，不依赖输入框重新激活，也没有后台轮询。
- 任务进展来自 llama.cpp 的 abort 回调：每算完一个计算图节点，心跳加一。取消也走这个回调。被取消的任务在工作线程上重置模型的上文缓存，之后的请求照常出分。
- 模型资源只归工作线程所有。任务退出之前，核心不释放模型。`suzu_core_destroy` 最多等工作线程 2 秒，超时就让它留在后台，进程随后退出。
- 打分队列最多积压 4 个任务。超出时丢掉已放弃的旧任务。旧任务很晚才算完时，结果只进缓存，不影响后面的按键。
- 崩溃保护默认关闭，关着时崩溃只记累计数，不熔断；启动时或 `suzu_core_reload_settings` 读到关闭，就解除已有的崩溃熔断。
- 崩溃熔断后 AI 关着，崩溃不再计数，不会循环崩溃。AI 开着连续运行满 10 分钟，崩溃计数清零。干净退出和计划内退出不计数，也不清零。
- 跨进程只保存崩溃熔断的状态，存在 `state_dir/suzu_ai_breaker.txt`，删除它等于手动恢复。忙和超时只记在内存里。
- 手动恢复（`suzu_core_ai_reset_breaker`）清除崩溃熔断和暂停。疑似停滞的任务还没退出时，故障闸门保持关闭。

前端负责三件事：

- 升级或退出时，在 SIGTERM 处理函数里调用 `suzu_core_mark_planned_exit`。
- 收到 `SUZU_EVENT_AI_STATE_CHANGED` 时读 `suzu_core_ai_get_status`，按状态提示。`SUZU_AI_BUSY` 只需轻提示，`busy_until_unix_ms` 是暂停结束的时刻。
- 菜单里提供“恢复 AI”，调用 `suzu_core_ai_reset_breaker`。

超时与进展由推理引擎报告：`Engine::set_wait_observer` 在每次 `score`、`generate`、`score_gen`、`lattice_decode` 返回时回调一次，`Engine::stall_ms` 给出当前任务多久没有进展。

## 设置读写

`src/settings/settings.cpp` 与 rime-suzu 的 `tools/settings/suzu_settings.py` 用同一套文件约定，两边写出的 `suzu_settings.yaml` 逐字节相同，可以交替使用：

- 覆盖值写在 `suzu_settings.yaml`，`rime_ice.custom.yaml` 的 patch 末尾用 `__patch: suzu_settings:/patch?` 引用它。没有这一行时自动加上，原文件先备份成 `.bak-before-settings`。
- 当前值依次取覆盖值、编译产物 `build/rime_ice.schema.yaml` 里的生效值、内置默认值。
- 字段、范围和校验文案与 Python 版一致。写入后新引擎自动生效；旧引擎要由调用方调用 `suzu_core_deploy`。

过渡期的 Python 设置页可以指向独立客户端的用户目录：

```bash
python3 tools/settings/suzu_settings.py --rime-dir <用户目录> --deploy-cmd "<部署命令>" --log-dir <日志目录>
```

## 测试

| 测试 | 内容 |
|---|---|
| `suzu_abi_smoke` | 以 C99 编译头文件，调用全部生命周期函数 |
| `suzu_core_unit_tests` | 熔断器（假时钟、假引擎）、设置读写与校验、JSON |
| `suzu_breaker_crash_test` | 经 C ABI 在子进程里制造段错误、被杀和计划内退出，检查熔断、恢复与开关 |
| `suzu_breaker_engine_test` | 接真实推理引擎，用故障注入模拟短时尖峰、持续高负载与恢复、可取消的停滞、取消失败且旧任务很晚才退出，以及退出时工作线程仍未返回。需要模型，没有时跳过 |

```bash
SUZU_TEST_MODEL=~/Library/Rime/suzu.gguf SUZU_TEST_VOCAB=~/Library/Rime/suzu.vocab.txt \
  ctest --test-dir tmp/build-input-core --output-on-failure
```
