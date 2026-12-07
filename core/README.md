# core：推理核心

本目录包含输入法候选重排的推理核心，仅支持 Suzu 模型，并为 Rime 的 Lua 脚本提供 `rime_llm` 模块。Suzu for macOS 通过 `input-core` 在进程内使用本核心，鼠须管与 Windows 小狼毫在进程内加载模块。Android 同文输入法通过守护进程 `rimellmd` 调用，客户端 `suzu_client` 编进 Trime 的 `librime_jni.so`。三端共用同一份推理与调度代码。

设计说明见 [docs/design/core-design.md](../docs/design/core-design.md)，测量报告见 [docs/design/core-measurements.md](../docs/design/core-measurements.md)。

## 分层

下层不依赖上层。每层一个目录：

| 目录 | 职责 | 线程 |
|---|---|---|
| `model/` | Suzu 推理：字符词表（`vocab`）、候选前缀树（`prefix_tree`）、llama.cpp 封装与上文缓存（`suzu_model`） | 单线程，无锁 |
| `lexicon/` | 候选生成用的词典索引与拼音切分：直接读雾凇的 `cn_dicts/base.dict.yaml`、`ext.dict.yaml`（2 到 3 字、所有字都在词表里的词） | 加载后只读，可多线程查询 |
| `runtime/` | 调度：独占模型的工作线程与带时限的请求（`engine`）、结果缓存、统计、只含数字的日志 | 一个工作线程 |
| `lua/` | 进程内模块 `rime_llm` 的参数转换（`rime_llm_module`），以及与客户端共用的部分（`lua_common`） | 调用方线程 |
| `ipc/` | 守护进程与客户端的帧读写和协议说明 | |
| `daemon/` | 守护进程：参数（`options`）、工作进程（`server`）、监督进程（`supervisor`）、状态文件（`status`） | 每连接一个线程 |
| `client/` | 守护进程客户端 `suzu_client`：连接（`connection`）、各 RPC（`client_core`）、推理后端（`daemon_backend`）、JNI 入口；Lua 接口 `rime_llm_client` 只是它的包装 | 调用方线程 |
| `platform/` | 平台相关能力。光标上文读取：Windows 在 `platform/windows/`，macOS 在 `platform/macos/`，其他平台为桩 | |
| `tools/` | 推理层基准与对照工具 `suzu_bench` | |

## Lua 接口

`rime/lua/` 与 `tests/` 依赖以下接口。新核心与旧核心兼容，扩展的部分标为“新增”。

### 函数

| 函数 | 行为 | 最长耗时 |
|---|---|---|
| `score(上文, 候选表, allow_sync)` | 返回按分数降序排列的候选表；不打分时返回 `nil, 原因` | 进程内：`allow_sync == false` 时 `budget_ms`（默认 40 ms），否则 `sync_budget_ms`（默认 70 ms）。客户端：各加 20 ms，默认 65 ms 与 90 ms |
| `generate(上文, 输入串, k, allow_sync)` | 候选生成：按输入串（简拼、或全拼与简拼混合，2 到 3 个字）在词典里匹配，由模型按上文挑出前 k 个（默认 10）。返回 `{ {w = 词, s = 模型分, r = 词频名次}, … }, 匹配到的词数`，按模型分降序；不生成时返回 `nil, 原因` | 同 `score` |
| `score_gen(上文, 候选表, 输入串, k, 模式)` | 第一阶段的打分与生成合成一次请求，共用第一阶段时限 `budget_ms`。模式 `"both"`（默认）把两者一起排队，打分当场失败时不生成。模式 `"gen_first"` 先生成，生成成功才打分。返回一张表：`ok`、`rank`（同 `score` 的返回值）或 `why`，`gen_ok`、`gen`、`gen_n`（同 `generate` 的两个返回值）或 `gen_why`。没有尝试的一项，原因为 `not_tried`。Android 客户端连到版本 4 以前的守护进程时，改为依次发送打分与生成请求 | 同 `score` |
| `get_scores()` | 最近一次成功打分的“候选 → 分数”表，分数为各字对数概率之和 | 立即返回 |
| `prepare(上文)` | 请求预解码，不阻塞。返回 `true` 表示已排上；模型未就绪时触发加载并返回 `false` | 进程内立即返回；客户端 50 ms |
| `is_ready()` | 模型是否就绪 | 进程内立即返回；客户端 50 ms，结果缓存 300 ms |
| `status()` | JSON 字符串，含 `"student":true`、状态与统计（新增统计字段） | 进程内立即返回；客户端 150 ms |
| `touch()` | 刷新“最近使用”时间（空闲卸载用） | 客户端 40 ms，1.5 秒最多一次 |
| `match_code(模式, 编码)` | 全串正则匹配；空模式恒为真，非法模式回退 `.{4}` | 立即返回 |
| `now_ms()`、`sleep_ms(毫秒)` | 单调时钟；测试用的睡眠（`sleep_ms` 为新增） | |
| `llm_context()`、`kick_context()`、`edit_reset_context()`、`fg_changed()`、`click_happened()` | 光标上文旁路。Windows 和 macOS 读取前台应用的光标前文字，其中 macOS 的 `fg_changed()`、`click_happened()` 恒为 `false`。Android 的客户端库由改版 Trime 写入文字，只有 `llm_context()` 返回内容。其他平台恒为 `nil` 或 `false` | 立即返回 |

