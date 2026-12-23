/* Apple IIe core: 6502/65C02 CPU, 128K memory map, soft switches, video,
 * Super Serial Card (slot 1) and AppleMouse (slot 4).
 * Built as a shared library and driven from a2.py. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8; typedef uint16_t u16; typedef uint64_t u64;

enum { S_RUN, S_EXIT, S_NOROM, S_BRK, S_ILLEGAL, S_BREAK, S_MLI, S_HANG, S_MOUSEREG };
#define QMAX 65536
#define TRACE 4096
#define FRAME 17030

typedef struct {
    /* a2.py mirrors this leading block: keep the two in the same order */
    u64 cycles;
    u16 pc; u8 a, x, y, s, p;
    u8 cmos, brk_vector, mli_trap, trap_code, realrom;
    u8 btn[3], paddle[4];
    u8 text, mixed, page2, hires, dhires, store80, ramrd, ramwrt, intcx,
       altzp, slotc3, col80, altchar, lcread, lcwrite, lcbank1, prewrite, akd;
    int32_t mx, my, mbtn;
    uint32_t tx_overruns, speaker_count, tx_len;
    /* private from here on */
    u8 mainm[65536], auxm[65536], lcb1[2][4096], rom[65536], slot[4096], intc8;
    u8 brkpt[65536];
    u8 klatch; u8 keyq[QMAX]; uint32_t kh, kt; u64 knext;
    u8 tx[QMAX], rxq[QMAX]; uint32_t rh, rt; u8 rxdata, rxfull, actl, acmd; u64 txdone, rxnext;
    u64 spk[QMAX]; u64 pdl; uint32_t sr; int level; u64 sfrac; double dc;
    int mlx, mly, mlb, mminx, mmaxx, mminy, mmaxy; u8 mmode;
    u16 trace[TRACE]; uint32_t tn;
} A2;

size_t a2_size(void) { return sizeof(A2); }

/* ---------------------------------------------------------------- memory */
static int aux_for(A2 *m, u16 a, int write) {
    if (a < 0x200) return m->altzp;
    if (m->store80) {
        if (a >= 0x400 && a < 0x800) return m->page2;
        if (m->hires && a >= 0x2000 && a < 0x4000) return m->page2;
    }
    return write ? m->ramwrt : m->ramrd;
}

static int baud_cycles(A2 *m) {
    static const int b[16] = {115200,50,75,110,135,150,300,600,1200,1800,2400,3600,4800,7200,9600,19200};
    return 10 * 1020484 / b[m->actl & 15];
}

static void key_poll(A2 *m) {
    if (!(m->klatch & 0x80) && m->kh != m->kt && m->cycles >= m->knext) {
        m->klatch = m->keyq[m->kh++ % QMAX] | 0x80;
        m->knext = m->cycles + FRAME;
    }
}
static void rx_poll(A2 *m) {
    if (!m->rxfull && m->rh != m->rt && m->cycles >= m->rxnext) {
        m->rxdata = m->rxq[m->rh++ % QMAX]; m->rxfull = 1;
        m->rxnext = m->cycles + baud_cycles(m);
    }
}

