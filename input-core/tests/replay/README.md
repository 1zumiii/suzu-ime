# Suzu Input Core 无 UI 确定性回放测试

本目录提供无 UI 的命令行回放工具 `suzu_replay` 与对照验证脚本 `run_replay_baseline.py`，直接通过 `input-core/include/suzu_core.h` 窄 C ABI 驱动 `libsuzu_input_core.dylib`。

## 构建

```bash
cmake -G Ninja -S input-core -B tmp/build-input-core
cmake --build tmp/build-input-core --target suzu_replay
```

## 运行全链路对照与基线回放

```bash
python3 input-core/tests/replay/run_replay_baseline.py \
  --replay-bin tmp/build-input-core/suzu_replay \
  --corpus-limit 80 \
  --key-interval-ms 5
```

脚本会在 `tmp/replay-verify/` 中建立两份隔离的用户目录（不改动 `~/Library/Rime`），依次验证：

1. **同上文对等对比**：Suzu Input Core（共用 `suzu::shared_engine()`）与现役 `~/Library/Rime/lua/rime_llm.so` 逐键比对全拼、AI 重排、AI 简拼生成、二段选词与用户词频学习。
2. **宿主上文推入与 `ime-26` 语料延迟基线**：复用 `tests/parity/data/cases.tsv`，经 `suzu_session_set_host_context` 推入上文，输出全按键与收尾触发键的 P50 / P95 / P99 / max 耗时。

## 冒烟对照（改代码前后各跑一次，几秒出结果）

```bash
python3 input-core/tests/replay/smoke.py --replay tmp/build-input-core/suzu_replay \
  --shared <SharedSupport 目录> --work tmp/smoke --out tmp/smoke/after.jsonl --compare tmp/smoke/before.jsonl
```

- `suzu_replay --fast`：模型请求都等到算完（环境变量 `SUZU_SYNC_AI`），不按按键间隔等待。只做功能对照，不能测延迟。
- 部署结果按词库文件缓存在 `--work/deploy-cache/`，只改方案时 Rime 增量重编方案。
- `--no-ai` 一档在负载下也逐条一致，用来做严格对照；开 AI 的一档要串行跑，“只有第 2 名以后不同”不算失败，个别首选不同先重跑一次再下结论。
