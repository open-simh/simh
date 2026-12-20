/* alpha_ev4_pal.c - Alpha EV4/Mikasa PAL dispatch shim

   Copyright (c) 2026, MIAI-MUSIF

   Permission is hereby granted, free of charge, to any person obtaining a
   copy of this software and associated documentation files (the "Software"),
   to deal in the Software without restriction, including without limitation
   the rights to use, copy, modify, merge, publish, distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so, subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
   THE AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
   IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
   CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

   Except as contained in this notice, the names of The Authors shall not be
   used in advertising or otherwise to promote the sale, use or other dealings
   in this Software without prior written authorization from the Authors.

   Authoritative model decision for Mikasa:
   - Primary strategy: run original PAL behavior through Mikasa handlers
     in alpha_mikasa.c (and progressively move logic into EV4 backend files).
   - During SRM execution, CALL_PAL functions not intercepted by the Mikasa
     platform handler are vectored into the active SRM PAL image.
   - After OS handoff, native PAL services are implemented in simulator code
     paths and progressively moved into EV4 backend files.
   - EV5 behavior remains isolated in alpha_ev5_pal.c for non-Mikasa models.
   - The M300X vectors firmware calls directly into its EV4 PAL image.
*/

#include "alpha_defs.h"
#include "alpha_ev5_defs.h"
#include "alpha_ev4_pal_defs.h"
#include "alpha_ev4_ipr.h"
#include "alpha_ev4_state.h"

#define STATIC_ASSERT_EQ(name, expr) typedef char static_assert_##name[(expr) ? 1 : -1]
STATIC_ASSERT_EQ(ev4_vec_intr, EV4_PAL_OFF_INTR == 0x00E0);
STATIC_ASSERT_EQ(ev4_ps_layout, (EV4_OSF_PS_M_IPL == 0x7) && (EV4_OSF_PS_M_CM == 0x8));
STATIC_ASSERT_EQ(ev4_cserve_putc, EV4_CSERVE_K_PUTC == 0x0F);

extern uint32 cpu_model;
extern t_uint64 PC_Global;
extern t_uint64 PC;
extern t_uint64 p1;
extern t_uint64 R[32];
extern t_uint64 ev5_palshad[PALSHAD_SIZE], ev5_palsave[PALSHAD_SIZE];
extern t_uint64 pcq[PCQ_SIZE];
extern int32 pcq_p;
extern uint32 pc_align, pal_mode, itlb_cm, dtlb_cm;
extern uint32 ir;
extern uint32 fpen, pcc_h, lock_flag;
extern uint32 ev5_ipl;
extern t_uint64 ev5_icsr;
extern t_uint64 ev5_excaddr, ev5_palbase;
extern t_stat ev5_palent (t_uint64 oldpc, uint32 paloff);
extern t_stat ev5_pal_proc_intr (uint32 lvl);
extern t_stat ev5_pal_proc_trap (uint32 summ);
extern t_stat ev5_pal_proc_excp (uint32 abval);
extern t_stat ev5_pal_proc_inst (uint32 fnc);

extern t_stat mikasa_pal_proc_intr (uint32 lvl);
extern t_stat mikasa_pal_proc_trap (uint32 summ);
extern t_stat mikasa_pal_proc_excp (uint32 abval);
extern t_stat mikasa_pal_proc_inst (uint32 fnc);
extern DEVICE mikasa_dev;
extern jmp_buf save_env;
extern t_bool mikasa_srm_bootstrap_active (void);
extern t_bool mikasa_srm_os_handoff_active (void);

#define MIKASA_DBG_PAL 0x0040
#define MIKASA_DBG_BOOT 0x0080

