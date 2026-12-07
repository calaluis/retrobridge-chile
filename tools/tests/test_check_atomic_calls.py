"""Self-tests for tools/ci/check_atomic_calls.py, on synthetic objdump listings.

Run with: python -m unittest discover -s tools/tests
"""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "ci"))

import check_atomic_calls as cac  # noqa: E402

# Excerpts of the real listing from CI (run 45413310899, ESP-IDF 6.1, xtensa-esp32-elf, -Og).
PLAIN = """
00000000 <rb::host::DataInHandover::request(rb::host::HandoverRequest)>:
   0:	004136        	entry	a1, 32
  20:	208830        	or	a8, a8, a3
  23:	0020c0        	memw
  26:	0289      	s32i.n	a8, a2, 0
  2a:	0020c0        	memw
  2d:	f01d      	retw.n

00000000 <rb::host::DataInHandover::ackFor(unsigned long, rb::host::HandoverAck&) const>:
   0:	004136        	entry	a1, 32
   3:	0020c0        	memw
   6:	1288      	l32i.n	a8, a2, 4
   8:	0020c0        	memw
  2a:	f01d      	retw.n

00000000 <rb::host::DataInHandover::pending() const>:
   0:	006136        	entry	a1, 48
   3:	0020c0        	memw
   6:	0238      	l32i.n	a3, a2, 0
   8:	0020c0        	memw
  2b:	f01d      	retw.n

00000000 <rb::host::DataInHandover::confirm(unsigned long, rb::host::HandoverAck)>:
   0:	004136        	entry	a1, 32
   c:	0020c0        	memw
   f:	1239      	s32i.n	a3, a2, 4
  11:	0020c0        	memw
  14:	f01d      	retw.n
"""

LIBATOMIC = """
00000000 <rb_probe_load()>:
   0:	004136        	entry	a1, 32
   3:	000081        	l32r	a8, fffc0004 <rb_probe_load()+0xfffc0004>
			3: R_XTENSA_SLOT0_OP	.literal+0x4
   6:	0008e0        	callx8	a8
			6: R_XTENSA_ASM_EXPAND	__atomic_load_8
"""

CRITICAL = """
   9:	000081        	l32r	a8, 0 <foo>
			9: R_XTENSA_SLOT0_OP	vPortEnterCritical
"""


class LockCalls(unittest.TestCase):
    def test_plain_loads_and_stores_pass(self):
        self.assertEqual(cac.lock_calls(PLAIN), [])

    def test_a_libatomic_call_fails(self):
        calls = cac.lock_calls(LIBATOMIC)
        self.assertEqual(len(calls), 1)
        self.assertIn("__atomic_load_8", calls[0])

    def test_a_critical_section_fails(self):
        self.assertEqual(len(cac.lock_calls(CRITICAL)), 1)

    def test_a_symbol_that_only_contains_atomic_passes(self):
        # Our own names (std::atomic in a demangled signature) are not calls into libatomic.
        listing = "0 <rb::host::f(std::atomic<unsigned long>&)>:\n   0:\tl32i.n\ta8, a2, 0\n"
        self.assertEqual(cac.lock_calls(listing), [])

    def test_the_plain_accesses_are_counted(self):
        self.assertEqual(cac.plain_accesses(PLAIN), {"memw": 8, "s32i.n": 2, "l32i.n": 2})


class RequiredAccesses(unittest.TestCase):
    def test_the_real_listing_has_every_access(self):
        self.assertEqual(cac.missing_accesses(PLAIN), [])

    def test_an_object_without_the_functions_fails(self):
        # Review of PR #100: no forbidden call in an empty object is not evidence.
        problems = cac.missing_accesses("")
        self.assertEqual(len(problems), 4)

    def test_a_missing_function_fails(self):
        listing = PLAIN.replace("DataInHandover::confirm(", "DataInHandover::other(")
        problems = cac.missing_accesses(listing)
        self.assertEqual(len(problems), 1)
        self.assertIn("confirm", problems[0])

    def test_a_store_without_its_barrier_before_fails(self):
        listing = PLAIN.replace("   c:\t0020c0        \tmemw\n   f:", "   c:\t0020c0        \tnop\n   f:")
        problems = cac.missing_accesses(listing)
        self.assertEqual(len(problems), 1)
        self.assertIn("confirm", problems[0])

    def test_a_load_without_its_barrier_after_fails(self):
        listing = PLAIN.replace("   6:\t0238      \tl32i.n\ta3, a2, 0\n   8:\t0020c0        \tmemw",
                                "   6:\t0238      \tl32i.n\ta3, a2, 0\n   8:\t0020c0        \tnop")
        problems = cac.missing_accesses(listing)
        self.assertEqual(len(problems), 1)
        self.assertIn("pending", problems[0])