static u8 io(A2 *m, u16 a, int wr, u8 v) {
    u8 r = a & 0xFF;
#define FLAG(f) return ((f) ? 0x80 : 0) | (m->klatch & 0x7F)
    if (r < 0x10) {
        if (!wr) { key_poll(m); return m->klatch; }
        u8 on = r & 1;
        switch (r >> 1) {
        case 0: m->store80 = on; break;  case 1: m->ramrd = on; break;
        case 2: m->ramwrt = on; break;   case 3: m->intcx = on; break;
        case 4: m->altzp = on; break;    case 5: m->slotc3 = on; break;
        case 6: m->col80 = on; break;    case 7: m->altchar = on; break;
        }
        return 0;
    }
    if (r < 0x20) {
        if (wr || r == 0x10) { u8 k = m->klatch; m->klatch &= 0x7F; return (k & 0x7F) | (m->akd ? 0x80 : 0); }
        switch (r) {
        case 0x11: FLAG(!m->lcbank1); case 0x12: FLAG(m->lcread);
        case 0x13: FLAG(m->ramrd);    case 0x14: FLAG(m->ramwrt);
        case 0x15: FLAG(m->intcx);    case 0x16: FLAG(m->altzp);
        case 0x17: FLAG(m->slotc3);   case 0x18: FLAG(m->store80);
        case 0x19: FLAG(m->cycles % FRAME < 192 * 65);   /* high = NOT in VBL */
        case 0x1A: FLAG(m->text);     case 0x1B: FLAG(m->mixed);
        case 0x1C: FLAG(m->page2);    case 0x1D: FLAG(m->hires);
        case 0x1E: FLAG(m->altchar);  case 0x1F: FLAG(m->col80);
        }
    }
    if ((r & 0xF0) == 0x30) {
        m->spk[m->speaker_count % QMAX] = m->cycles; m->speaker_count++; return 0;
    }
    if (r >= 0x50 && r < 0x60) {
        u8 on = r & 1;
        switch (r) {
        case 0x50: case 0x51: m->text = on; break;
        case 0x52: case 0x53: m->mixed = on; break;
        case 0x54: case 0x55: m->page2 = on; break;
        case 0x56: case 0x57: m->hires = on; break;
        case 0x5E: case 0x5F: m->dhires = !on; break;
        }
        return 0;
    }
    if (r >= 0x61 && r <= 0x63) return m->btn[r - 0x61] ? 0x80 : 0;
    if (r >= 0x64 && r <= 0x67) return m->cycles < m->pdl + m->paddle[r - 0x64] * 11 + 8 ? 0x80 : 0;
    if ((r & 0xF0) == 0x70) { m->pdl = m->cycles; return 0; }
    if ((r & 0xF0) == 0x80) {                              /* language card */
        m->lcbank1 = (r >> 3) & 1;
        m->lcread = (r & 3) == 0 || (r & 3) == 3;
        if (r & 1) { if (!wr && m->prewrite) m->lcwrite = 1; m->prewrite = !wr; }
        else m->lcwrite = m->prewrite = 0;
        return 0;
    }
    if (r >= 0x98 && r <= 0x9B) {                          /* 6551, slot 1 */
        switch (r & 3) {
        case 0:
            if (wr) {
                if (m->cycles < m->txdone) { m->tx_overruns++; return 0; }
                if (m->tx_len < QMAX) m->tx[m->tx_len++] = v;
                m->txdone = m->cycles + baud_cycles(m);
                return 0;
            }
            m->rxfull = 0; return m->rxdata;
        case 1:
            if (wr) { m->acmd &= 0xE0; return 0; }         /* programmed reset */
            rx_poll(m);
            return (m->cycles >= m->txdone ? 0x10 : 0) | (m->rxfull ? 8 : 0);
        case 2: if (wr) m->acmd = v; return m->acmd;
        case 3: if (wr) m->actl = v; return m->actl;
        }
    }
    return 0;
}

static u8 *lcptr(A2 *m, u16 a) {
    if (a < 0xE000 && m->lcbank1) return &m->lcb1[m->altzp][a & 0xFFF];
    return &(m->altzp ? m->auxm : m->mainm)[a];
}

static u8 rd(A2 *m, u16 a) {
    if (a < 0xC000) return (aux_for(m, a, 0) ? m->auxm : m->mainm)[a];
    if (a < 0xC100) return io(m, a, 0, 0);
    if (a >= 0xD000) return m->lcread ? *lcptr(m, a) : m->rom[a];
    if (a >= 0xC300 && a < 0xC400 && !m->slotc3) { m->intc8 = 1; return m->rom[a]; }
    u8 internal = m->intcx || (a >= 0xC800 && m->intc8);
    if (a == 0xCFFF) m->intc8 = 0;
    return internal ? m->rom[a] : m->slot[a - 0xC000];
}
static void wr(A2 *m, u16 a, u8 v) {
    if (a < 0xC000) (aux_for(m, a, 1) ? m->auxm : m->mainm)[a] = v;
    else if (a < 0xC100) io(m, a, 1, v);
    else if (a >= 0xD000 && m->lcwrite) *lcptr(m, a) = v;
}
u8 a2_peek(A2 *m, u16 a) { return a >= 0xC000 && a < 0xC100 ? 0 : rd(m, a); }
void a2_poke(A2 *m, u16 a, u8 v) { if (a < 0xC000 || a >= 0xC100) wr(m, a, v); }
u8 a2_ram(A2 *m, int aux, u16 a) { return (aux ? m->auxm : m->mainm)[a]; }
void a2_rom(A2 *m, u16 a, const u8 *d, int n) { memcpy(m->rom + a, d, n); }
void a2_slot(A2 *m, u16 a, const u8 *d, int n) { memcpy(m->slot + a - 0xC000, d, n); }
void a2_break(A2 *m, u16 a, int on) { m->brkpt[a] = on; }

/* --------------------------------------------------------------- opcodes */
enum { IMP, ACC, IMM, ZP, ZPX, ZPY, ABS, ABX, ABY, IZX, IZY, IND, REL, IZP, IAX };
#define OPS \
 X(ADC) X(AND) X(ASL) X(BCC) X(BCS) X(BEQ) X(BIT) X(BMI) X(BNE) X(BPL) X(BRA) X(BRK) \
 X(BVC) X(BVS) X(CLC) X(CLD) X(CLI) X(CLV) X(CMP) X(CPX) X(CPY) X(DEC) X(DEX) X(DEY) \
 X(EOR) X(INC) X(INX) X(INY) X(JMP) X(JSR) X(LDA) X(LDX) X(LDY) X(LSR) X(NOP) X(ORA) \
 X(PHA) X(PHP) X(PHX) X(PHY) X(PLA) X(PLP) X(PLX) X(PLY) X(ROL) X(ROR) X(RTI) X(RTS) \
 X(SBC) X(SEC) X(SED) X(SEI) X(STA) X(STX) X(STY) X(STZ) X(TAX) X(TAY) X(TRB) X(TSB) \
 X(TSX) X(TXA) X(TXS) X(TYA)