`score` 不打分时的原因码：

| 原因 | 含义 | 是否计为跳过 |
|---|---|---|
| `no_context` | 上文不足 2 个字 | 否 |
| `few_candidates` | 候选不足 2 个 | 否 |
| `loading` | 模型正在加载 | 是 |
| `no_model` | 未配置模型、文件缺失或加载失败（同一配置失败后 30 秒内不重试） | 是 |
| `off` | 手动关闭 | 是 |
| `timeout` | 时限内没算完。任务继续算完，结果进缓存，下一次同样的请求直接命中 | 是 |
| `error` | 推理出错，缓存已清空，下次自愈 | 是 |
| `down` | 客户端连不上守护进程 | 是 |

`generate` 另有两个原因码：`no_lexicon`（没有配置 `lexicon_dir`/`gen_beam`，或词典索引还在后台加载、加载失败）与 `not_applicable`（输入能完整切成纯音节，即全拼；或字数超出 2 到 3）。只匹配到一个词时也生成。客户端遇到不支持生成的旧版守护进程时返回 `unsupported`。

旧核心在上文不足 2 个字时返回不带原因的 `nil`，守护进程把它计入跳过。新核心给出原因 `no_context`，统计里单列。

### 属性

可写属性通过 `__index`、`__newindex` 访问，不能预先写入模块表。

| 属性 | 含义 |
|---|---|
| `model_path` | 模型文件。未设置 `student_vocab` 时按同名规则找词表（`suzu.gguf` → `suzu.vocab.txt`） |
| `student_vocab` | 词表文件 |
| `student_ctx` | 上文最多取最后几个字，默认 30 |
| `n_threads` | 推理线程数，默认 4，不超过核数减一 |
| `n_seq_max` | 旧口径：候选上限为 `n_seq_max - 1`，默认 12 |
| `idle_unload_sec` | 空闲多少秒后卸载模型，0 为不卸载（默认） |
| `use_repack` | llama.cpp 的 CPU 权重重排，加载前设置才生效 |
| `log_dir` | 日志目录，日志文件为 `rime_llm_log.txt` |
| `budget_ms`、`sync_budget_ms` | 新增：两种打分请求的时限 |
| `lexicon_dir` | 候选生成的词典目录（雾凇的 `cn_dicts`）；空为不生成。从一个目录换成另一个目录只重读词典索引，不重载模型，切换期间候选生成返回 `no_lexicon`。再次设成同一个目录时，核对词典文件（含旁边 `suzu_addons/` 里的附加词库）的清单、大小与修改时间，有变化才重读，重读期间继续用旧索引。守护进程没有这个属性，客户端用 `set_lexicon(目录名)` 指定 rime 目录下的子目录。词典索引在模型就绪后由单独的线程加载，打分不必等它；主机上 36.7 万词约 0.5 秒，常驻内存约多 17 MB |
| `gen_beam` | 候选生成每层最多展开的节点数（两字词即展开的首字数）；0 为不生成。序列池按它的 2 倍预留 |
| `max_ctx`、`min_tokens`、`n_ctx` | 旧脚本会设置的属性。赋值被接受并忽略，读取得到 `nil` |

