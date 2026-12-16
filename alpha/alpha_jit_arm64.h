/* alpha_jit_arm64.h - AArch64 Linux backend for the Alpha JIT

   Copyright (c) 2026, MIAI-MUSIF
   See LICENSE.txt for license terms.

   Included by alpha_cpu.c. Each block follows AAPCS64 and returns the
   number of completed instructions. A short count requests interpretation
   of the next word. An extra count signals a taken conditional branch or
   a store that synchronized the CPU state. Both end a block. */

#ifndef ALPHA_JIT_ARM64_H_
#define ALPHA_JIT_ARM64_H_

typedef uint32 (*A64_BLOCK) (t_uint64 *regs, uint32 remaining);

typedef struct {
    uint32 code[JIT_MAX_LEN * 32 + 32];
    uint32 used;
    } A64_CODE;

static void a64_emit (A64_CODE *c, uint32 word)
{
if (c->used < sizeof (c->code) / sizeof (c->code[0]))
    c->code[c->used] = word;
c->used++;
}

/* X19 holds R, W20 the event budget. X0-X3 and X16 are scratch. */
static void a64_imm (A64_CODE *c, uint32 rd, t_uint64 value)
{
uint32 shift;

a64_emit (c, 0xD2800000 | ((value & 0xFFFF) << 5) | rd);  /* MOVZ */
for (shift = 16; shift < 64; shift += 16) {
    uint32 part = (uint32) (value >> shift) & 0xFFFF;
    if (part)
        a64_emit (c, 0xF2800000 | (shift << 17) | (part << 5) | rd);
    }
}

static void a64_read (A64_CODE *c, uint32 rd, uint32 reg)
{
if (reg == 31)
    a64_emit (c, 0xAA1F03E0 | rd);                     /* MOV Xd,XZR */
else a64_emit (c, 0xF9400260 | (reg << 10) | rd);     /* LDR Xd,[X19,#8*reg] */
}

static void a64_write (A64_CODE *c, uint32 reg)
{
if (reg != 31)
    a64_emit (c, 0xF9000260 | (reg << 10));            /* STR X0,[X19,#8*reg] */
}

static void a64_call (A64_CODE *c, uintptr_t target)
{
a64_imm (c, 16, target);
a64_emit (c, 0xD63F0200);                              /* BLR X16 */
}

static void a64_return (A64_CODE *c)
{
a64_emit (c, 0xF9400BFE);                              /* LDR X30,[SP,#16] */
a64_emit (c, 0xA8C253F3);                              /* LDP X19,X20,[SP],#32 */
a64_emit (c, 0xD65F03C0);                              /* RET */
}

static void a64_bool (A64_CODE *c, uint32 cond)
{
a64_emit (c, 0x1A9F07E0 | ((cond ^ 1) << 12));         /* CSET W0,cond */
}

/* Only non-trapping operations admitted by jit_can reach this emitter. */
static void a64_opr (A64_CODE *c, uint32 w)
{
uint32 op = I_GETOP (w), fn = I_GETIFNC (w), rc = I_GETRC (w);
uint32 ins = 0, cond = 0, scale = 0;
t_bool sext = FALSE;

if (rc == 31)
    return;
switch (op) {
    case OP_IALU:
        switch (fn) {
            case 0x1D: cond = 3; break;                 /* LO */
            case 0x2D: cond = 0; break;                 /* EQ */
            case 0x3D: cond = 9; break;                 /* LS */
            case 0x4D: cond = 11; break;                /* LT */
            case 0x6D: cond = 13; break;                /* LE */
            case 0x0F: goto helper;                     /* CMPBGE */
            default:
                ins = (fn & 8) ? 0xCB010000 : 0x8B010000; /* SUB/ADD X0,X0,X1 */
                sext = !(fn & 0x20);
                scale = (fn & 2) ? ((fn & 16) ? 3 : 2) : 0;
                break;
            }
        break;
    case OP_ILOG:
        switch (fn) {
            case 0x00: ins = 0x8A010000; break;         /* AND */
            case 0x08: ins = 0x8A210000; break;         /* BIC */
            case 0x20: ins = 0xAA010000; break;         /* ORR */
            case 0x28: ins = 0xAA210000; break;         /* ORN */
            case 0x40: ins = 0xCA010000; break;         /* EOR */
            case 0x48: ins = 0xCA210000; break;         /* EON */
            default: goto helper;
            }
        break;
    case OP_ISHFT:
        switch (fn) {
            case 0x39: ins = 0x9AC12000; break;         /* LSLV */
            case 0x34: ins = 0x9AC12400; break;         /* LSRV */
            case 0x3C: ins = 0x9AC12800; break;         /* ASRV */
            default: goto helper;
            }
        break;
    case OP_IMUL:
        ins = fn == 0x30 ? 0x9BC17C00 : 0x9B017C00;   /* UMULH/MUL */
        sext = fn == 0;
        break;
    }
a64_read (c, 0, I_GETRA (w));
if (w & I_ILIT)
    a64_imm (c, 1, I_GETLIT8 (w));
else a64_read (c, 1, I_GETRB (w));
if (scale)
    a64_emit (c, 0xD3400000 | ((64 - scale) << 16) | ((63 - scale) << 10));
if (ins)
    a64_emit (c, ins);
else {
    a64_emit (c, 0xEB01001F);                          /* CMP X0,X1 */
    a64_bool (c, cond);
    }
if (sext)
    a64_emit (c, 0x93407C00);                          /* SXTW X0,W0 */
a64_write (c, rc);
return;

helper:
a64_imm (c, 0, w);
a64_call (c, (uintptr_t) jit_opr);
}

