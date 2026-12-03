# Suzu Input Core

Suzu 独立客户端的跨平台输入核心。平台前端（macOS 的 IMK，以后 Windows 的 TSF）只通过 [`include/suzu_core.h`](include/suzu_core.h) 的窄 C ABI 调用它。核心封装 librime 会话、进程内推理、AI 熔断和设置读写，Rime 是唯一数据源。

鼠须管和小狼毫方案仍用 `core/` 编出的 `rime_llm.so`，不经过本目录。

## 构成

产物是一个动态库 `libsuzu_input_core.dylib`，包含：

- C ABI 的实现（`src/`）。
- 进程内推理核心 `core/runtime`，静态链入，含 llama.cpp。
- Lua 模块 `rime_llm`（`core/lua/rime_llm_module.cpp`）。Lua 脚本从 `package.cpath` 找到本库，调用 `luaopen_rime_llm`。Lua 模块和 C ABI 共用同一个 `suzu::shared_engine()`，熔断和状态查询读取的是 Lua 正在使用的引擎。

本库直接链接 librime 和 librime-lua：

- librime-lua 加载时就向 librime 注册 Rime 模块 `lua`，不依赖插件目录扫描。
- librime-lua 导出全部 `lua_*` 符号，`rime_llm` 在加载时解析这些符号，不需要 `-undefined dynamic_lookup`。

## 依赖

| 依赖 | 版本 | 位置 |
|---|---|---|
| librime | 1.16.0（`a251145`），与现役鼠须管 1.1.2 相同 | `~/Dev/ime-deps/librime-1.16.0/dist` |
| librime-lua | `68f9c36`，内嵌 Lua 5.4.8，随 librime 发布包提供 | 同上，`lib/rime-plugins/` |
| llama.cpp、Lua 头文件 | 与 `core/` 相同 | 见 `core/cmake/deps.cmake` |

依赖根目录默认取环境变量 `IME_DEPS`，其次 `~/Dev/ime-deps`。librime 用脚本下载官方发布包并校验 sha256：

```bash
input-core/scripts/fetch_librime.sh
```

`rime_llm` 用 Lua 5.4.6 的头文件编译，运行时链接 librime-lua 内嵌的 5.4.8。两者同属 5.4，C API 兼容，现役鼠须管也是这样搭配。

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
| `SUZU_INPUT_CORE_WITH_RIME` | `ON` | 链接 librime 与 librime-lua |
| `SUZU_INPUT_CORE_WITH_AI` | `ON` | 链入推理核心与 `rime_llm`，需要 `WITH_RIME` |
| `SUZU_INPUT_CORE_TESTS` | `ON` | 构建 ABI 冒烟测试 |

macOS 前端工程见 [`macos/SuzuInput`](../macos/SuzuInput/CMakeLists.txt)，它用 `add_subdirectory` 引入本目录。

## ABI 约定

完整说明在头文件里，要点如下：

- 纯 C：不透明句柄、平坦结构体、定宽整数、`bool` 和 UTF-8 字符串。预编辑里的位置按 UTF-16 码元计。
- 调用方传入的结构体首个字段是 `struct_size`。以后只在结构体末尾追加字段，主版本 `SUZU_CORE_ABI_VERSION` 不变。
- 每次按键跨一次边界，返回一份不可变快照 `SuzuSnapshot`。快照是一整块内存，含上屏文字、预编辑、当前页候选和状态，用 `suzu_snapshot_release` 释放。`changed` 标出相对上一份快照变了哪几部分。
- `SuzuCore` 的函数可在任意线程调用。同一个 `SuzuSession` 同一时刻只能有一个线程调用，`suzu_session_set_host_context` 例外，前端可以在读取宿主上文的后台线程上调用它。
- 按键路径上只有 AI 重排的同步等待，受 40/70 ms 时限约束。模型加载、下载和读取宿主上文都不在按键路径上。
- 设置函数 `suzu_settings_*` 只读写用户目录里的覆盖文件，不需要核心实例。设置 App 可以直接调用，不必启动 Rime。

## 当前进度

T1（ime-105）只搭了骨架：

- 握手、句柄和快照的生命周期是真实实现。
- 按键一律交还宿主（`handled` 为 `false`）。
- 部署、选项、方案、AI 控制和设置读写返回 `SUZU_E_NOT_IMPLEMENTED`。
- 宿主上文暂用 `core/platform/ctxlink_stub.cpp`。

后续任务按头文件的契约填实现，不改函数签名：

| 任务 | 内容 |
|---|---|
| T2（ime-106） | Rime 会话、部署和快照内容。把 `ctxlink` 换成由 `suzu_session_set_host_context` 推入的实现 |
| T3（ime-107） | 熔断（`suzu_core_ai_*`、`suzu_core_mark_planned_exit`）与设置读写（`suzu_settings_*`） |
| T4（ime-108） | 前端键码转换、预编辑、候选窗，调用以上接口 |