typedef struct {
    t_uint64 iccsr, hirr, hier, sirr, astrr, aster, sier;
    t_uint64 sl_rcv, sl_clr, sl_xmit;
    t_uint64 exc_addr, pal_base, ps, mmcsr, va;
    t_uint64 abox_ctl, biu_ctl, biu_stat, dc_stat, fill_addr, fill_syndrome, bc_tag;
    t_uint64 pt_ent_int, pt_ent_arith, pt_ent_mm, pt_ent_una, pt_ent_sys, pt_ent_if;
    t_uint64 pt_impure, pt_usp, pt_ksp, pt_kgp, pt_int_mask, pt_sys_val;
    t_uint64 pt_mces, pt_whami, pt_ptbr, pt_vpt_ptr, pt_prev_pal, pt_prcb;
} EV4_PAL_STATE;

static EV4_PAL_STATE ev4_pal_state;
EV4_SHARED_STATE ev4_state = { 0 };

static void ev4_use_shadow (void)
{
if (!ev4_state.shadow_active) {
    PAL_USE_SHADOW;
    ev4_state.shadow_active = 1;
    }
}

static void ev4_use_main (void)
{
if (ev4_state.shadow_active) {
    PAL_USE_MAIN;
    ev4_state.shadow_active = 0;
    }
}

/* 21064 Hardware Reference Manual, 4.8.2. Bits 11:0 are a single
   signed displacement; PHY and ALT together select locked physical I/O. */
t_stat ev4_hw_memory (uint32 inst, t_bool store)
{
extern uint32 ev5_alt_mode;
uint32 ra = I_GETRA (inst);
uint32 disp = inst & 0xFFF;
t_bool physical = (inst & 0x8000) != 0;
t_bool alternate = (inst & 0x4000) != 0;
t_bool quad = (inst & 0x1000) != 0;
t_bool locked = physical && alternate;
t_uint64 addr = R[I_GETRB (inst)] + (int32)(disp ^ 0x800) - 0x800;
t_uint64 value;

addr &= ~(t_uint64)(quad ? 7 : 3);
if (!physical) {
    uint32 mode = alternate ? ev5_alt_mode : dtlb_cm;
    uint32 access = store ? ACC_W (mode) : ACC_R (mode);
    if (!store && (inst & 0x2000))
        access |= ACC_W (mode);
    addr = trans_d_mode (addr, access, mode);
    }
if (store) {
    if (!locked || lock_flag) {
        if (quad) WritePQ (addr, R[ra]);
        else WritePL (addr, R[ra]);
        }
    if (locked) {
        if (ra != 31) R[ra] = lock_flag;
        lock_flag = 0;
        }
    }
else {
    value = quad ? ReadPQ (addr) : ReadPL (addr);
    if (ra != 31) R[ra] = quad ? value : SEXT_L_Q (value);
    if (locked) lock_flag = 1;
    }
return SCPE_OK;
}

static t_stat ev4_unhandled_event (const char *kind, uint32 code)
{
sim_debug (MIKASA_DBG_PAL, &mikasa_dev,
    "EV4PAL unhandled %s code=%u pc=%016llX\n",
    kind, code, (unsigned long long) PC);
sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
    "EV4PAL unhandled %s code=%u pc=%016llX p1=%016llX ir=%08X "
    "pal=%u itlb_cm=%u dtlb_cm=%u sp=%016llX ra=%016llX gp=%016llX\n",
    kind, code, (unsigned long long) PC, (unsigned long long) p1,
    ir, pal_mode, itlb_cm, dtlb_cm, (unsigned long long) R[30],
    (unsigned long long) R[26], (unsigned long long) R[29]);
return SCPE_IERR;
}

static t_stat ev4_palent (t_uint64 fpc, uint32 off)
{
ev4_state.exc_addr = fpc | pal_mode;
ev4_state.pal_base = ev5_palbase;
ev5_excaddr = ev4_state.exc_addr;
PCQ_ENTRY;
PC = ev4_state.pal_base + off;
/* Native 21064 PALcode saves scratch GPRs explicitly in PAL_TEMP.
   Context switches must see and restore the interrupted GPR file. */
if (!pal_mode && cpu_model != ALPHA_PLATFORM_M300X)
    ev4_use_shadow ();
pal_mode = 1;
ev4_state.pal_mode = 1;
return SCPE_OK;
}

