# core：推理核心

本目录包含输入法候选重排的推理核心，仅支持 Suzu 模型。macOS 与 Windows 客户端通过 `input-core` 在进程内使用本核心。Android 同文输入法通过守护进程 `rimellmd` 或应用内推理服务调用，客户端 `suzu_client` 编进 Trime 的 `librime_jni.so`。三端共用同一份推理与调度代码，以及 `logic/`、`pipeline/`、`addons/` 里的原生候选管线。

设计说明见 [docs/design/core-design.md](../docs/design/core-design.md)，测量报告见 [docs/design/core-measurements.md](../docs/design/core-measurements.md)。

## 分层

下层不依赖上层。每层一个目录：

| 目录 | 职责 | 线程 |
|---|---|---|
| `model/` | Suzu 推理：字符词表（`vocab`）、候选前缀树（`prefix_tree`）、llama.cpp 封装与上文缓存（`suzu_model`） | 单线程，无锁 |
| `lexicon/` | 候选生成用的词典索引与拼音切分：直接读雾凇的 `cn_dicts/base.dict.yaml`、`ext.dict.yaml`（2 到 3 字、所有字都在词表里的词） | 加载后只读，可多线程查询 |
| `runtime/` | 调度：独占模型的工作线程与带时限的请求（`engine`）、结果缓存、统计、只含数字的日志 | 一个工作线程 |
| `logic/` | 业务层：重排、统一排序、个人词对、最近使用、输入记录、上文接入层 | 调用方线程 |
| `pipeline/` | 候选管线运行器：惰性拉取、翻页续跑、过滤器与翻译器的顺序 | 调用方线程 |
| `addons/` | 方案工具的原生实现（原雾凇等方案的 `lua_*` 组件：农历、计算器、错音提示、置顶候选等） | 调用方线程 |
| `ipc/` | 守护进程与客户端的帧读写和协议说明 | |
| `daemon/` | 守护进程：参数（`options`）、工作进程（`server`）、监督进程（`supervisor`）、状态文件（`status`） | 每连接一个线程 |
| `client/` | 守护进程客户端 `suzu_client`：连接（`connection`）、各 RPC（`client_core`）、推理后端（`daemon_backend`）、JNI 入口 | 调用方线程 |
| `platform/` | 光标上文接口 `ctxlink.h`，桌面端由 `input-core/src/ai/ctxlink_host.cpp` 实现 | |
| `tools/` | 基准与对照工具（`suzu_bench`、`suzu_parity_cases`、`suzu_rescore`）与推理核心的端到端测试 `suzu_engine_test` | |

## 接口

业务层经 `logic/ai_backend.h` 的 `AiBackend` 调用推理核心。桌面端的实现是 `input-core/src/ai/inproc_backend.cpp`，直接调用 `runtime/engine.h` 的 `Engine`。Android 的实现是 `client/daemon_backend.cpp`，经守护进程调用。两者语义相同。

### 请求

| 请求 | 行为 | 最长耗时 |
|---|---|---|
| `score(上文, 候选, 时限)` | 返回每个候选的分数（各字对数概率之和），不打分时返回原因 | 时限。桌面端第一阶段 60 ms，第二阶段 70 ms。Android 客户端为 65 ms 与 90 ms |
| `generate(上文, 输入串, k, 时限)` | 候选生成：按输入串（简拼、或全拼与简拼混合，2 到 3 个字）在词典里匹配，由模型按上文挑出前 k 个，返回词、模型分与词频名次，按模型分降序 | 同 `score` |
| `score_gen(上文, 候选, 输入串, k, 模式, 时限)` | 第一阶段的打分与生成合成一次请求，共用第一阶段时限。模式 `Both` 把两者一起排队，打分当场失败时不生成。模式 `GenFirst` 先生成，生成成功才打分。打分与生成都没命中缓存时共用一次解码 | 同 `score` |
| `prepare(上文)` | 请求预解码，不阻塞。模型未就绪时触发加载 | 立即返回。Android 客户端 50 ms |
| `is_ready()`、`status_fields()` | 模型是否就绪，以及状态与统计（JSON 字段） | 立即返回 |
| `touch()` | 刷新“最近使用”时间（空闲卸载用） | 立即返回 |
| `word_weight(词)` | 词典权重（词频先验），不在索引里返回 -1 | 立即返回 |

不打分时的原因码（`score_reason`）：