守护进程模式下，客户端另有 `set_enabled(开关)`、`screen_off(熄屏)`、`connected()`、`port` 属性，`backend` 为 `"daemon-client"`；进程内模块的 `backend` 为 `"inproc"`。

## 构建

依赖两份第三方源码。默认位置按顺序查找：环境变量 `IME_DEPS`、`~/Dev/ime-deps`、仓库旁边的 `rime-llm-mac-port/`（旧布局）。可用 `-DSUZU_DEPS_ROOT=` 整体指定，或用 `-DSUZU_LLAMA_DIR=`、`-DSUZU_LUA_DIR=` 分别指定：

```
~/Dev/ime-deps/
  llama.cpp/            llama.cpp，固定在标签 b11632
  deps/lua-5.4.6/src/   Lua 5.4.6 源码（sha256 7d5ea1b9cb6aa0b59ca3dde1c6adcb57ef83a1ba8e5432c0ecd06bf439b3ad88）
```

获取方式：

```bash
git clone --depth 1 --branch b11632 https://github.com/ggml-org/llama.cpp.git ~/Dev/ime-deps/llama.cpp
curl -LO https://www.lua.org/ftp/lua-5.4.6.tar.gz && mkdir -p ~/Dev/ime-deps/deps && tar xf lua-5.4.6.tar.gz -C ~/Dev/ime-deps/deps/
```

CMake 选项：

| 选项 | 默认 | 作用 |
|---|---|---|
| `SUZU_BUILD_LUA_MODULE` | ON | 进程内模块 `rime_llm.so`（Windows 为 `rime_llm.dll`） |
| `SUZU_BUILD_DAEMON` | Linux 与 Android 上 ON | 守护进程 `rimellmd` 与客户端 `client/librime_llm.so` |
| `SUZU_BUILD_LUA_CLIENT` | ON | 构建 Lua 版客户端 `librime_llm.so`。Android 的 APK 不再用它，`build_apk.sh` 设为 OFF |
| `SUZU_BUILD_TOOLS` | OFF | `suzu_bench` 与测试用的 Lua 解释器 `lua54` |
| `SUZU_LUA_HOST_LIB` | 空 | 构建 Lua 版客户端时：提供 `lua_*` 符号的宿主库 |
| `SUZU_REPACK` | OFF | 默认打开 CPU 权重重排 |
| `SUZU_TEST_HOOKS` | OFF | 测量用：按环境变量 `SUZU_SLOWDOWN` 的倍数拉长每次解码，发布构建不要打开 |

### Linux（测试与测量）

```bash
cmake -G Ninja -S core -B core/build -DSUZU_BUILD_TOOLS=ON
cmake --build core/build
tests/run_all.sh core/build <suzu.gguf> <suzu.vocab.txt>
```

### macOS（鼠须管）

依赖 Xcode 命令行工具、CMake 与 Ninja。产物为 arm64 的 Mach-O bundle，`lua_*` 符号在运行时由鼠须管的 `librime-lua.dylib` 提供：

```bash
cmake -G Ninja -S core -B core/build
cmake --build core/build --target rime_llm
macos/squirrel/install_llm.sh core/build/rime_llm.so <suzu.gguf> <suzu.vocab.txt>
```

指令集基线固定为 M1（`armv8.4-a+dotprod+fp16`），不用 `-mcpu=native`，这样在新芯片上编出的模块也能在 M1 上运行。在 M1 Pro 上与 `-mcpu=native` 对比，延迟没有差别。

安装脚本先删除旧的 `.so` 再复制并重新签名。原地覆盖会让 macOS 缓存的代码签名失效，鼠须管加载时会被系统终止，原因见 [macos/README.md](../macos/README.md)。

