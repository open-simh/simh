/* alpha_jit_arm64.h - AArch64 backend for the Alpha JIT

   Copyright (c) 2026, MIAI-MUSIF
   See LICENSE.txt for license terms.

   Included by alpha_cpu.c. A shared AAPCS64 entry saves the callee-saved
   registers once per chain. Each block checks its own event budget and
   instruction words before executing, even after a page change. */

#ifndef ALPHA_JIT_ARM64_H_
#define ALPHA_JIT_ARM64_H_

typedef uint32 (*A64_ENTRY) (t_uint64 *, uint32, const JIT_ROW *, const uint8 *,
    const uint8 *const *, JIT_STATE *, int32 *, t_uint64 *, const uint8 *);

/* X19 = R, W20 = remaining events, X21 = translation rows, X22 = fetch
   page, X23 = entry table, X24 = CPU state, X25 = &pcq_p, X26 = pcq,
   W27 = last completed word. The ninth argument is the initial entry. */
static const uint32 a64_entry[] = {
    0xA9BB53F3, 0xA9015BF5, 0xA90263F7, 0xA9036BF9, 0xA9047BFB, /* STP */
    0xAA0003F3, 0x2A0103F4, 0xAA0203F5, 0xAA0303F6,  /* MOV X19-X22,X0-X3 */
    0xAA0403F7, 0xAA0503F8, 0xAA0603F9, 0xAA0703FA,  /* MOV X23-X26,X4-X7 */
    0x2A1F03FB, 0xF9402BF0, 0xD61F0200               /* clear IR, LDR X16,[SP,#80], BR X16 */
    };

static const uint32 a64_leave[] = {
    0x29000714, 0xB9000B1B,                           /* save remaining, offset and IR */
    0xA9447BFB, 0xA9436BF9, 0xA94263F7, 0xA9415BF5, 0xA8C553F3, /* LDP */
    0xD65F03C0                                        /* RET */
    };

/* The row has already passed the full page and access checks. Restore
   the data mini TLB on a tag change, following fast_dpa_mapped's NLU
   rule. X2 points to the row, X4 to the mini TLB. Preserve X0 and X3. */
static const uint32 a64_mini_refill[] = {
    0xA9421845, 0xA9001885,                           /* LDP/STP X5,X6 */
    0xB9401845,                                       /* LDR W5,[X2,#idx] */
    0xF9400306 | (offsetof (JIT_STATE, nlu) << 7),
    0xB94000C7, 0x6B0500FF, 0x540000E1,              /* if (*nlu != idx) return */
    0xF9400307 | (offsetof (JIT_STATE, abox14) << 7),
    0xB94000E7, 0x37480087,                           /* TBNZ W7,#9,return */
    0x110004A5, 0x120014A5, 0xB90000C5,              /* *nlu = (idx + 1) & 63 */
    0xD65F03C0                                        /* RET */
    };

#define A64_MINI_OFFSET (sizeof (a64_entry) + sizeof (a64_leave))

typedef char a64_layout_check[(offsetof (JIT_STATE, rem) == 0 &&
    offsetof (JIT_STATE, off) == 4 && offsetof (JIT_STATE, ir) == 8 &&
    offsetof (JIT_ROW, rtag) == 0 && offsetof (JIT_ROW, wtag) == 8 &&
    offsetof (JIT_ROW, bias) == 16 && sizeof (JIT_ROW) == 64 &&
    offsetof (JIT_ROW, idx) == 24 && offsetof (JIT_ROW, mini) == 32 &&
    sizeof (TLBENT) == 16 && offsetof (TLBENT, tag) == 0 &&
    offsetof (TLBENT, pfn) == 8 && offsetof (TLBENT, pte) == 12 &&
    DTLB_SIZE == 64 && EV4_ABOX_DTB_RR == (1u << 9) &&
    A64_MINI_OFFSET + sizeof (a64_mini_refill) <= JIT_SHARED_SIZE &&
    VA_N_OFF == 13 && PCQ_MASK == 63 && sizeof (void *) == 8) ? 1 : -1];

typedef struct {
    uint32 code[JIT_MAX_LEN * 56 + 96];
    const uint32 *words;
    uint32 used;
    uint32 result;                                      /* guest copy still in X0, or 31 */
    } A64_CODE;

