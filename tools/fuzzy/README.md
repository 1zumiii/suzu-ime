# 模糊音离线研究工具

本目录是模糊音研究的离线原型与评测脚本，不接入产品，不改推理策略和模型。研究报告见 Claude Doc“Suzu AI 模糊音研究报告”，本目录的 `results/` 保存了报告引用的原始输出。

## 文件

| 文件 | 作用 |
| --- | --- |
| `rules.py` | 音对规则表、合成扰动、`fuzzy_raw` 的 Python 版、按音对归因的原型 `fuzzy_pairs` |
| `stage_rime.py` | 从 rime-suzu 与 frost 词库包生成 6 个方案变体（base、prod、d6、z6、dext、zext），各用独立的 prism |
| `rime_probe.cpp` | 用 librime 1.18 内部接口逐条输入、取前 N 个候选与耗时，输出 JSONL |
| `make_sets.py` | 合成评测集：全拼、简拼、混拼和按音对扰动的模糊输入 |
| `eval_fuzzy.py` | 恢复率、正常输入误伤、窗口覆盖、延迟；含 λ=0 时 Suzu 统一排序的模拟 |
| `sweep_fp.py` | 扫模糊扣分 fp |
| `noisy_channel.py` | 加词频先验后的扣分（噪声信道）上限估计 |
| `lattice_proto.py` | 在全拼词图上加带代价的模糊边，量规模，并用一元词频代理解码 |
| `local_harness.py` | 本地带上文评测：抽目标词、导出打分请求、按 `rank_unified.cpp` 的公式重算排序 |
| `cpp/rescore_fused.cpp` | `core/tools/rescore.cpp` 的副本，多收模型 B 与权重，用于 Syzygy 组合打分 |

## 复现

librime 须为 1.18.0。在本仓库外编译 librime 后：

```bash
c++ -std=c++17 -O2 -I<librime>/src -I<librime>/build/src -I<librime>/include \
    tools/fuzzy/rime_probe.cpp -L<lib> -lrime -Wl,-rpath,<lib> -o rime_probe
python3 -I tools/fuzzy/stage_rime.py <rime-suzu> <frost 词库包目录> <out> base prod d6 z6 dext zext
python3 -I tools/fuzzy/make_sets.py <frost>/cn_dicts_frost set.jsonl --words 3000 --chars 600 --seed 7
python3 -I -c 'import json;s={};[s.setdefault(json.loads(l)["in"],1) for l in open("set.jsonl")];print("\n".join(s))' > inputs.txt
for v in base prod d6 z6 dext zext; do ./rime_probe <out>/shared <out>/user fz_$v 30 < inputs.txt > out_$v.jsonl; done
python3 -I tools/fuzzy/eval_fuzzy.py <数据目录>
```

带模型分的评测见 `local_harness.py` 开头的说明。`cpp/rescore_fused.cpp` 的编译方法：在 core 的构建目录里按 `suzu_rescore` 的编译命令编译这个文件，链接同样的库。

## 限制

合成集按词频取词，只扰动拼音，没有真实用户的模糊习惯分布。云端没有模型，`results/` 里所有“首选”都不含模型分；模型与 Syzygy 的效果须在本地用 `local_harness.py` 跑。延迟只测了 Rime 一侧，测量机器是云端 x86 容器，不代表手机。
