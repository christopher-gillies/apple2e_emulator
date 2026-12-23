"""Apple IIe emulator for testing assembly code. See README.md.

    from a2 import Apple2
    m = Apple2.program("hello.s"); m.run(); assert "HELLO" in m.screen()
"""
import ctypes as C, os, re, struct, subprocess, zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
BUILD = HERE / "build"
CLOCK = 1020484          # CPU cycles per second
FRAME = 17030            # CPU cycles per video frame
STOPS = ["running", "exit", "norom", "brk", "illegal", "breakpoint", "mli", "hang", "mousereg"]


class A2Error(Exception):
    pass


# ------------------------------------------------------------------ building
def _newer(out, *srcs):
    return not out.exists() or any(s.stat().st_mtime > out.stat().st_mtime for s in srcs)


def _sh(*cmd):
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True)
    if r.returncode:
        raise A2Error((r.stderr or r.stdout).strip())
    return r.stdout


def _lib():
    BUILD.mkdir(exist_ok=True)
    so, src = BUILD / "core.so", HERE / "core.c"
    if _newer(so, src):
        tmp = BUILD / f"core.{os.getpid()}.so"
        _sh("cc", "-O2", "-shared", "-fPIC", "-o", tmp, src)
        tmp.replace(so)
    lib = C.CDLL(str(so))
    lib.a2_size.restype = C.c_size_t
    lib.a2_opname.restype = C.c_char_p
    lib.a2_audio.argtypes = [C.c_void_p, C.c_void_p, C.c_int, C.c_double]
    lib.a2_run.argtypes = [C.c_void_p, C.c_uint64]
    return lib


def _builtin_rom():
    BUILD.mkdir(exist_ok=True)
    out, src, cfg = BUILD / "builtin.rom", HERE / "rom.s", HERE / "rom.cfg"
    if _newer(out, src, cfg):
        _sh("ca65", "-o", BUILD / "rom.o", src)
        _sh("ld65", "-C", cfg, "-o", out, BUILD / "rom.o")
    return out.read_bytes()


def _real_rom(cpu):
    d = HERE / "roms"
    parts = ("apple2e/342-0135-b.64", "apple2e/342-0134-a.64") if cpu == "6502" else \
            ("apple2ee/342-0304-a.e10", "apple2ee/342-0303-a.e8")
    if all((d / p).exists() for p in parts):
        return b"".join((d / p).read_bytes() for p in parts)       # $C000-$FFFF
    return None


# ---------------------------------------------------------- Merlin -> ca65
_IMPLIED = set("""ASL LSR ROL ROR BRK CLC CLD CLI CLV DEX DEY INX INY NOP PHA PHP PHX PHY PLA PLP PLX PLY
RTI RTS SEC SED SEI TAX TAY TSX TXA TXS TYA""".split())
_NOARG = _IMPLIED - {"ASL", "LSR", "ROL", "ROR"}
_IGNORE = set("LST LSTDO TR PAG PAGE SKP AST DAT EXP CYC TTL DSK SAV TYP OBJ USR END KBD DUM_".split())


def is_merlin(text):
    if re.search(r"(?mi)^\s*\.(org|segment|byte|word|proc|include|setcpu|code)\b|^\w+:", text):
        return False
    return bool(re.search(r"(?mi)^(\*|\S*\s+(ORG|EQU|DFB|ASC|DA|HEX)\s)|^\S+\s+=\s", text))


def _split(line):
    """label, opcode, operand -- quote-aware, comment removed."""
    label = ""
    if line[:1] not in (" ", "\t"):
        m = re.match(r"[^\s;]*", line)
        label, line = m.group(), line[m.end():]
    line = line.strip()
    m = re.match(r"[^\s;]*", line)
    op, rest = m.group(), line[m.end():].lstrip()
    out, q = "", None
    for i, ch in enumerate(rest):
        if q:
            q = None if ch == q else q
        elif ch in "\"'" and ch in rest[i + 1:]:
            q = ch
        elif ch.isspace() or ch == ";":
            break
        out += ch
    return label, op, out


