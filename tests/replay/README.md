# Suzu Input Core 无 UI 确定性回放测试（`tests/replay`）

本目录提供无 UI 的命令行回放工具 `suzu_replay` 与对照验证脚本 `run_replay_baseline.py`，直接通过 `input-core/include/suzu_core.h` 窄 C ABI 驱动 `libsuzu_input_core.dylib`。

## 构建

```bash
cmake -G Ninja -S input-core -B tmp/build-input-core
cmake --build tmp/build-input-core --target suzu_replay
```

## 运行全链路对照与基线回放

```bash
python3 tests/replay/run_replay_baseline.py \
  --replay-bin tmp/build-input-core/suzu_replay \
  --corpus-limit 80 \
  --key-interval-ms 5
```

脚本会在 `tmp/replay-verify/` 中建立两份隔离的用户目录（不改动 `~/Library/Rime`），依次验证：

1. **同上文对等对比**：Suzu Input Core（共用 `suzu::shared_engine()`）与现役 `~/Library/Rime/lua/rime_llm.so` 逐键比对全拼、AI 重排、AI 简拼生成、二段选词与用户词频学习。
2. **宿主上文推入与 `ime-26` 语料延迟基线**：复用 `tests/parity/data/cases.tsv`，经 `suzu_session_set_host_context` 推入上文，输出全按键与收尾触发键的 P50 / P95 / P99 / max 耗时。