/* Retain the checked translation, lock and store-hook paths of the CPU.
   The caller stops before a failed access so the interpreter can fault. */
static uint32 a64_memory (uint32 w, uint32 n, uint32 off, uint32 rem)
{
uint32 op = I_GETOP (w), ra = I_GETRA (w);
t_uint64 base = R[I_GETRB (w)], ea = (base + SEXT_MDSP (I_GETMDSP (w))) & M64;

switch (op) {
    case OP_LDL: return jit_ldl (ea, ra);
    case OP_LDQ: return jit_ldq (ea, ra);
    case OP_LDQ_U: return jit_ldq_u (ea, ra);
    case OP_LDL_L: return jit_ldl_l (ea, ra);
    case OP_LDQ_L: return jit_ldq_l (ea, ra);
    case OP_STL: return jit_stl (ea, ra, n, off, w, rem);
    case OP_STQ: return jit_stq (ea, ra, n, off, w, rem);
    case OP_STQ_U: return jit_stq_u (ea, ra, n, off, w, rem);
    case OP_STL_C: return jit_stl_c (ea, ra, n, off, w, rem);
    case OP_STQ_C: return jit_stq_c (ea, ra, n, off, w, rem);
    case OP_LDBU: case OP_LDWU: case OP_STB: case OP_STW:
        return jit_bwx (ea, w);
    case OP_PAL1B: case OP_PAL1F: {
        t_bool quad = (w & 0x1000) != 0;
        int32 disp = es40_fast || cpu_model == ALPHA_PLATFORM_M300X
            ? (int32) ((w & 0xFFF) ^ 0x800) - 0x800
            : (int32) SEXT_HW_LD_DSP (HW_LD_GETDSP (w));
        uint8 *p;

        ea = (base + disp) & (quad ? ~7ULL : ~3ULL);
        if (ea >= jit_st.pal_limit)
            return 0;
        p = (uint8 *) M + ea;
        if (op == OP_PAL1F)
            memcpy (p, &R[ra], quad ? 8 : 4);
        else if (ra != 31) {
            if (quad)
                memcpy (&R[ra], p, 8);
            else {
                int32 v;
                memcpy (&v, p, 4);
                R[ra] = (t_uint64) (t_int64) v;
                }
            }
        return 1;
        }
    }
return 0;
}

