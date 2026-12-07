"""panel-control-web E0: the existing diag-web is on in both menu packages, set once in the shared fragment.

sdkconfig.menu-sio is applied to menu-sio and, before its own fragment, to menu-sio-cinta. The three settings
the diag-web needs live there with the values menu-sio-cinta already had; menu-sio-cinta does not repeat them,
and the bench (sdkconfig.bench-c8, without sdkconfig.menu-sio) does not carry them.
"""
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
DIAG_WEB = {
    "CONFIG_RB_DIAG_WEB": "y",
    "CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE": "3584",
    "CONFIG_LWIP_LOCAL_HOSTNAME": '"retrobridge"',
}


def settings(name: str) -> dict:
    out = {}
    for line in (REPO / name).read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if line and not line.startswith("#") and "=" in line:
            key, value = line.split("=", 1)
            out[key] = value
    return out


class DiagWebSdkconfigTest(unittest.TestCase):
    def test_the_shared_menu_fragment_turns_the_diag_web_on(self):
        menu = settings("sdkconfig.menu-sio")
        for key, value in DIAG_WEB.items():
            self.assertEqual(menu.get(key), value, key)

    def test_the_tape_fragment_does_not_repeat_them(self):
        tape = settings("sdkconfig.menu-sio-cinta")
        self.assertEqual(sorted(set(DIAG_WEB) & set(tape)), [])
        self.assertEqual(tape.get("CONFIG_RB_MENU_SIO_TAPE_OUTPUT"), "y")

    def test_the_bench_does_not_carry_them(self):
        bench = settings("sdkconfig.bench-c8")
        self.assertEqual(sorted(set(DIAG_WEB) & set(bench)), [])


if __name__ == "__main__":
    unittest.main()