static t_stat ev4_call_palent (t_uint64 fpc, uint32 fnc)
{
uint32 off = ((fnc & 0x3F) << 6) |
    ((fnc & 0x80) ? EV4_PAL_OFF_CALLUNPR : EV4_PAL_OFF_CALLPR);

if (!(fnc & 0x80) && (itlb_cm != MODE_K))
    ABORT (EXC_RSVI);
return ev4_palent (fpc, off);
}

t_stat ev4_rei (void)
{
uint32 new_pal = ((uint32) ev4_state.exc_addr) & 1;
static uint32 trace_count = 0;

if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (trace_count < 128) &&
    ((VA_GETSEXT (PC) != 0) || (ev4_state.exc_addr == 0))) {
    sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
        "EV4PAL HW_REI pc=%llX exc=%llX ev5=%llX pal=%u "
        "r26=%llX r27=%llX gp=%llX sp=%llX\n",
        (unsigned long long) PC,
        (unsigned long long) ev4_state.exc_addr,
        (unsigned long long) ev5_excaddr, pal_mode,
        (unsigned long long) R[26], (unsigned long long) R[27],
        (unsigned long long) R[29], (unsigned long long) R[30]);
    trace_count++;
    }
PCQ_ENTRY;
/* On the 21064, EXC_ADDR<0> selects PALmode. Both low bits are
   discarded when loading the virtual program counter (HRM 4.8.3). */
PC = (cpu_model == ALPHA_PLATFORM_M300X) ?
    (ev4_state.exc_addr & ~(t_uint64)3) : ev4_state.exc_addr;
if (pal_mode && !new_pal && cpu_model != ALPHA_PLATFORM_M300X) {
    if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
        mikasa_sync_pal_rom_shadow ();
    ev4_use_main ();
    }
pal_mode = new_pal;
ev4_state.pal_mode = new_pal;
return SCPE_OK;
}

void ev4_sync_from_simh (void)
{
ev4_state.pc = PC;
ev4_state.pc_align = pc_align;
ev4_state.pal_mode = pal_mode;
ev4_state.itlb_cm = itlb_cm;
ev4_state.dtlb_cm = dtlb_cm;
ev4_state.ipl = ev5_ipl;
ev4_state.fpen = fpen;
ev4_state.pcc_h = pcc_h;
ev4_state.pcc_l = PCC_L;
ev4_state.lock_flag = lock_flag;
}

void ev4_sync_to_simh (void)
{
PC = ev4_state.pc;
pc_align = ev4_state.pc_align;
pal_mode = ev4_state.pal_mode;
itlb_cm = ev4_state.itlb_cm;
itlb_gen++, IFC_FAST_INVALIDATE ();                                             /* itlb_cm may change */
dtlb_cm = ev4_state.dtlb_cm;
ev5_ipl = ev4_state.ipl;
fpen = ev4_state.fpen;
pcc_h = ev4_state.pcc_h;
PCC_L = ev4_state.pcc_l;
lock_flag = ev4_state.lock_flag;
}

t_stat pal_proc_intr (uint32 lvl)
{
if (cpu_model == ALPHA_PLATFORM_ES40)
    return ev6_interrupt ();
if (cpu_model == ALPHA_PLATFORM_M300X)
    return ev4_palent (PC, EV4_PAL_OFF_INTR);
if (cpu_model == ALPHA_MODEL_MIKASA_4_266) {
    ev4_sync_from_simh ();
    sim_debug (MIKASA_DBG_PAL, &mikasa_dev,
        "EV4PAL dispatch intr lvl=%u pc=%016llX\n",
        lvl, (unsigned long long) PC);
    ev4_pal_state.hirr = lvl;
    t_stat r = mikasa_pal_proc_intr (lvl);

    if (r != SCPE_NOFNC)
        return r;
    return ev4_palent (PC, EV4_PAL_OFF_INTR);
    }
return ev5_pal_proc_intr (lvl);
}

