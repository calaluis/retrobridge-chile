"""panel-cinta-tiempo (N2, PR #142): the page writes the tape time as m:ss.s, rounded to the tenth first, so a
time just under a minute is 1:00.0, never 0:60.0. Runs the page's own T() with node; skipped without node."""
import json
import re
import shutil
import subprocess
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
PAGE = REPO / "components" / "rb_diag_log" / "src" / "diag_page.cpp"
CASES = {
    0: "0:00.0",
    59949: "0:59.9",
    59950: "1:00.0",
    59960: "1:00.0",
    61000: "1:01.0",
    253948: "4:13.9",
    280500: "4:40.5",
    599999: "10:00.0",
}


class PanelTapeTime(unittest.TestCase):
    def test_minute_carries(self):
        node = shutil.which("node")
        if node is None:
            self.skipTest("node not found")
        found = re.search(r"const T=(m=>.*?),p=el\(\"progress\"\)", PAGE.read_text(encoding="utf-8"))
        self.assertIsNotNone(found, "T() not found in the page")
        script = "const T=%s;console.log(JSON.stringify(%s.map(T)))" % (found.group(1), json.dumps(list(CASES)))
        out = subprocess.run([node, "-e", script], capture_output=True, text=True, check=True).stdout
        self.assertEqual(list(CASES.values()), json.loads(out))


if __name__ == "__main__":
    unittest.main()
