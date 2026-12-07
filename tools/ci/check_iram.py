"""Fails when a package's IRAM grows more than its plan allows (panel-control-web E1, T0).

  check_iram.py --size reports/size.txt --base 119267 --max-growth 128

Reads the "IRAM" row of `idf.py size` (used bytes, the first number). Exit 0 within base + max-growth, 1 above
it or when the row is missing.
"""
import argparse
import re
import sys
from pathlib import Path

# The row "│ IRAM │ <used> │ …": the name alone in its cell, then one whole integer (no "119,267" read as 119).
_ROW = re.compile(r"^\W*IRAM\s*│\s*(\d+)\s*│", re.MULTILINE)


def iram_used(text: str):
    m = _ROW.search(text)
    return int(m.group(1)) if m else None


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--size", required=True, type=Path)
    ap.add_argument("--base", required=True, type=int)
    ap.add_argument("--max-growth", required=True, type=int)
    a = ap.parse_args(argv)
    used = iram_used(a.size.read_text(encoding="utf-8", errors="replace"))
    if used is None:
        print(f"FALLO IRAM: no hay fila IRAM en {a.size}")
        return 1
    limit = a.base + a.max_growth
    growth = used - a.base
    verdict = "OK   " if used <= limit else "FALLO"
    print(f"{verdict} IRAM: {used} B usados, base {a.base}, crecimiento {growth:+d} B, maximo +{a.max_growth} B")
    return 0 if used <= limit else 1


if __name__ == "__main__":
    sys.exit(main())