t_stat pal_proc_trap (uint32 summ)
{
if (cpu_model == ALPHA_PLATFORM_ES40)
    return ev6_trap (summ);
if (cpu_model == ALPHA_PLATFORM_M300X)
    return ev4_palent (PC, EV4_PAL_OFF_ARITH);
if (cpu_model == ALPHA_MODEL_MIKASA_4_266) {
    ev4_sync_from_simh ();
    sim_debug (MIKASA_DBG_PAL, &mikasa_dev,
        "EV4PAL dispatch trap summ=%u pc=%016llX\n",
        summ, (unsigned long long) PC);
    t_stat r = mikasa_pal_proc_trap (summ);

    if (r != SCPE_NOFNC)
        return r;
    return ev4_unhandled_event ("trap", summ);
    }
return ev5_pal_proc_trap (summ);
}

/* 21064 HRM 4.7.1.2 and 5.3.4: keep the first VA and MM_CSR until
   PAL reads VA. Data references run after the interpreter advances PC. */
static t_stat ev4_data_exception (uint32 vector, uint32 flags)
{
extern uint32 ev5_va_lock, ev5_mm_stat;
extern t_uint64 ev5_va;
if (!ev5_va_lock) {
    ev5_va = p1;
    ev5_mm_stat = (I_GETOP (ir) << 9) | (I_GETRA (ir) << 4) | flags;
    ev5_va_lock = 1;
    }
return ev4_palent (PC - 4, vector);
}

/* uranus-2.0cache: an unaligned data reference raises the 21064 UNALIGN
   trap.  Like a data fault it latches VA and MM_CSR (opcode, Ra and the
   WR bit, set for stores); the PALcode UNALIGN flow then emulates the
   access.  This helper gives the WR bit. */
static uint32 ev4_align_wr (void)
{
switch (I_GETOP (ir)) {
    case OP_STW: case OP_STL: case OP_STQ: case OP_STL_C: case OP_STQ_C:
    case OP_STF: case OP_STG: case OP_STS: case OP_STT:
        return 1;
    }
return 0;
}

t_stat pal_proc_excp (uint32 abval)
{
if (cpu_model == ALPHA_PLATFORM_ES40)
    return ev6_exception (abval);
if (cpu_model == ALPHA_PLATFORM_M300X) {
    switch (abval) {
        case EXC_TBM + EXC_E: return ev4_palent (PC, EV4_PAL_OFF_ITBM);
        case EXC_TBM + EXC_R:
        case EXC_TBM + EXC_W:
            return ev4_data_exception (pal_mode ? EV4_PAL_OFF_DTBM_PAL : EV4_PAL_OFF_DTBM,
                abval == EXC_TBM + EXC_W);
        case EXC_ACV + EXC_E:
        case EXC_BVA + EXC_E:
            return ev4_palent (PC, EV4_PAL_OFF_IACV);
        case EXC_ACV + EXC_R: case EXC_BVA + EXC_R:
            return ev4_data_exception (EV4_PAL_OFF_DFAULT, 2);
        case EXC_ACV + EXC_W: case EXC_BVA + EXC_W:
            return ev4_data_exception (EV4_PAL_OFF_DFAULT, 3);
        case EXC_FOX + EXC_R:
            return ev4_data_exception (EV4_PAL_OFF_DFAULT, 4);
        case EXC_FOX + EXC_W:
            return ev4_data_exception (EV4_PAL_OFF_DFAULT, 9);
        case EXC_ALIGN:
            return ev4_data_exception (EV4_PAL_OFF_UNALIGN, ev4_align_wr ());
        case EXC_RSVI:  return ev4_palent (PC - 4, EV4_PAL_OFF_OPCDEC);
        case EXC_FPDIS: return ev4_palent (PC - 4, EV4_PAL_OFF_FEN);
        default:
            return sim_messagef (SCPE_NOFNC, "M300X: unimplemented EV4 exception %X at PC %llX\n",
                abval, (unsigned long long) PC);
        }
    }
if (cpu_model == ALPHA_MODEL_MIKASA_4_266) {
    ev4_sync_from_simh ();
    sim_debug (MIKASA_DBG_PAL, &mikasa_dev,
        "EV4PAL dispatch excp abval=%u pc=%016llX\n",
        abval, (unsigned long long) PC);
    t_stat r = mikasa_pal_proc_excp (abval);

    if (r != SCPE_NOFNC)
        return r;
    return ev4_unhandled_event ("excp", abval);
    }
return ev5_pal_proc_excp (abval);
}