enum { O_NONE,
#define X(n) O_##n,
OPS
#undef X
};
static const char *names[] = { "???",
#define X(n) #n,
OPS
#undef X
};
typedef struct { u8 op, mode, cyc, cmos; } Op;
#define N(c,o,m,y) [c] = { O_##o, m, y, 0 }
#define C(c,o,m,y) [c] = { O_##o, m, y, 1 }
#define ALU(o,b) N(b+0x09,o,IMM,2),N(b+0x05,o,ZP,3),N(b+0x15,o,ZPX,4),N(b+0x0D,o,ABS,4),\
  N(b+0x1D,o,ABX,4),N(b+0x19,o,ABY,4),N(b+0x01,o,IZX,6),N(b+0x11,o,IZY,5),C(b+0x12,o,IZP,5)
#define RMW(o,b) N(b+0x06,o,ZP,5),N(b+0x16,o,ZPX,6),N(b+0x0E,o,ABS,6),N(b+0x1E,o,ABX,7)
static const Op ops[256] = {
  ALU(ORA,0x00), ALU(AND,0x20), ALU(EOR,0x40), ALU(ADC,0x60), ALU(LDA,0xA0), ALU(CMP,0xC0), ALU(SBC,0xE0),
  N(0x85,STA,ZP,3),N(0x95,STA,ZPX,4),N(0x8D,STA,ABS,4),N(0x9D,STA,ABX,5),N(0x99,STA,ABY,5),
  N(0x81,STA,IZX,6),N(0x91,STA,IZY,6),C(0x92,STA,IZP,5),
  RMW(ASL,0x00), RMW(ROL,0x20), RMW(LSR,0x40), RMW(ROR,0x60), RMW(DEC,0xC0), RMW(INC,0xE0),
  N(0x0A,ASL,ACC,2),N(0x2A,ROL,ACC,2),N(0x4A,LSR,ACC,2),N(0x6A,ROR,ACC,2),C(0x3A,DEC,ACC,2),C(0x1A,INC,ACC,2),
  N(0x10,BPL,REL,2),N(0x30,BMI,REL,2),N(0x50,BVC,REL,2),N(0x70,BVS,REL,2),
  N(0x90,BCC,REL,2),N(0xB0,BCS,REL,2),N(0xD0,BNE,REL,2),N(0xF0,BEQ,REL,2),C(0x80,BRA,REL,2),
  N(0x24,BIT,ZP,3),N(0x2C,BIT,ABS,4),C(0x89,BIT,IMM,2),C(0x34,BIT,ZPX,4),C(0x3C,BIT,ABX,4),
  N(0x00,BRK,IMP,7),N(0x20,JSR,ABS,6),N(0x40,RTI,IMP,6),N(0x60,RTS,IMP,6),
  N(0x4C,JMP,ABS,3),N(0x6C,JMP,IND,5),C(0x7C,JMP,IAX,6),
  N(0x08,PHP,IMP,3),N(0x28,PLP,IMP,4),N(0x48,PHA,IMP,3),N(0x68,PLA,IMP,4),
  C(0xDA,PHX,IMP,3),C(0xFA,PLX,IMP,4),C(0x5A,PHY,IMP,3),C(0x7A,PLY,IMP,4),
  N(0x18,CLC,IMP,2),N(0x38,SEC,IMP,2),N(0x58,CLI,IMP,2),N(0x78,SEI,IMP,2),N(0xB8,CLV,IMP,2),N(0xD8,CLD,IMP,2),N(0xF8,SED,IMP,2),
  N(0x88,DEY,IMP,2),N(0xCA,DEX,IMP,2),N(0xC8,INY,IMP,2),N(0xE8,INX,IMP,2),N(0xEA,NOP,IMP,2),
  N(0xAA,TAX,IMP,2),N(0x8A,TXA,IMP,2),N(0xA8,TAY,IMP,2),N(0x98,TYA,IMP,2),N(0xBA,TSX,IMP,2),N(0x9A,TXS,IMP,2),
  N(0xA2,LDX,IMM,2),N(0xA6,LDX,ZP,3),N(0xB6,LDX,ZPY,4),N(0xAE,LDX,ABS,4),N(0xBE,LDX,ABY,4),
  N(0xA0,LDY,IMM,2),N(0xA4,LDY,ZP,3),N(0xB4,LDY,ZPX,4),N(0xAC,LDY,ABS,4),N(0xBC,LDY,ABX,4),
  N(0x86,STX,ZP,3),N(0x96,STX,ZPY,4),N(0x8E,STX,ABS,4),N(0x84,STY,ZP,3),N(0x94,STY,ZPX,4),N(0x8C,STY,ABS,4),
  N(0xE0,CPX,IMM,2),N(0xE4,CPX,ZP,3),N(0xEC,CPX,ABS,4),N(0xC0,CPY,IMM,2),N(0xC4,CPY,ZP,3),N(0xCC,CPY,ABS,4),
  C(0x64,STZ,ZP,3),C(0x74,STZ,ZPX,4),C(0x9C,STZ,ABS,4),C(0x9E,STZ,ABX,5),
  C(0x04,TSB,ZP,5),C(0x0C,TSB,ABS,6),C(0x14,TRB,ZP,5),C(0x1C,TRB,ABS,6),
};
const char *a2_opname(int op) { return names[ops[op].op]; }
int a2_opmode(int op) { return ops[op].op ? ops[op].mode : -1; }

