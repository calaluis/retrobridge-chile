"""panel-control-web E1, T0: the CI fails when the menu-sio IRAM grows more than the plan allows.

The base is the menu-sio IRAM of E0 (873ab4a, plan panel-control-web-e1 §3): 119 267 bytes of 131 072. The check
reads the "IRAM" row of `idf.py size` (reports/size.txt) and fails above base + tolerance, or when the row is
missing: a check that cannot find its number must not pass.
"""
import io
import sys
import tempfile
from contextlib import redirect_stdout
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "ci"))

import check_iram  # noqa: E402

# Rows 13-22 of a real menu-sio size.txt (ESP-IDF 6.1), plus a look-alike DIRAM row before IRAM.
TEXT = """\
│ Flash Code            │       886293 │          │                │               │
│    .text              │       886293 │          │                │               │
│ Flash Data            │       209864 │          │                │               │
│    .rodata            │       209592 │          │                │               │
│ DIRAM                 │       250000 │    50.00 │         250000 │        500000 │
│ IRAM                  │       {used} │    90.99 │          11805 │        131072 │
│    .text              │       118239 │    90.21 │                │               │
│    .vectors           │         1028 │     0.78 │                │               │
│ DRAM                  │       115507 │    63.91 │          65229 │        180736 │
"""
WORKFLOW = Path(__file__).resolve().parents[2] / ".github" / "workflows" / "ci.yml"


def size_file(text: str) -> Path:
    d = Path(tempfile.mkdtemp())
    p = d / "size.txt"
    p.write_text(text, encoding="utf-8")
    return p


class IramUsedTest(unittest.TestCase):
    def test_it_reads_the_iram_row_not_its_text_subsection(self):
        self.assertEqual(check_iram.iram_used(TEXT.format(used=119267)), 119267)

    def test_a_number_with_separators_is_not_read_as_a_smaller_one(self):
        self.assertIsNone(check_iram.iram_used(TEXT.format(used="119,267")))

    def test_a_size_without_the_row_gives_none(self):
        self.assertIsNone(check_iram.iram_used("│ DRAM │ 115507 │\n"))


class MainTest(unittest.TestCase):
    def run_main(self, used: int) -> int:
        p = size_file(TEXT.format(used=used))
        out = io.StringIO()
        with redirect_stdout(out):
            rc = check_iram.main(["--size", str(p), "--base", "119267", "--max-growth", "128"])
        self.output = out.getvalue()
        return rc

    def test_the_base_passes(self):
        self.assertEqual(self.run_main(119267), 0)

    def test_growth_within_the_tolerance_passes(self):
        self.assertEqual(self.run_main(119267 + 128), 0)
        self.assertTrue(self.output.startswith("OK"), self.output)

    def test_growth_over_the_tolerance_fails(self):
        self.assertEqual(self.run_main(119267 + 129), 1)
        self.assertTrue(self.output.startswith("FALLO"), self.output)

    def test_a_missing_row_fails(self):
        p = size_file("│ DRAM │ 115507 │\n")
        self.assertEqual(check_iram.main(["--size", str(p), "--base", "119267", "--max-growth", "128"]), 1)


    def test_a_missing_file_fails(self):
        with self.assertRaises(OSError):
            check_iram.main(["--size", "no-such-size.txt", "--base", "1", "--max-growth", "0"])


class WorkflowTest(unittest.TestCase):
    def test_the_ci_checks_menu_sio_with_the_plan_values(self):
        text = WORKFLOW.read_text(encoding="utf-8")
        self.assertIn("check_iram.py --size reports/size.txt --base 119267 --max-growth 128", text)


if __name__ == "__main__":
    unittest.main()