# menu-cinta T9a.7: TapeProgress (std::atomic<bool>) in main/cassette_ports.cpp, byte accesses.
PROGRESS = """
00000000 <rb::menusio::ProgressSink::publish(bool)>:
   0:	004136        	entry	a1, 32
   3:	2228      	l32i.n	a2, a2, 4
   5:	0020c0        	memw
   8:	004232        	s8i	a3, a2, 0
   b:	f01d      	retw.n

00000000 <rb::menusio::tapeEnded(rb::host::TapeProgress const&)>:
   0:	004136        	entry	a1, 32
   3:	000222        	l8ui	a2, a2, 0
   6:	0020c0        	memw
   9:	f01d      	retw.n
00000000 <rb::menusio::ProgressSink::position(unsigned long, unsigned long)>:
   0:	004136        	entry	a1, 32
   3:	2228      	l32i.n	a2, a2, 4
   7:	0020c0        	memw
   a:	0429      	s32i.n	a4, a2, 4
   c:	f01d      	retw.n

00000000 <rb::menusio::tapePosition(rb::host::TapeProgress const&)>:
   0:	004136        	entry	a1, 32
   3:	1238      	l32i.n	a3, a2, 4
   8:	0020c0        	memw
   b:	f01d      	retw.n
"""


class ProgressAccesses(unittest.TestCase):
    def test_the_byte_store_and_load_pass(self):
        self.assertEqual(cac.missing_accesses(PROGRESS, cac.PROFILES["progress"]), [])
        self.assertEqual(cac.lock_calls(PROGRESS), [])

    def test_the_handover_profile_does_not_accept_the_progress_object(self):
        self.assertEqual(len(cac.missing_accesses(PROGRESS)), 4)

    def test_a_missing_position_fails(self):
        # panel-control-web E1 T3: the tape position is checked like the end.
        listing = PROGRESS.replace("ProgressSink::position(", "ProgressSink::other(")
        problems = cac.missing_accesses(listing, cac.PROFILES["progress"])
        self.assertEqual(len(problems), 1)
        self.assertIn("position", problems[0])
        listing = PROGRESS.replace("   8:	0020c0        	memw", "   8:	0020c0        	nop")
        problems = cac.missing_accesses(listing, cac.PROFILES["progress"])
        self.assertEqual(len(problems), 1)
        self.assertIn("tapePosition", problems[0])

    def test_the_position_kept_out_of_line_passes_on_its_accessor(self):
        # The menu-sio build of cd13e34: ProgressSink::position() and tapePosition() only call TapeProgress's
        # accessors, emitted out of line; the barrier pattern is there, so the check passes on them.
        out_of_line = PROGRESS.split("00000000 <rb::menusio::ProgressSink::position(")[0] + """
00000000 <rb::menusio::ProgressSink::position(unsigned long, unsigned long)>:
   0:	004136        	entry	a1, 32
   d:	0008e0        	callx8	a8
  10:	f01d      	retw.n

00000000 <rb::host::TapeProgress::publishPosition(unsigned long, unsigned long)>:
   0:	004136        	entry	a1, 32
  12:	0020c0        	memw
  15:	1239      	s32i.n	a3, a2, 4
  1a:	f01d      	retw.n

00000000 <rb::menusio::tapePosition(rb::host::TapeProgress const&)>:
   0:	006136        	entry	a1, 48
   9:	0008e0        	callx8	a8
  17:	f01d      	retw.n

00000000 <rb::host::TapeProgress::position() const>:
   0:	006136        	entry	a1, 48
   6:	1238      	l32i.n	a3, a2, 4
   8:	0020c0        	memw
   b:	f01d      	retw.n
"""
        self.assertEqual(cac.missing_accesses(out_of_line, cac.PROFILES["progress"]), [])
        no_barrier = out_of_line.replace("  12:	0020c0        	memw", "  12:	0020c0        	nop")
        problems = cac.missing_accesses(no_barrier, cac.PROFILES["progress"])
        self.assertEqual(len(problems), 1)
        self.assertIn("position", problems[0])

    def test_a_missing_publish_fails(self):
        listing = PROGRESS.replace("ProgressSink::publish(", "ProgressSink::other(")
        problems = cac.missing_accesses(listing, cac.PROFILES["progress"])
        self.assertEqual(len(problems), 1)
        self.assertIn("publish", problems[0])

    def test_a_byte_store_without_its_barrier_fails(self):
        listing = PROGRESS.replace("   5:\t0020c0        \tmemw", "   5:\t0020c0        \tnop")
        problems = cac.missing_accesses(listing, cac.PROFILES["progress"])
        self.assertEqual(len(problems), 1)
        self.assertIn("publish", problems[0])

    def test_a_byte_load_without_its_barrier_fails(self):
        listing = PROGRESS.replace("   6:\t0020c0        \tmemw", "   6:\t0020c0        \tnop")
        problems = cac.missing_accesses(listing, cac.PROFILES["progress"])
        self.assertEqual(len(problems), 1)
        self.assertIn("tapeEnded", problems[0])

    def test_the_take_diagnostic_profiles_do_not_accept_the_progress_object(self):
        # fix-cinta-data-in-65xe: each new profile names its own functions; another object fails them all.
        self.assertEqual(len(cac.missing_accesses(PROGRESS, cac.PROFILES["probe"])), 2)
        self.assertEqual(len(cac.missing_accesses(PROGRESS, cac.PROFILES["tick"])), 2)

    def test_the_byte_accesses_are_counted(self):
        self.assertEqual(cac.plain_accesses(PROGRESS), {"l32i.n": 3, "memw": 4, "s8i": 1, "l8ui": 1, "s32i.n": 1})


