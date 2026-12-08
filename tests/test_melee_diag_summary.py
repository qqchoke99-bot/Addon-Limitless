"""Synthetic BDS console log parsing; no game or third-party dependencies."""
import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "summarize-melee-diag.py"
SPEC = importlib.util.spec_from_file_location("melee_diag_summary", SCRIPT)
SUMMARY = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(SUMMARY)


def target(sequence=7, stage="inner", **fields):
    values = dict(sequence=sequence, tick=100, player=-5, gun="tacz:m870", target=-42,
                  type="minecraft:zombie", stage=stage, r="1.250", degrees="0.000",
                  L="2.250", halfAngle="15.000", los="skipped")
    values.update(fields)
    return "[meleediag] target " + " ".join(f"{k}={v}" for k, v in values.items())


class MeleeSummaryTests(unittest.TestCase):
    def render(self, lines):
        output = []
        SUMMARY.summarize(lines, output.append)
        return "\n".join(output)

    def test_ansi_group_sequence_and_resolve(self):
        text = self.render(["unrelated", "\x1b[32m[INFO] " + target() + "\x1b[0m",
                            target(stage="angle", target=43, degrees="25.500"),
                            "[meleediag] resolve sequence=7 gun=tacz:m870 targets=2 hit=0 damaged=0 overflow=false"])
        self.assertIn("swings=1 malformed=0", text)
        self.assertIn("tacz:m870\t7\t-42\tinner\t1.250\t0.000\t2.250\t15.000", text)
        self.assertIn("贴脸，r<L", text)
        self.assertIn("夹角超半角，检查朝向或眼位", text)
        self.assertIn("aabb=0 inner=1 angle=1 los=0 hit=0", text)

    def test_all_stages_nan_and_guns(self):
        text = self.render([target(sequence=n + 1, stage=stage, gun="tacz:ak47", degrees="nan")
                            for n, stage in enumerate(SUMMARY.STAGES)])
        self.assertIn("swings=5 malformed=0", text)
        self.assertIn("aabb=1 inner=1 angle=1 los=1 hit=1", text)
        self.assertIn("\tnan\t", text)
        self.assertIn("tacz:ak47", text)

    def test_budget_is_not_target_or_failure(self):
        text = self.render([target(), "[meleediag] target budget sequence=7 gun=tacz:m870 limit=8"])
        self.assertIn("目标行已截断", text)
        self.assertIn("inner=1", text)
        self.assertNotIn("inner=2", text)

    def test_empty_resolve_and_missing_resolve(self):
        text = self.render(["[meleediag] resolve sequence=9 gun=tacz:ak47 targets=0 hit=0 damaged=0 overflow=false", target()])
        self.assertIn("tacz:ak47\t9\t-\tno_target_rows", text)
        self.assertIn("resolve sequence=7 missing", text)

    def test_malformed_and_request_sequence_not_grouped(self):
        text = self.render(["[meleediag] request sequence=7 gun=tacz:m870",
                            "[meleediag] target sequence=0", "[meleediag] target sequence=7 stage=bogus",
                            target(r="wrong"), "[meleediag] target budget tick=1", target()])
        self.assertIn("swings=1 malformed=4", text)

    def test_resolve_can_supply_gun_after_target(self):
        line = target().replace("gun=tacz:m870 ", "")
        text = self.render([line, "[meleediag] resolve sequence=7 gun=tacz:m870 targets=1 hit=0 damaged=0"])
        self.assertIn("tacz:m870\t7", text)

    def test_cli_utf8_bom_and_ansi(self):
        with tempfile.TemporaryDirectory(dir=Path(__file__).resolve().parents[1].parent) as directory:
            log = Path(directory) / "console.txt"
            log.write_text("\x1b[32m" + target() + "\x1b[0m\n", encoding="utf-8-sig")
            result = subprocess.run([sys.executable, str(SCRIPT), str(log)], capture_output=True, encoding="utf-8",
                                    env={**__import__("os").environ, "PYTHONIOENCODING": "utf-8"}, check=True)
            self.assertIn("swings=1 malformed=0", result.stdout)
            self.assertIn("贴脸，r<L", result.stdout)


if __name__ == "__main__":
    unittest.main()