static void a64_emit (A64_CODE *c, uint32 word)
{
if (c->used < sizeof (c->code) / sizeof (c->code[0]))
    c->code[c->used] = word;
c->used++;
}

/* X0-X7 and X16 are scratch. */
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
if (reg != 31 && reg == c->result) {
    if (rd)
        a64_emit (c, 0xAA0003E0 | rd);                 /* MOV Xd,X0 */
    return;
    }
if (reg == 31)
    a64_emit (c, 0xAA1F03E0 | rd);                     /* MOV Xd,XZR */
else a64_emit (c, 0xF9400260 | (reg << 10) | rd);     /* LDR Xd,[X19,#8*reg] */
}

static void a64_write (A64_CODE *c, uint32 reg)
{
c->result = reg;
if (reg != 31)
    a64_emit (c, 0xF9000260 | (reg << 10));            /* STR X0,[X19,#8*reg] */
}

static void a64_call (A64_CODE *c, uintptr_t target)
{
c->result = 31;
a64_imm (c, 16, target);
a64_emit (c, 0xD63F0200);                              /* BLR X16 */
}

static void a64_return (A64_CODE *c, uint32 reason)
{
uint32 back;

a64_imm (c, 0, reason);
back = ((uint32) (jit_hot - jit_code) - sizeof (a64_entry)) / 4 + c->used;
a64_emit (c, 0x14000000 | ((0u - back) & 0x3FFFFFF)); /* B shared epilogue */
}

static void a64_exit (A64_CODE *c, uint32 reason, uint32 off)
{
a64_imm (c, 1, off);
a64_return (c, reason);
}

/* Fix up a local 19-bit conditional branch or literal load. */
static void a64_patch (A64_CODE *c, uint32 at)
{
if (at < sizeof (c->code) / sizeof (c->code[0]))
    c->code[at] |= (c->used - at) << 5;
}

static void a64_bool (A64_CODE *c, uint32 cond)
{
a64_emit (c, 0x1A9F07E0 | ((cond ^ 1) << 12));         /* CSET W0,cond */
}

/* The variable shifts use the low six bits of the bit count, so scaling
   by eight selects the low three bits of the Alpha byte offset. */
static void a64_bytes (A64_CODE *c, uint32 fn)
{
uint32 bits = 8u << ((fn >> 4) & 3);
uint32 mask = (bits - 1) << 10;
t_bool high = (fn & 0x40) != 0;

a64_emit (c, 0xD37DF021);                             /* LSL X1,X1,#3 */
if (high)
    a64_emit (c, 0xCB0103E1);                         /* NEG X1,X1 */
switch (fn & 15) {
    case 6: case 10:                                   /* EXTxx */
        a64_emit (c, high ? 0x9AC12000 : 0x9AC12400);  /* LSLV/LSRV X0,X0,X1 */
        if (bits < 64)
            a64_emit (c, 0x92400000 | mask);           /* AND X0,X0,#mask */
        break;
    case 11: case 7:                                   /* INSxx */
        if (bits < 64)
            a64_emit (c, 0x92400000 | mask);
        a64_emit (c, high ? 0x9AC12400 : 0x9AC12000);  /* LSRV/LSLV X0,X0,X1 */
        if (high) {                                    /* No high bytes at offset zero */
            a64_emit (c, 0xF240143F);                  /* TST X1,#63 */
            a64_emit (c, 0x9A9F1000);                  /* CSEL X0,X0,XZR,NE */
            }
        break;
    case 2:                                            /* MSKxx */
        a64_emit (c, bits == 64 ? 0x92800002 : 0xB24003E2 | mask); /* MOV X2,#mask */
        a64_emit (c, high ? 0x9AC12442 : 0x9AC12042);  /* LSRV/LSLV X2,X2,X1 */
        if (high) {
            a64_emit (c, 0xF240143F);                  /* TST X1,#63 */
            a64_emit (c, 0x9A9F1042);                  /* CSEL X2,X2,XZR,NE */
            }
        a64_emit (c, 0x8A220000);                      /* BIC X0,X0,X2 */
        break;
    }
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
            case 0x0F:                                  /* CMPBGE */
#if defined (__ARM_NEON)
                break;
#else
                goto helper;
#endif
            default:
                ins = (fn & 8) ? 0xCB010000 : 0x8B010000; /* SUB/ADD X0,X0,X1 */
                sext = !(fn & 0x20);
                scale = (fn & 2) ? ((fn & 16) ? 3 : 2) : 0;
                break;
            }
        break;
    case OP_ILOG:
        switch (fn) {
            case 0x14: cond = 1; break;                 /* CMOVLBS */
            case 0x16: cond = 0; break;                 /* CMOVLBC */
            case 0x24: cond = 0; break;                 /* CMOVEQ */
            case 0x26: cond = 1; break;                 /* CMOVNE */
            case 0x44: cond = 11; break;                /* CMOVLT */
            case 0x46: cond = 10; break;                /* CMOVGE */
            case 0x64: cond = 13; break;                /* CMOVLE */
            case 0x66: cond = 12; break;                /* CMOVGT */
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
            case 0x30: case 0x31:                      /* ZAP/ZAPNOT */
                if (w & I_ILIT) {
                    uint32 m = I_GETLIT8 (w);

                    a64_read (c, 0, I_GETRA (w));
                    a64_imm (c, 1, byte_zap (M64, fn == 0x30 ? m : ~m));
                    a64_emit (c, 0x8A010000);           /* AND X0,X0,X1 */
                    a64_write (c, rc);
                    return;
                    }
#if !defined (__ARM_NEON)
                goto helper;
#endif
                break;
            }
        break;
    case OP_IMUL:
        ins = fn == 0x30 ? 0x9BC17C00 : 0x9B017C00;   /* UMULH/MUL */
        sext = fn == 0;
        break;
    }
