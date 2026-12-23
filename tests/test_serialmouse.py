"""Example of testing a real program: apple2_serial_mouse/serialmouse2.s"""
import unittest
from a2 import Apple2, HERE

SOURCE = HERE.parent / "apple2_serial_mouse/serialmouse2.s"


@unittest.skipUnless(SOURCE.exists(), "serialmouse2.s not found")
class SerialMouse(unittest.TestCase):
    def setUp(self):
        self.m = Apple2.program(SOURCE)
        self.m.run_to("LOOP")

    def sent(self, cycles=200_000):
        self.m.run(cycles)
        return self.m.serial_out()

    def test_quiet_when_nothing_happens(self):
        self.assertEqual(self.sent(), b"")

    def test_keys(self):
        self.m.type("Hi{LEFT}")
        self.assertEqual(self.sent(), b"Hi\x08")

    def test_open_apple_sends_ctrl_marker(self):
        self.m.apples(open=True)
        self.m.type("c")
        self.assertEqual(self.sent(), b"\x1dc")

    def test_mouse_move_is_relative_to_512(self):
        self.m.mouse(5, -3)
        self.assertEqual(self.sent(), bytes([0x1E, 0x05, 0x02, 0xFD, 0x01, 0x20]))
        self.assertEqual(self.sent(), b"")

    def test_click_and_right_click(self):
        self.m.mouse(button=1)
        self.assertEqual(self.sent()[-1] & 0x81, 0x80)
        self.m.mouse(button=0)
        self.assertEqual(self.sent()[-1] & 0x80, 0)
        self.m.apples(open=True)
        self.m.mouse(button=1)
        self.assertEqual(self.sent()[-1] & 0x81, 0x81)

    def test_reset_restarts_it(self):
        self.m.reset()
        self.m.run_to("INIT")

    def test_both_apples_q_quits(self):
        self.m.apples(open=True, solid=True)
        self.m.type("q")
        self.assertEqual(self.m.run(), "exit")

    def test_never_overruns_the_serial_card(self):
        self.m.type("abc")
        self.m.mouse(9, 9)
        self.sent()
        self.assertEqual(self.m.s.tx_overruns, 0)