static t_bool a64_translate (JIT_BLK *b, uint32 fo)
{
A64_CODE c;
uint32 i, w, op, ra;
size_t bytes, span;
uint8 *page;

c.used = 0;
a64_emit (&c, 0xA9BE53F3);                             /* STP X19,X20,[SP,#-32]! */
a64_emit (&c, 0xF9000BFE);                             /* STR X30,[SP,#16] */
a64_emit (&c, 0xAA0003F3);                             /* MOV X19,X0 */
a64_emit (&c, 0x2A0103F4);                             /* MOV W20,W1 */
for (i = 0; i < b->len; i++) {
    w = b->w[i];
    op = I_GETOP (w);
    ra = I_GETRA (w);
    switch (op) {
        case OP_IALU: case OP_ILOG: case OP_ISHFT: case OP_IMUL:
            a64_opr (&c, w);
            break;
        case OP_LDA: case OP_LDAH: {
            int32 imm = op == OP_LDA ? (int32) SEXT_MDSP (I_GETMDSP (w))
                                     : (int32) (I_GETMDSP (w) << 16);
            if (ra == 31)
                break;
            a64_read (&c, 0, I_GETRB (w));
            if (imm >= -4095 && imm <= 4095)
                a64_emit (&c, (imm < 0 ? 0xD1000000 : 0x91000000) |
                    ((uint32) (imm < 0 ? -imm : imm) << 10));
            else {
                a64_imm (&c, 1, (t_uint64) (t_int64) imm);
                a64_emit (&c, 0x8B010000);
                }
            a64_write (&c, ra);
            break;
            }
        case OP_MISC: case OP_BR: case OP_BSR: case OP_JMP:
            break;
        case OP_BLBC: case OP_BEQ: case OP_BLT: case OP_BLE:
        case OP_BLBS: case OP_BNE: case OP_BGE: case OP_BGT: {
            static const uint8 cc[] = { 0, 0, 11, 13, 1, 1, 10, 12 };

            a64_read (&c, 0, ra);
            if (op == OP_BLBC || op == OP_BLBS)
                a64_emit (&c, 0xF240001F);             /* TST X0,#1 */
            else a64_emit (&c, 0xF100001F);            /* CMP X0,#0 */
            a64_bool (&c, cc[op & 7]);
            a64_emit (&c, 0x11000000 | (b->len << 10));
            break;
            }
        default:
            if (ra == 31 && !jit_isstore (w) && op != OP_PAL1B)
                break;
            a64_imm (&c, 0, w);
            a64_imm (&c, 1, i + 1);
            a64_imm (&c, 2, fo + (i + 1) * 4);
            a64_emit (&c, 0x2A1403E3);                 /* MOV W3,W20 */
            a64_call (&c, (uintptr_t) a64_memory);
            a64_emit (&c, 0x7100041F);                 /* CMP W0,#1 */
            a64_emit (&c, 0x540000A0);                 /* B.EQ past early return */
            a64_emit (&c, 0x11000000 | (i << 10));     /* i on miss, i+2 on sync */
            a64_return (&c);
            break;
        }
    }
if (!jit_cbr (b->w[b->len - 1]))
    a64_imm (&c, 0, b->len);
a64_return (&c);
bytes = c.used * sizeof (uint32);
if (bytes > sizeof (c.code) || bytes > (size_t) (jit_code + JIT_CODE_SIZE - JIT_COLD_SIZE - jit_hot))
    return FALSE;

/* Translation only runs outside generated code. Keep writable and
   executable permissions separate, including after a buffer reset. */
page = (uint8 *) ((uintptr_t) jit_hot & ~(jit_page_size - 1));
span = (size_t) (jit_hot - page) + bytes;
if (mprotect (page, span, PROT_READ | PROT_WRITE))
    return FALSE;
memcpy (jit_hot, c.code, bytes);
__builtin___clear_cache ((char *) jit_hot, (char *) jit_hot + bytes);
if (mprotect (page, span, PROT_READ | PROT_EXEC)) {
    jit_flush_pending = TRUE;
    return FALSE;
    }
b->chain = jit_hot;
jit_hot += bytes;
return TRUE;
}

/* Chain only within the validated fetch page. Check after every store,
   including a store through an alias of the page containing this block. */
static uint32 a64_run (const uint8 *fmem, JIT_PAGE *pg, JIT_BLK *b,
    uint32 fo, uint32 rem)
{
uint32 count, w, op, ra, next, reason;
t_uint64 target;

for (;;) {
    if (memcmp (fmem + fo, b->w, b->len * 4)) {
        jit_st.rem = rem;
        jit_st.off = fo;
        jit_st.rel = (int32) fo;
        return JIT_STALE;
        }
    count = ((A64_BLOCK) b->chain) (R, rem);
    if (count < b->len) {
        if (count)
            jit_st.ir = b->w[count - 1];
        jit_st.rem = rem - count;
        jit_st.off = fo + count * 4;
        return JIT_SLOW;
        }
    rem -= b->len;
    next = fo + b->len * 4;
    w = b->w[b->len - 1];
    jit_st.ir = w;
    op = I_GETOP (w);
    reason = JIT_NEXT_SEQ;
    if (jit_last (w) || (count > b->len && jit_cbr (w))) {
        ra = I_GETRA (w);
        target = R[I_GETRB (w)];                       /* JMP may overwrite Rb */
        pcq[pcq_p = (pcq_p - 1) & PCQ_MASK] = (jit_st.pcbase + next - 4) & M64;
        if (jit_last (w) && ra != 31)
            R[ra] = (jit_st.pclink + next) & M64;
        if (op == OP_JMP) {
            jit_st.abs = (target & ~3ULL) | jit_st.pclow;
            jit_st.rem = rem;
            jit_st.off = next;
            return JIT_ABS;
            }
        jit_st.rel = (int32) (SEXT_BDSP (I_GETBDSP (w)) << 2);
        if (next + jit_st.rel > VA_M_OFF) {
            jit_st.rem = rem;
            jit_st.off = next;
            return JIT_FAR;
            }
        next += jit_st.rel;
        reason = JIT_NEXT_TAKEN;
        }
    else if (count > b->len)
        return JIT_STORE_OUT;
    fo = next;
    if (fo > VA_M_OFF || !(b = pg->blk[fo >> 2]) || rem < b->len) {
        jit_st.rem = rem;
        jit_st.off = fo;
        return reason;
        }
    }
}

#endif