def merlin_to_ca65(text):
    """Translate Merlin 8 source line for line (so error line numbers still match)."""
    org, out, gen = 0x8000, [], {}
    code_seen = False

    def expr(s, n):
        def ch(m):
            c = ord(m.group(2)) | (0x80 if m.group(1) == '"' else 0)
            return f"${c:02X}"
        s = re.sub(r"([\"'])(.)\1?", ch, s)
        s = re.sub(r"\](\w+)", lambda m: ref(m.group(1), n), s)
        s = re.sub(r"(?<![\w:]):(\w+)", r"@\1", s)
        s = s.replace("!", "^").replace(".", "|")
        if re.search(r"[\w)][+\-^|&][\w$%@]+[*/]", s):
            raise A2Error(f"line {n}: Merlin evaluates '{s}' left to right, ca65 does not; split it up")
        return s

    def ref(name, n):
        if name not in gen:
            raise A2Error(f"line {n}: ]{name} used before it is defined (forward ] references are not supported)")
        return f"__{name}_{gen[name]}"

    def chars(s, n):
        m = re.match(r"(.)(.*?)\1(.*)$", s)
        if not m:
            raise A2Error(f"line {n}: bad string {s}")
        hi = 0x80 if m.group(1) < "'" else 0
        tail = [int(h, 16) for h in re.findall(r"[0-9A-Fa-f]{2}", m.group(3))]
        return [ord(c) | hi for c in m.group(2)], tail

    def data(v):
        return ".byte " + ",".join(f"${b:02X}" for b in v) if v else ""

    for n, line in enumerate(text.splitlines(), 1):
        line = line.rstrip()
        if not line or line[0] in "*;" or line.lstrip()[:1] == ";":
            out.append("")
            continue
        label, op, arg = _split(line)
        up = op.upper()
        if up in ("EQU", "="):
            value = expr(arg, n)                     # evaluated before ]x is redefined
            if label.startswith("]"):
                gen[label[1:]] = gen.get(label[1:], 0) + 1
                label = ref(label[1:], n)
            out.append(f"{label} = {value}")
            continue
        pre = ""
        if label:
            if label.startswith("]"):
                gen[label[1:]] = gen.get(label[1:], 0) + 1
                pre = ref(label[1:], n) + ": "
            elif label.startswith(":"):
                pre = f"@{label[1:]}: "
            else:
                pre = label + ": "
        if not op or up in _IGNORE:
            body = ""
        elif up == "ORG":
            if code_seen:
                raise A2Error(f"line {n}: only one ORG, before any code, is supported")
            m = re.match(r"\$([0-9A-Fa-f]+)$|(\d+)$", arg)
            if not m:
                raise A2Error(f"line {n}: ORG needs a plain number")
            org, body = int(m.group(1), 16) if m.group(1) else int(m.group(2)), ""
        elif up == "XC":
            body = '.setcpu "65C02"'
        elif up in ("DFB", "DB"):
            body = ".byte " + ",".join(p if p[:1] in "<>" else f"<({p})" for p in expr(arg, n).replace("#", "").split(","))
        elif up in ("DA", "DW"):
            body = ".word " + expr(arg, n)
        elif up == "DDB":
            body = ".dbyt " + expr(arg, n)
        elif up == "HEX":
            body = data(bytes.fromhex(arg.replace(",", "")))
        elif up == "DS":
            body = ".res " + ("(256-(*&255))&255" if arg.startswith("\\") else expr(arg, n))
        elif up in ("ASC", "INV", "FLS", "REV", "DCI", "STR"):
            s, tail = chars(arg, n)
            if up == "REV":
                s = s[::-1]
            elif up == "INV":
                s = [c & 0x3F for c in s]
            elif up == "FLS":
                s = [c & 0x3F | 0x40 for c in s]
            elif up == "DCI" and s:
                s[-1] ^= 0x80
            elif up == "STR":
                s = [len(s)] + s
            body = data(s + tail)
        elif up == "DO":
            body = ".if " + expr(arg, n)
        elif up in ("ELSE", "FIN"):
            body = {"ELSE": ".else", "FIN": ".endif"}[up]
        elif len(up) == 3 or (len(up) == 4 and up[3] == ":"):
            absolute = up.endswith(":")
            up = up[:3]
            a = "" if up in _NOARG else expr(arg, n)
            if up in _IMPLIED - _NOARG and a.upper() in ("", "A"):
                a = "a"
            body = f"{up.lower()} {'a:' if absolute else ''}{a}"
        else:
            raise A2Error(f"line {n}: Merlin directive {op} is not supported")
        code_seen |= bool(body) and up not in ("ORG", "XC", "DO", "ELSE", "FIN")
        out.append(pre + body)
    return org, "\n".join(out) + "\n"


