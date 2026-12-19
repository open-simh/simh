/* alpha_jit_x64.h - x86-64 instruction emitter for the Alpha JIT

   Small assembler used by the JIT of alpha_cpu.c (see there).  It only
   writes the encodings the JIT needs, one function per form, to the
   pointer jp.  Registers are numbered as in the hardware encoding. */

#ifndef ALPHA_JIT_X64_H_
#define ALPHA_JIT_X64_H_

#include <string.h>

#define X_RAX   0
#define X_RCX   1
#define X_RDX   2
#define X_RBX   3
#define X_RSP   4
#define X_RBP   5
#define X_RSI   6
#define X_RDI   7
#define X_R8    8
#define X_R9    9
#define X_R10   10
#define X_R11   11
#define X_R12   12
#define X_R13   13
#define X_R14   14
#define X_R15   15
#define X_NOIDX (-1)

/* Condition codes (the low nibble of jcc, setcc, cmovcc). */

#define XC_B    0x2
#define XC_AE   0x3
#define XC_E    0x4
#define XC_NE   0x5
#define XC_BE   0x6
#define XC_A    0x7
#define XC_S    0x8
#define XC_NS   0x9
#define XC_L    0xC
#define XC_GE   0xD
#define XC_LE   0xE
#define XC_G    0xF

/* ALU operation numbers: the /n of the immediate forms. */

#define XA_ADD  0
#define XA_OR   1
#define XA_AND  4
#define XA_SUB  5
#define XA_XOR  6
#define XA_CMP  7

static unsigned char *jp;                               /* emit pointer */

static void x1 (unsigned int b) { *jp++ = (unsigned char) b; }
static void x4 (unsigned int v) { memcpy (jp, &v, 4); jp += 4; }
static void x8 (unsigned long long v) { memcpy (jp, &v, 8); jp += 8; }

/* REX prefix when needed: w = 64-bit operand, reg = ModRM.reg register,
   idx = SIB index register, base = ModRM.rm or SIB base register. */

static void x_rex (unsigned int w, unsigned int reg, int idx, unsigned int base,
    unsigned int force)
{
unsigned int r = 0x40 | (w? 8: 0) | ((reg & 8)? 4: 0) |
    (((idx >= 0) && (idx & 8))? 2: 0) | ((base & 8)? 1: 0);

if ((r != 0x40) || force)
    x1 (r);
}

/* ModRM (+ SIB, displacement) for [base + idx*2^sc + disp]. */

static void x_mem (unsigned int reg, unsigned int base, int idx, unsigned int sc,
    int disp)
{
unsigned int mod, rm = base & 7;
int sib = (idx >= 0) || (rm == 4);

if ((disp == 0) && (rm != 5))
    mod = 0;
else if ((disp >= -128) && (disp <= 127))
    mod = 1;
else mod = 2;
x1 ((mod << 6) | ((reg & 7) << 3) | (sib? 4: rm));
if (sib)
    x1 ((sc << 6) | (((idx >= 0)? (idx & 7): 4) << 3) | rm);
if (mod == 1)
    x1 ((unsigned int) disp & 0xFF);
else if (mod == 2)
    x4 ((unsigned int) disp);
}

/* op r, [mem] and op [mem], r with one-byte opcode (mov 8B/89, add 03/01,
   lea 8D, movsxd 63, cmp 3B/39, ...).  w selects 64-bit. */

static void x_op_m (unsigned int w, unsigned int op, unsigned int reg,
    unsigned int base, int idx, unsigned int sc, int disp)
{
x_rex (w, reg, idx, base, 0);
x1 (op);
x_mem (reg, base, idx, sc, disp);
}

/* Same with a 0F xx opcode. */

static void x_op2_m (unsigned int w, unsigned int op, unsigned int reg,
    unsigned int base, int idx, unsigned int sc, int disp)
{
x_rex (w, reg, idx, base, 0);
x1 (0x0F);
x1 (op);
x_mem (reg, base, idx, sc, disp);
}

/* Register to register: op rm, reg (opcode forms 89, 01, 29, 21, 09, 31,
   39, 85 ...: the register field is the source). */

static void x_rr (unsigned int w, unsigned int op, unsigned int rm, unsigned int reg)
{
x_rex (w, reg, X_NOIDX, rm, 0);
x1 (op);
x1 (0xC0 | ((reg & 7) << 3) | (rm & 7));
}

static void x_mov_rr (unsigned int w, unsigned int dst, unsigned int src)
{
x_rr (w, 0x89, dst, src);
}

/* ALU r/m, imm: add, or, and, sub, xor, cmp (op = XA_*) on a register. */

static void x_alu_ri (unsigned int w, unsigned int op, unsigned int reg, int imm)
{
x_rex (w, 0, X_NOIDX, reg, 0);
if ((imm >= -128) && (imm <= 127)) {
    x1 (0x83);
    x1 (0xC0 | (op << 3) | (reg & 7));
    x1 ((unsigned int) imm & 0xFF);
    }
else {
    x1 (0x81);
    x1 (0xC0 | (op << 3) | (reg & 7));
    x4 ((unsigned int) imm);
    }
}

