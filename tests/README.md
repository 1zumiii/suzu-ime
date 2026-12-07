# 测试

## 推理核心（需要模型）

推理核心的端到端测试都能在 Linux 或 macOS 主机上运行，不需要真机：

```bash
tests/run_all.sh <core 的构建目录> <suzu.gguf> <suzu.vocab.txt> [--quick]
```

构建目录用 `-DSUZU_BUILD_TOOLS=ON` 构建，须含 `suzu_engine_test` 与 `suzu_parity_cases`。含 `rimellmd` 时一并测试守护进程（守护进程只在 Linux 上构建）。构建方法见 `core/README.md`。

在 M1 Pro 上依次运行约 50 秒，6 核以上并行运行时耗时更短。测试的并行与超时策略如下：

- 引擎测试、留出集对照、守护进程测试三组互不依赖，在 6 核及以上的机器上默认并行，核数更少时依次运行。`--parallel`、`--serial` 可强制指定。引擎测试组里有计时检查，组内始终依次运行。
- 运行前先跑一遍 `suzu_engine_test student`，确认模型可加载，并将路径统一转为绝对路径。模型加载失败时，整个脚本立即中止。核心返回 `no_model` 时，各测试的等待循环也立即退出，避免每项测试都等待 60 秒。
- 空闲卸载类测试的时限用 1 秒；守护进程测试在主机上把监督进程的心跳调为 0.5 秒（`--heartbeat-ms 500 --max-backoff-s 1`），冻结检测由约 22 秒缩短到约 3 秒。

## 业务层、方案工具与管线（不需要模型）

四个独立的 CMake 工程，各自用 `ctest` 跑，CI 在 Linux 上也跑：

```bash
for t in logic addons pipeline client; do
  cmake -G Ninja -S core/$t/tests -B tmp/$t-build && cmake --build tmp/$t-build && ctest --test-dir tmp/$t-build
done
```

`logic/tests` 里的两项差分对照（`suzu_logic_diff`、`suzu_filter_diff`）读 `core/logic/tests/data/` 里冻结的期望结果，这份数据是迁移前 Lua 参考实现的输出。

桌面输入核心（input-core）的测试见 [input-core/README.md](../input-core/README.md)。

## 清单

| 文件 | 内容 | 需要模型 |
|---|---|---|
| `core/tools/engine_test.cpp`（`suzu_engine_test student`） | 加载、几组同音词的排序、粗略耗时，词表外字排到末尾 | 是 |
| `suzu_engine_test gen` | 候选生成：适用范围（全拼不生成）、简拼、混合输入、隔音符、三字词、词频名次、词表外字、换词典目录。束宽足够大时与逐个打分一致。`score_gen` 与分别调用 `score`、`generate` 的结果一致，两种模式的跳过规则，超时后打分结果照样进缓存，共用解码与拆分 | 是 |
| `suzu_engine_test ctx_miss` | 上文未命中的归因：逐一构造预解码命中、准备了另一段上文、近期没有预解码、预解码来晚了、还在排队、被新任务覆盖、准备过但槽位被改写，检查状态里 `ctx_miss` 只有对应的计数加一 | 是 |
| `suzu_engine_test idle` | 空闲卸载、内存归还、透明重载 | 是 |
| `suzu_engine_test race`、`loading`、`reinit`、`toggles`、`exit_wait`、`exit_window` | 卸载与输入交错、加载中输入、引擎销毁后重建、配置反复切换、带着工作线程退出 | 是 |
| `core/tools/ctx_slots_test.cpp`（`suzu_ctx_test`） | 上文缓存的两个槽：两段上文交替、逐次上屏、第一与第二阶段交替、退格、窗口滑动时实际解码的上文字数，以及分数与从头计算一致 | 是 |
| `core/tools/score_gen_test.cpp`（`suzu_sg_test`） | 打分与生成共用一次解码：随机构造前缀大量重叠的上文、原生候选与生成词，核对与分别调用 `score`、`generate` 的结果一致。llama.cpp 的结果随同批的其他序列有微小浮动，分数差容许 0.15，束宽边缘近乎同分时展开到的词可能不同，不一致的不超过 1%。另报两种做法送进模型的字数 | 是 |
| `core/tools/parity_cases.cpp`（`suzu_parity_cases`）、`parity/compare.py`、`parity/data/` | 1293 题留出集逐题打分，与 Suzu-2.4 的基准对照 | 是 |
| `daemon/test_daemon.py` | 守护进程：协议、认证、非法输入、时限、并发、换词典与附加词库变化后重读，合并请求 `U` 与分别请求 `Q`、`W` 的应答逐字相同。`--chaos` 做 kill -9、SIGSTOP、删除模型的恢复测试。`--host` 在本机运行，不加则经 adb 测手机上的守护进程 | 是 |
| `daemon/test_embedded.py` | 应用内推理服务的嵌入入口（`rimellm_embedded`，与 Android 的 JNI 入口走同一个 `run_embedded`）：端口被占时等待而不退出、监听成功后才写令牌、认证与打分、`host` 字段为 `app`、没有监督进程、被杀后不自行重启 | 是 |
| `daemon/test_student.py` | 在手机上另起一个守护进程核对排序与延迟（经 adb） | 是 |
| `core/logic/tests/` | 业务层：重排、统一排序、个人词对、选词统计、输入事件流、上文接入层、中英混输，以及两项差分对照 | 否 |
| `core/addons/tests/` | 方案工具的原生实现，逐个工具单测 | 否 |
| `core/pipeline/tests/` | 管线运行器：惰性拉取、翻页续跑、翻译器插入位置、未启用的过滤器跳过 | 否 |
| `core/client/tests/` | 守护进程客户端（进程内的假守护进程） | 否 |

## 词表外字的处理

对于含词表外字（编码为 `<unk>`）的候选，核心返回无效分（-1e12），业务层把它排到同组末尾。`<unk>` 在训练语料中很常见，单个 `<unk>` 的对数概率远高于任何真实词语。若直接采用该分数，生僻字候选（如“𦜳”“蚍蜉”“噼噼”）会被错误地排到首位。

此规则改变了 1293 题留出集中 8 题的首选，Suzu-2.1 的首选准确率由 92.42% 升到 92.73%。逐题对照的基准按此规则生成。

## 留出集对照

`tests/parity/data/cases.tsv` 有 1293 题，每行为编号、占位列、上文和用 `|` 分隔的同音候选。句子取自模型仓库 Suzu 的 `tests/holdout` 与 `tests/domain`（自编，不含个人数据），候选由雾凇拼音的词典按读音列出。`res_suzu-2.4.tsv` 是 Suzu-2.4（Q8_0）逐题的排序与分数。

`run_all.sh` 先核对模型文件的 sha256 前缀，是 Suzu-2.4 才跑这一项，否则跳过；通过的条件是首选一致率不低于 99.9%。它检查的是核心改动前后打分不变，不是准确率。同一份权重在 macOS 上重复运行、换线程数，结果逐题相同。

换模型版本时重新生成基准，并修改 `run_all.sh` 里的 `PARITY_BASE` 与 `PARITY_SHA`：

```bash
<构建目录>/suzu_parity_cases <suzu.gguf> <suzu.vocab.txt> tests/parity/data/cases.tsv tests/parity/data/res_<版本>.tsv 2
```

环境变量 `SUZU_PARITY_DIR` 可指向另一套题目与基准。