/* Read the other operands before replacing the previous X0 value. */
if (op == OP_ILOG && !ins)
    a64_read (c, 2, rc);
if (w & I_ILIT)
    a64_imm (c, 1, I_GETLIT8 (w));
else a64_read (c, 1, I_GETRB (w));
a64_read (c, 0, I_GETRA (w));
if (scale)
    a64_emit (c, 0xD3400000 | ((64 - scale) << 16) | ((63 - scale) << 10));
if (ins)
    a64_emit (c, ins);
#if defined (__ARM_NEON)
else if (op == OP_IALU && fn == 0x0F) {
    /* Pack the eight unsigned comparison results into one byte. */
    a64_emit (c, 0x9E670000);                          /* FMOV D0,X0 */
    a64_emit (c, 0x9E670021);                          /* FMOV D1,X1 */
    a64_emit (c, 0x2E213C00);                          /* CMHS V0.8B,V0.8B,V1.8B */
    a64_imm (c, 2, 0x8040201008040201ULL);
    a64_emit (c, 0x9E670041);                          /* FMOV D1,X2 */
    a64_emit (c, 0x0E211C00);                          /* AND V0.8B,V0.8B,V1.8B */
    a64_emit (c, 0x0E31B800);                          /* ADDV B0,V0.8B */
    a64_emit (c, 0x0E013C00);                          /* UMOV W0,V0.B[0] */
    }
else if (op == OP_ISHFT && (fn == 0x30 || fn == 0x31)) {
    a64_emit (c, 0x0E010C20);                          /* DUP V0.8B,W1 */
    a64_imm (c, 2, 0x8040201008040201ULL);
    a64_emit (c, 0x9E670041);                          /* FMOV D1,X2 */
    a64_emit (c, 0x0E218C00);                          /* CMTST V0.8B,V0.8B,V1.8B */
    a64_emit (c, 0x9E660001);                          /* FMOV X1,D0 */
    a64_emit (c, fn == 0x30 ? 0x8A210000 : 0x8A010000); /* BIC/AND X0,X0,X1 */
    }
#endif
else if (op == OP_ISHFT)
    a64_bytes (c, fn);
else if (op == OP_ILOG) {
    if (fn == 0x14 || fn == 0x16)
        a64_emit (c, 0xF240001F);                      /* TST X0,#1 */
    else a64_emit (c, 0xF100001F);                     /* CMP X0,#0 */
    a64_emit (c, 0x9A820020 | (cond << 12));           /* CSEL X0,X1,X2,cond */
    }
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

static void a64_add_offset (A64_CODE *c, int32 imm)
{
if (!imm)
    return;
if (imm >= -4095 && imm <= 4095)
    a64_emit (c, (imm < 0 ? 0xD1000000 : 0x91000000) |
        ((uint32) (imm < 0 ? -imm : imm) << 10));
else {
    a64_imm (c, 1, (t_uint64) (t_int64) imm);
    a64_emit (c, 0x8B010000);
    }
}

