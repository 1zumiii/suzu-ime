# Suzu Input Core 无 UI 确定性回放测试

本目录提供无 UI 的命令行回放工具 `suzu_replay` 与冒烟对照脚本 `smoke.py`，直接通过 `input-core/include/suzu_core.h` 窄 C ABI 驱动 `libsuzu_input_core.dylib`。

## 构建

```bash
cmake -G Ninja -S input-core -B tmp/build-input-core
cmake --build tmp/build-input-core --target suzu_replay
```

## 冒烟对照（改代码前后各跑一次，几秒出结果）

```bash
python3 input-core/tests/replay/smoke.py --replay tmp/build-input-core/suzu_replay \
  --shared <SharedSupport 目录> --work tmp/smoke --out tmp/smoke/after.jsonl --compare tmp/smoke/before.jsonl
```

- `suzu_replay --fast`：模型请求都等到算完（环境变量 `SUZU_SYNC_AI`），不按按键间隔等待。只做功能对照，不能测延迟。
- 部署结果按词库文件缓存在 `--work/deploy-cache/`，只改方案时 Rime 增量重编方案。
- `--no-ai` 一档在负载下也逐条一致，用来做严格对照；开 AI 的一档要串行跑，“只有第 2 名以后不同”不算失败，个别首选不同先重跑一次再下结论。