# fix-cinta-data-in-65xe (review PR #124, M1): the issue #125 counters. Synthetic listings in the shape of
# the real ones: the release store is in write() itself, or in the bump() helper when it is not inlined.
UART_WRITE = """
00000000 <rb::esp::EspSioUart::write(rb::core::Span<unsigned char const>)>:
   0:	004136        	entry	a1, 32
  23:	0020c0        	memw
  26:	0289      	s32i.n	a8, a2, 0
  2d:	f01d      	retw.n
"""

UART_BUMP = """
00000000 <rb::esp::(anonymous namespace)::bump(std::atomic<unsigned long>&)>:
   0:	004136        	entry	a1, 32
   3:	0288      	l32i.n	a8, a2, 0
   6:	0020c0        	memw
   9:	0289      	s32i.n	a8, a2, 0
   d:	f01d      	retw.n

00000000 <rb::esp::EspSioUart::write(rb::core::Span<unsigned char const>)>:
   0:	004136        	entry	a1, 32
   6:	0008e0        	callx8	a8
   d:	f01d      	retw.n
"""

MENU_SERVE = """
00000000 <rb::host::MenuSioTransport::serveMenu(rb::app::CommandBytes const&)>:
   0:	004136        	entry	a1, 32
  23:	0020c0        	memw
  26:	0289      	s32i.n	a8, a2, 0
  2d:	f01d      	retw.n
"""


# Issue #126: the FSK cut log. record() publishes with a release store, take() reads with an acquire load.
CUTLOG = """
00000000 <rb::cassette::FskCutLog::record(rb::cassette::FskCutEvent const&)>:
   0:	004136        	entry	a1, 32
  23:	0020c0        	memw
  26:	0289      	s32i.n	a8, a2, 0
  2d:	f01d      	retw.n

00000000 <rb::cassette::FskCutLog::take(rb::cassette::FskCutEvent&, unsigned long&)>:
   0:	004136        	entry	a1, 32
   3:	0288      	l32i.n	a8, a2, 0
   6:	0020c0        	memw
   d:	f01d      	retw.n
"""


class CutLog(unittest.TestCase):
    def test_the_cut_log_passes_with_its_release_store_and_acquire_load(self):
        self.assertEqual(cac.missing_accesses(CUTLOG, cac.PROFILES["cutlog"]), [])

    def test_a_take_without_its_barrier_fails_the_cut_log_profile(self):
        broken = CUTLOG.replace("   6:\t0020c0        \tmemw\n", "")
        self.assertNotEqual(broken, CUTLOG)
        self.assertEqual(len(cac.missing_accesses(broken, cac.PROFILES["cutlog"])), 1)

    def test_another_object_fails_the_cut_log_profile(self):
        self.assertEqual(len(cac.missing_accesses(PROGRESS, cac.PROFILES["cutlog"])), 2)


class IssueCounters(unittest.TestCase):
    def test_the_uart_counters_pass_when_write_stores_with_a_barrier(self):
        self.assertEqual(cac.missing_accesses(UART_WRITE, cac.PROFILES["uart"]), [])

    def test_the_uart_counters_pass_when_the_store_is_in_bump(self):
        self.assertEqual(cac.missing_accesses(UART_BUMP, cac.PROFILES["uart"]), [])

    def test_the_menu_counters_pass_when_serve_menu_stores_with_a_barrier(self):
        self.assertEqual(cac.missing_accesses(MENU_SERVE, cac.PROFILES["menu"]), [])

    def test_a_store_without_its_barrier_fails_the_uart_profile(self):
        broken = UART_WRITE.replace("  23:\t0020c0        \tmemw\n", "")
        self.assertNotEqual(broken, UART_WRITE)
        self.assertEqual(len(cac.missing_accesses(broken, cac.PROFILES["uart"])), 1)

    def test_another_object_fails_the_counter_profiles(self):
        self.assertEqual(len(cac.missing_accesses(PROGRESS, cac.PROFILES["uart"])), 1)
        self.assertEqual(len(cac.missing_accesses(PROGRESS, cac.PROFILES["menu"])), 1)
        self.assertEqual(len(cac.missing_accesses(UART_WRITE, cac.PROFILES["menu"])), 1)

    def test_a_libatomic_call_in_the_counters_object_is_caught(self):
        self.assertTrue(cac.lock_calls(UART_WRITE + LIBATOMIC))


if __name__ == "__main__":
    unittest.main()