/* Emit the checked C call for RAM misses, PAL transfers, locked operations
   and disabled inline accesses. A return code of 2 includes the store. */
static void a64_access (A64_CODE *c, uint32 w, uint32 i, uint32 fo)
{
uint32 ok, failed;

a64_imm (c, 0, w);
a64_imm (c, 1, i + 1);
a64_imm (c, 2, fo + (i + 1) * 4);
a64_emit (c, 0x2A1403E3);                             /* MOV W3,W20 */
a64_call (c, (uintptr_t) a64_memory);
a64_emit (c, 0x7100041F);                             /* CMP W0,#1 */
ok = c->used;
a64_emit (c, 0x54000000);                             /* B.EQ continue */
if (jit_isstore (w)) {
    failed = c->used;
    a64_emit (c, 0x34000000);                         /* CBZ W0,failed */
    a64_exit (c, JIT_STORE_OUT, fo + (i + 1) * 4);
    a64_patch (c, failed);
    }
if (i) {
    a64_imm (c, 27, c->words[i - 1]);
    a64_emit (c, 0x51000294 | (i << 10));             /* SUB W20,W20,#i */
    }
a64_exit (c, JIT_SLOW, fo + i * 4);
a64_patch (c, ok);
}

typedef struct {
    uint32 align, miss, resume;
    } A64_REFILL;

/* Both CPU families install tags only for complete RAM pages. Legacy
   write tags also require that no platform store hook needs the write.
   A tag miss or alignment fault takes the original checked path. */
static void a64_ram_access (A64_CODE *c, uint32 w, uint32 i, uint32 fo,
    A64_REFILL *refill)
{
uint32 op = I_GETOP (w), ra = I_GETRA (w), shift;
t_bool store = jit_isstore (w);
static const uint32 loads[] = { 0x38636800, 0x78636800, 0xB8A36800, 0xF8636800 };
static const uint32 stores[] = { 0x38236801, 0x78236801, 0xB8236801, 0xF8236801 };

switch (op) {
    case OP_LDBU: case OP_STB: shift = 0; break;
    case OP_LDWU: case OP_STW: shift = 1; break;
    case OP_LDL: case OP_STL: shift = 2; break;
    case OP_LDQ: case OP_STQ: case OP_LDQ_U: case OP_STQ_U: shift = 3; break;
    default:
        a64_access (c, w, i, fo);
        return;
    }
a64_read (c, 0, I_GETRB (w));
c->result = 31;                                        /* X0 now holds an address */
a64_add_offset (c, (int32) SEXT_MDSP (I_GETMDSP (w)));
if (op == OP_LDQ_U || op == OP_STQ_U)
    a64_emit (c, 0x927DF000);                          /* AND X0,X0,#-8 */
else if (shift) {
    a64_emit (c, 0xF240001F | ((shift - 1) << 10));   /* TST X0,#alignment-1 */
    refill->align = c->used;
    a64_emit (c, 0x54000001);                          /* B.NE slow */
    }
a64_emit (c, 0xD34D5002);                             /* UBFX X2,X0,#13,#8 */
a64_emit (c, 0x8B021AA2);                             /* ADD X2,X21,X2,LSL #6 */
a64_emit (c, store ? 0xF9400443 : 0xF9400043);         /* LDR X3,[X2,#wtag/rtag] */
a64_emit (c, 0xEB40347F);                             /* CMP X3,X0,LSR #13 */
a64_emit (c, 0xF9400843);                             /* LDR X3,[X2,#bias] */
refill->miss = c->used;
a64_emit (c, 0x54000001);                             /* B.NE slow */
if (!es40_fast) {
    uint32 back;

    a64_emit (c, 0xF9400304 | (offsetof (JIT_STATE, dmini) << 7));
    a64_emit (c, 0xB9400085);                          /* LDR W5,[X4,#tag] */
    a64_emit (c, 0xB9402041);                          /* LDR W1,[X2,#mini] */
    a64_emit (c, 0x6B0100BF);                          /* CMP W5,W1 */
    a64_emit (c, 0x54000040);                          /* B.EQ hit */
    back = ((uint32) (jit_hot - jit_code) - A64_MINI_OFFSET) / 4 + c->used;
    a64_emit (c, 0x94000000 | ((0u - back) & 0x3FFFFFF)); /* BL mini refill */
    }
if (store) {
    a64_read (c, 1, ra);
    a64_emit (c, stores[shift]);                       /* STR [X0,X3] */
    }
else {
    a64_emit (c, loads[shift]);                        /* LDR [X0,X3] */
    a64_write (c, ra);
    }
refill->resume = c->used;
}