/* ----------------------------------------------------------------- mouse */
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int mouse_call(A2 *m, int fn) {
    u8 *r = m->mainm;
    if (fn != 1 && (m->x != 0xC4 || m->y != 0x40)) return S_MOUSEREG;
    m->p &= ~1;
    switch (fn) {
    case 0: if (m->a > 15) m->p |= 1; else { m->mmode = m->a; r[0x7FC] = m->a; } break;
    case 1: m->p |= 1; return S_RUN;                       /* no mouse interrupts */
    case 2: {
        m->mx = clampi(m->mx, m->mminx, m->mmaxx); m->my = clampi(m->my, m->mminy, m->mmaxy);
        int moved = m->mx != m->mlx || m->my != m->mly;
        r[0x47C] = m->mx; r[0x57C] = m->mx >> 8; r[0x4FC] = m->my; r[0x5FC] = m->my >> 8;
        r[0x77C] = (m->mbtn ? 0x80 : 0) | (m->mlb ? 0x40 : 0) | (moved ? 0x20 : 0);
        m->mlx = m->mx; m->mly = m->my; m->mlb = m->mbtn; break; }
    case 3: m->mx = m->my = 0; r[0x47C] = r[0x57C] = r[0x4FC] = r[0x5FC] = 0; m->mlx = m->mly = 0; break;
    case 4: m->mx = r[0x47C] | r[0x57C] << 8; m->my = r[0x4FC] | r[0x5FC] << 8;
            m->mlx = m->mx; m->mly = m->my; break;
    case 5: { int lo = (int16_t)(r[0x478] | r[0x578] << 8), hi = (int16_t)(r[0x4F8] | r[0x5F8] << 8);
            if (m->a & 1) { m->mminy = lo; m->mmaxy = hi; } else { m->mminx = lo; m->mmaxx = hi; } break; }
    case 6: m->mx = m->mlx = m->mminx; m->my = m->mly = m->mminy; break;
    case 7: m->mminx = m->mminy = 0; m->mmaxx = m->mmaxy = 1023; m->mx = m->my = m->mlx = m->mly = 0;
            m->mlb = 0; m->mmode = 0; break;
    }
    /* The card's firmware does not preserve registers, so make that visible. */
    m->a = 0xA5; m->x = 0x5A; m->y = 0xE7;
    return S_RUN;
}

/* ------------------------------------------------------------------- CPU */
enum { FC = 1, FZ = 2, FI = 4, FD = 8, FB = 16, FU = 32, FV = 64, FN = 128 };
#define NZ(v) (m->p = (m->p & ~(FN | FZ)) | ((v) & 0x80) | ((v) ? 0 : FZ))
#define SETF(f, c) (m->p = (c) ? m->p | (f) : m->p & ~(f))
#define PUSH(v) wr(m, 0x100 | m->s--, (v))
#define POP() rd(m, 0x100 | ++m->s)

static void adc(A2 *m, u8 v) {
    int c = m->p & FC, t = m->a + v + c;
    if (m->p & FD) {
        int lo = (m->a & 15) + (v & 15) + c, hi = (m->a >> 4) + (v >> 4);
        SETF(FZ, !(t & 0xFF));
        if (lo > 9) { lo += 6; hi++; }
        SETF(FN, hi & 8);
        SETF(FV, ~(m->a ^ v) & (m->a ^ (hi << 4)) & 0x80);
        if (hi > 9) hi += 6;
        SETF(FC, hi > 15);
        m->a = (hi << 4) | (lo & 15);
        if (m->cmos) { NZ(m->a); m->cycles++; }
        return;
    }
    SETF(FC, t > 255); SETF(FV, ~(m->a ^ v) & (m->a ^ t) & 0x80);
    m->a = t; NZ(m->a);
}
static void sbc(A2 *m, u8 v) {
    int b = !(m->p & FC), t = m->a - v - b, a = m->a;
    SETF(FC, t >= 0); SETF(FV, (a ^ v) & (a ^ t) & 0x80);
    m->a = t; NZ(m->a);
    if (m->p & FD) {
        int lo = (a & 15) - (v & 15) - b;
        if (m->cmos) {
            int r = t; if (t < 0) r -= 0x60; if (lo < 0) r -= 6;
            m->a = r; NZ(m->a); m->cycles++;
        } else {
            int hi = (a >> 4) - (v >> 4);
            if (lo < 0) { lo -= 6; hi--; }
            if (hi < 0) hi -= 6;
            m->a = (hi << 4) | (lo & 15);
        }
    }
}
static void cmp(A2 *m, u8 r, u8 v) { SETF(FC, r >= v); u8 t = r - v; NZ(t); }