| 原因 | 含义 | 是否计为跳过 |
|---|---|---|
| `no_context` | 上文不足 2 个字（6 字以上的整句候选没有上文也打分） | 否 |
| `few_candidates` | 候选不足 2 个 | 否 |
| `loading` | 模型正在加载 | 是 |
| `no_model` | 未配置模型、文件缺失或加载失败（同一配置失败后 30 秒内不重试） | 是 |
| `off` | 手动关闭 | 是 |
| `timeout` | 时限内没算完。任务继续算完，结果进缓存，下一次同样的请求直接命中 | 是 |
| `error` | 推理出错，缓存已清空，下次自愈 | 是 |
| `busy`、`fault` | 熔断器暂停发请求：机器忙，或推理任务疑似无响应 | 是 |
| `down` | Android 客户端连不上守护进程 | 是 |

候选生成另有两个原因码：`no_lexicon`（没有配置词典目录或 `gen_beam`，或词典索引还在后台加载、加载失败）与 `not_applicable`（输入能完整切成纯音节，即全拼，或字数超出 2 到 3）。只匹配到一个词时也生成。

### 配置

`EngineConfig` 的各项，改动后由工作线程按需卸载并重载模型：

| 配置 | 含义 |
|---|---|
| `model_path`、`vocab_path` | 模型与词表文件，必须成对 |
| `context_chars` | 上文最多取最后几个字，默认 96 |
| `n_threads`、`small_batch_threads` | 推理线程数，默认按 CPU 拓扑取大核数（桌面 2 到 6，移动端少一个） |
| `max_candidates` | 每组打分的候选上限，默认 16 |
| `idle_unload_sec` | 空闲多少秒后卸载模型，0 为不卸载（默认） |
| `repack` | llama.cpp 的 CPU 权重重排 |
| `lexicon_dir` | 候选生成的词典目录（雾凇的 `cn_dicts`），空为不生成。换目录只重读词典索引，不重载模型，切换期间候选生成返回 `no_lexicon`。再次设成同一个目录时，核对词典文件（含旁边 `suzu_addons/` 里按 `enabled.txt` 启用的附加词库，不含 `.ref.yaml` 原稿）的清单、大小与修改时间，有变化才重读。词典索引在模型就绪后由单独的线程加载，打分不必等它。主机上 36.7 万词约 0.5 秒，常驻内存约多 17 MB |
| `gen_beam` | 候选生成每层最多展开的节点数（两字词即展开的首字数）；0 为不生成。序列池按它的 2 倍预留 |
| `share_decode` | `score_gen` 的打分与生成共用一次解码，默认开 |

## 构建

依赖 llama.cpp 源码，固定在标签 b11632。默认位置按顺序查找：环境变量 `IME_DEPS`、`~/Dev/ime-deps`。可用 `-DSUZU_DEPS_ROOT=` 整体指定，或用 `-DSUZU_LLAMA_DIR=` 单独指定：

```bash
git clone --depth 1 --branch b11632 https://github.com/ggml-org/llama.cpp.git ~/Dev/ime-deps/llama.cpp
```

Suzu 自研的差分注意力模型（Pleroma 系列）需要改过的 GPT-2 计算图。构建时用 `third_party/llama.cpp/gpt2.cpp` 替换 llama.cpp 的 `src/models/gpt2.cpp`，依赖目录本身不改动；标准 GPT-2 模型的结果不受影响。该文件基于 b11632，llama.cpp 换成其他版本时配置会报错。

CMake 选项：

| 选项 | 默认 | 作用 |
|---|---|---|
| `SUZU_BUILD_DAEMON` | Linux 与 Android 上 ON | 守护进程 `rimellmd`、应用内推理服务与客户端静态库 `suzu_client` |
| `SUZU_BUILD_TOOLS` | OFF | 基准与对照工具，以及端到端测试 `suzu_engine_test` |
| `SUZU_REPACK` | macOS、Android、Windows 上 ON，其余平台 OFF | 设置推理引擎的 CPU 权重重排默认值 |
| `SUZU_ARM_Q8_R8` | macOS 与 Android 上 ON，其余平台 OFF | 启用重排时，ARM 构建可用八列内核计算 Q8_0 矩阵乘，重排结果经本地文件映射缓存 |
| `SUZU_TEST_HOOKS` | OFF | 测量用：按环境变量 `SUZU_SLOWDOWN` 的倍数拉长每次解码，发布构建不要打开 |