/* The entry table is updated when a stale block is removed or replaced.
   Every destination starts with the budget and code checks below. */
static void a64_chain (A64_CODE *c, uint32 next, uint32 reason)
{
if (next <= VA_M_OFF) {
    a64_emit (c, 0xF94002F0 | ((next >> 2) << 10));    /* LDR X16,[X23,#slot*8] */
    a64_emit (c, 0xB4000050);                          /* CBZ X16,exit */
    a64_emit (c, 0xD61F0200);                          /* BR X16 */
    }
a64_exit (c, reason, next);
}

/* The shared transfer helper validates the fetch and the native entry.
   Return the entry table alongside the target in X0/X1 (AAPCS64). */
typedef struct {
    const uint8 *entry;
    const uint8 *const *table;
    } A64_XRET;

static A64_XRET a64_xfer (t_uint64 target, uint32 rem)
{
JIT_XRET nx = jit_xfer (target, rem);
A64_XRET result = { nx.entry, NULL };

if (nx.entry) {
    uintptr_t off = (uintptr_t) nx.fmem - (uintptr_t) M;

    jit_st.fmem = nx.fmem;
    result.table = jit_tab[off >> VA_N_OFF]->ent;
    }
else jit_st.abs = target;
return result;
}

/* X0 holds the complete target. Publish IR before a possible fetch fault. */
static void a64_cross (A64_CODE *c, uint32 next)
{
a64_emit (c, 0xB9000B1B);                             /* STR W27,[X24,#ir] */
a64_emit (c, 0x2A1403E1);                             /* MOV W1,W20 */
a64_call (c, (uintptr_t) a64_xfer);
a64_emit (c, 0xB4000080);                             /* CBZ X0,exit */
a64_emit (c, 0xAA0103F7);                             /* MOV X23,X1 */
a64_emit (c, 0xF9400316 | (offsetof (JIT_STATE, fmem) << 7));
a64_emit (c, 0xD61F0000);                             /* BR X0 */
a64_exit (c, JIT_ABS, next);
}

static void a64_transfer (A64_CODE *c, uint32 w, uint32 next)
{
uint32 ra = I_GETRA (w), op = I_GETOP (w);
uint32 rel = (uint32) (SEXT_BDSP (I_GETBDSP (w)) << 2);

c->result = 31;
a64_emit (c, 0xF9400300 | (offsetof (JIT_STATE, pcbase) << 7));
a64_add_offset (c, (int32) next - 4);
a64_emit (c, 0xB9400321);                             /* LDR W1,[X25] */
a64_emit (c, 0x51000421);                             /* SUB W1,W1,#1 */
a64_emit (c, 0x12001421);                             /* AND W1,W1,#63 */
a64_emit (c, 0xB9000321);                             /* STR W1,[X25] */
a64_emit (c, 0xF8217B40);                             /* STR X0,[X26,X1,LSL #3] */
if (op == OP_JMP)
    a64_read (c, 2, I_GETRB (w));                      /* read target before link */
if (jit_last (w) && ra != 31) {
    a64_emit (c, 0xF9400300 | (offsetof (JIT_STATE, pclink) << 7));
    a64_add_offset (c, (int32) next);
    a64_write (c, ra);
    }
if (op == OP_JMP) {
    uint32 cross;

    a64_emit (c, 0xF9400300 | (offsetof (JIT_STATE, pclow) << 7));
    a64_emit (c, 0x927EF442);                         /* AND X2,X2,#-4 */
    a64_emit (c, 0xAA020000);                         /* ORR X0,X0,X2 */
    a64_emit (c, 0xF9400301 | (offsetof (JIT_STATE, pcbase) << 7));
    a64_emit (c, 0xCA000021);                         /* EOR X1,X1,X0 */
    a64_emit (c, 0xD34DFC21);                         /* LSR X1,X1,#13 */
    cross = c->used;
    a64_emit (c, 0xB5000001);                         /* CBNZ X1,cross */
    a64_emit (c, 0xD3423001);                         /* UBFX X1,X0,#2,#11 */
    a64_emit (c, 0xF8617AF0);                         /* LDR X16,[X23,X1,LSL #3] */
    a64_emit (c, 0xB4000050);                         /* CBZ X16,miss */
    a64_emit (c, 0xD61F0200);                         /* BR X16 */
    a64_emit (c, 0x531E7421);                         /* LSL W1,W1,#2 */
    a64_return (c, JIT_NEXT_TAKEN);
    a64_patch (c, cross);
    a64_cross (c, next);
    }
else if (next + rel <= VA_M_OFF)
    a64_chain (c, next + rel, JIT_NEXT_TAKEN);
else {
    a64_emit (c, 0xF9400300 | (offsetof (JIT_STATE, pcbase) << 7));
    a64_add_offset (c, (int32) (next + rel));
    a64_cross (c, next);
    }
}