static int step(A2 *m) {
    u16 pc0 = m->pc, ea = 0; int cross = 0;
    m->trace[m->tn++ % TRACE] = pc0;
    if (pc0 == 0xBF00 && m->mli_trap) return S_MLI;
    u8 code = rd(m, pc0);
    if (code == 0x02 && pc0 >= 0xC100 && (pc0 < 0xD000 || (!m->realrom && !m->lcread))) {   /* our ROM's trap opcode */
        u8 t = rd(m, pc0 + 1); m->trap_code = t;
        if (t == 1) return S_EXIT;
        if (t >= 0x10 && t < 0x18) {
            int r = mouse_call(m, t - 0x10);
            if (r == S_RUN) { m->pc += 2; m->cycles += 200; }
            return r;
        }
        return S_NOROM;
    }
    Op o = ops[code];
    if (!o.op || (o.cmos && !m->cmos)) return S_ILLEGAL;
    m->pc++;
    m->cycles += o.cyc;
#define F8() rd(m, m->pc++)
#define W(z) (rd(m, (u8)(z)) | rd(m, (u8)((z) + 1)) << 8)
    u16 b;
    switch (o.mode) {
    case IMM: ea = m->pc++; break;
    case ZP: ea = F8(); break;
    case ZPX: ea = (u8)(F8() + m->x); break;
    case ZPY: ea = (u8)(F8() + m->y); break;
    case ABS: ea = F8(); ea |= F8() << 8; break;
    case ABX: b = F8(); b |= F8() << 8; ea = b + m->x; cross = (b ^ ea) >> 8 != 0; break;
    case ABY: b = F8(); b |= F8() << 8; ea = b + m->y; cross = (b ^ ea) >> 8 != 0; break;
    case IZX: { u8 z = F8() + m->x; ea = W(z); break; }
    case IZY: { u8 z = F8(); b = W(z); ea = b + m->y; cross = (b ^ ea) >> 8 != 0; break; }
    case IZP: { u8 z = F8(); ea = W(z); break; }
    case IND: b = F8(); b |= F8() << 8;
        if (m->cmos) { ea = rd(m, b) | rd(m, b + 1) << 8; m->cycles++; }
        else ea = rd(m, b) | rd(m, (b & 0xFF00) | (u8)(b + 1)) << 8;
        break;
    case IAX: b = F8(); b |= F8() << 8; b += m->x; ea = rd(m, b) | rd(m, b + 1) << 8; break;
    case REL: { int8_t d = F8(); ea = m->pc + d; break; }
    }
    u8 v; int c;
#define RD() (m->cycles += cross, rd(m, ea))
#define BR(cond) if (cond) { m->cycles += 1 + (((m->pc ^ ea) >> 8) != 0); m->pc = ea; \
                             if (ea == pc0) return S_HANG; } break