def assemble(path, org=None, cpu="6502"):
    """Assemble ca65 or Merlin source. Returns (load address, bytes, symbols)."""
    path = Path(path).resolve()
    if not path.exists():
        raise A2Error(f"{path}: no such file")
    if path.suffix.lower() in (".bin", ".obj"):
        return org or 0x803, path.read_bytes(), {}
    BUILD.mkdir(exist_ok=True)
    text = path.read_text(errors="replace")
    stem = BUILD / f"{path.stem}.{zlib.crc32(str(path).encode()):08x}"
    src, found = path, None
    if is_merlin(text):
        try:
            found, text = merlin_to_ca65(text)
        except A2Error as e:
            raise A2Error(f"{path.name}: {e}") from None
        src = stem.with_suffix(".s")
        src.write_text(text)
    else:
        m = re.search(r"(?mi)^\s*\.org\s+\$([0-9a-f]+)", text)
        found = int(m.group(1), 16) if m else 0x803
    org = org if org is not None else found
    obj, out, lbl = (stem.with_suffix(s) for s in (".o", ".bin", ".lbl"))
    try:
        _sh("ca65", "--cpu", "65C02" if cpu == "65c02" else "6502", "-t", "apple2", "-g",
            "-I", path.parent, "-l", stem.with_suffix(".lst"), "-o", obj, src)
    except A2Error as e:
        raise A2Error(str(e).replace(str(src), path.name)) from None
    _sh("ld65", "-C", "apple2-asm.cfg", "-S", hex(org), "-Ln", lbl, "-o", out, obj)
    syms = {}
    for line in lbl.read_text().splitlines():
        _, a, name = line.split()
        if not name.startswith(".__"):           # linker-made symbols
            syms[name[1:]] = int(a, 16)
    return org, out.read_bytes(), syms


# ----------------------------------------------------------------- machine
class _State(C.Structure):         # must match the leading fields of A2 in core.c
    _fields_ = [("cycles", C.c_uint64), ("pc", C.c_uint16)] + \
        [(n, C.c_uint8) for n in "a x y s p cmos brk_vector mli_trap trap_code realrom".split()] + \
        [("btn", C.c_uint8 * 3), ("paddle", C.c_uint8 * 4)] + \
        [(n, C.c_uint8) for n in """text mixed page2 hires dhires store80 ramrd ramwrt intcx
            altzp slotc3 col80 altchar lcread lcwrite lcbank1 prewrite akd""".split()] + \
        [(n, C.c_int32) for n in "mx my mbtn".split()] + \
        [(n, C.c_uint32) for n in "tx_overruns speaker_count tx_len".split()]


_FMT = ["", " A", " #${0:02X}", " ${0:02X}", " ${0:02X},X", " ${0:02X},Y", " {1}", " {1},X", " {1},Y",
        " (${0:02X},X)", " (${0:02X}),Y", " ({1})", " {2}", " (${0:02X})", " ({1},X)"]
_LEN = [1, 1, 2, 2, 2, 2, 3, 3, 3, 2, 2, 3, 2, 2, 3]
KEYS = {"\n": 13, "LEFT": 8, "RIGHT": 21, "UP": 11, "DOWN": 10, "ESC": 27, "DEL": 127, "TAB": 9, "RETURN": 13}