/* An earlier store can rewrite the rest of the block. Check words up
   to and including the next store immediately before executing them. */
static void a64_check (A64_CODE *c, uint32 fo, uint32 i, uint32 len,
    uint32 *literal, uint32 *changed)
{
uint32 end = i;

while (end + 1 < len && !jit_isstore (c->words[end]))
    end++;
for (; i <= end; i++) {
    uint32 off = fo + i * 4;
    t_bool pair = !(off & 4) && i < end;

    a64_emit (c, (pair ? 0xF94002C1 : 0xB94002C1) | ((off >> (pair ? 3 : 2)) << 10));
    literal[i] = c->used;
    a64_emit (c, pair ? 0x58000002 : 0x18000002);     /* LDR X2/W2,literal */
    a64_emit (c, 0xEB02003F);                         /* CMP X1,X2 */
    changed[i] = c->used;
    a64_emit (c, 0x54000001);                         /* B.NE stale */
    if (pair)
        i++;
    }
}

static void a64_commit (A64_CODE *c, uint32 n)
{
a64_emit (c, 0x51000294 | (n << 10));                 /* SUB W20,W20,#n */
a64_imm (c, 27, c->words[n - 1]);
}

static t_bool a64_translate (JIT_BLK *b, uint32 fo)
{
A64_CODE c;
uint32 i, j, w, op, ra, budget, next = fo + b->len * 4;
uint32 literal[JIT_MAX_LEN] = { 0 }, changed[JIT_MAX_LEN], taken[JIT_MAX_LEN] = { 0 };
A64_REFILL refill[JIT_MAX_LEN] = { { 0 } };
size_t bytes;
#if !defined (__APPLE__)
size_t span;
uint8 *page;
#endif

c.used = 0;
c.result = 31;
c.words = b->w;
a64_emit (&c, 0x7100029F | (b->len << 10));            /* CMP W20,#len */
budget = c.used;
a64_emit (&c, 0x54000003);                             /* B.LO budget */
for (i = 0; i < b->len; i++) {
    if (i == 0 || jit_isstore (b->w[i - 1]))
        a64_check (&c, fo, i, b->len, literal, changed);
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
            a64_add_offset (&c, imm);
            a64_write (&c, ra);
            break;
            }
        case OP_PAL19: case OP_PAL1D: {
            uint32 allowed;

            /* A cached PAL page can be reached outside PAL mode. */
            a64_emit (&c, 0xF9400302 | (offsetof (JIT_STATE, pal_limit) << 7));
            allowed = c.used;
            a64_emit (&c, 0xB5000002);                  /* CBNZ X2,allowed */
            if (i)
                a64_commit (&c, i);
            a64_exit (&c, JIT_SLOW, fo + i * 4);
            a64_patch (&c, allowed);
            a64_imm (&c, 2, (uintptr_t) &ev5_paltemp[w & 31]);
            if (op == OP_PAL1D) {
                a64_read (&c, 1, ra);
                a64_emit (&c, 0xF9000041);              /* STR X1,[X2] */
                }
            else if (ra != 31) {
                a64_emit (&c, 0xF9400040);              /* LDR X0,[X2] */
                a64_write (&c, ra);
                }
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
            taken[i] = c.used;
            a64_emit (&c, 0x54000000 | cc[op & 7]);
            c.result = ra;
            break;
            }
        default:
            if (ra == 31 && !jit_isstore (w) && op != OP_PAL1B)
                break;
            if (JIT_NROWS == 256 &&
                (jit_flags & (jit_isstore (w) ? JF_ST : JF_LD)))
                a64_ram_access (&c, w, i, fo, &refill[i]);
            else a64_access (&c, w, i, fo);
            break;
        }
    }
