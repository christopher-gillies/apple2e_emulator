"""Checks of the emulator itself. Run with ./a2 test"""
import tempfile, unittest
from pathlib import Path
from a2 import Apple2, A2Error, HERE, _real_rom, merlin_to_ca65

ROMS = ["builtin"] + (["real"] if _real_rom("6502") else [])


def prog(text, **kw):
    with tempfile.TemporaryDirectory() as d:
        p = Path(d) / "t.s"
        p.write_text(text)
        return Apple2.program(p, **kw)


class OnEveryMachine(unittest.TestCase):
    """The same behaviour is expected from Apple's ROMs and the built-in one."""

    def each(self):
        for rom in ROMS:
            for cpu in ("6502", "65c02"):
                with self.subTest(rom=rom, cpu=cpu):
                    yield {"rom": rom, "cpu": cpu}

    def test_examples(self):
        for kw in self.each():
            m = Apple2.program(HERE / "examples/hello.s", **kw)
            self.assertEqual(m.run(), "exit")
            self.assertEqual(m.lines()[1].strip(), "HELLO, APPLE IIE")
            m = Apple2.program(HERE / "examples/bars.s", **kw)
            m.run_to("WAITKEY")
            self.assertEqual((m.s.text, m.s.hires, m.peek(0x2008)), (0, 1, 0x2A))
            m.type(" ")
            self.assertEqual(m.run(), "exit")
            self.assertEqual(m.s.text, 1)

    def test_text_routines(self):
        for kw in self.each():
            m = Apple2(**kw)
            m.call(0xFC58)
            m.call(0xFDDA, a=0x3F)
            m.call(0xFDED, a=0x8D)
            m.call(0xFE80)
            m.call(0xFDED, a=0xC1)
            m.call(0xFE84)
            self.assertEqual(m.screen(), "3F\nA")
            self.assertEqual(m.peek(0x480), 0x01)           # inverse A
            m.poke(0x24, 5)
            m.call(0xFB5B, a=23)                            # bottom line, then scroll
            m.call(0xFDED, a=0xDA)
            m.call(0xFD8E)
            self.assertEqual(m.lines()[22][5], "Z")
            self.assertEqual(m.lines()[0][0], "A")
            self.assertEqual((m.peek(0x24), m.peek(0x25)), (0, 23))

    def test_wait_timing(self):
        for kw in self.each():
            m = Apple2(**kw)
            for a in (1, 10, 0x40, 0xFF):
                self.assertEqual(m.call(0xFCA8, a=a), (26 + 27 * a + 5 * a * a) // 2 + 0)

    def test_getln(self):
        for kw in self.each():
            m = prog(" .org $6000\n lda #$BE\n sta $33\n jsr $FD6A\n stx $300\n rts\n", **kw)
            m.type("CATS{LEFT}\n")
            self.assertEqual(m.run(), "exit")
            self.assertEqual((m.peek(0x300), m.peek(0x200, 4)), (3, b"\xc3\xc1\xd4\x8d"))

    def test_lores(self):
        for kw in self.each():
            m = Apple2(**kw)
            m.call(0xFB40)
            m.call(0xF864, a=9)
            m.poke(0x2C, 12)
            m.call(0xF819, a=5, y=10)                       # HLINE 10-12 at row 5
            self.assertEqual(m.peek(0x500 + 10, 4), b"\x90\x90\x90\x00")
            m.call(0xF871, a=5, y=11)                       # SCRN
            self.assertEqual(m.s.a, 9)


class Hardware(unittest.TestCase):
    def test_language_card(self):
        m = prog(""" .org $6000
 lda $C08B
 lda $C08B
 lda #$11
 sta $D000
 lda $C083
 lda $C083
 lda #$22
 sta $D000
 lda $C08B
 lda $D000
 sta $300
 lda $C083
 lda $D000
 sta $301
 lda $C08A
 rts
""")
        self.assertEqual(m.run(), "exit")
        self.assertEqual(m.peek(0x300, 2), b"\x11\x22")

    def test_aux_memory_and_80_columns(self):
        m = prog(""" .org $6000
 sta $C001
 sta $C00D
 sta $C055
 lda #$C1
 sta $400
 sta $C054
 lda #$C2
 sta $400
 rts
""")
        self.assertEqual(m.run(), "exit")
        self.assertEqual((m.aux(0x400), m.peek(0x400)), (b"\xc1", 0xC2))
        self.assertTrue(m.lines()[0].startswith("AB"))

    def test_paddle_speaker_vbl(self):
        m = Apple2()
        for v in (0, 100, 255):
            m.s.paddle[0] = v
            m.call(0xFB1E, x=0)
            self.assertAlmostEqual(m.s.y, v, delta=2)
        n = m.s.speaker_count
        m.call(0xFBDD)
        self.assertEqual(m.s.speaker_count - n, 192)
        t = m.speaker()[-20:]
        self.assertAlmostEqual(1020484 / (t[-1] - t[-3]), 933, delta=30)
        m = prog(" .org $6000\nw1: bit $C019\n bmi w1\nw2: bit $C019\n bpl w2\n rts\n")
        self.assertEqual(m.run(), "exit")
        self.assertLess(m.s.cycles % 17030, 40)

    def test_serial_overrun_is_noticed(self):
        m = prog(" .org $6000\n lda #1\n sta $C098\n sta $C098\n rts\n")
        m.run()
        self.assertEqual((m.serial_out(), m.s.tx_overruns), (b"\x01", 1))


class Problems(unittest.TestCase):
    def test_reported(self):
        for src, stop, text in (
                ("start: brk\n", "brk", "BRK at start"),
                ("start: .byte $1A\n", "illegal", "illegal opcode $1A"),
                ("start: jsr $BF00\n .byte $C8\n .word 0\n", "mli", "ProDOS call $C8 from start"),
                ("start: jmp start\n", "hang", "endless loop at start"),
                ("start: jmp $C41C\n", "running", ""),
                ("start: jsr $C480\n", "mousereg", "needs X=$C4")):
            m = prog(" .org $6000\n" + src)
            self.assertEqual(m.run(100000) if stop != "running" else "running", stop)
            self.assertIn(text, m.why())
        m = prog(" .org $6000\nstart: jsr $FECD\n", rom="builtin")
        m.run()
        self.assertIn("ROM routine the built-in ROM lacks: $FECD, from start", m.why())

    def test_assembler_errors_name_the_line(self):
        for src in (" .org $6000\n nop\n lda #300\n", " ORG $6000\n NOP\n LDA #300\n", " ORG $6000\n NOP\n MACX 5\n"):
            with self.assertRaisesRegex(A2Error, r"3"):
                prog(src)


class Merlin(unittest.TestCase):
    def test_data(self):
        m = prog("""* comment
VAL EQU $12
 ORG $6000
START RTS ; done
 ASC "AB",8D
 ASC 'AB'
 DCI 'AB'
 INV "AB"
 STR 'ABC'
 HEX 01,02FF
 DFB VAL,>START,#'A'
 DA START
 DS 2
 ASC "A;B C"
 LSR ; shift it
""")
        self.assertEqual(m.peek(0x6001, m.size - 1), bytes.fromhex(
            "C1C28D 4142 41C2 0102 03414243 0102FF 126041 0060 0000 C1BBC2A0C3 4A"))

    def test_local_and_variable_labels(self):
        m = prog(""" ORG $6000
A1 LDX #3
]LP DEX
 BNE ]LP
 LDY #3
]LP DEY
 BNE ]LP
 BEQ :X
 BRK
:X RTS
B1 BRK
:X RTS
""")
        self.assertEqual(m.run(), "exit")

    def test_mixed_precedence_is_refused(self):
        with self.assertRaisesRegex(A2Error, "line 1.*left to right"):
            merlin_to_ca65(" LDA #A+1*2\n")


if __name__ == "__main__":
    unittest.main()