t_stat pal_proc_inst (uint32 fnc)
{
if (cpu_model == ALPHA_PLATFORM_ES40)
    return ev6_call_pal (fnc);
if (cpu_model == ALPHA_PLATFORM_M300X)
    return ev4_call_palent (PC, fnc);
if (cpu_model == ALPHA_MODEL_MIKASA_4_266) {
    static uint32 mikasa_halt_trace = 0;

    ev4_sync_from_simh ();
    if ((fnc == 0) && (mikasa_halt_trace < 64)) {
        uint32 prev = 0;

        if (PC >= 4)
            prev = ReadPL ((PC - 4) & M64);
        if (getenv ("MIKASA_TRACE_EXECINIT_POSTINIT_STDOUT") != NULL)
            sim_printf ("EV4PAL CALL_PAL HALT stdout pc=%llX pal=%u "
                "bootpal=%u handoff=%u itlb_cm=%u prev=%08X "
                "r0=%llX r16=%llX r17=%llX r18=%llX r19=%llX "
                "r20=%llX r21=%llX r26=%llX r27=%llX sp=%llX\n",
                (unsigned long long) PC, pal_mode,
                mikasa_srm_bootstrap_active (),
                mikasa_srm_os_handoff_active (), itlb_cm, prev,
                (unsigned long long) R[0],
                (unsigned long long) R[16],
                (unsigned long long) R[17],
                (unsigned long long) R[18],
                (unsigned long long) R[19],
                (unsigned long long) R[20],
                (unsigned long long) R[21],
                (unsigned long long) R[26],
                (unsigned long long) R[27],
                (unsigned long long) R[30]);
        sim_debug (MIKASA_DBG_PAL, &mikasa_dev, "EV4PAL CALL_PAL HALT pc=%llX pal=%u bootpal=%u "
            "handoff=%u itlb_cm=%u prev=%08X r0=%llX r16=%llX "
            "r17=%llX r18=%llX r19=%llX r20=%llX r21=%llX "
            "r26=%llX r27=%llX sp=%llX\n",
            (unsigned long long) PC, pal_mode,
            mikasa_srm_bootstrap_active (),
            mikasa_srm_os_handoff_active (), itlb_cm, prev,
            (unsigned long long) R[0], (unsigned long long) R[16],
            (unsigned long long) R[17], (unsigned long long) R[18],
            (unsigned long long) R[19], (unsigned long long) R[20],
            (unsigned long long) R[21], (unsigned long long) R[26],
            (unsigned long long) R[27], (unsigned long long) R[30]);
        mikasa_halt_trace++;
        }
    sim_debug (MIKASA_DBG_PAL, &mikasa_dev,
        "EV4PAL dispatch inst fnc=%u pc=%016llX\n",
        fnc, (unsigned long long) PC);
    t_stat r = mikasa_pal_proc_inst (fnc);

    if (r != SCPE_NOFNC)
        return r;
    return ev4_call_palent (PC, fnc);
    }
return ev5_pal_proc_inst (fnc);
}

t_stat ev4_pal_proc_mfpr (uint32 ir)
{
return ev4_pal_mfpr (ir);
}

t_stat ev4_pal_proc_mtpr (uint32 ir)
{
return ev4_pal_mtpr (ir);
}