w = b->w[b->len - 1];
a64_commit (&c, b->len);
if (jit_last (w))
    a64_transfer (&c, w, next);
else a64_chain (&c, next, JIT_NEXT_SEQ);

/* Only the taken path pays for a PC queue update and a transfer. */
for (i = 0; i < b->len; i++) {
    if (taken[i]) {
        a64_patch (&c, taken[i]);
        a64_commit (&c, i + 1);
        a64_transfer (&c, b->w[i], fo + (i + 1) * 4);
        }
    }
a64_patch (&c, budget);
a64_exit (&c, JIT_NEXT_TAKEN, fo);
for (i = 0; i < b->len; i = j) {
    for (j = i; j < b->len; ) {
        if (literal[j])
            a64_patch (&c, changed[j]);
        if (jit_isstore (b->w[j++]))
            break;
        }
    /* Drop the original translation, but resume after completed stores. */
    if (i)
        a64_commit (&c, i);
    a64_imm (&c, 0, fo);
    a64_emit (&c, 0xB9000300 | (offsetof (JIT_STATE, rel) << 8));
    a64_exit (&c, JIT_STALE, fo + i * 4);
    }
/* Keep refills out of the RAM hit path. Restore the forwarded register
   on a successful load before rejoining the rest of the block. */
for (i = 0; i < b->len; i++) {
    if (!refill[i].miss)
        continue;
    if (refill[i].align)
        a64_patch (&c, refill[i].align);
    a64_patch (&c, refill[i].miss);
    w = b->w[i];
    a64_access (&c, w, i, fo);
    if (!jit_isstore (w))
        a64_read (&c, 0, I_GETRA (w));
    a64_emit (&c, 0x14000000 | ((refill[i].resume - c.used) & 0x3FFFFFF));
    }
/* A paired load references two adjacent words through one literal. */
for (i = 0; i < b->len; i++) {
    if (literal[i])
        a64_patch (&c, literal[i]);
    a64_emit (&c, b->w[i]);
    }
bytes = c.used * sizeof (uint32);
if (bytes > sizeof (c.code))
    return FALSE;
if (bytes > (size_t) (jit_code + JIT_CODE_SIZE - JIT_COLD_SIZE - jit_hot)) {
    jit_flush_pending = TRUE;
    return FALSE;
    }

/* Translation only runs outside generated code. Keep writable and
   executable permissions separate, including after a buffer reset. */
#if !defined (__APPLE__)
page = jit_hot == jit_code + JIT_SHARED_SIZE ? jit_code :
    (uint8 *) ((uintptr_t) jit_hot & ~(jit_page_size - 1));
span = (size_t) (jit_hot - page) + bytes;
if (mprotect (page, span, PROT_READ | PROT_WRITE))
    return FALSE;
#endif
if (jit_hot == jit_code + JIT_SHARED_SIZE) {
    memcpy (jit_code, a64_entry, sizeof (a64_entry));
    memcpy (jit_code + sizeof (a64_entry), a64_leave, sizeof (a64_leave));
    memcpy (jit_code + A64_MINI_OFFSET, a64_mini_refill, sizeof (a64_mini_refill));
    __builtin___clear_cache ((char *) jit_code,
        (char *) jit_code + A64_MINI_OFFSET + sizeof (a64_mini_refill));
    }
memcpy (jit_hot, c.code, bytes);
__builtin___clear_cache ((char *) jit_hot, (char *) jit_hot + bytes);
#if !defined (__APPLE__)
if (mprotect (page, span, PROT_READ | PROT_EXEC)) {
    jit_flush_pending = TRUE;
    return FALSE;
    }
#endif
b->chain = jit_hot;
jit_hot += bytes;
return TRUE;
}

static uint32 a64_run (const uint8 *fmem, JIT_PAGE *pg, JIT_BLK *b,
    uint32 fo, uint32 rem)
{
(void) fo;
return ((A64_ENTRY) jit_code) (R, rem, jit_ctx.row, fmem, pg->ent,
    &jit_st, &pcq_p, pcq, b->chain);
}

#endif