### Windows（小狼毫）

在“x64 Native Tools Command Prompt for VS 2022”中执行（`clang-cl` 需在 PATH 中，来自 LLVM 或 VS 的“C++ Clang tools”组件）：

```bat
cmake -G Ninja -S core -B core\build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
cmake --build core\build --target rime_llm
```

Windows 上的推理核心用 clang-cl 编译，仍使用 MSVC 的头文件、运行库与链接器。用 MSVC（cl.exe）编出的 ggml CPU 内核约慢一倍：Ryzen 7 9700X 上 PG100 每题 10 个候选、6 线程打分的 P50 为 7.3 ms，clang-cl 为 3.8 ms，逐题打分首选一致。CMake 检测到 cl.exe 时会给出警告。

产物为 `core\build\rime_llm.dll`。小狼毫不导出 `lua_*`，因此与原项目做法相同，Lua 源码编进 DLL。光标上文读取的代码在 `platform/windows/ctxlink_win.cpp`，移自原项目。Lua 脚本已切换为与 macOS、Android 共用的 `ai_rerank_*` 系列（原项目的 `llm_filter.lua`、`llm_processor.lua` 及 [windows/weasel/rime-llm-rerank-windows.patch](../windows/weasel/rime-llm-rerank-windows.patch) 仅保留作回退）。

指令集基线固定为 AVX2，另启用 FMA、F16C，关闭 AVX-512，不使用 `GGML_NATIVE`。在支持 AVX-512 的 CPU 上，`GGML_NATIVE` 构建的 DLL 会包含 AVX-512 指令。若在不支持的 CPU 上加载，小狼毫服务进程会立即崩溃，导致新打开的窗口无响应。

AVX2 覆盖约 2013 年以后的 Intel 与 2015 年以后的 AMD CPU，在 Ryzen 9700X 上比 `GGML_NATIVE` 慢 3% 到 6%。发布前可用 `dumpbin /disasm rime_llm.dll | findstr zmm` 检查，不应有输出。

### Android（同文输入法）

依赖 Android NDK r28c（`28.2.13676358`）。完整的 APK 构建由 [android/trime/build_apk.sh](../android/trime/build_apk.sh) 完成。客户端 `client/` 与业务层由 Trime 的 Gradle 编进 `librime_jni.so`，这里只编守护进程与应用内推理服务：

```bash
cmake -G Ninja -S core -B build_android \
  -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30 \
  -DSUZU_BUILD_LUA_MODULE=OFF -DSUZU_BUILD_LUA_CLIENT=OFF
cmake --build build_android --target rimellmd rimellm_service
```

交叉编译默认使用 `armv8.2-a+dotprod+fp16`（约 2018 年以后的 arm64 芯片），可用 `-DSUZU_ANDROID_ARM_ARCH=...` 修改。不加 i8mm：没有 i8mm 的手机（约 2022 年以前的芯片）运行带 i8mm 的守护进程会直接崩溃，而在骁龙 8 Gen 2 上实测，带不带 i8mm 打分延迟没有可见差别。守护进程的命令行参数、令牌文件与状态文件的旧字段与旧版相同，改版 Trime 的启动脚本与 AI 徽标无需改动。

## 发布

1. 用发布配置构建（`SUZU_TEST_HOOKS` 保持 OFF）。
2. 在 Linux 或 macOS 上跑 `tests/run_all.sh`，结果须为 `ALL OK`，其中留出集首选一致率不低于 99.9%（基准基于 Suzu-2.4，使用其他权重时跳过该项）。
3. macOS：`macos/squirrel/install_llm.sh` 安装后重启鼠须管，用 `status()` 确认 `"state":"ready"`。
4. Android：`android/trime/build_apk.sh` 出包并安装，点 AI 徽标启动守护进程，长按徽标确认在线；`ai_status.json` 的 `engine` 与 `client` 两个对象记录新核心的统计。
5. Windows：按上一节构建并实测。
6. 配置仓库 rime-suzu 用 `tools/sync_core.sh` 同步 `rime/lua/`。
