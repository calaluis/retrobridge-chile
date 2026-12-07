"""panel-control-web E1, T0: the CI fails when the menu-sio IRAM grows more than the plan allows.

The base is the menu-sio IRAM of E0 (873ab4a, plan panel-control-web-e1 §3): 119 267 bytes of 131 072. The check
reads the "IRAM" row of `idf.py size` (reports/size.txt) and fails above base + tolerance, or when the row is
missing: a check that cannot find its number must not pass.
"""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "ci"))

import check_iram  # noqa: E402

ROW = "│ IRAM                  │       {used} │    90.99 │          11805 │        131072 │"
TEXT = "retrobridge.bin binary size 0x12e6f0 bytes.\n│ DRAM │ 115507 │\n" + ROW + "\n│    .text │ 118239 │\n"


def size_file(text: str) -> Path:
    d = Path(tempfile.mkdtemp())
    p = d / "size.txt"
    p.write_text(text, encoding="utf-8")
    return p


class IramUsedTest(unittest.TestCase):
    def test_it_reads_the_iram_row_not_its_text_subsection(self):
        self.assertEqual(check_iram.iram_used(TEXT.format(used=119267)), 119267)

    def test_a_size_without_the_row_gives_none(self):
        self.assertIsNone(check_iram.iram_used("│ DRAM │ 115507 │\n"))


class MainTest(unittest.TestCase):
    def run_main(self, used: int) -> int:
        p = size_file(TEXT.format(used=used))
        return check_iram.main(["--size", str(p), "--base", "119267", "--max-growth", "128"])

    def test_the_base_passes(self):
        self.assertEqual(self.run_main(119267), 0)

    def test_growth_within_the_tolerance_passes(self):
        self.assertEqual(self.run_main(119267 + 128), 0)

    def test_growth_over_the_tolerance_fails(self):
        self.assertEqual(self.run_main(119267 + 129), 1)

    def test_a_missing_row_fails(self):
        p = size_file("│ DRAM │ 115507 │\n")
        self.assertEqual(check_iram.main(["--size", str(p), "--base", "119267", "--max-growth", "128"]), 1)


if __name__ == "__main__":
    unittest.main()