桌面端不单独构建本目录：`input-core` 用 `add_subdirectory` 引入，只取静态库，见 [input-core/README.md](../input-core/README.md)。

### Linux 与 macOS（测试与测量）

```bash
cmake -G Ninja -S core -B core/build -DSUZU_BUILD_TOOLS=ON
cmake --build core/build
tests/run_all.sh core/build <suzu.gguf> <suzu.vocab.txt>
```

不需要模型的单测分在 `logic/tests`、`addons/tests`、`pipeline/tests`、`client/tests` 四个独立的 CMake 工程里，用法见 [tests/README.md](../tests/README.md)。

macOS 上的指令集基线固定为 M1（`armv8.4-a+dotprod+fp16`），不用 `-mcpu=native`，这样在新芯片上编出的库也能在 M1 上运行。在 M1 Pro 上与 `-mcpu=native` 对比，延迟没有差别。

macOS 首次加载模型时，会将 R8 重排后的权重写入 `~/Library/Caches/izumiii.suzu.inputmethod.Suzu/r8-v1/`，并以只读方式映射到内存。PG200 和 Sophia 两个模型的缓存共占用约 95 MiB 磁盘空间。缓存只包含重排后的模型权重和校验值，不包含输入内容。删除缓存不会影响原始 GGUF 文件，下次加载时会自动重建。缓存不可用时，推理核心会在内存中重排权重。

沿用旧构建目录时，CMake 会保留原有设置。可用 `-DSUZU_REPACK=ON` 开启重排，或用 `-DSUZU_REPACK=OFF` 关闭重排。如需保留重排并改用 llama.cpp 原有内核，设置 `-DSUZU_REPACK=ON -DSUZU_ARM_Q8_R8=OFF`。

### Windows

Windows 上的推理核心用 clang-cl 编译，仍使用 MSVC 的头文件、运行库与链接器。用 MSVC（cl.exe）编出的 ggml CPU 内核约慢一倍：Ryzen 7 9700X 上 PG100 每题 10 个候选、6 线程打分的 P50 为 7.3 ms，clang-cl 为 3.8 ms，逐题打分首选一致。CMake 检测到 cl.exe 时会给出警告。构建步骤见 [windows/Installer/README.md](../windows/Installer/README.md)。

指令集基线固定为 AVX2，另启用 FMA、F16C，关闭 AVX-512，不使用 `GGML_NATIVE`。在支持 AVX-512 的 CPU 上，`GGML_NATIVE` 构建的 DLL 会包含 AVX-512 指令，在不支持的 CPU 上加载时服务进程会立即崩溃。

AVX2 覆盖约 2013 年以后的 Intel 与 2015 年以后的 AMD CPU，在 Ryzen 9700X 上比 `GGML_NATIVE` 慢 3% 到 6%。发布前可用 `dumpbin /disasm rime_llm.dll | findstr zmm` 检查，不应有输出。

### Android（同文输入法）

依赖 Android NDK r28c（`28.2.13676358`）。完整的 APK 构建由 [android/trime/build_apk.sh](../android/trime/build_apk.sh) 完成。客户端 `client/`、业务层与原生管线由 Trime 的 Gradle 编进 `librime_jni.so`，这里只编守护进程与应用内推理服务：

```bash
cmake -G Ninja -S core -B build_android \
  -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30
cmake --build build_android --target rimellmd rimellm_service
```

交叉编译默认使用 `armv8.2-a+dotprod+fp16`（约 2018 年以后的 arm64 芯片），可用 `-DSUZU_ANDROID_ARM_ARCH=...` 修改。默认不加 i8mm：没有 i8mm 的手机（约 2022 年以前的芯片）运行带 i8mm 的守护进程会直接崩溃。

## 发布

1. 用发布配置构建（`SUZU_TEST_HOOKS` 保持 OFF）。
2. 在 Linux 或 macOS 上跑 `tests/run_all.sh`，结果须为 `ALL OK`，其中留出集首选一致率不低于 99.9%（基准按权重挑选，见 [tests/README.md](../tests/README.md)）。
3. Android：`android/trime/build_apk.sh` 出包并安装，确认 AI 徽标在线。`ai_status.json` 的 `engine` 与 `client` 两个对象记录核心的统计。
4. macOS、Windows：按各自目录的说明打包并实测。