/* ALU [mem], imm (qword when w, else dword). */

static void x_alu_mi (unsigned int w, unsigned int op, unsigned int base, int idx,
    unsigned int sc, int disp, int imm)
{
x_rex (w, 0, idx, base, 0);
if ((imm >= -128) && (imm <= 127)) {
    x1 (0x83);
    x_mem (op, base, idx, sc, disp);
    x1 ((unsigned int) imm & 0xFF);
    }
else {
    x1 (0x81);
    x_mem (op, base, idx, sc, disp);
    x4 ((unsigned int) imm);
    }
}

/* mov r32, imm32 (zero extends) and mov r64, imm64. */

static void x_mov_ri32 (unsigned int reg, unsigned int imm)
{
x_rex (0, 0, X_NOIDX, reg, 0);
x1 (0xB8 | (reg & 7));
x4 (imm);
}

static void x_mov_ri64 (unsigned int reg, unsigned long long imm)
{
x_rex (1, 0, X_NOIDX, reg, 0);
x1 (0xB8 | (reg & 7));
x8 (imm);
}

/* mov dword [mem], imm32 and mov qword [mem], simm32. */

static void x_mov_mi (unsigned int w, unsigned int base, int idx, unsigned int sc,
    int disp, unsigned int imm)
{
x_rex (w, 0, idx, base, 0);
x1 (0xC7);
x_mem (0, base, idx, sc, disp);
x4 (imm);
}

/* Shifts by an immediate: sub = 4 shl, 5 shr, 7 sar. */

static void x_shift_ri (unsigned int w, unsigned int sub, unsigned int reg,
    unsigned int n)
{
x_rex (w, 0, X_NOIDX, reg, 0);
x1 (0xC1);
x1 (0xC0 | (sub << 3) | (reg & 7));
x1 (n);
}

/* test byte [mem], imm8 */

static void x_test_mb (unsigned int base, int idx, unsigned int sc, int disp,
    unsigned int imm)
{
x_rex (0, 0, idx, base, 0);
x1 (0xF6);
x_mem (0, base, idx, sc, disp);
x1 (imm);
}

/* movups xmm0, [mem] and movups [mem], xmm0 */

static void x_movups_ld (unsigned int base, int idx, unsigned int sc, int disp)
{
x_op2_m (0, 0x10, 0, base, idx, sc, disp);
}

static void x_movups_st (unsigned int base, int idx, unsigned int sc, int disp)
{
x_op2_m (0, 0x11, 0, base, idx, sc, disp);
}

static void x_push (unsigned int reg)
{
x_rex (0, 0, X_NOIDX, reg, 0);
x1 (0x50 | (reg & 7));
}

static void x_pop (unsigned int reg)
{
x_rex (0, 0, X_NOIDX, reg, 0);
x1 (0x58 | (reg & 7));
}

static void x_ret (void) { x1 (0xC3); }

/* jmp r64 and jmp qword [mem] */

static void x_jmp_r (unsigned int reg)
{
x_rex (0, 0, X_NOIDX, reg, 0);
x1 (0xFF);
x1 (0xE0 | (reg & 7));
}

static void x_jmp_m (unsigned int base, int idx, unsigned int sc, int disp)
{
x_rex (0, 0, idx, base, 0);
x1 (0xFF);
x_mem (4, base, idx, sc, disp);
}

/* Jumps.  The rel32 forms return the address of the displacement to patch;
   x_patch32 points a rel32 at a target, x_patch8 a rel8 (0 if it does not
   fit). */

static unsigned char *x_jcc32 (unsigned int cc)
{
x1 (0x0F);
x1 (0x80 | cc);
x4 (0);
return jp - 4;
}

static unsigned char *x_jcc8 (unsigned int cc)
{
x1 (0x70 | cc);
x1 (0);
return jp - 1;
}

static unsigned char *x_jmp32 (void)
{
x1 (0xE9);
x4 (0);
return jp - 4;
}

static unsigned char *x_call32 (void)
{
x1 (0xE8);
x4 (0);
return jp - 4;
}

static void x_patch32 (unsigned char *at, const unsigned char *to)
{
int rel = (int) (to - (at + 4));

memcpy (at, &rel, 4);
}

static int x_patch8 (unsigned char *at, const unsigned char *to)
{
long rel = to - (at + 1);

if ((rel < -128) || (rel > 127))
    return 0;
*at = (unsigned char) rel;
return 1;
}

/* Jump or call to an absolute position in the code buffer. */

static void x_jmp_to (const unsigned char *to)
{
x_patch32 (x_jmp32 (), to);
}

static void x_jcc_to (unsigned int cc, const unsigned char *to)
{
x_patch32 (x_jcc32 (cc), to);
}

static void x_call_to (const unsigned char *to)
{
x_patch32 (x_call32 (), to);
}

/* call [rip + disp32] to a pointer slot at address slot. */

static void x_call_slot (const void *slot)
{
x1 (0xFF);
x1 (0x15);
x4 (0);
x_patch32 (jp - 4, (const unsigned char *) slot);
}

#endif /* ALPHA_JIT_X64_H_ */
