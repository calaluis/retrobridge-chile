"""The firmware version is the commit (review of PR #136, H2).

firmware_package.py checks that esp_app_desc's version is a prefix of the pinned commit ("versión = commit
fijado"). Since the release tag v1.0.0, ESP-IDF's own `git describe --tags` gives "v1.0.0-N-g<hash>", which
that check rejects. The project CMakeLists.txt therefore sets PROJECT_VER, before project(), from a describe
that ignores every tag and keeps "-dirty": the same short hash as before the tag. The check is not weakened.
"""
import re
import subprocess
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
CMAKE = REPO / "CMakeLists.txt"
DESCRIBE = ["describe", "--always", "--dirty", "--exclude=*"]


def git(*args: str) -> str:
    return subprocess.run(["git", *args], cwd=REPO, capture_output=True, text=True, check=True).stdout.strip()


class ProjectVersionTest(unittest.TestCase):
    def test_project_ver_is_set_before_project_from_a_describe_without_tags(self):
        text = CMAKE.read_text(encoding="utf-8")
        self.assertIn("describe --always --dirty --exclude=*", text)
        set_at = text.find('set(PROJECT_VER "${rb_git_version}")')
        project_at = text.find("project(retrobridge)")
        self.assertTrue(0 <= set_at < project_at, (set_at, project_at))

    def test_that_describe_gives_a_prefix_of_head_even_with_a_release_tag(self):
        version = git(*DESCRIBE)
        head = git("rev-parse", "HEAD")
        short = version[:-len("-dirty")] if version.endswith("-dirty") else version
        self.assertRegex(short, re.compile(r"^[0-9a-f]{7,}$"))
        self.assertTrue(head.startswith(short), (version, head))


if __name__ == "__main__":
    unittest.main()
