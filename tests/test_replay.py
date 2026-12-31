"""离线回放首位可比性回归。运行 python3 -IB tests/test_replay.py。"""
import io
from pathlib import Path
import sys
import unittest
from contextlib import redirect_stdout
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import replay  # noqa: E402


def record(name, first="小翼", original="小翼"):
    group = [{"t": "小姨", "r": 1}, {"t": "校医", "r": 2}]
    return {"v": 1, "id": name, "input": "xiaoyi", "ft": first, "of": original, "chosen": first,
            "rp": {"uni": 1, "gp1": 1, "n1": "小姨", "nat": [{"t": "小姨"}], "g": group}}


def run(records, *options):
    output = io.StringIO()
    with patch.object(sys, "argv", ["replay.py", "synthetic", *options]), redirect_stdout(output), \
            patch.object(replay.corpus_io, "read_replay", return_value=records), \
            patch.object(replay.corpus_io, "read_corpus", return_value=([], set())):
        try:
            replay.main()
        except SystemExit as exc:
            return exc.code, output.getvalue()
    return 0, output.getvalue()


class ReplayHeadTest(unittest.TestCase):
    def test_oov_slots(self):
        r = record("slots")
        g = [{"t": "没啥", "r": 1, "oov": 1}, {"t": "没沙", "r": 2, "s": -12},
             {"t": "没傻", "r": 3, "s": -3}]
        r["rp"].update(hn=5, g=g)
        self.assertEqual(replay.evaluate(r, {}, None), ("没啥", True))
        g[0], g[1] = g[1], g[0]
        self.assertEqual(replay.evaluate(r, {}, None), ("没傻", True))
        r["rp"]["gp1"] = 2
        self.assertEqual(replay.evaluate(r, {}, None), ("小姨", True))


    def test_legacy_pin_excluded_from_rate(self):
        pin = record("pin")
        dup = record("dup")
        dup["rp"]["nat"].append({"t": "小翼"})  # 原生同文在打分组以外
        normal = record("normal", "小姨", "小姨")
        code, out = run([pin, dup, normal])
        self.assertEqual(code, 0)
        self.assertIn("不可比较 2 条，可比较 1 条，自检不一致 0 条", out)
        self.assertRegex(out, r"当时配置\s+100\.0%")
        self.assertNotIn("首位命中率", run([pin])[1])

    def test_ambiguous_text_requires_explicit_pin(self):
        same = record("same", "校医", "校医")
        self.assertEqual(run([same], "--check")[0], 1)
        same["rp"]["pinned"] = 1
        self.assertIn("不可比较 1 条", run([same], "--check")[1])

    def test_preserve_real_mismatches(self):
        mapped = record("mapped")
        mapped["rp"]["pinned"] = 0
        records = [mapped, record("within", "校医", "小姨"), record("outside", "小翼", "小姨")]
        code, out = run(records, "--check")
        self.assertEqual(code, 1)
        self.assertIn("不可比较 0 条，可比较 3 条，自检不一致 3 条", out)

    def test_stage_two_and_other_slots_are_comparable(self):
        stage2 = record("stage2")
        stage2["rp"].update(s2="小翼", s2w1="小姨", s2cmp=0, hn=5)
        for e in stage2["rp"]["g"]:
            e["s"] = -1
        prefix = record("prefix", "小姨", "小姨")
        prefix["rp"]["gp1"] = 2
        prefix["rp"]["g"] = [{"t": "校医", "r": 1}]
        code, out = run([stage2, prefix], "--check")
        self.assertEqual(code, 0)
        self.assertIn("不可比较 0 条，可比较 2 条，自检不一致 0 条", out)


if __name__ == "__main__":
    unittest.main()