class Apple2:
    """One Apple IIe: 128K, Super Serial Card in slot 1, AppleMouse in slot 4.

    cpu: "6502" (original IIe) or "65c02" (Enhanced IIe)
    rom: "auto" (Apple's ROM if it is in roms/, else built in), "real" or "builtin"
    """
    lib = None

    def __init__(self, cpu="6502", rom="auto"):
        cls = Apple2
        cls.lib = cls.lib or _lib()
        if cpu not in ("6502", "65c02") or rom not in ("auto", "real", "builtin"):
            raise A2Error(f"unknown cpu/rom {cpu}/{rom}")
        self.cpu, self.sym, self.load_addr, self.size = cpu, {}, 0, 0
        self._buf = C.create_string_buffer(self.lib.a2_size())
        self._p = C.byref(self._buf)
        self.s = _State.from_buffer(self._buf)
        self._breaks = set()
        self.stop = "running"
        self.lib.a2_init(self._p, cpu == "65c02")
        real = _real_rom(cpu) if rom != "builtin" else None
        if rom == "real" and not real:
            raise A2Error("Apple ROMs not found in roms/ (see README.md)")
        if real:
            self.lib.a2_rom(self._p, 0xC100, real[0x100:], 0x3F00)
        else:
            d = bytearray(_builtin_rom())
            if cpu == "65c02":
                d[0xFBC0 - 0xD000] = 0xE0
            self.lib.a2_rom(self._p, 0xD000, bytes(d), 0x3000)
        self.s.realrom = bool(real)
        self._cards()
        self._boot()

    def _cards(self):
        def slot(a, *b):
            self.lib.a2_slot(self._p, a, bytes(b), len(b))
        for a, v in ((0xC105, 0x38), (0xC107, 0x18), (0xC10B, 1), (0xC10C, 0x31),
                     (0xC405, 0x38), (0xC407, 0x18), (0xC40B, 1), (0xC40C, 0x20), (0xC4FB, 0xD6)):
            slot(a, v)
        for i in range(8):                       # mouse firmware entry points
            slot(0xC412 + i, 0x80 + i * 4)
            slot(0xC480 + i * 4, 2, 0x10 + i, 0x60)

    def _boot(self):
        self.lib.a2_softreset(self._p)
        if self.s.realrom:
            for _ in range(200):                 # wait for the Applesoft prompt
                self.lib.a2_run(self._p, 20000)
                if "]" in self.screen():
                    self.s.intcx = 0         # enhanced KEYIN runs from internal $Cxxx ROM
                    break
            else:
                raise A2Error("ROM did not reach the BASIC prompt:\n" + self.screen())
            for a in (0xE000, 0xE003, 0xFF59, 0xFF65, 0xFF69):
                self.lib.a2_break(self._p, a, 2)
            self.call(0xFC58)
        else:
            self.lib.a2_run(self._p, 1000000)
        self.poke(0x3D0, 0x4C, 0x03, 0xE0)       # DOS/ProDOS warm start = program is done
        self.s.mli_trap = 1

    # -- loading and running
    @classmethod
    def program(cls, path, org=None, cpu="6502", rom="auto"):
        """Assemble a source file, load it, and get ready to run it as BRUN would."""
        addr, code, syms = assemble(path, org, cpu)
        m = cls(cpu, rom)
        m.load(addr, code)
        m.sym = syms
        return m

    def load(self, addr, code, start=None):
        self.poke(addr, *code)
        self.load_addr, self.size = addr, len(code)
        self.s.s = 0xFD
        self.poke(0x1FE, 0x02, 0xE0)             # RTS goes to the BASIC warm start
        self.s.pc = addr if start is None else self.addr(start)
        self.stop = "running"

    def addr(self, a):
        if isinstance(a, int):
            return a
        if a not in self.sym:
            raise A2Error(f"no such label: {a}")
        return self.sym[a]

    def run(self, cycles=10_000_000):
        """Run until the program stops or the cycle budget is used. Returns the reason."""
        self.stop = STOPS[self.lib.a2_run(self._p, int(cycles))]
        return self.stop

    def run_to(self, where, cycles=10_000_000):
        """Run until execution reaches an address or label."""
        a = self.addr(where)
        self.lib.a2_break(self._p, a, 1)
        try:
            if self.run(cycles) != "breakpoint" or self.s.pc != a:
                raise A2Error(f"did not reach {where}: {self.why()}")
        finally:
            self.lib.a2_break(self._p, a, 2 if a in (0xE000, 0xE003, 0xFF59, 0xFF65, 0xFF69) and self.s.realrom
                              else int(a in self._breaks))

    def run_until(self, cond, cycles=10_000_000, every=2000):
        """Run until cond(machine) is true. A string means: until it is on screen."""
        test = (lambda m: cond in m.screen()) if isinstance(cond, str) else cond
        end = self.s.cycles + cycles
        while not test(self):
            if self.s.cycles >= end or self.run(every) != "running":
                if test(self):
                    return
                raise A2Error(f"condition not met: {self.why()}\n{self.screen()}")

    def breakpoint(self, where, on=True):
        a = self.addr(where)
        self.lib.a2_break(self._p, a, int(on))
        (self._breaks.add if on else self._breaks.discard)(a)

    def call(self, where, a=0, x=0, y=0, carry=0, cycles=10_000_000):
        """JSR to one routine; returns the cycles it took (including the JSR and RTS)."""
        s, ret = self.s, 0x02F0
        pc, sp = s.pc, s.s
        s.a, s.x, s.y, s.p = a, x, y, (s.p & 0xF6) | carry
        self.poke(0x100 | s.s, ret - 1 >> 8)
        self.poke(0x100 | (s.s - 1 & 0xFF), ret - 1 & 0xFF)
        s.s = s.s - 2 & 0xFF
        s.pc = self.addr(where)
        t = s.cycles
        self.run_to(ret, cycles)
        if s.s != sp:
            raise A2Error(f"stack is off by {(sp - s.s) & 0xFF} after {where}")
        s.pc = pc
        return s.cycles - t + 6

    def reset(self):
        """Press Ctrl-Reset."""
        self.lib.a2_softreset(self._p)

    # -- memory
    def peek(self, a, n=None):
        a = self.addr(a)
        if n is None:
            return self.lib.a2_peek(self._p, a)
        return bytes(self.lib.a2_peek(self._p, a + i) for i in range(n))

    def peek16(self, a):
        return int.from_bytes(self.peek(a, 2), "little")

    def poke(self, a, *vals):
        a = self.addr(a)
        for i, v in enumerate(vals):
            self.lib.a2_poke(self._p, a + i, v)

    def aux(self, a, n=1):
        """Read auxiliary memory directly."""
        return bytes(self.lib.a2_ram(self._p, 1, self.addr(a) + i) for i in range(n))

    # -- input and output
    def type(self, text):
        """Queue keys. Use {LEFT} {ESC} {^C} etc. for special ones; newline is Return."""
        for tok in re.findall(r"\{[^{}]+\}|.", text, re.S):
            if tok[0] == "{" and len(tok) > 1:
                t = tok[1:-1].upper()
                k = ord(t[1]) & 31 if t[0] == "^" and len(t) == 2 else KEYS.get(t)
                if k is None:
                    raise A2Error(f"unknown key {tok}")
            else:
                k = KEYS.get(tok, ord(tok))
            self.lib.a2_key(self._p, k)

    def apples(self, open=False, solid=False):
        self.s.btn[0], self.s.btn[1] = open, solid

    def mouse(self, dx=0, dy=0, button=None):
        self.s.mx += dx
        self.s.my += dy
        if button is not None:
            self.s.mbtn = button

    def serial_in(self, data):
        for b in data:
            self.lib.a2_serial_in(self._p, b)

    def serial_out(self):
        """Bytes the program has sent since the last call."""
        buf = C.create_string_buffer(65536)
        n = self.lib.a2_serial_out(self._p, buf)
        return buf.raw[:n]

    def speaker(self):
        """Cycle times at which the speaker was toggled."""
        buf = (C.c_uint64 * 65536)()
        return list(buf[:self.lib.a2_speaker(self._p, buf)])

    def audio(self, rate=44100):
        """Speaker sound since the last call, as signed 16-bit mono samples."""
        out = []
        buf = C.create_string_buffer(65536)
        while True:
            n = self.lib.a2_audio(self._p, buf, 32768, rate)
            out.append(buf.raw[:n * 2])
            if n < 32768:
                return b"".join(out)

    def record(self, path, seconds, rate=44100):
        """Run for a while and save the speaker sound as a WAV file."""
        import wave
        self.audio(rate)
        data = b""
        for _ in range(int(seconds * 10)):
            self.run(CLOCK // 10)
            data += self.audio(rate)
        with wave.open(str(path), "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(rate)
            w.writeframes(data)
        return data

    def lines(self):
        t, at = C.create_string_buffer(1920), C.create_string_buffer(1920)
        w = self.lib.a2_text(self._p, t, at)
        return [t.raw[r * 80:r * 80 + w].decode("ascii").replace("\x7f", "#") for r in range(24)]

    def screen(self):
        return "\n".join(l.rstrip() for l in self.lines()).rstrip()

    def rgb(self):
        fb = C.create_string_buffer(560 * 384 * 3)
        self.lib.a2_render(self._p, fb)
        return fb.raw

    def screenshot(self, path):
        d = self.rgb()
        raw = b"".join(b"\0" + d[y * 1680:(y + 1) * 1680] for y in range(384))

        def chunk(t, b):
            return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b))
        Path(path).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 560, 384, 8, 2, 0, 0, 0))
                               + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))

    # -- debugging
    def name(self, a):
        if self.load_addr <= a < self.load_addr + self.size:
            best = max(((v, k) for k, v in self.sym.items() if self.load_addr <= v <= a), default=None)
            if best:
                return best[1] + (f"+{a - best[0]}" if a != best[0] else "")
        return f"${a:04X}"

    def disasm(self, a):
        op = self.peek(a)
        mode = self.lib.a2_opmode(op)
        if mode < 0:
            return f"${a:04X}  ??? ${op:02X}", 1
        lo, hi = self.peek(a + 1), self.peek(a + 2)
        rel = a + 2 + (lo - 256 if lo > 127 else lo) & 0xFFFF
        n = _LEN[mode]
        raw = " ".join(f"{self.peek(a + i):02X}" for i in range(n))
        name = self.lib.a2_opname(op).decode()
        return f"${a:04X}  {raw:8}  {name}" + _FMT[mode].format(lo, self.name(lo | hi << 8), self.name(rel)), n

    def trace(self, n=12):
        buf = (C.c_uint16 * 4096)()
        k = self.lib.a2_trace(self._p, buf, n)
        return "\n".join(f"  {self.name(a):14} {self.disasm(a)[0]}" for a in buf[:k])

    def regs(self):
        s = self.s
        flags = "".join(f if s.p & b else "-" for f, b in zip("NVDIZC", (128, 64, 8, 4, 2, 1)))
        return f"PC={s.pc:04X} A={s.a:02X} X={s.x:02X} Y={s.y:02X} S={s.s:02X} {flags}"

    def why(self):
        pc = self.name(self.s.pc)
        caller = self.peek16(0x100 | (self.s.s + 1 & 0xFF)) - 2 & 0xFFFF
        return {
            "running": f"still running at {pc} (cycle limit reached)",
            "exit": "program finished",
            "norom": f"called a ROM routine the built-in ROM lacks: ${self.s.pc:04X}, from {self.name(caller)}",
            "brk": f"BRK at {pc}",
            "illegal": f"illegal opcode ${self.peek(self.s.pc):02X} for the {self.cpu} at {pc}",
            "breakpoint": f"breakpoint at {pc}",
            "mli": f"ProDOS call ${self.peek(caller + 3):02X} from {self.name(caller)}: no ProDOS here, use './a2 mame'",
            "hang": f"stopped in an endless loop at {pc}",
            "mousereg": f"mouse firmware called with X=${self.s.x:02X} Y=${self.s.y:02X}; it needs X=$C4 Y=$40",
        }[self.stop]

    @property
    def crashed(self):
        return self.stop in ("norom", "brk", "illegal", "mli", "mousereg")