#define SHIFT(expr, carry) \
        v = o.mode == ACC ? m->a : rd(m, ea); c = m->p & FC; (void)c; SETF(FC, carry); v = expr; NZ(v); \
        if (o.mode == ACC) m->a = v; else wr(m, ea, v); \
        m->cycles += m->cmos && o.mode == ABX ? cross - 1 : 0; break
    switch (o.op) {
    case O_LDA: m->a = RD(); NZ(m->a); break;
    case O_LDX: m->x = RD(); NZ(m->x); break;
    case O_LDY: m->y = RD(); NZ(m->y); break;
    case O_STA: wr(m, ea, m->a); break;
    case O_STX: wr(m, ea, m->x); break;
    case O_STY: wr(m, ea, m->y); break;
    case O_STZ: wr(m, ea, 0); break;
    case O_ADC: adc(m, RD()); break;
    case O_SBC: sbc(m, RD()); break;
    case O_AND: m->a &= RD(); NZ(m->a); break;
    case O_ORA: m->a |= RD(); NZ(m->a); break;
    case O_EOR: m->a ^= RD(); NZ(m->a); break;
    case O_CMP: cmp(m, m->a, RD()); break;
    case O_CPX: cmp(m, m->x, RD()); break;
    case O_CPY: cmp(m, m->y, RD()); break;
    case O_BIT: v = RD(); SETF(FZ, !(m->a & v));
        if (o.mode != IMM) m->p = (m->p & 0x3F) | (v & 0xC0);
        break;
    case O_TSB: v = rd(m, ea); SETF(FZ, !(m->a & v)); wr(m, ea, v | m->a); break;
    case O_TRB: v = rd(m, ea); SETF(FZ, !(m->a & v)); wr(m, ea, v & ~m->a); break;
    case O_ASL: SHIFT(v << 1, v & 0x80);
    case O_LSR: SHIFT(v >> 1, v & 1);
    case O_ROL: SHIFT(v << 1 | c, v & 0x80);
    case O_ROR: SHIFT(v >> 1 | c << 7, v & 1);
    case O_INC: if (o.mode == ACC) { m->a++; NZ(m->a); } else { v = rd(m, ea) + 1; wr(m, ea, v); NZ(v); } break;
    case O_DEC: if (o.mode == ACC) { m->a--; NZ(m->a); } else { v = rd(m, ea) - 1; wr(m, ea, v); NZ(v); } break;
    case O_INX: m->x++; NZ(m->x); break;  case O_INY: m->y++; NZ(m->y); break;
    case O_DEX: m->x--; NZ(m->x); break;  case O_DEY: m->y--; NZ(m->y); break;
    case O_TAX: m->x = m->a; NZ(m->x); break;  case O_TAY: m->y = m->a; NZ(m->y); break;
    case O_TXA: m->a = m->x; NZ(m->a); break;  case O_TYA: m->a = m->y; NZ(m->a); break;
    case O_TSX: m->x = m->s; NZ(m->x); break;  case O_TXS: m->s = m->x; break;
    case O_CLC: SETF(FC, 0); break;  case O_SEC: SETF(FC, 1); break;
    case O_CLI: SETF(FI, 0); break;  case O_SEI: SETF(FI, 1); break;
    case O_CLD: SETF(FD, 0); break;  case O_SED: SETF(FD, 1); break;
    case O_CLV: SETF(FV, 0); break;  case O_NOP: break;
    case O_PHA: PUSH(m->a); break;   case O_PHX: PUSH(m->x); break;  case O_PHY: PUSH(m->y); break;
    case O_PHP: PUSH(m->p | FB | FU); break;
    case O_PLA: m->a = POP(); NZ(m->a); break;
    case O_PLX: m->x = POP(); NZ(m->x); break;
    case O_PLY: m->y = POP(); NZ(m->y); break;
    case O_PLP: m->p = (POP() & ~FB) | FU; break;
    case O_BPL: BR(!(m->p & FN)); case O_BMI: BR(m->p & FN);
    case O_BVC: BR(!(m->p & FV)); case O_BVS: BR(m->p & FV);
    case O_BCC: BR(!(m->p & FC)); case O_BCS: BR(m->p & FC);
    case O_BNE: BR(!(m->p & FZ)); case O_BEQ: BR(m->p & FZ);
    case O_BRA: BR(1);
    case O_JMP: m->pc = ea; if (ea == pc0) return S_HANG; break;
    case O_JSR: b = m->pc - 1; PUSH(b >> 8); PUSH(b); m->pc = ea; break;
    case O_RTS: b = POP(); b |= POP() << 8; m->pc = b + 1; break;
    case O_RTI: m->p = (POP() & ~FB) | FU; b = POP(); b |= POP() << 8; m->pc = b; break;
    case O_BRK:
        if (!m->brk_vector) { m->pc = pc0; return S_BRK; }
        b = m->pc + 1; PUSH(b >> 8); PUSH(b); PUSH(m->p | FB | FU); m->p |= FI;
        if (m->cmos) m->p &= ~FD;
        m->pc = rd(m, 0xFFFE) | rd(m, 0xFFFF) << 8; break;
    }
    return S_RUN;
}

int a2_run(A2 *m, u64 budget) {
    u64 end = m->cycles + budget; int first = 1;
    while (m->cycles < end) {
        if (m->brkpt[m->pc] == 2) return S_EXIT;
        if (m->brkpt[m->pc] && !first) return S_BREAK;
        first = 0;
        int r = step(m);
        if (r) return r;
    }
    return S_RUN;
}
int a2_step(A2 *m) { return step(m); }

/* --------------------------------------------------------------- devices */
void a2_init(A2 *m, int cmos) {
    memset(m, 0, sizeof *m);
    m->cmos = cmos; m->s = 0xFF; m->p = FU | FI; m->text = 1; m->lcwrite = 0;
    m->mmaxx = m->mmaxy = 1023; m->actl = 0x1E;
    memset(m->paddle, 127, 4);
    memset(m->rom, 0x02, sizeof m->rom); memset(m->slot, 0x02, sizeof m->slot);
}
void a2_softreset(A2 *m) {
    m->text = 1; m->mixed = m->page2 = m->hires = m->dhires = m->store80 = m->ramrd = m->ramwrt = 0;
    m->intcx = m->altzp = m->slotc3 = m->col80 = m->altchar = m->lcread = m->lcwrite = m->lcbank1 = m->intc8 = 0;
    m->s = 0xFF; m->p = FU | FI; m->pc = m->rom[0xFFFC] | m->rom[0xFFFD] << 8;
}
void a2_key(A2 *m, u8 k) {
    if (m->kh == m->kt && m->knext < m->cycles + FRAME) m->knext = m->cycles + FRAME;
    m->keyq[m->kt++ % QMAX] = k & 0x7F;
}
int a2_keys_pending(A2 *m) { return (m->kt - m->kh) + (m->klatch >> 7); }
void a2_serial_in(A2 *m, u8 b) { m->rxq[m->rt++ % QMAX] = b; }
int a2_serial_out(A2 *m, u8 *buf) { int n = m->tx_len; memcpy(buf, m->tx, n); m->tx_len = 0; return n; }
int a2_speaker(A2 *m, u64 *buf) { int n = m->speaker_count < QMAX ? m->speaker_count : QMAX; memcpy(buf, m->spk, n * 8); return n; }
/* Speaker output since the last call as 16-bit samples: each sample is the average
 * speaker position over its period, with the DC level removed. */
int a2_audio(A2 *m, int16_t *out, int max, double rate) {
    double per = 1020484.0 / rate, t0 = m->sfrac / 256.0; int n = 0;
    if (m->speaker_count - m->sr > QMAX) m->sr = m->speaker_count - QMAX;
    while (n < max && t0 + per <= m->cycles) {
        double t1 = t0 + per, t = t0, on = 0;
        while (m->sr != m->speaker_count && m->spk[m->sr % QMAX] < t1) {
            double e = m->spk[m->sr++ % QMAX]; if (e < t) e = t;
            on += m->level * (e - t); t = e; m->level ^= 1;
        }
        double v = (on + m->level * (t1 - t)) / per;
        m->dc += (v - m->dc) * 0.004;
        out[n++] = (int16_t)((v - m->dc) * 14000);
        t0 = t1;
    }
    m->sfrac = (u64)(t0 * 256);
    return n;
}
int a2_trace(A2 *m, u16 *buf, int n) {
    if (n > TRACE) n = TRACE;
    if ((uint32_t)n > m->tn) n = m->tn;
    for (int i = 0; i < n; i++) buf[i] = m->trace[(m->tn - n + i) % TRACE];
    return n;
}

/* ----------------------------------------------------------------- video */
static const u8 font[96][5] = {   /* 5x7, column bytes, bit 0 = top; $20-$7F */
{0,0,0,0,0},{0,0,0x5F,0,0},{0,7,0,7,0},{0x14,0x7F,0x14,0x7F,0x14},{0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,8,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},{0,5,3,0,0},
{0,0x1C,0x22,0x41,0},{0,0x41,0x22,0x1C,0},{0x14,8,0x3E,8,0x14},{8,8,0x3E,8,8},{0,0x50,0x30,0,0},{8,8,8,8,8},{0,0x60,0x60,0,0},{0x20,0x10,8,4,2},
{0x3E,0x51,0x49,0x45,0x3E},{0,0x42,0x7F,0x40,0},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},{0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{1,0x71,9,5,3},
{0x36,0x49,0x49,0x49,0x36},{6,0x49,0x49,0x29,0x1E},{0,0x36,0x36,0,0},{0,0x56,0x36,0,0},{8,0x14,0x22,0x41,0},{0x14,0x14,0x14,0x14,0x14},{0,0x41,0x22,0x14,8},{2,1,0x51,9,6},
{0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},{0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,9,9,9,1},{0x3E,0x41,0x49,0x49,0x7A},
{0x7F,8,8,8,0x7F},{0,0x41,0x7F,0x41,0},{0x20,0x40,0x41,0x3F,1},{0x7F,8,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},{0x7F,2,0xC,2,0x7F},{0x7F,4,8,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
{0x7F,9,9,9,6},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,9,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},{1,1,0x7F,1,1},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},
{0x63,0x14,8,0x14,0x63},{7,8,0x70,8,7},{0x61,0x51,0x49,0x45,0x43},{0,0x7F,0x41,0x41,0},{2,4,8,0x10,0x20},{0,0x41,0x41,0x7F,0},{4,2,1,2,4},{0x40,0x40,0x40,0x40,0x40},
{0,1,2,4,0},{0x20,0x54,0x54,0x54,0x78},{0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},{0x38,0x44,0x44,0x48,0x7F},{0x38,0x54,0x54,0x54,0x18},{8,0x7E,9,1,2},{0x0C,0x52,0x52,0x52,0x3E},
{0x7F,8,4,4,0x78},{0,0x44,0x7D,0x40,0},{0x20,0x40,0x44,0x3D,0},{0x7F,0x10,0x28,0x44,0},{0,0x41,0x7F,0x40,0},{0x7C,4,0x18,4,0x78},{0x7C,8,4,4,0x78},{0x38,0x44,0x44,0x44,0x38},
{0x7C,0x14,0x14,0x14,8},{8,0x14,0x14,0x18,0x7C},{0x7C,8,4,4,8},{0x48,0x54,0x54,0x54,0x20},{4,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},{0x3C,0x40,0x30,0x40,0x3C},
{0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},{0x44,0x64,0x54,0x4C,0x44},{0,8,0x36,0x41,0},{0,0,0x7F,0,0},{0,0x41,0x36,8,0},{8,4,8,0x10,8},{0x2A,0x55,0x2A,0x55,0x2A}};

static const u8 pal[16][3] = {{0,0,0},{221,0,51},{0,0,153},{221,34,221},{0,119,34},{85,85,85},{34,34,255},{102,170,255},
  {136,85,0},{255,102,0},{170,170,170},{255,153,136},{17,221,0},{255,255,0},{68,255,153},{255,255,255}};

/* screen code -> ASCII; *inv: 1 = inverse, 2 = flash */
static u8 glyph(A2 *m, u8 c, int *inv) {
    *inv = 0;
    if (c >= 0x80) { c &= 0x7F; return c < 0x20 ? c + 0x40 : c; }
    if (c >= 0x40 && !m->altchar) { *inv = 2; c &= 0x3F; }
    else { *inv = 1; if (c >= 0x60) return c; c &= 0x3F; }
    return c < 0x20 ? c + 0x40 : c;
}
static u16 rowbase(int r) { return 0x400 + (r & 7) * 0x80 + (r >> 3) * 40; }
static int dpage(A2 *m) { return m->page2 && !m->store80; }

/* 24 rows of 80 ASCII codes (or 40, zero padded); returns the width */
int a2_text(A2 *m, u8 *out, u8 *attr) {
    int w = m->col80 ? 80 : 40, inv; u16 off = dpage(m) ? 0x400 : 0;
    memset(out, 0, 24 * 80);
    for (int r = 0; r < 24; r++) for (int c = 0; c < w; c++) {
        u16 a = rowbase(r) + off + (w == 80 ? c / 2 : c);
        out[r * 80 + c] = glyph(m, (w == 80 && !(c & 1) ? m->auxm : m->mainm)[a], &inv);
        attr[r * 80 + c] = inv;
    }
    return w;
}

static void px(u8 *fb, int x, int y, const u8 *c) {        /* one dot of 560x192, two lines tall */
    for (int k = 0; k < 2; k++) memcpy(fb + ((y * 2 + k) * 560 + x) * 3, c, 3);
}
void a2_render(A2 *m, u8 *fb) {                             /* 560x384 RGB */
    static const u8 *W = pal[15], *K = pal[0];
    u8 txt[24 * 80], at[24 * 80];
    int w = a2_text(m, txt, at), flash = (m->cycles / FRAME / 16) & 1;
    for (int y = 0; y < 192; y++) {
        int row = y >> 3, textrow = m->text || (m->mixed && row >= 20);
        if (textrow) {
            int dw = w == 80 ? 1 : 2;
            for (int c = 0; c < w; c++) {
                const u8 *g = font[txt[row * 80 + c] - 0x20]; u8 t = at[row * 80 + c];
                int inv = t == 1 || (t == 2 && flash);
                for (int x = 0; x < 7; x++) {
                    int on = x >= 1 && x <= 5 && (g[x - 1] >> (y & 7) & 1);
                    for (int k = 0; k < dw; k++) px(fb, (c * 7 + x) * dw + k, y, on != inv ? W : K);
                }
            }
        } else if (!m->hires) {
            u16 a = rowbase(row) + (dpage(m) ? 0x400 : 0); int hi = (y & 4) != 0, dbl = m->col80 && m->dhires;
            for (int c = 0; c < 40; c++) for (int x = 0; x < 14; x++) {
                u8 v = m->mainm[a + c];
                if (dbl && x < 7) { u8 z = m->auxm[a + c]; v = ((z << 1) & 0xEE) | ((z >> 3) & 0x11); }
                px(fb, c * 14 + x, y, pal[hi ? v >> 4 : v & 15]);
            }
        } else {
            u16 a = 0x2000 + (dpage(m) ? 0x2000 : 0) + (y & 7) * 0x400 + ((y >> 3) & 7) * 0x80 + (y >> 6) * 40;
            if (m->col80 && m->dhires) {
                u8 d[564] = {0};
                for (int c = 0; c < 80; c++) { u8 v = (c & 1 ? m->mainm : m->auxm)[a + c / 2];
                    for (int x = 0; x < 7; x++) d[c * 7 + x] = v >> x & 1; }
                for (int x = 0; x < 560; x++) { int q = x & ~3, v = d[q] | d[q+1] << 1 | d[q+2] << 2 | d[q+3] << 3;
                    px(fb, x, y, pal[((v << 1) & 15) | v >> 3]); }
            } else {
                u8 d[282] = {0}, h[282] = {0};
                for (int c = 0; c < 40; c++) { u8 v = m->mainm[a + c];
                    for (int x = 0; x < 7; x++) { d[1 + c * 7 + x] = v >> x & 1; h[1 + c * 7 + x] = v >> 7; } }
                for (int x = 0; x < 280; x++) {
                    int i = x + 1; const u8 *col = K;
                    if (d[i] && (d[i-1] || d[i+1])) col = W;
                    else if (d[i] || (d[i-1] && d[i+1])) {
                        int odd = d[i] ? x & 1 : !(x & 1);
                        col = pal[h[i] ? (odd ? 9 : 6) : (odd ? 12 : 3)];
                    }
                    px(fb, x * 2, y, col); px(fb, x * 2 + 1, y, col);
                }
            }
        }
    }
}
