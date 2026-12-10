/* alpha_cpu.c: Alpha CPU simulator

   Copyright (c) 2003-2017, Robert M Supnik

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
   ROBERT M SUPNIK BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
   IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
   CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

   Except as contained in this notice, the name of Robert M Supnik shall not be
   used in advertising or otherwise to promote the sale, use or other dealings
   in this Software without prior written authorization from Robert M Supnik.

   05-Oct-2017  RMS     Fixed reversed definitions of FTOIS, FTOIT (Maurice Marks)
   27-May-2017  RMS     Fixed MIN/MAXx4 iteration counts (Mark Pizzolato)
   26-May-2017  RMS     Fixed other reversed definitions in opcode 12
   28-Apr-2017  RMS     Fixed reversed definitions of INSQH, EXTQH (Maurice Marks)

   Alpha architecturally-defined CPU state:

   PC<63:0>                     program counter
   R[0:31]<63:0>                integer registers
   F[0:31]<63:0>                floating registers
   FPCR<63:0>                   floating point control register
                                (only left 32b are implemented)
   PCC<63:0>                    hardware cycle counter
   trap_summ<6:0>               arithmetic trap summary
   trap_mask<63:0>              arithmetic trap register mask
   lock_flag<varies>            load_locked flag
   vax_flag<0>                  VAX compatibility interrupt flag
   FEN<0>                       floating point enable flag

   The Alpha CPU privileged state is "soft" and varies significantly from
   operating system to operating system.  Alpha provides an intermediate layer
   of software (called PALcode) that implements the privileged state as well
   as a library of complex instruction functions.  PALcode implementations
   are chip specific and system specific, as well as OS specific.

   Alpha memory management is also "soft" and supported a variety of mapping
   schemes.  VMS and Unix use a three level page table and directly expose
   the underlying 64b hardware PTE.  NT uses a condensed 32b PTE.

   All Alpha instructions are 32b wide.  There are five basic formats: PALcall,
   branch, memory reference, integer operate, and floating operate.

    3 3 2 2 2 2 2 2 2 2 2 2 1 1 1 1 1 1 1 1 1 1
    1 0 9 8 7 6 5 4 3 2 1 0 9 8 7 6 5 4 3 2 1 0 9 8 7 6 5 4 3 2 1 0
   +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
   |           |                                                   |
   |   opcode  |                   PAL function                    | PAL
   |           |                                                   |
   +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+

    3 3 2 2 2 2 2 2 2 2 2 2 1 1 1 1 1 1 1 1 1 1
    1 0 9 8 7 6 5 4 3 2 1 0 9 8 7 6 5 4 3 2 1 0 9 8 7 6 5 4 3 2 1 0
   +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
   |           |         |                                         |
   |   opcode  |    Ra   |           branch displacement           | branch
   |           |         |                                         |
   +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+

    3 3 2 2 2 2 2 2 2 2 2 2 1 1 1 1 1 1 1 1 1 1
    1 0 9 8 7 6 5 4 3 2 1 0 9 8 7 6 5 4 3 2 1 0 9 8 7 6 5 4 3 2 1 0
   +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
   |           |         |         |                               |
   |   opcode  |    Ra   |    Rb   |      address displacement     | memory
   |           |         |         |                               | reference
   +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+

    3 3 2 2 2 2 2 2 2 2 2 2 1 1 1 1 1 1 1 1 1 1
    1 0 9 8 7 6 5 4 3 2 1 0 9 8 7 6 5 4 3 2 1 0 9 8 7 6 5 4 3 2 1 0
   +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
   |           |         |         |     | |             |         |
   |   opcode  |    Ra   |    Rb   |0 0 0|0|  function   |    Rc   | integer
   |           |         |         |     | |             |         | operate
   +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
                         |               | |
                         |    literal    |1|
                         |               | |
                         +-+-+-+-+-+-+-+-+-+

    3 3 2 2 2 2 2 2 2 2 2 2 1 1 1 1 1 1 1 1 1 1
    1 0 9 8 7 6 5 4 3 2 1 0 9 8 7 6 5 4 3 2 1 0 9 8 7 6 5 4 3 2 1 0
   +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
   |           |         |         |     |   |           |         |
   |   opcode  |    Ra   |    Rb   | trap|rnd|  function |    Rc   | floating
   |           |         |         |     |   |           |         | operate
   +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+

   Memory reference format is also used for some two-operand operates;
   the address displacement is the function code.

   This routine is the instruction decode routine for the Alpha.  It
   is called from the simulator control program to execute instructions
   in simulated memory, starting at the simulated PC.  It runs until an
   enabled exception is encountered.

   General notes:

   1. Traps and interrupts.  Variable trap_summ summarizes the outstanding
      trap requests (if any).  Variable intr_summ summarizes the outstanding
      interrupt requests (if any).

   2. Interrupt requests are maintained in the int_req array, one word per
      interrupt level, one bit per device.

   3. Adding I/O devices.  These modules must be modified:

        alpha_defs.h    add device address and interrupt definitions
        alpha_sys.c     add sim_devices table entry
*/

#include "alpha_defs.h"
#include "alpha_ev5_defs.h"
#include "alpha_ev4_state.h"

extern void mikasa_trace_low_pc_cpu_jump (t_uint64 inst_pc, uint32 ir,
    uint32 ra, uint32 rb, t_uint64 rbv, t_uint64 new_pc);

#define UNIT_V_CONH     (UNIT_V_UF + 0)                 /* halt to console */
#define UNIT_V_MSIZE    (UNIT_V_UF + 1)
#define UNIT_CONH       (1 << UNIT_V_CONH)
#define UNIT_MSIZE      (1 << UNIT_V_MSIZE)

#define HIST_PC         0x2
#define HIST_MIN        64
#define HIST_MAX        (1 << 18)

enum {
    ALPHA_CPU_500AU,
    ALPHA_CPU_MIKASA_4_266,
    ALPHA_CPU_MIKASA_4_200,
    ALPHA_CPU_MIKASA_4_233,
    ALPHA_CPU_M300X
    };

static const ALPHA_CPU_PROFILE cpu_profiles[] = {
    [ALPHA_CPU_M300X] = {
        .name = "DEC 3000 Model 300X",
        .architecture = "EV4/21064 profile",
        .platform = ALPHA_PLATFORM_M300X,
        .implementation = IMPLV_EV4,
        .frequency_hz = 175000000,
        .dc_stat_chip_id = 7
        },
    [ALPHA_CPU_500AU] = {
        .name = "AlphaStation 500au",
        .architecture = "EV5/21164 profile",
        .platform = ALPHA_PLATFORM_500AU,
        .implementation = IMPLV_EV5,
        .architecture_mask = AMASK_BWX | AMASK_PRC,
        .frequency_hz = 500000000
        },
    [ALPHA_CPU_MIKASA_4_200] = {
        .name = "AlphaServer 1000 4/200",
        .architecture = "EV4/21064 profile",
        .platform = ALPHA_PLATFORM_MIKASA,
        .implementation = IMPLV_EV4,
        .frequency_hz = 200000000,
        .hwrpb_cpu_type = 0x100000002ULL,
        .hwrpb_cpu_variant = 7,
        .srm_cpu_version = 3,
        .dc_stat_chip_id = 7
        },
    [ALPHA_CPU_MIKASA_4_233] = {
        .name = "AlphaServer 1000 4/233",
        .architecture = "EV45/21064A profile",
        .platform = ALPHA_PLATFORM_MIKASA,
        .implementation = IMPLV_EV4,
        .frequency_hz = 233333333,
        .hwrpb_cpu_type = 0x200000006ULL,
        .hwrpb_cpu_variant = 7,
        .srm_cpu_version = 2,
        .dc_stat_chip_id = 3
        },
    [ALPHA_CPU_MIKASA_4_266] = {
        .name = "AlphaServer 1000 4/266",
        .architecture = "EV45/21064A profile",
        .platform = ALPHA_PLATFORM_MIKASA,
        .implementation = IMPLV_EV4,
        .frequency_hz = 266666666,
        .hwrpb_cpu_type = 0x200000006ULL,
        .hwrpb_cpu_variant = 7,
        .srm_cpu_version = 2,
        .dc_stat_chip_id = 3
        }
    };

static uint32 cpu_module = ALPHA_CPU_500AU;

typedef struct {
    t_uint64            pc;
    uint32              ir;
    uint32              filler;
    t_uint64            ra;
    t_uint64            rb;
    } InstHistory;

#define H_A             0x01
#define H_B             0x02
#define H_B_LIT         0x04
#define H_EA            0x08
#define H_EA_B          0x10
#define H_EA_L16        0x20
#define H_MRF           (H_A|H_B|H_EA)
#define H_BRA           (H_A|H_EA|H_EA_B)
#define H_IOP           (H_A|H_B|H_B_LIT)
#define H_FOP           (H_A|H_B)
#define H_PAL           (H_A|H_EA|H_EA_L16)
#define H_JMP           (H_A|H_B|H_EA|H_EA_L16)

t_uint64 *M = 0;                                        /* memory */
t_uint64 R[32];                                         /* integer reg */
t_uint64 FR[32];                                        /* floating reg */
t_uint64 PC;                                            /* PC, <1:0> MBZ */
uint32 pc_align = 0;                                    /* PC<1:0> */
t_uint64 trap_mask = 0;                                 /* trap reg mask */
uint32 trap_summ = 0;                                   /* trap summary */
uint32 fpcr = 0;                                        /* fp ctrl reg */
ALPHA_PCC_FX alpha_pcc_fx = { 0 };
t_uint64 alpha_pcc_add = 0;                            /* see alpha_defs.h */                      /* rpcc low, fraction */
uint32 pcc_h = 0;                                       /* rpcc low */
uint32 pcc_enb = 0;
uint32 arch_mask = AMASK_BWX | AMASK_PRC;               /* arch mask */
uint32 impl_ver = IMPLV_EV5;                            /* impl version */
uint32 cpu_model = ALPHA_PLATFORM_500AU;                /* system platform */
uint32 lock_flag = 0;                                   /* load lock flag */
uint32 vax_flag = 0;                                    /* vax intr flag */
uint32 intr_summ = 0;                                   /* interrupt summary */
uint32 pal_mode = 1;                                    /* PAL mode */
uint32 pal_type = PAL_UNDF;                             /* PAL type */
uint32 dmapen = 0;                                      /* data mapping enable */
uint32 fpen = 0;                                        /* flt point enabled */
uint32 ir = 0;                                          /* instruction register */
t_uint64 p1 = 0;                                        /* exception parameter */
uint32 int_req[IPL_HLVL] = { 0 };                       /* interrupt requests */
REG *pcq_r = NULL;                                      /* PC queue reg ptr */
t_uint64 pcq[PCQ_SIZE] = { 0 };                         /* PC queue */
int32 pcq_p = 0;                                        /* PC queue ptr */
uint32 cpu_astop = 0;
uint32 hst_p = 0;                                       /* history pointer */
uint32 hst_lnt = 0;                                     /* history length */
InstHistory *hst = NULL;                                /* instruction history */
jmp_buf save_env;

const t_uint64 byte_mask[8] = {
    0x00000000000000FF, 0x000000000000FF00,
    0x0000000000FF0000, 0x00000000FF000000,
    0x000000FF00000000, 0x0000FF0000000000,
    0x00FF000000000000, 0xFF00000000000000
    };

const t_uint64 word_mask[4] = {
    0x000000000000FFFF, 0x00000000FFFF0000,
    0x0000FFFF00000000, 0xFFFF000000000000
    };

t_uint64 uemul64 (t_uint64 a, t_uint64 b, t_uint64 *hi);
t_uint64 byte_zap (t_uint64 op, uint32 mask);
t_stat cpu_reset (DEVICE *dptr);
t_stat cpu_boot (int32 unitno, DEVICE *dptr);
t_stat cpu_ex (t_value *vptr, t_addr exta, UNIT *uptr, int32 sw);
t_stat cpu_dep (t_value val, t_addr exta, UNIT *uptr, int32 sw);
t_stat cpu_set_size (UNIT *uptr, int32 val, CONST char *cptr, void *desc);
t_stat cpu_set_model (UNIT *uptr, int32 val, CONST char *cptr, void *desc);
t_stat cpu_set_hist (UNIT *uptr, int32 val, CONST char *cptr, void *desc);
t_stat cpu_show_model (FILE *st, UNIT *uptr, int32 val, CONST void *desc);
t_stat cpu_show_hist (FILE *st, UNIT *uptr, int32 val, CONST void *desc);
t_stat cpu_set_cache (UNIT *uptr, int32 val, CONST char *cptr, void *desc);
t_stat cpu_show_cache (FILE *st, UNIT *uptr, int32 val, CONST void *desc);
t_stat cpu_show_virt (FILE *of, UNIT *uptr, int32 val, CONST void *desc);
t_stat cpu_fprint_one_inst (FILE *st, uint32 ir, t_uint64 pc, t_uint64 ra, t_uint64 rb);
t_stat mikasa_boot_rom (int32 unitno);
extern uint32 itlb_cm;
extern uint32 itlb_spage;
extern uint32 cm_eacc;
extern TLBENT i_mini_tlb;
extern IFETCH_CACHE ifc;
extern t_bool mikasa_boot_fetch_plain;
extern void mikasa_mmu_update_quiet (void);
extern void mikasa_mmu_refresh_env_quiet (void);
extern t_uint64 trans_i (t_uint64 va);
extern uint32 mikasa_scc_scale;
extern t_uint64 mikasa_pcc_step;
#define mikasa_pcc_fraction (alpha_pcc_fx.w.frac)
extern DEVICE mikasa_dev;
extern t_bool mikasa_mmu_quiet;
extern t_bool mikasa_mmu_fast;
extern uint32 dtlb_spage;
extern uint32 cm_racc, cm_wacc;
extern UNIT cpu_unit;
extern TLBENT d_mini_tlb;
extern uint32 dtlb_asn, dtlb_nlu;
extern DTLB_VCACHE dvc[DVC_SIZE];
extern void mikasa_mem_write (t_uint64 pa, t_uint64 dat, uint32 lnt);

/* Inline data access for the quiet path (see MMU_QUIET in alpha_mmu.c).
   fast_dpa returns TRUE and the physical address only when ReadL/ReadQ/
   WriteL/WriteQ would take their quiet path, translate through the data
   mini TLB as trans_d_fast does (a mini TLB miss that the data search
   cache answers refills the mini TLB with the same side effects) and reach
   memory.  The caller then does exactly what those routines do on that
   path.  In every other case it returns FALSE and the caller calls the
   routine itself, which then finds the same translation state as it would
   have without fast_dpa. */

/* The mapped part of fast_dpa (dmapen set), with dtlb_spage in spage.
   The fast loop of sim_instr calls it directly. */

#if defined (__GNUC__)
__attribute__ ((always_inline))
#endif
static inline t_bool fast_dpa_mapped (t_uint64 va, uint32 acc, uint32 spage,
    t_uint64 *pa)
{
uint32 vpn = VA_GETVPN (va);
uint32 va_sext = VA_GETSEXT (va);

if (((va_sext != 0) && (va_sext != VA_M_SEXT)) ||
    ((spage & SPEN_43) && (VPN_GETSP43 (vpn) == 2)) ||
    ((spage & SPEN_32) && (VPN_GETSP32 (vpn) == 0x1FFE)))
    return FALSE;
if (vpn != d_mini_tlb.tag) {                            /* mini TLB miss? */
    DTLB_VCACHE *c = &dvc[vpn & (DVC_SIZE - 1)];

    if ((c->gen != dtlb_gen) || (c->vpn != vpn) ||
        (c->asn != dtlb_asn))                           /* search needed? */
        return FALSE;
    d_mini_tlb.tag = vpn;                               /* as trans_d_fast */
    d_mini_tlb.pte = c->pte;
    d_mini_tlb.pfn = c->pfn;
    d_mini_tlb.gh_mask = 0;
    if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
        ((dtlb_nlu == c->idx) &&
         !(ev4_state.abox_ipr_raw[14] & EV4_ABOX_DTB_RR)))
        dtlb_nlu = (c->idx + 1) % DTLB_SIZE;
    }
if (acc & ~d_mini_tlb.pte)
    return FALSE;
*pa = TLB_PHYS_ADDR (&d_mini_tlb, va);
return ADDR_IS_MEM (*pa);
}

#if defined (__GNUC__)
__attribute__ ((always_inline))
#endif
static inline t_bool fast_dpa (t_uint64 va, uint32 acc, t_uint64 *pa)
{
if (!mikasa_mmu_fast)                                   /* quiet, no debug */
    return FALSE;
if (dmapen)
    return fast_dpa_mapped (va, acc, dtlb_spage, pa);
*pa = va;
return ADDR_IS_MEM (*pa);
}

static inline t_uint64 fast_read_l (t_uint64 va)
{
t_uint64 pa;

if (!(va & 3) && fast_dpa (va, cm_racc, &pa))
    return (pa & 4) ? ((M[pa >> 3] >> 32) & M32) : (M[pa >> 3] & M32);
return ReadL (va);
}

static inline t_uint64 fast_read_q (t_uint64 va)
{
t_uint64 pa;

if (!(va & 7) && fast_dpa (va, cm_racc, &pa))
    return M[pa >> 3];
return ReadQ (va);
}

static inline void fast_write_l (t_uint64 va, t_uint64 dat)
{
t_uint64 pa;

if (!(va & 3) && fast_dpa (va, cm_wacc, &pa)) {
    dat = dat & M32;
    if (pa & 4) M[pa >> 3] = (M[pa >> 3] & M32) | (dat << 32);
    else M[pa >> 3] = (M[pa >> 3] & ~((t_uint64) M32)) | dat;
    mikasa_mem_write (pa, dat, L_LONG);
    return;
    }
WriteL (va, dat);
}

static inline void fast_write_q (t_uint64 va, t_uint64 dat)
{
t_uint64 pa;

if (!(va & 7) && fast_dpa (va, cm_wacc, &pa)) {
    M[pa >> 3] = dat;
    mikasa_mem_write (pa, dat, L_QUAD);
    return;
    }
WriteQ (va, dat);
}

#define MIKASA_DBG_TRACE 0x0100

extern t_uint64 op_ldf (t_uint64 op);
extern t_uint64 op_ldg (t_uint64 op);
extern t_uint64 op_lds (t_uint64 op);
extern t_uint64 op_stf (t_uint64 op);
extern t_uint64 op_stg (t_uint64 op);
extern t_uint64 op_sts (t_uint64 op);
extern t_uint64 vax_sqrt (uint32 ir, uint32 dp);
extern t_uint64 ieee_sqrt (uint32 ir, uint32 dp);
extern void vax_fop (uint32 ir);
extern void ieee_fop (uint32 ir);
extern t_stat pal_19 (uint32 ir);
extern t_stat pal_1b (uint32 ir);
extern t_stat pal_1d (uint32 ir);
extern t_stat pal_1e (uint32 ir);
extern t_stat pal_1f (uint32 ir);
extern t_uint64 trans_c (t_uint64 va);
extern t_stat cpu_show_tlb (FILE *of, UNIT *uptr, int32 val, CONST void *desc);
extern uint32 pal_eval_intr (uint32 flag);
extern t_stat pal_proc_excp (uint32 type);
extern t_stat pal_proc_trap (uint32 type);
extern t_stat pal_proc_intr (uint32 type);
extern t_stat pal_proc_inst (uint32 fnc);
extern uint32 tlb_set_cm (int32 cm);

/* CPU data structures

   cpu_dev      CPU device descriptor
   cpu_unit     CPU unit
   cpu_reg      CPU register list
   cpu_mod      CPU modifier list
*/

UNIT cpu_unit = { UDATA (NULL, UNIT_FIX + UNIT_BINK, INITMEMSIZE) };

REG cpu_reg[] = {
    { HRDATA (PC, PC, 64), PV_LEFT },
    { HRDATA (PCALG, pc_align, 3) },
    { HRDATA (R0, R[0], 64) },
    { HRDATA (R1, R[1], 64) },
    { HRDATA (R2, R[2], 64) },
    { HRDATA (R3, R[3], 64) },
    { HRDATA (R4, R[4], 64) },
    { HRDATA (R5, R[5], 64) },
    { HRDATA (R6, R[6], 64) },
    { HRDATA (R7, R[7], 64) },
    { HRDATA (R8, R[8], 64) },
    { HRDATA (R9, R[9], 64) },
    { HRDATA (R10, R[10], 64) },
    { HRDATA (R11, R[11], 64) },
    { HRDATA (R12, R[12], 64) },
    { HRDATA (R13, R[13], 64) },
    { HRDATA (R14, R[14], 64) },
    { HRDATA (R15, R[15], 64) },
    { HRDATA (R16, R[16], 64) },
    { HRDATA (R17, R[17], 64) },
    { HRDATA (R18, R[18], 64) },
    { HRDATA (R19, R[19], 64) },
    { HRDATA (R20, R[20], 64) },
    { HRDATA (R21, R[21], 64) },
    { HRDATA (R22, R[22], 64) },
    { HRDATA (R23, R[23], 64) },
    { HRDATA (R24, R[24], 64) },
    { HRDATA (R25, R[25], 64) },
    { HRDATA (R26, R[26], 64) },
    { HRDATA (R27, R[27], 64) },
    { HRDATA (R28, R[28], 64) },
    { HRDATA (R29, R[29], 64) },
    { HRDATA (R30, R[30], 64) },
    { HRDATA (R31, R[31], 64), REG_RO },
    { HRDATA (F0, FR[0], 64) },
    { HRDATA (F1, FR[1], 64) },
    { HRDATA (F2, FR[2], 64) },
    { HRDATA (F3, FR[3], 64) },
    { HRDATA (F4, FR[4], 64) },
    { HRDATA (F5, FR[5], 64) },
    { HRDATA (F6, FR[6], 64) },
    { HRDATA (F7, FR[7], 64) },
    { HRDATA (F8, FR[8], 64) },
    { HRDATA (F9, FR[9], 64) },
    { HRDATA (F10, FR[10], 64) },
    { HRDATA (F11, FR[11], 64) },
    { HRDATA (F12, FR[12], 64) },
    { HRDATA (F13, FR[13], 64) },
    { HRDATA (F14, FR[14], 64) },
    { HRDATA (F15, FR[15], 64) },
    { HRDATA (F16, FR[16], 64) },
    { HRDATA (F17, FR[17], 64) },
    { HRDATA (F18, FR[18], 64) },
    { HRDATA (F19, FR[19], 64) },
    { HRDATA (F20, FR[20], 64) },
    { HRDATA (F21, FR[21], 64) },
    { HRDATA (F22, FR[22], 64) },
    { HRDATA (F23, FR[23], 64) },
    { HRDATA (F24, FR[24], 64) },
    { HRDATA (F25, FR[25], 64) },
    { HRDATA (F26, FR[26], 64) },
    { HRDATA (F27, FR[27], 64) },
    { HRDATA (F28, FR[28], 64) },
    { HRDATA (F29, FR[29], 64) },
    { HRDATA (F30, FR[30], 64) },
    { HRDATA (F31, FR[31], 64), REG_RO },
    { HRDATA (FPCR, fpcr, 32) },
    { FLDATA (FEN, fpen, 0) },
    { HRDATA (TRAPS, trap_summ, 8) },
    { HRDATA (TRAPM, trap_mask, 64) },
    { HRDATA (PCCH, pcc_h, 32) },
    { HRDATA (PCCL, PCC_L, 32) },
    { FLDATA (LOCK, lock_flag, 0) },
    { FLDATA (VAXF, vax_flag, 0) },
    { FLDATA (PALMODE, pal_mode, 0) },
    { HRDATA (PALTYPE, pal_type, 2), REG_HRO },
    { FLDATA (DMAPEN, dmapen, 0) },
    { DRDATA (MODEL, cpu_model, 8), REG_HRO|REG_DEPOSIT },
    { DRDATA (MODULE, cpu_module, 3), REG_HRO },
    { HRDATA (AMASK, arch_mask, 13), REG_RO },
    { HRDATA (IMPLV, impl_ver, 2), REG_RO },
    { BRDATA (PCQ, pcq, 16, 32, PCQ_SIZE), REG_RO+REG_CIRC },
    { HRDATA (PCQP, pcq_p, 6), REG_HRO },
    { HRDATA (WRU, sim_int_char, 8) },
    { NULL }
    };

MTAB cpu_mod[] = {
    { MTAB_XTD|MTAB_VDV, 0, "IDLE", "IDLE", &sim_set_idle, &sim_show_idle,
      NULL, "Enable Mikasa wait-for-interrupt and OpenVMS idle detection" },
    { MTAB_XTD|MTAB_VDV, 0, NULL, "NOIDLE", &sim_clr_idle, NULL,
      NULL, "Disable idle detection" },
    { MTAB_XTD|MTAB_VDV, ALPHA_CPU_M300X, NULL, "DEC3000-M300X",
      &cpu_set_model, NULL, NULL, "Select experimental DEC 3000 Model 300X" },
    { MTAB_XTD|MTAB_VDV, ALPHA_CPU_500AU, NULL, "500AU",
      &cpu_set_model, NULL, NULL, "Set CPU model to AlphaStation 500au" },
    { MTAB_XTD|MTAB_VDV, ALPHA_CPU_MIKASA_4_266, NULL, "MIKASA",
      &cpu_set_model, NULL, NULL, "Alias for ALPHASERVER1000-4/266" },
    { MTAB_XTD|MTAB_VDV, ALPHA_CPU_MIKASA_4_200, NULL, "ALPHASERVER1000-4/200",
      &cpu_set_model, NULL, NULL, "Set CPU model to AlphaServer 1000 4/200" },
    { MTAB_XTD|MTAB_VDV, ALPHA_CPU_MIKASA_4_200, NULL, "MIKASA-4/200",
      &cpu_set_model, NULL, NULL, "Alias for ALPHASERVER1000-4/200" },
    { MTAB_XTD|MTAB_VDV, ALPHA_CPU_MIKASA_4_233, NULL, "ALPHASERVER1000-4/233",
      &cpu_set_model, NULL, NULL, "Set CPU model to AlphaServer 1000 4/233" },
    { MTAB_XTD|MTAB_VDV, ALPHA_CPU_MIKASA_4_233, NULL, "MIKASA-4/233",
      &cpu_set_model, NULL, NULL, "Alias for ALPHASERVER1000-4/233" },
    { MTAB_XTD|MTAB_VDV, ALPHA_CPU_MIKASA_4_266, NULL, "ALPHASERVER1000-4/266",
      &cpu_set_model, NULL, NULL, "Set CPU model to AlphaServer 1000 4/266" },
    { MTAB_XTD|MTAB_VDV, ALPHA_CPU_MIKASA_4_266, NULL, "MIKASA-4/266",
      &cpu_set_model, NULL, NULL, "Alias for ALPHASERVER1000-4/266" },
    { UNIT_MSIZE, (1u << 25), NULL, "32M", &cpu_set_size },
    { UNIT_MSIZE, (1u << 26), NULL, "64M", &cpu_set_size },
    { UNIT_MSIZE, (1u << 27), NULL, "128M", &cpu_set_size },
    { UNIT_MSIZE, (1u << 28), NULL, "256M", &cpu_set_size },
    { UNIT_MSIZE, (1u << 29), NULL, "512M", &cpu_set_size },
    { UNIT_MSIZE, (1u << 30), NULL, "1G", &cpu_set_size },
    { UNIT_CONH, 0, "HALT to SIMH", "SIMHALT", NULL },
    { UNIT_CONH, UNIT_CONH, "HALT to console", "CONHALT", NULL },
    { MTAB_XTD|MTAB_VDV|MTAB_NMO|MTAB_SHP, 0, "MODEL", NULL,
      NULL, &cpu_show_model },
    { MTAB_XTD|MTAB_VDV|MTAB_NMO|MTAB_SHP, 0, "VIRTUAL", NULL,
      NULL, &cpu_show_virt },
    { MTAB_XTD|MTAB_VDV|MTAB_NMO|MTAB_SHP, 0, "ITLB", NULL,
      NULL, &cpu_show_tlb },
    { MTAB_XTD|MTAB_VDV|MTAB_NMO|MTAB_SHP, 1, "DTLB", NULL,
      NULL, &cpu_show_tlb },
    { MTAB_XTD|MTAB_VDV|MTAB_NMO|MTAB_SHP, 0, "HISTORY", "HISTORY",
      &cpu_set_hist, &cpu_show_hist },
    { MTAB_XTD|MTAB_VDV|MTAB_VALR|MTAB_NMO|MTAB_SHP, 0, "CACHE", "CACHE",
      &cpu_set_cache, &cpu_show_cache, NULL,
      "Decoded instruction cache of the fast loop: CACHE=ENABLE or CACHE=DISABLE (default)" },
    { 0 }
    };

DEVICE cpu_dev = {
    "CPU", &cpu_unit, cpu_reg, cpu_mod,
    1, 16, 48, 8, 16, 64,
    &cpu_ex, &cpu_dep, &cpu_reset,
    &cpu_boot, NULL, NULL,
    NULL, DEV_DYNM|DEV_DEBUG, 0,
    NULL, &cpu_set_size, NULL
    };

/* Sleeping advances the free-running counter at the same rate as execution. */
static void mikasa_advance_pcc (uint32 intervals)
{
if (mikasa_pcc_step) {
    t_uint64 cycles = mikasa_pcc_step * intervals + mikasa_pcc_fraction;
    PCC_L += (uint32)(cycles >> 32);
    mikasa_pcc_fraction = (uint32)cycles;
    }
else
    PCC_L += intervals * (mikasa_scc_scale ? mikasa_scc_scale : 1);
}

void mikasa_idle (t_bool respect_ipl)
{
if (sim_idle_enab && !sim_step && !pal_eval_intr (respect_ipl)) {
    int32 skipped = sim_idle_until_event (MIKASA_CLOCK_TMR);
    if (pcc_enb && skipped > 0)
        mikasa_advance_pcc ((uint32)skipped);
    }
}

/* SCH$IDLE on V6.2 calls the idle hook before branching back. On V7.3
   the taken BNE after the idle mask test goes straight back to polling. */
static const uint32 vms62_idle_prefix[] = {
    0xa2ee1750, 0x47ff0419, 0x46e50011, 0xe6200031,
    0xa74d0048, 0xa76d0050, 0x6b5a4000
    };
static const uint32 vms73_idle_prefix_8a[] = {
    0x40190059, 0xa3190000, 0xf7000203, 0xa22e2900,
    0xf2200205, 0xa2ee1700, 0x46e50011
    };
/* The code before the V7.3 -119 back edge varies. The poll itself is
   LDL R23,1700(R14) / AND R23,R5,R17 / BNE R17. */
static const uint32 vms73_idle_prefix_89[] = {
    0xa2ee1700, 0x46e50011
    };

/* Inspect only the already fetched kernel page, regardless of load address. */
static t_bool mikasa_vms_idle_branch (t_uint64 pc, const uint32 *prefix, size_t bytes)
{
t_uint64 pa;
size_t i;

if (cpu_model != ALPHA_PLATFORM_MIKASA || pal_type != PAL_VMS || pal_mode ||
    itlb_cm != MODE_K || R[5] != 1 || VA_GETOFF (pc) < bytes)
    return FALSE;
pa = trans_i (pc);
if (!ADDR_IS_MEM (pa))
    return FALSE;
for (i = 0; i < bytes / sizeof (prefix[0]); ++i)
    if (ReadPL (pa - bytes + i * 4) != prefix[i])
        return FALSE;
return TRUE;
}

/* Optional instruction diagnostics run only when requested at the console. */
static void mikasa_trace_instruction (t_uint64 inst_pc, t_bool trace_postinit,
    t_bool trace_alloc)
{
static uint32 mikasa_execinit_postinit_cpu_trace;
if (trace_postinit &&
    (mikasa_execinit_postinit_cpu_trace < 4096) &&
    (((inst_pc >= 0xFFFFFFFF82026000ULL) &&
      (inst_pc < 0xFFFFFFFF82028100ULL)) ||
     ((inst_pc >= 0xFFFFFFFF87C50670ULL) &&
      (inst_pc < 0xFFFFFFFF87C50740ULL)))) {
    sim_printf (
        "MIKASA EXECINIT-CPU pc=%llX ir=%08X "
        "r0=%llX r1=%llX r2=%llX r3=%llX r4=%llX r5=%llX "
        "r6=%llX r7=%llX r8=%llX r13=%llX r16=%llX r17=%llX "
        "r18=%llX r19=%llX r20=%llX r21=%llX ra=%llX pv=%llX "
        "gp=%llX sp=%llX pal=%u\n",
        (unsigned long long) inst_pc, ir,
        (unsigned long long) R[0], (unsigned long long) R[1],
        (unsigned long long) R[2], (unsigned long long) R[3],
        (unsigned long long) R[4], (unsigned long long) R[5],
        (unsigned long long) R[6], (unsigned long long) R[7],
        (unsigned long long) R[8], (unsigned long long) R[13],
        (unsigned long long) R[16], (unsigned long long) R[17],
        (unsigned long long) R[18], (unsigned long long) R[19],
        (unsigned long long) R[20], (unsigned long long) R[21],
        (unsigned long long) R[26], (unsigned long long) R[27],
        (unsigned long long) R[29], (unsigned long long) SP,
        pal_mode);
    mikasa_execinit_postinit_cpu_trace++;
    }
if (trace_alloc &&
    (((inst_pc >= 0xFFFFFFFF874C2B00ULL) &&
      (inst_pc < 0xFFFFFFFF874C3600ULL)) ||
     ((inst_pc >= 0xFFFFFFFF874C5A70ULL) &&
      (inst_pc < 0xFFFFFFFF874C5DB0ULL)) ||
     ((inst_pc >= 0xFFFFFFFF874C5DD0ULL) &&
      (inst_pc < 0xFFFFFFFF874C6170ULL)) ||
     ((inst_pc >= 0xFFFFFFFF80015F70ULL) &&
      (inst_pc < 0xFFFFFFFF80016320ULL)) ||
     ((inst_pc >= 0xFFFFFFFF874CEA00ULL) &&
      (inst_pc < 0xFFFFFFFF874CEC00ULL)))) {
    static uint32 mikasa_exec_alloc_cpu_trace = 0;

    if (mikasa_exec_alloc_cpu_trace < 2048) {
        sim_printf (
            "MIKASA EXECALLOC-CPU pc=%llX ir=%08X "
            "r0=%llX r1=%llX r2=%llX r3=%llX r4=%llX r5=%llX "
            "r6=%llX r7=%llX r8=%llX r9=%llX r10=%llX r13=%llX "
            "r14=%llX r15=%llX r16=%llX r17=%llX r18=%llX "
            "r22=%llX r24=%llX r25=%llX ra=%llX pv=%llX "
            "gp=%llX sp=%llX\n",
            (unsigned long long) inst_pc, ir,
            (unsigned long long) R[0], (unsigned long long) R[1],
            (unsigned long long) R[2], (unsigned long long) R[3],
            (unsigned long long) R[4], (unsigned long long) R[5],
            (unsigned long long) R[6], (unsigned long long) R[7],
            (unsigned long long) R[8], (unsigned long long) R[9],
            (unsigned long long) R[10], (unsigned long long) R[13],
            (unsigned long long) R[14], (unsigned long long) R[15],
            (unsigned long long) R[16], (unsigned long long) R[17],
            (unsigned long long) R[18], (unsigned long long) R[22],
            (unsigned long long) R[24], (unsigned long long) R[25],
            (unsigned long long) R[26], (unsigned long long) R[27],
            (unsigned long long) R[29], (unsigned long long) SP);
        mikasa_exec_alloc_cpu_trace++;
        }
    }
}

/* Integer operate functions (opcodes 10, 11, 12), shared by the main
   instruction switch and the fast loop in sim_instr.  rav, rbv and rcv
   are R[ra], the second operand and the old R[rc]; the result goes to
   R[rc] unless rc is 31. */

#if defined (__GNUC__)
#define ALPHA_OP_INLINE inline __attribute__ ((always_inline))
#else
#define ALPHA_OP_INLINE inline
#endif

static ALPHA_OP_INLINE t_uint64 alpha_op_ialu (uint32 ir, t_uint64 rav, t_uint64 rbv,
    t_uint64 rcv)
{
int32 i;
t_uint64 res;
uint32 fnc = I_GETIFNC (ir);

switch (fnc) {                                  /* case on function */

    case 0x00:                                      /* ADDL */
        res = SEXT_L_Q (rav + rbv);
        break;

    case 0x02:                                      /* S4ADDL */
        res = SEXT_L_Q ((rav << 2) + rbv);
        break;

    case 0x09:                                      /* SUBL */
        res = SEXT_L_Q (rav - rbv);
        break;

    case 0x0B:                                      /* S4SUBL */
        res = SEXT_L_Q ((rav << 2) - rbv);
        break;

    case 0x0F:                                      /* CMPBGE */
        for (i = 0, res = 0; i < 8; i++) {
            if ((rav & byte_mask[i]) >= (rbv & byte_mask[i]))
                res = res | ((t_uint64) 1u << i);
            }
        break;

    case 0x12:                                      /* S8ADDL */
        res = SEXT_L_Q ((rav << 3) + rbv);
        break;

    case 0x1B:                                      /* S8SUBL */
        res = SEXT_L_Q ((rav << 3) - rbv);
        break;

    case 0x1D:                                      /* CMPULT */
        res = (rav < rbv);
        break;

    case 0x20:                                      /* ADDQ */
        res = rav + rbv;
        break;

    case 0x22:                                      /* S4ADDQ */
        res = (rav << 2) + rbv;
        break;

    case 0x29:                                      /* SUBQ */
        res = rav - rbv;
        break;

    case 0x2B:                                      /* S4SUBQ */
        res = (rav << 2) - rbv;
        break;

    case 0x2D:                                      /* CMPEQ */
        res = (rav == rbv);
        break;

    case 0x32:                                      /* S8ADDQ */
        res = (rav << 3) + rbv;
        break;

    case 0x3B:                                      /* S8SUBQ */
        res = (rav << 3) - rbv;
        break;

    case 0x3D:                                      /* CMPULE */
        res = (rav <= rbv);
        break;

    case 0x40:                                      /* ADDL/V */
        res = SEXT_L_Q (rav + rbv);
        if (((~rav ^ rbv) & (rav ^ res)) & L_SIGN)
            arith_trap (TRAP_IOV, ir);
        break;

    case 0x49:                                      /* SUBL/V */
        res = SEXT_L_Q (rav - rbv);
        if (((rav ^ rbv) & (~rbv ^ res)) & L_SIGN)
            arith_trap (TRAP_IOV, ir);
        break;

    case 0x4D:                                      /* CMPLT */
        res = (rav ^ Q_SIGN) < (rbv ^ Q_SIGN);
        break;

    case 0x60:                                      /* ADDQ/V */
        res = rav + rbv;
        if (((~rav ^ rbv) & (rav ^ res)) & Q_SIGN)
            arith_trap (TRAP_IOV, ir);
        break;

    case 0x69:                                      /* SUBQ/V */
        res = rav - rbv;
        if (((rav ^ rbv) & (~rbv ^ res)) & Q_SIGN)
            arith_trap (TRAP_IOV, ir);
        break;

    case 0x6D:                                      /* CMPLE */
        res = (rav ^ Q_SIGN) <= (rbv ^ Q_SIGN);
        break;
    default:
        res = rcv;
        break;
    }
return res;
}

static ALPHA_OP_INLINE t_uint64 alpha_op_ilog (uint32 ir, t_uint64 rav, t_uint64 rbv,
    t_uint64 rcv)
{
t_uint64 res;
uint32 fnc = I_GETIFNC (ir);

switch (fnc) {                                  /* case on function */

    case 0x00:                                      /* AND */
        res = rav & rbv;
        break;

    case 0x08:                                      /* BIC */
        res = rav & ~rbv;
        break;

    case 0x14:                                      /* CMOVLBS */
        if ((rav & 1) != 0) res = rbv;
        else res = rcv;
        break;

    case 0x16:                                      /* CMOVLBC */
        if ((rav & 1) == 0) res = rbv;
        else res = rcv;
        break;

    case 0x20:                                      /* BIS */
        res = rav | rbv;
        break;

    case 0x24:                                      /* CMOVEQ */
        if (rav == 0) res = rbv;
        else res = rcv;
        break;

    case 0x26:                                      /* CMOVNE */
        if (rav != 0) res = rbv;
        else res = rcv;
        break;

    case 0x28:                                      /* ORNOT */
        res = rav | ~rbv;
        break;

    case 0x40:                                      /* XOR */
        res = rav ^ rbv;
        break;

    case 0x44:                                      /* CMOVLT */
        if (rav & Q_SIGN) res = rbv;
        else res = rcv;
        break;

    case 0x46:                                      /* CMOVGE */
        if (!(rav & Q_SIGN)) res = rbv;
        else res = rcv;
        break;

    case 0x48:                                      /* EQV */
        res = rav ^ ~rbv;
        break;

    case 0x61:                                      /* AMASK */
        res = rbv & ~arch_mask;
        break;

    case 0x64:                                      /* CMOVLE */
        if ((rav & Q_SIGN) || (rav == 0)) res = rbv;
        else res = rcv;
        break;

    case 0x66:                                      /* CMOVGT */
        if (!(rav & Q_SIGN) && (rav != 0)) res = rbv;
        else res = rcv;
        break;

    case 0x6C:                                      /* IMPLVER */
        res = impl_ver;
        break;

    default:
        res = rcv;
        break;
    }
return res;
}

static ALPHA_OP_INLINE t_uint64 alpha_op_ishft (uint32 ir, t_uint64 rav, t_uint64 rbv,
    t_uint64 rcv)
{
uint32 sc;
t_uint64 res;
uint32 fnc = I_GETIFNC (ir);

switch (fnc) {                                  /* case on function */

    case 0x02:                                      /* MSKBL */
        sc = ((uint32) rbv) & 7;
        res = byte_zap (rav, 0x1 << sc);
        break;

    case 0x06:                                      /* EXTBL */
        sc = (((uint32) rbv) << 3) & 0x3F;
        res = (rav >> sc) & M8;
        break;

    case 0x0B:                                      /* INSBL */
        sc = (((uint32) rbv) << 3) & 0x3F;
        res = (rav & M8) << sc;
        break;

    case 0x12:                                      /* MSKWL */
        sc = ((uint32) rbv) & 7;
        res = byte_zap (rav, 0x3 << sc);
        break;

    case 0x16:                                      /* EXTWL */
        sc = (((uint32) rbv) << 3) & 0x3F;
        res = (rav >> sc) & M16;
        break;

    case 0x1B:                                      /* INSWL */
        sc = (((uint32) rbv) << 3) & 0x3F;
        res = (rav & M16) << sc;
        break;

    case 0x22:                                      /* MSKLL */
        sc = ((uint32) rbv) & 7;
        res = byte_zap (rav, 0xF << sc);
        break;

    case 0x26:                                      /* EXTLL */
        sc = (((uint32) rbv) << 3) & 0x3F;
        res = (rav >> sc) & M32;
        break;

    case 0x2B:                                      /* INSLL */
        sc = (((uint32) rbv) << 3) & 0x3F;
        res = (rav & M32) << sc;
        break;

    case 0x30:                                      /* ZAP */
        res = byte_zap (rav, (uint32) rbv);
        break;

    case 0x31:                                      /* ZAPNOT */
        res = byte_zap (rav, ~((uint32) rbv));
        break;

    case 0x32:                                      /* MSKQL */
        sc = ((uint32) rbv) & 7;
        res = byte_zap (rav, 0xFF << sc);
        break;

    case 0x34:                                      /* SRL */
        sc = ((uint32) rbv) & 0x3F;
        res = rav >> sc;
        break;

    case 0x36:                                      /* EXTQL */
        sc = (((uint32) rbv) << 3) & 0x3F;
        res = rav >> sc;
        break;

    case 0x39:                                      /* SLL */
        sc = ((uint32) rbv) & 0x3F;
        res = rav << sc;
        break;

    case 0x3B:                                      /* INSQL */
        sc = (((uint32) rbv) << 3) & 0x3F;
        res = rav << sc;
        break;

    case 0x3C:                                      /* SRA */
        sc = ((uint32) rbv) & 0x3F;
        res = (rav >> sc);
        if (sc && (rav & Q_SIGN)) res = res |
            (((t_uint64) M64) << (64 - sc));
        break;

    case 0x52:                                      /* MSKWH */
        sc = 8 - (((uint32) rbv) & 7);
        res = byte_zap (rav, 0x3 >> sc);
        break;

    case 0x57:                                      /* INSWH */
        sc = (64 - (((uint32) rbv) << 3)) & 0x3F;
        res = sc ? (rav & M16) >> sc : 0;
        break;

    case 0x5A:                                      /* EXTWH */
        sc = (64 - (((uint32) rbv) << 3)) & 0x3F;
        res = (rav << sc) & M16;
        break;

    case 0x62:                                      /* MSKLH */
        sc = 8 - (((uint32) rbv) & 7);
        res = byte_zap (rav, 0xF >> sc);
        break;

    case 0x67:                                      /* INSLH */
        sc = (64 - (((uint32) rbv) << 3)) & 0x3F;
        res = sc ? (rav & M32) >> sc : 0;
        break;

    case 0x6A:                                      /* EXTLH */
        sc = (64 - (((uint32) rbv) << 3)) & 0x3F;
        res = (rav << sc) & M32;
        break;

    case 0x72:                                      /* MSKQH */
        sc = 8 - (((uint32) rbv) & 7);
        res = byte_zap (rav, 0xFF >> sc);
        break;

    case 0x77:                                      /* INSQH */
        sc = (64 - (((uint32) rbv) << 3)) & 0x3F;
        res = sc ? rav >> sc : 0;
        break;

    case 0x7A:                                      /* EXTQH */
        sc = (64 - (((uint32) rbv) << 3)) & 0x3F;
        res = rav << sc;
        break;

    default:
        res = rcv;
        break;
    }
return res;
}

/* PCC increment per instruction (see alpha_defs.h).  The same as the
   original in-line code: Mikasa adds mikasa_pcc_step to the fixed-point
   word if set, otherwise SCCSCALE (at least 1) cycles; other models add 1
   cycle.  Adding n << 32 to the word adds n to PCC_L modulo 2^32 and
   leaves the fraction unchanged. */

void alpha_pcc_update_add (void)
{
if (!pcc_enb)
    alpha_pcc_add = 0;
else if (cpu_model == ALPHA_PLATFORM_MIKASA) {
    if (mikasa_pcc_step)
        alpha_pcc_add = mikasa_pcc_step;
    else alpha_pcc_add = ((t_uint64) (mikasa_scc_scale ? mikasa_scc_scale : 1)) << 32;
    }
else alpha_pcc_add = ((t_uint64) 1) << 32;
}


/* Decoded instruction cache of the fast loop in sim_instr.  One page of
   entries per physical memory page that the fast loop has fetched from,
   one entry per longword: the instruction word it was decoded from, the
   handler (a label in sim_instr) and a displacement already sign-extended
   and shifted.  The fast loop uses an entry only if its word is the word
   now in memory, and decodes it again otherwise, so memory written by
   anything (stores, DMA, the console) can never run stale code.  A new
   page starts with every entry pointing at the decoder.  The pages are
   allocated when first needed and all freed past FDEC_MAX_PAGES. */

typedef struct {
    const void          *h;                             /* handler */
    uint32              w;                              /* instruction */
    int32               imm;                            /* displacement */
    } FAST_DEC;

#define FDEC_PAGE_N     (1u << (VA_N_OFF - 2))          /* entries per page */
#define FDEC_MAX_PAGES  2048                            /* 64 MB of entries */

/* Switch of the decoded instruction cache: SET CPU CACHE=ENABLE or
   DISABLE.  Off unless the configuration file turns it on; then the fast
   loop runs without the cache (the second fast loop below). */

static t_bool alpha_fast_cache = FALSE;

static FAST_DEC **fdec_tab = NULL;                      /* by physical page */
static uint32 fdec_ntab = 0;
static uint32 fdec_used = 0;
static const t_uint64 *fdec_m = NULL;                   /* M of fdec_tab */

static void fdec_free_all (void)
{
uint32 i;

for (i = 0; i < fdec_ntab; i++) {
    free (fdec_tab[i]);
    fdec_tab[i] = NULL;
    }
fdec_used = 0;
}

/* Give back all memory of the cache. */

static void fdec_release (void)
{
fdec_free_all ();
free (fdec_tab);
fdec_tab = NULL;
fdec_ntab = 0;
fdec_m = NULL;
}

/* Called at sim_instr start: the table follows M and MEMSIZE. */

static void fdec_check_mem (void)
{
uint32 n = (uint32) (((t_uint64) MEMSIZE) >> VA_N_OFF);

if ((fdec_m == M) && (fdec_ntab == n) && ((fdec_tab != NULL) || (n == 0)))
    return;
fdec_free_all ();
free (fdec_tab);
fdec_tab = NULL;
fdec_ntab = 0;
fdec_m = M;
if ((M == NULL) || (n == 0))
    return;
fdec_tab = (FAST_DEC **) calloc (n, sizeof (FAST_DEC *));
if (fdec_tab != NULL)
    fdec_ntab = n;
}

/* New page of entries for physical page ppn, all pointing at init. */

static FAST_DEC *fdec_alloc (uint32 ppn, const void *init)
{
FAST_DEC *p;
uint32 i;

if (fdec_used >= FDEC_MAX_PAGES)                        /* too many? */
    fdec_free_all ();                                   /* start again */
p = (FAST_DEC *) malloc (FDEC_PAGE_N * sizeof (FAST_DEC));
if (p == NULL)
    return NULL;
for (i = 0; i < FDEC_PAGE_N; i++) {
    p[i].h = init;
    p[i].w = 0;
    p[i].imm = 0;
    }
fdec_tab[ppn] = p;
fdec_used++;
return p;
}

t_stat cpu_set_cache (UNIT *uptr, int32 val, CONST char *cptr, void *desc)
{
if ((cptr == NULL) || (*cptr == 0))
    return SCPE_MISVAL;
if (MATCH_CMD (cptr, "ENABLE") == 0)
    alpha_fast_cache = TRUE;
else if (MATCH_CMD (cptr, "DISABLE") == 0) {
    alpha_fast_cache = FALSE;
    fdec_release ();
    }
else return SCPE_ARG;
return SCPE_OK;
}

t_stat cpu_show_cache (FILE *st, UNIT *uptr, int32 val, CONST void *desc)
{
fprintf (st, "cache=%s\n", alpha_fast_cache? "enable": "disable");
return SCPE_OK;
}

/* The fast loop without the decoded instruction cache (CACHE=DISABLE) is a
   function of its own: a function with computed gotos links every indirect
   jump to every label whose address is taken, so two such loops in one
   function slow each other down.  It returns 1 to go on at the loop head of
   sim_instr and 0 to run the instruction at PC there; the state is passed in
   the globals (PC, sim_interval, PCC, ir). */

#if defined (__GNUC__) && defined (__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#if !defined (__clang__)
__attribute__ ((noinline, optimize ("no-crossjumping")))
#else
__attribute__ ((noinline))
#endif
static int alpha_fast_loop3 (void)
{
uint32 ra, rb, rc, fnc;
t_uint64 rbv, res;
/* Unlisted opcodes use the slow path. More specific initializers replace
   the fallback entry without a per-instruction NULL handler check. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"
    static const void *const fast_op[64] = {
        [0 ... 63] = &&fast3_exit_slow,
        [OP_LDA] = &&fast3_lda,      [OP_LDAH] = &&fast3_ldah,
        [OP_LDQ_U] = &&fast3_ldq_u,  [OP_STQ_U] = &&fast3_stq_u,
        [OP_IALU] = &&fast3_ialu,    [OP_ILOG] = &&fast3_ilog,
        [OP_ISHFT] = &&fast3_ishft,  [OP_JMP] = &&fast3_jmp,
        [OP_LDL] = &&fast3_ldl,      [OP_LDQ] = &&fast3_ldq,
        [OP_STL] = &&fast3_stl,      [OP_STQ] = &&fast3_stq,
        [OP_BR] = &&fast3_br,        [OP_BSR] = &&fast3_br,
        [OP_BLBC] = &&fast3_blbc,    [OP_BEQ] = &&fast3_beq,
        [OP_BLT] = &&fast3_blt,      [OP_BLE] = &&fast3_ble,
        [OP_BLBS] = &&fast3_blbs,    [OP_BNE] = &&fast3_bne,
        [OP_BGE] = &&fast3_bge,      [OP_BGT] = &&fast3_bgt
        };
#pragma GCC diagnostic pop
    t_uint64 fpc = PC;
    int32 fint = sim_interval;
    t_uint64 fpcc = alpha_pcc_fx.q;
    t_uint64 fpcc_add = alpha_pcc_add;
    const t_uint64 fvpage = ifc_fast_vpage;
    const uint8 *const fmem = (const uint8 *) ifc_fast_mem;
    uint32 fir = ir;
    uint32 fspage = dtlb_spage;                     /* for fast_dpa_mapped */
    uint32 fracc = cm_racc;
    uint32 fwacc = cm_wacc;
    uint32 w;
    t_uint64 fea, fpa, fdat;

#define FAST_NEXT       if (fint <= 0) goto fast3_exit_top; \
                    if ((fpc >> VA_N_OFF) != fvpage) goto fast3_exit_slow; \
                    memcpy (&w, fmem + (fpc & (VA_M_OFF & ~3)), sizeof (w)); \
                    ra = I_GETRA (w); \
                    rb = I_GETRB (w); \
                    goto *fast_op[I_GETOP (w)]
#define FAST_COMMIT     fint = fint - 1, fpcc = fpcc + fpcc_add, \
                    fpc = (fpc + 4) & M64, fir = w
#define FAST_SYNC_OUT   PC = fpc, sim_interval = fint, \
                    alpha_pcc_fx.q = fpcc, ir = fir
#define FAST_PCQ        pcq[pcq_p = (pcq_p - 1) & PCQ_MASK] = (fpc - 4) & M64
#define FAST_BRANCH     fpc = (fpc + (SEXT_BDSP (I_GETBDSP (w)) << 2)) & M64
#define FAST_COND_BR(c) FAST_COMMIT; \
                    if (c) { FAST_PCQ; FAST_BRANCH; } \
                    FAST_NEXT
#define FAST_MEM_EA     ((R[rb] + SEXT_MDSP (I_GETMDSP (w))) & M64)
#define FAST_OPR(f)     rc = I_GETRC (w); \
                    rbv = (w & I_ILIT)? I_GETLIT8 (w): R[rb]; \
                    res = f (w, R[ra], rbv, R[rc]); \
                    if (rc != 31) R[rc] = res & M64; \
                    FAST_NEXT

    FAST_NEXT;

fast3_ialu:
    fnc = I_GETIFNC (w);
    if (((fnc & 0x5F) == 0x40) || ((fnc & 0x5F) == 0x49))
        goto fast3_exit_slow;                        /* /V: may trap */
    FAST_COMMIT;
    FAST_OPR (alpha_op_ialu);

fast3_ilog:
    FAST_COMMIT;
    FAST_OPR (alpha_op_ilog);

fast3_ishft:
    FAST_COMMIT;
    FAST_OPR (alpha_op_ishft);

fast3_lda:
    FAST_COMMIT;
    if (ra != 31)
        R[ra] = (R[rb] + SEXT_MDSP (I_GETMDSP (w))) & M64;
    FAST_NEXT;

fast3_ldah:
    FAST_COMMIT;
    if (ra != 31)
        R[ra] = (R[rb] + SEXT_L_Q (I_GETMDSP (w) << 16)) & M64;
    FAST_NEXT;

fast3_ldq_u:
    if (ra != 31) {
        fea = FAST_MEM_EA & ~7;
        if (!fast_dpa_mapped (fea, fracc, fspage, &fpa))
            goto fast3_exit_slow;
        FAST_COMMIT;
        R[ra] = M[fpa >> 3];
        }
    else FAST_COMMIT;
    FAST_NEXT;

fast3_ldl:
    if (ra != 31) {
        fea = FAST_MEM_EA;
        if ((fea & 3) || !fast_dpa_mapped (fea, fracc, fspage, &fpa))
            goto fast3_exit_slow;
        FAST_COMMIT;
        fdat = (fpa & 4)? ((M[fpa >> 3] >> 32) & M32):
            (M[fpa >> 3] & M32);
        R[ra] = SEXT_L_Q (fdat);
        }
    else FAST_COMMIT;
    FAST_NEXT;

fast3_ldq:
    if (ra != 31) {
        fea = FAST_MEM_EA;
        if ((fea & 7) || !fast_dpa_mapped (fea, fracc, fspage, &fpa))
            goto fast3_exit_slow;
        FAST_COMMIT;
        R[ra] = M[fpa >> 3];
        }
    else FAST_COMMIT;
    FAST_NEXT;

fast3_stl:
    fea = FAST_MEM_EA;
    if ((fea & 3) || !fast_dpa_mapped (fea, fwacc, fspage, &fpa))
        goto fast3_exit_slow;
    FAST_COMMIT;
    fdat = R[ra] & M32;
    if (fpa & 4) M[fpa >> 3] = (M[fpa >> 3] & M32) | (fdat << 32);
    else M[fpa >> 3] = (M[fpa >> 3] & ~((t_uint64) M32)) | fdat;
    FAST_SYNC_OUT;
    mikasa_mem_write (fpa, fdat, L_LONG);
    goto fast3_store_done;

fast3_stq:
    fea = FAST_MEM_EA;
    if ((fea & 7) || !fast_dpa_mapped (fea, fwacc, fspage, &fpa))
        goto fast3_exit_slow;
    FAST_COMMIT;
    fdat = R[ra];
    M[fpa >> 3] = fdat;
    FAST_SYNC_OUT;
    mikasa_mem_write (fpa, fdat, L_QUAD);
    goto fast3_store_done;

fast3_stq_u:
    fea = FAST_MEM_EA & ~7;
    if (!fast_dpa_mapped (fea, fwacc, fspage, &fpa))
        goto fast3_exit_slow;
    FAST_COMMIT;
    fdat = R[ra];
    M[fpa >> 3] = fdat;
    FAST_SYNC_OUT;
    mikasa_mem_write (fpa, fdat, L_QUAD);
    goto fast3_store_done;

fast3_jmp:                                           /* JMP, JSR, RET, JSR_CO */
    FAST_COMMIT;                                    /* trace hooks are off */
    FAST_PCQ;
    fdat = R[rb];                                   /* in case Ra = Rb */
    if (ra != 31) R[ra] = fpc & ~((t_uint64) 3);
    fpc = (fdat & ~((t_uint64) 3)) | (fpc & 3);
    FAST_NEXT;

fast3_br:                                            /* BR, BSR */
    if (w == 0xc3ffff78)                            /* VMS idle branch */
        goto fast3_exit_slow;
    FAST_COMMIT;
    FAST_PCQ;
    if (ra != 31) R[ra] = fpc & ~((t_uint64) 3);
    FAST_BRANCH;
    FAST_NEXT;

fast3_blbc:
    FAST_COND_BR ((R[ra] & 1) == 0);

fast3_beq:
    FAST_COND_BR (R[ra] == 0);

fast3_blt:
    FAST_COND_BR (R[ra] & Q_SIGN);

fast3_ble:
    FAST_COND_BR ((R[ra] == 0) || (R[ra] & Q_SIGN));

fast3_blbs:
    FAST_COND_BR ((R[ra] & 1) != 0);

fast3_bne:
    if ((w == 0xf63fff8a) || (w == 0xf63fff89))
        goto fast3_exit_slow;                        /* VMS idle branches */
    FAST_COND_BR (R[ra] != 0);

fast3_bge:
    FAST_COND_BR (!(R[ra] & Q_SIGN));

fast3_bgt:
    FAST_COND_BR ((R[ra] != 0) && !(R[ra] & Q_SIGN));

fast3_store_done:                                    /* after the call */
    fpc = PC;                                       /* read state again */
    fint = sim_interval;
    fpcc = alpha_pcc_fx.q;
    fpcc_add = alpha_pcc_add;
    fir = ir;
    fspage = dtlb_spage;
    fracc = cm_racc;
    fwacc = cm_wacc;
    if (pal_mode || (intr_summ != 0) || (trap_summ != 0) ||
        !mikasa_mmu_fast || !dmapen ||
        (ifc_fast_vpage != fvpage) ||
        ((const uint8 *) ifc_fast_mem != fmem))
        goto fast3_exit_top;
    FAST_NEXT;

fast3_exit_top:                                      /* to the loop head */
    FAST_SYNC_OUT;
    return 1;

fast3_exit_slow:                                     /* run it below */
    FAST_SYNC_OUT;
    return 0;

#undef FAST_NEXT
#undef FAST_COMMIT
#undef FAST_SYNC_OUT
#undef FAST_PCQ
#undef FAST_BRANCH
#undef FAST_COND_BR
#undef FAST_MEM_EA
#undef FAST_OPR
}
#endif

/* Keep a copy of the fast loop dispatch at the end of every instruction
   (see the fast loop below): do not let GCC merge them. */

#if defined (__GNUC__) && !defined (__clang__)
__attribute__ ((optimize ("no-crossjumping")))
#endif
t_stat sim_instr (void)
{
t_stat reason;
int abortval;
t_bool tracing;
t_bool slow_trace;                                      /* any trace or debug */
t_bool is_mikasa;
t_bool stop_check;                                      /* astop or breakpoints */
t_bool fast_loop_ok;                                    /* fast loop allowed */
t_bool trace_jmp_post = FALSE;
t_bool trace_postinit = FALSE, trace_alloc = FALSE;

if (cpu_model == ALPHA_PLATFORM_MIKASA) {
    mikasa_refresh_trace_flags ();
    trace_jmp_post = getenv ("MIKASA_TRACE_JMP_POST") != NULL;
    trace_postinit = getenv ("MIKASA_TRACE_EXECINIT_POSTINIT_STDOUT") != NULL;
    trace_alloc = getenv ("MIKASA_TRACE_EXEC_ALLOC_CPU") != NULL;
    }
if (cpu_model == ALPHA_PLATFORM_M300X)
    mikasa_mmu_refresh_env_quiet ();
mikasa_mmu_update_quiet ();                             /* cpu_model may change */
PC = PC | pc_align;                                     /* put PC together */
abortval = setjmp (save_env);                           /* set abort hdlr */
if (abortval != 0) {                                    /* exception? */
    if (abortval < 0) {                                 /* SCP stop? */
        PCC_L = PCC_L & M32;
        pcq_r->qptr = pcq_p;                            /* update pc q ptr */
        pc_align = ((uint32) PC) & 3;                   /* separate PC<1:0> */
        PC = PC & 0xFFFFFFFFFFFFFFFC;
        return -abortval;
        }
    reason = pal_proc_excp (abortval);                  /* pal processing */
    }
else reason = 0;
tlb_set_cm (-1);                                        /* resync cm */
itlb_gen++;                                             /* console may have changed TLBs */
dtlb_gen++;
IFC_FAST_INVALIDATE ();                                 /* sim_deb, M may have changed */
if (alpha_fast_cache)
    fdec_check_mem ();                                  /* M may have changed */
tracing = ((hst_lnt != 0) || DEBUG_PRS (cpu_dev));
slow_trace = tracing || trace_postinit || trace_alloc || (sim_deb != NULL);
is_mikasa = (cpu_model == ALPHA_PLATFORM_MIKASA);
stop_check = (cpu_astop != 0) || (sim_brk_summ != 0);   /* set only by SCP */
alpha_pcc_update_add ();                                /* SCP may have changed it */
fast_loop_ok = !slow_trace && !stop_check;

intr_summ = pal_eval_intr (1);                          /* eval interrupts */

/* Main instruction loop */

while (reason == 0) {

    int32 i;
    uint32 op, ra, rb, rc, fnc, sc, s32, t32;
    t_uint64 inst_pc;
    t_int64 s1, s2, sr;
    t_uint64 ea, dsp, rbv, res, s64, t64;

    if ((sim_interval <= 0) | (intr_summ != 0) |        /* anything to do? */
        stop_check) {

        if (cpu_astop) {                                /* debug stop? */
            cpu_astop = 0;                              /* clear */
            reason = SCPE_STOP;                         /* stop simulation */
            break;
            }

        if (sim_interval <= 0) {                        /* chk clock queue */
            if ((reason = sim_process_event ())) break;
            intr_summ = pal_eval_intr (1);              /* eval interrupts */
            }

        if (intr_summ && !pal_mode) {                   /* interrupt pending? */
            reason = pal_proc_intr (intr_summ);         /* pal processing */
            intr_summ = pal_eval_intr (1);              /* eval interrupts */
            continue;
            }

        if (sim_brk_summ && sim_brk_test (PC, SWMASK ('E'))) {  /* breakpoint? */
            reason = STOP_IBKPT;                        /* stop simulation */
            break;
            }
        }

/* Fast loop.  It runs the common instructions (integer operates without
   overflow traps, LDA, LDAH, aligned LDL, LDQ, LDQ_U, STL, STQ, STQ_U on
   memory through fast_dpa, the integer branches, JMP, JSR and RET) with
   PC, the event counter and the PCC in registers.  It is entered only in
   the state where the loop head above has nothing to do for them: no
   PALmode, no pending interrupt, no trace, debug, breakpoint or
   pre-instruction hook, and PC on the fast fetch page.  It also needs
   mikasa_mmu_fast (with it the JMP trace hooks do nothing, as they test
   MIKASA_* environment variables) and data mapping on; it keeps
   dtlb_spage, cm_racc and cm_wacc in registers.  Each instruction is checked before it
   changes anything; one it cannot run whole (other opcode, unaligned or
   slow access, idle branch, page change) leaves the loop untouched and
   runs below as before.  The only call is mikasa_mem_write after a store:
   the state is written back before it and read again after it.

   With CACHE=ENABLE instructions go through the decoded instruction cache (see
   FAST_DEC): each entry goes straight to a handler made for its opcode
   and function (register or literal operand), with the instructions that
   do nothing (operates to R31, LDA and loads to R31) sent to fast_nop and
   the ones the loop does not run sent to fast_exit_slow.  An entry is
   used only if its word is the word fetched now; otherwise fast_decode
   fills it again.

   The loop dispatches with computed gotos (a GCC extension), repeated at
   the end of every instruction.  Other compilers skip the fast loop. */

#if defined (__GNUC__) && defined (__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    if (alpha_fast_cache && fast_loop_ok && !pal_mode && (intr_summ == 0) &&
        mikasa_mmu_fast && dmapen &&
        ((PC >> VA_N_OFF) == ifc_fast_vpage)) {

/* Integer operate functions the loop runs, by group (not the /V ones,
   which may trap). */

#define FAST_IALU_FNCS(X,g,v)  X(g,v,00) X(g,v,02) X(g,v,09) X(g,v,0B) \
    X(g,v,0F) X(g,v,12) X(g,v,1B) X(g,v,1D) X(g,v,20) X(g,v,22) \
    X(g,v,29) X(g,v,2B) X(g,v,2D) X(g,v,32) X(g,v,3B) X(g,v,3D) \
    X(g,v,4D) X(g,v,6D)
#define FAST_ILOG_FNCS(X,g,v)  X(g,v,00) X(g,v,08) X(g,v,14) X(g,v,16) \
    X(g,v,20) X(g,v,24) X(g,v,26) X(g,v,28) X(g,v,40) X(g,v,44) \
    X(g,v,46) X(g,v,48) X(g,v,61) X(g,v,64) X(g,v,66) X(g,v,6C)
#define FAST_ISHFT_FNCS(X,g,v) X(g,v,02) X(g,v,06) X(g,v,0B) X(g,v,12) \
    X(g,v,16) X(g,v,1B) X(g,v,22) X(g,v,26) X(g,v,2B) X(g,v,30) \
    X(g,v,31) X(g,v,32) X(g,v,34) X(g,v,36) X(g,v,39) X(g,v,3B) \
    X(g,v,3C) X(g,v,52) X(g,v,57) X(g,v,5A) X(g,v,62) X(g,v,67) \
    X(g,v,6A) X(g,v,72) X(g,v,77) X(g,v,7A)
#define FAST_TAB(g,v,f) [0x##f] = &&fast_##g##_##v##_##f,

/* Unlisted opcodes use the slow path. More specific initializers replace
   the fallback entry without a per-instruction NULL handler check. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"
        static const void *const fast_ialu_tab[2][128] = {
            { [0 ... 127] = &&fast_exit_slow, FAST_IALU_FNCS (FAST_TAB, ialu, r) },
            { [0 ... 127] = &&fast_exit_slow, FAST_IALU_FNCS (FAST_TAB, ialu, l) }
            };
        static const void *const fast_ilog_tab[2][128] = {
            { [0 ... 127] = &&fast_exit_slow, FAST_ILOG_FNCS (FAST_TAB, ilog, r) },
            { [0 ... 127] = &&fast_exit_slow, FAST_ILOG_FNCS (FAST_TAB, ilog, l) }
            };
        static const void *const fast_ishft_tab[2][128] = {
            { [0 ... 127] = &&fast_exit_slow, FAST_ISHFT_FNCS (FAST_TAB, ishft, r) },
            { [0 ... 127] = &&fast_exit_slow, FAST_ISHFT_FNCS (FAST_TAB, ishft, l) }
            };
#pragma GCC diagnostic pop
        t_uint64 fpc = PC;
        int32 fint = sim_interval;
        t_uint64 fpcc = alpha_pcc_fx.q;
        t_uint64 fpcc_add = alpha_pcc_add;
        const t_uint64 fvpage = ifc_fast_vpage;
        const uint8 *const fmem = (const uint8 *) ifc_fast_mem;
        uint32 fir = ir;
        uint32 fspage = dtlb_spage;                     /* for fast_dpa_mapped */
        uint32 fracc = cm_racc;
        uint32 fwacc = cm_wacc;
        uint32 w;
        t_uint64 fea, fpa, fdat;
        uintptr_t fmoff = (uintptr_t) fmem - (uintptr_t) M;
        FAST_DEC *fdec, *fe;
        uint32 fo;                                      /* offset in page */
        const void *fh;

        if ((fmem == NULL) || ((uintptr_t) fmem < (uintptr_t) M) ||
            (fmoff & VA_M_OFF) || ((fmoff >> VA_N_OFF) >= fdec_ntab))
            goto fast_exit_slow;                        /* not a memory page */
        fdec = fdec_tab[fmoff >> VA_N_OFF];
        if ((fdec == NULL) &&
            ((fdec = fdec_alloc ((uint32) (fmoff >> VA_N_OFF), &&fast_decode)) == NULL))
            goto fast_exit_slow;

#define FAST_NEXT       if (fint <= 0) goto fast_exit_top; \
                        if ((fpc >> VA_N_OFF) != fvpage) goto fast_exit_slow; \
                        fo = ((uint32) fpc) & (VA_M_OFF & ~3); \
                        memcpy (&w, fmem + fo, sizeof (w)); \
                        fe = (FAST_DEC *) (((uint8 *) fdec) + \
                            fo * (sizeof (FAST_DEC) / sizeof (w))); \
                        if (fe->w != w) goto fast_decode; \
                        goto *fe->h
#define FAST_COMMIT     fint = fint - 1, fpcc = fpcc + fpcc_add, \
                        fpc = (fpc + 4) & M64, fir = w
#define FAST_SYNC_OUT   PC = fpc, sim_interval = fint, \
                        alpha_pcc_fx.q = fpcc, ir = fir
#define FAST_PCQ        pcq[pcq_p = (pcq_p - 1) & PCQ_MASK] = (fpc - 4) & M64
#define FAST_IMM        ((t_uint64) (t_int64) fe->imm)
#define FAST_BRANCH     fpc = (fpc + FAST_IMM) & M64
#define FAST_RA         R[I_GETRA (w)]
#define FAST_COND_BR(c) FAST_COMMIT; \
                        if (c) { FAST_PCQ; FAST_BRANCH; } \
                        FAST_NEXT
#define FAST_MEM_EA     ((R[I_GETRB (w)] + FAST_IMM) & M64)
#define FAST_OPR(g,v,f) fast_##g##_##v##_##f: \
                        FAST_COMMIT; \
                        rc = I_GETRC (w); \
                        R[rc] = alpha_op_##g (0x##f << I_V_IFNC, FAST_RA, \
                            FAST_LIT_##v? I_GETLIT8 (w): R[I_GETRB (w)], \
                            R[rc]) & M64; \
                        FAST_NEXT;
#define FAST_LIT_r      0                               /* register operand */
#define FAST_LIT_l      1                               /* literal operand */

        FAST_NEXT;

        FAST_IALU_FNCS (FAST_OPR, ialu, r)
        FAST_IALU_FNCS (FAST_OPR, ialu, l)
        FAST_ILOG_FNCS (FAST_OPR, ilog, r)
        FAST_ILOG_FNCS (FAST_OPR, ilog, l)
        FAST_ISHFT_FNCS (FAST_OPR, ishft, r)
        FAST_ISHFT_FNCS (FAST_OPR, ishft, l)

    fast_nop:                                           /* result unused */
        FAST_COMMIT;
        FAST_NEXT;

    fast_lda:                                           /* LDA, LDAH */
        FAST_COMMIT;
        FAST_RA = (R[I_GETRB (w)] + FAST_IMM) & M64;
        FAST_NEXT;

    fast_ldq_u:                                         /* Ra not 31 */
        fea = FAST_MEM_EA & ~7;
        if (!fast_dpa_mapped (fea, fracc, fspage, &fpa))
            goto fast_exit_slow;
        FAST_COMMIT;
        FAST_RA = M[fpa >> 3];
        FAST_NEXT;

    fast_ldl:                                           /* Ra not 31 */
        fea = FAST_MEM_EA;
        if ((fea & 3) || !fast_dpa_mapped (fea, fracc, fspage, &fpa))
            goto fast_exit_slow;
        FAST_COMMIT;
        fdat = (fpa & 4)? ((M[fpa >> 3] >> 32) & M32):
            (M[fpa >> 3] & M32);
        FAST_RA = SEXT_L_Q (fdat);
        FAST_NEXT;

    fast_ldq:                                           /* Ra not 31 */
        fea = FAST_MEM_EA;
        if ((fea & 7) || !fast_dpa_mapped (fea, fracc, fspage, &fpa))
            goto fast_exit_slow;
        FAST_COMMIT;
        FAST_RA = M[fpa >> 3];
        FAST_NEXT;

    fast_stl:
        fea = FAST_MEM_EA;
        if ((fea & 3) || !fast_dpa_mapped (fea, fwacc, fspage, &fpa))
            goto fast_exit_slow;
        FAST_COMMIT;
        fdat = FAST_RA & M32;
        if (fpa & 4) M[fpa >> 3] = (M[fpa >> 3] & M32) | (fdat << 32);
        else M[fpa >> 3] = (M[fpa >> 3] & ~((t_uint64) M32)) | fdat;
        FAST_SYNC_OUT;
        mikasa_mem_write (fpa, fdat, L_LONG);
        goto fast_store_done;

    fast_stq:
        fea = FAST_MEM_EA;
        if ((fea & 7) || !fast_dpa_mapped (fea, fwacc, fspage, &fpa))
            goto fast_exit_slow;
        FAST_COMMIT;
        fdat = FAST_RA;
        M[fpa >> 3] = fdat;
        FAST_SYNC_OUT;
        mikasa_mem_write (fpa, fdat, L_QUAD);
        goto fast_store_done;

    fast_stq_u:
        fea = FAST_MEM_EA & ~7;
        if (!fast_dpa_mapped (fea, fwacc, fspage, &fpa))
            goto fast_exit_slow;
        FAST_COMMIT;
        fdat = FAST_RA;
        M[fpa >> 3] = fdat;
        FAST_SYNC_OUT;
        mikasa_mem_write (fpa, fdat, L_QUAD);
        goto fast_store_done;

    fast_jmp:                                           /* JMP, JSR, RET, JSR_CO */
        FAST_COMMIT;                                    /* trace hooks are off */
        FAST_PCQ;
        fdat = R[I_GETRB (w)];                          /* in case Ra = Rb */
        if (I_GETRA (w) != 31) FAST_RA = fpc & ~((t_uint64) 3);
        fpc = (fdat & ~((t_uint64) 3)) | (fpc & 3);
        FAST_NEXT;

    fast_br:                                            /* BR, BSR to R31 */
        FAST_COMMIT;
        FAST_PCQ;
        FAST_BRANCH;
        FAST_NEXT;

    fast_bsr:                                           /* BR, BSR, Ra not 31 */
        FAST_COMMIT;
        FAST_PCQ;
        FAST_RA = fpc & ~((t_uint64) 3);
        FAST_BRANCH;
        FAST_NEXT;

    fast_blbc:
        FAST_COND_BR ((FAST_RA & 1) == 0);

    fast_beq:
        FAST_COND_BR (FAST_RA == 0);

    fast_blt:
        FAST_COND_BR (FAST_RA & Q_SIGN);

    fast_ble:
        FAST_COND_BR ((FAST_RA == 0) || (FAST_RA & Q_SIGN));

    fast_blbs:
        FAST_COND_BR ((FAST_RA & 1) != 0);

    fast_bne:
        FAST_COND_BR (FAST_RA != 0);

    fast_bge:
        FAST_COND_BR (!(FAST_RA & Q_SIGN));

    fast_bgt:
        FAST_COND_BR ((FAST_RA != 0) && !(FAST_RA & Q_SIGN));

    fast_decode:                                        /* fill entry fe for w */
        fe->w = w;
        fe->imm = 0;
        switch (I_GETOP (w)) {

        case OP_IALU:
            fh = fast_ialu_tab[(w & I_ILIT) != 0][I_GETIFNC (w)];
            goto fast_dec_opr;

        case OP_ILOG:
            fh = fast_ilog_tab[(w & I_ILIT) != 0][I_GETIFNC (w)];
            goto fast_dec_opr;

        case OP_ISHFT:
            fh = fast_ishft_tab[(w & I_ILIT) != 0][I_GETIFNC (w)];
        fast_dec_opr:
            if ((fh != &&fast_exit_slow) && (I_GETRC (w) == 31))
                fh = &&fast_nop;                        /* no trap, no result */
            break;

        case OP_LDA:
            fe->imm = (int32) SEXT_MDSP (I_GETMDSP (w));
            fh = (I_GETRA (w) == 31)? &&fast_nop: &&fast_lda;
            break;

        case OP_LDAH:
            fe->imm = (int32) (I_GETMDSP (w) << 16);
            fh = (I_GETRA (w) == 31)? &&fast_nop: &&fast_lda;
            break;

        case OP_LDQ_U:
            fe->imm = (int32) SEXT_MDSP (I_GETMDSP (w));
            fh = (I_GETRA (w) == 31)? &&fast_nop: &&fast_ldq_u;
            break;

        case OP_LDL:
            fe->imm = (int32) SEXT_MDSP (I_GETMDSP (w));
            fh = (I_GETRA (w) == 31)? &&fast_nop: &&fast_ldl;
            break;

        case OP_LDQ:
            fe->imm = (int32) SEXT_MDSP (I_GETMDSP (w));
            fh = (I_GETRA (w) == 31)? &&fast_nop: &&fast_ldq;
            break;

        case OP_STL:
            fe->imm = (int32) SEXT_MDSP (I_GETMDSP (w));
            fh = &&fast_stl;
            break;

        case OP_STQ:
            fe->imm = (int32) SEXT_MDSP (I_GETMDSP (w));
            fh = &&fast_stq;
            break;

        case OP_STQ_U:
            fe->imm = (int32) SEXT_MDSP (I_GETMDSP (w));
            fh = &&fast_stq_u;
            break;

        case OP_JMP:
            fh = &&fast_jmp;
            break;

        case OP_BR:
        case OP_BSR:
            fe->imm = (int32) (SEXT_BDSP (I_GETBDSP (w)) << 2);
            if (w == 0xc3ffff78)                        /* VMS idle branch */
                fh = &&fast_exit_slow;
            else fh = (I_GETRA (w) == 31)? &&fast_br: &&fast_bsr;
            break;

        case OP_BLBC: fh = &&fast_blbc; goto fast_dec_br;
        case OP_BEQ:  fh = &&fast_beq;  goto fast_dec_br;
        case OP_BLT:  fh = &&fast_blt;  goto fast_dec_br;
        case OP_BLE:  fh = &&fast_ble;  goto fast_dec_br;
        case OP_BLBS: fh = &&fast_blbs; goto fast_dec_br;
        case OP_BGE:  fh = &&fast_bge;  goto fast_dec_br;
        case OP_BGT:  fh = &&fast_bgt;  goto fast_dec_br;
        case OP_BNE:
            if ((w == 0xf63fff8a) || (w == 0xf63fff89))
                fh = &&fast_exit_slow;                  /* VMS idle branches */
            else fh = &&fast_bne;
        fast_dec_br:
            fe->imm = (int32) (SEXT_BDSP (I_GETBDSP (w)) << 2);
            break;

        default:
            fh = &&fast_exit_slow;
            break;
            }
        fe->h = fh;
        goto *fh;

    fast_store_done:                                    /* after the call */
        fpc = PC;                                       /* read state again */
        fint = sim_interval;
        fpcc = alpha_pcc_fx.q;
        fpcc_add = alpha_pcc_add;
        fir = ir;
        fspage = dtlb_spage;
        fracc = cm_racc;
        fwacc = cm_wacc;
        if (pal_mode || (intr_summ != 0) || (trap_summ != 0) ||
            !mikasa_mmu_fast || !dmapen ||
            (ifc_fast_vpage != fvpage) ||
            ((const uint8 *) ifc_fast_mem != fmem))
            goto fast_exit_top;
        FAST_NEXT;

    fast_exit_top:                                      /* to the loop head */
        FAST_SYNC_OUT;
        continue;

    fast_exit_slow:                                     /* run it below */
        FAST_SYNC_OUT;

#undef FAST_IALU_FNCS
#undef FAST_ILOG_FNCS
#undef FAST_ISHFT_FNCS
#undef FAST_TAB
#undef FAST_NEXT
#undef FAST_COMMIT
#undef FAST_SYNC_OUT
#undef FAST_PCQ
#undef FAST_IMM
#undef FAST_BRANCH
#undef FAST_RA
#undef FAST_COND_BR
#undef FAST_MEM_EA
#undef FAST_OPR
#undef FAST_LIT_r
#undef FAST_LIT_l
        }
#endif

/* The cache is off: the fast loop without the decoded instruction cache. */

#if defined (__GNUC__) && defined (__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    if (!alpha_fast_cache && fast_loop_ok && !pal_mode && (intr_summ == 0) &&
        mikasa_mmu_fast && dmapen &&
        ((PC >> VA_N_OFF) == ifc_fast_vpage)) {
        if (alpha_fast_loop3 ())                        /* 1: loop head */
            continue;
        }
#endif

    sim_interval = sim_interval - 1;                    /* count instr */
    alpha_pcc_fx.q += alpha_pcc_add;                    /* PCC; fraction carries */
    inst_pc = PC & M64;
    if (!pal_mode && ((PC >> VA_N_OFF) == ifc_fast_vpage)) {
#if defined (__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
        uint32 iw;                                      /* longword in page */

        memcpy (&iw, ((uint8 *) ifc_fast_mem) + (PC & (VA_M_OFF & ~3)),
            sizeof (iw));
        ir = iw;
#else
        t_uint64 iq = ifc_fast_mem[VA_GETOFF (PC) >> 3];  /* fast path page */
        ir = (PC & 4) ? (uint32) (iq >> 32) : (uint32) iq;
#endif
        }
    else if (!pal_mode && (sim_deb == NULL) && IFC_HIT (PC) && (ifc.mem != NULL) &&
        ((cpu_model != ALPHA_MODEL_MIKASA_4_266) || mikasa_boot_fetch_plain)) {
        t_uint64 iq = ifc.mem[VA_GETOFF (PC) >> 3];     /* ReadI fast path */
        ir = (PC & 4) ? (uint32) (iq >> 32) : (uint32) iq;
        ifc_fast_mem = ifc.mem;                         /* page meets them all */
        ifc_fast_vpage = ifc.vpage;
        }
    else ir = ReadI (PC);                               /* get instruction */
    op = I_GETOP (ir);                                  /* get opcode */
    ra = I_GETRA (ir);                                  /* get ra */
    rb = I_GETRB (ir);                                  /* get rb */

    if (slow_trace) {                                   /* trace or debug? */
        if (trace_postinit || trace_alloc)
            mikasa_trace_instruction (inst_pc, trace_postinit, trace_alloc);
        if (is_mikasa &&
            (inst_pc >= 0x1B940) && (inst_pc <= 0x1B954))
            sim_debug (MIKASA_DBG_TRACE, &mikasa_dev,
                "MIKASA CPU pre pc=%llX ir=%08X op=%02X ra=%u rb=%u "
                "r26=%llX r29=%llX sp=%llX\n",
                (unsigned long long) inst_pc, ir, op, ra, rb,
                (unsigned long long) R[26], (unsigned long long) R[29],
                (unsigned long long) SP);

        if (tracing) {                                  /* trace or history? */
            if (hst_lnt) {                              /* history enabled? */
                hst_p = (hst_p + 1);                    /* next entry */
                if (hst_p >= hst_lnt) hst_p = 0;
                hst[hst_p].pc = PC | pc_align | HIST_PC;    /* save PC */
                hst[hst_p].ir = ir;                     /* save ir */
                hst[hst_p].ra = R[ra];                  /* save Ra */
                hst[hst_p].rb = R[rb];                  /* save Rb */
                }
            if (DEBUG_PRS (cpu_dev))                    /* trace enabled? */
                cpu_fprint_one_inst (sim_deb, ir, PC | pc_align, R[ra], R[rb]);
            }
        }

    PC = (PC + 4) & M64;                                /* advance PC */
    switch (op) {

/* Memory reference instructions */

    case OP_LDA:                                        /* LDA */
        if (ra != 31) {
            dsp = I_GETMDSP (ir);
            ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
            R[ra] = ea;
            }
        break;

    case OP_LDAH:                                       /* LDAH */
        if (ra != 31) {
            dsp = I_GETMDSP (ir) << 16;
            ea = (R[rb] + SEXT_L_Q (dsp)) & M64;
            R[ra] = ea;
            }
        break;

    case OP_LDBU:                                       /* LDBU */
        if (!(arch_mask & AMASK_BWX)) ABORT (EXC_RSVI); /* EV56 or later */
        if (ra != 31) {
            dsp = I_GETMDSP (ir);
            ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
            R[ra] = ReadB (ea);
            }
        break;

    case OP_LDQ_U:                                      /* LDQ_U */
        if (ra != 31) {
            dsp = I_GETMDSP (ir);
            ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
            R[ra] = fast_read_q (ea & ~7);              /* ignore ea<2:0> */
            }
        break;

    case OP_LDWU:                                       /* LDWU */
        if (!(arch_mask & AMASK_BWX)) ABORT (EXC_RSVI); /* EV56 or later */
        if (ra != 31) {
            dsp = I_GETMDSP (ir);
            ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
            R[ra] = ReadW (ea);
            }
        break;

    case OP_STW:                                        /* STW */
        if (!(arch_mask & AMASK_BWX)) ABORT (EXC_RSVI); /* EV56 or later */
        dsp = I_GETMDSP (ir);
        ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
        WriteW (ea, R[ra]);
        break;

    case OP_STB:                                        /* STB */
        if (!(arch_mask & AMASK_BWX)) ABORT (EXC_RSVI); /* EV56 or later */
        dsp = I_GETMDSP (ir);
        ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
        WriteB (ea, R[ra]);
        break;

    case OP_STQ_U:                                      /* STQ_U */
        dsp = I_GETMDSP (ir);
        ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
        fast_write_q (ea & ~7, R[ra]);                  /* ignore ea<2:0> */
        break;

    case OP_LDF:                                        /* LDF */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        if (ra != 31) {
            dsp = I_GETMDSP (ir);
            ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
            FR[ra] = op_ldf (ReadL (ea));               /* swizzle bits */
            }
        break;

    case OP_LDG:                                        /* LDG */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        if (ra != 31) {
            dsp = I_GETMDSP (ir);
            ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
            FR[ra] = op_ldg (ReadQ (ea));               /* swizzle bits */
            }
        break;

    case OP_LDS:                                        /* LDS */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        if (ra != 31) {
            dsp = I_GETMDSP (ir);
            ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
            FR[ra] = op_lds (ReadL (ea));               /* swizzle bits */
            }
        break;

    case OP_LDT:                                        /* LDT */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        if (ra != 31) {
            dsp = I_GETMDSP (ir);
            ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
            FR[ra] = ReadQ (ea);                        /* no swizzling needed */
            }
        break;

    case OP_STF:                                        /* STF */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        dsp = I_GETMDSP (ir);
        ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
        WriteL (ea, op_stf (FR[ra]));                   /* swizzle bits */
        break;

    case OP_STG:                                        /* STG */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        dsp = I_GETMDSP (ir);
        ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
        WriteQ (ea, op_stg (FR[ra]));                   /* swizzle bits */
        break;

    case OP_STS:                                        /* STS */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        dsp = I_GETMDSP (ir);
        ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
        WriteL (ea, op_sts (FR[ra]));                   /* swizzle bits */
        break;

    case OP_STT:                                        /* STT */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        dsp = I_GETMDSP (ir);
        ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
        WriteQ (ea, FR[ra]);                            /* no swizzling needed */
        break;

    case OP_LDL:                                        /* LDL */
        if (ra != 31) {
            dsp = I_GETMDSP (ir);
            ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
            res = fast_read_l (ea);
            R[ra] = SEXT_L_Q (res);
            }
        break;

    case OP_LDQ:                                        /* LDQ */
        if (ra != 31) {
            dsp = I_GETMDSP (ir);
            ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
            R[ra] = fast_read_q (ea);
            }
        break;

    case OP_LDL_L:                                      /* LDL_L */
        if (ra != 31) {
            dsp = I_GETMDSP (ir);
            ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
            res = ReadL (ea);
            R[ra] = SEXT_L_Q (res);
            lock_flag = 1;                              /* set lock flag */
            }
        break;

    case OP_LDQ_L:                                      /* LDQ_L */
        if (ra != 31) {
            dsp = I_GETMDSP (ir);
            ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
            R[ra] = ReadQ (ea);
            lock_flag = 1;                              /* set lock flag */
            }
        break;

    case OP_STL:                                        /* STL */
        dsp = I_GETMDSP (ir);
        ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
        fast_write_l (ea, R[ra]);
        break;

    case OP_STQ:                                        /* STQ */
        dsp = I_GETMDSP (ir);
        ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
        fast_write_q (ea, R[ra]);
        break;

    case OP_STL_C:                                      /* STL_C */
        dsp = I_GETMDSP (ir);
        ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
        if (lock_flag) {                                /* unlocking? ok */
            WriteL (ea, R[ra]);
            if (ra != 31) R[ra] = 1;                    /* write succeeds */
            }
        else R[ra] = 0;                                 /* write fails */
        lock_flag = 0;                                  /* clear lock */
        break;

    case OP_STQ_C:                                      /* STQ_C */
        dsp = I_GETMDSP (ir);
        ea = (R[rb] + SEXT_MDSP (dsp)) & M64;
        if (lock_flag) {                                /* unlocking? ok */
            WriteQ (ea, R[ra]);
            if (ra != 31) R[ra] = 1;                    /* write succeeds */
            }
        else R[ra] = 0;                                 /* write fails */
        lock_flag = 0;                                  /* clear lock */
        break;

/* Control instructions */

    case OP_JMP:                                        /* JMP */
        PCQ_ENTRY;
        if ((cpu_model == ALPHA_PLATFORM_MIKASA) &&
            trace_jmp_post &&
            (((PC >= 0xFFFFFFFF874C5D20ULL) &&
              (PC < 0xFFFFFFFF874C5D40ULL)) ||
             ((PC >= 0xFFFFFFFF82024000ULL) &&
              (PC < 0xFFFFFFFF82026000ULL)) ||
             ((inst_pc >= 0xFFFFFFFF874C5D20ULL) &&
              (inst_pc < 0xFFFFFFFF874C5D40ULL)) ||
             ((inst_pc >= 0xFFFFFFFF82024000ULL) &&
              (inst_pc < 0xFFFFFFFF82026000ULL)))) {
            sim_printf ("MIKASA JMP pre pc=%llX ir=%08X ra=%u rb=%u "
                "rbv=%llX r26=%llX r27=%llX r29=%llX sp=%llX\n",
                (unsigned long long) PC, ir, ra, rb,
                (unsigned long long) R[rb],
                (unsigned long long) R[26],
                (unsigned long long) R[27],
                (unsigned long long) R[29],
                (unsigned long long) SP);
            }
        rbv = R[rb];                                    /* in case Ra = Rb */
        if (ra != 31) R[ra] = PC & ~((t_uint64) 3);     /* save PC */
        PC = (rbv & ~((t_uint64) 3)) | (PC & 3);        /* jump */
        if (cpu_model == ALPHA_PLATFORM_MIKASA)
            mikasa_trace_low_pc_cpu_jump (inst_pc, ir, ra, rb, rbv, PC);
        if ((cpu_model == ALPHA_PLATFORM_MIKASA) &&
            trace_jmp_post &&
            (((PC >= 0xFFFFFFFF874C5D20ULL) &&
              (PC < 0xFFFFFFFF874C5D40ULL)) ||
             ((PC >= 0xFFFFFFFF82024000ULL) &&
              (PC < 0xFFFFFFFF82026000ULL)) ||
             ((inst_pc >= 0xFFFFFFFF874C5D20ULL) &&
              (inst_pc < 0xFFFFFFFF874C5D40ULL)) ||
             ((inst_pc >= 0xFFFFFFFF82024000ULL) &&
              (inst_pc < 0xFFFFFFFF82026000ULL)))) {
            sim_printf ("MIKASA JMP post oldpc=%llX newpc=%llX ir=%08X "
                "ra=%u rb=%u rbv=%llX r26=%llX r27=%llX r29=%llX "
                "sp=%llX\n",
                (unsigned long long) inst_pc, (unsigned long long) PC,
                ir, ra, rb, (unsigned long long) rbv,
                (unsigned long long) R[26],
                (unsigned long long) R[27],
                (unsigned long long) R[29],
                (unsigned long long) SP);
            }
        break;

    case OP_BR:                                         /* BR, BSR */
    case OP_BSR:
        if (ir == 0xc3ffff78 && sim_idle_enab && R[26] == inst_pc &&
            mikasa_vms_idle_branch (inst_pc, vms62_idle_prefix, sizeof (vms62_idle_prefix)))
            mikasa_idle (TRUE);  /* Only deliverable interrupts wake SCH$IDLE. */
        PCQ_ENTRY;
        if (ra != 31) R[ra] = PC & ~((t_uint64) 3);     /* save PC */
        dsp = I_GETBDSP (ir);
        PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;       /* branch */
        break;

    case OP_FBEQ:                                       /* FBEQ */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        if ((FR[ra] & ~FPR_SIGN) == 0) {                /* +0 or - 0? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            }
        break;

    case OP_FBLT:                                       /* FBLT */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        if (FR[ra] > FPR_SIGN) {                        /* -0 to -n? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            }
        break;

    case OP_FBLE:                                       /* FBLE */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        if ((FR[ra] & FPR_SIGN) || (FR[ra] == 0)) {     /* - or 0? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            }
        break;

    case OP_FBNE:                                       /* FBNE */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        if ((FR[ra] & ~FPR_SIGN) != 0) {                /* not +0 or -0? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            }
        break;

    case OP_FBGE:                                       /* FBGE */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        if (FR[ra] <= FPR_SIGN) {                       /* +0 to +n? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            }
        break;

    case OP_FBGT:                                       /* FBGT */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        if (!(FR[ra] & FPR_SIGN) && (FR[ra] != 0)) {    /* not - and not 0? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            }
        break;

    case OP_BLBC:                                       /* BLBC */
        if ((R[ra] & 1) == 0) {                         /* R<0> == 0? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            }
        break;

    case OP_BEQ:                                        /* BEQ */
        if (R[ra] == 0) {                               /* R == 0? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            }
        break;

    case OP_BLT:                                        /* BLT */
        if (R[ra] & Q_SIGN) {                           /* R<63> == 1? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            }
        break;

    case OP_BLE:                                        /* BLE */
        if ((R[ra] == 0) || (R[ra] & Q_SIGN)) {         /* R == 0 || R<63> == 1? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            }
        break;

    case OP_BLBS:                                       /* BLBS */
        if ((R[ra] & 1) != 0) {                         /* R<0> == 1? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            }
        break;

    case OP_BNE:                                        /* BNE */
        if (R[ra] != 0) {                               /* R != 0? */
            if (sim_idle_enab &&
                ((ir == 0xf63fff8a && mikasa_vms_idle_branch (inst_pc,
                    vms73_idle_prefix_8a, sizeof (vms73_idle_prefix_8a))) ||
                 (ir == 0xf63fff89 && R[17] == 1 && (R[23] & 1) &&
                  mikasa_vms_idle_branch (inst_pc, vms73_idle_prefix_89,
                                          sizeof (vms73_idle_prefix_89)))))
                mikasa_idle (TRUE);
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            }
        break;

    case OP_BGE:                                        /* BGE */
        if (!(R[ra] & Q_SIGN)) {                        /* R<63> == 0? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            }
        break;

    case OP_BGT:                                        /* BGT */
        if ((R[ra] != 0) && !(R[ra] & Q_SIGN)) {        /* R != 0 && R<63> == 0? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            }
        break;

/* Integer arithmetic operates (10) */

    case OP_IALU:                                       /* integer arith opr */
        rc = I_GETRC (ir);                              /* get rc */
        if (ir & I_ILIT) rbv = I_GETLIT8 (ir);          /* literal? rbv = lit */
        else rbv = R[rb];                               /* no, rbv = R[rb] */
        res = alpha_op_ialu (ir, R[ra], rbv, R[rc]);
        if (rc != 31) R[rc] = res & M64;
        break;

/* Integer logical operates (11) */

    case OP_ILOG:                                       /* integer logic opr */
        rc = I_GETRC (ir);                              /* get rc */
        if (ir & I_ILIT) rbv = I_GETLIT8 (ir);          /* literal? rbv = lit */
        else rbv = R[rb];                               /* no, rbv = R[rb] */
        res = alpha_op_ilog (ir, R[ra], rbv, R[rc]);
        if (rc != 31) R[rc] = res & M64;
        break;

/* Integer logical shifts (12) */

    case OP_ISHFT:                                      /* integer shifts */
        rc = I_GETRC (ir);                              /* get rc */
        if (ir & I_ILIT) rbv = I_GETLIT8 (ir);          /* literal? rbv = lit */
        else rbv = R[rb];                               /* no, rbv = R[rb] */
        res = alpha_op_ishft (ir, R[ra], rbv, R[rc]);
        if (rc != 31) R[rc] = res & M64;
        break;

/* Integer multiply (13) */

    case OP_IMUL:                                       /* integer multiply */
        rc = I_GETRC (ir);                              /* get rc */
        if (ir & I_ILIT) rbv = I_GETLIT8 (ir);          /* literal? rbv = lit */
        else rbv = R[rb];                               /* no, rbv = R[rb] */
        fnc = I_GETIFNC (ir);                           /* get function */                              
        switch (fnc) {                                  /* case on function */

        case 0x00:                                      /* MULL */
            s1 = SEXT_L_Q (R[ra]);
            s2 = SEXT_L_Q (rbv);
            sr = s1 * s2;
            res = SEXT_L_Q (sr);
            break;

        case 0x20:                                      /* MULQ */
            res = uemul64 (R[ra], rbv, NULL);           /* low 64b invariant */
            break;                                      /* with sign/unsigned */

        case 0x30:                                      /* UMULH */
            uemul64 (R[ra], rbv, &res);
            break;

        case 0x40:                                      /* MULL/V */
            s1 = SEXT_L_Q (R[ra]);
            s2 = SEXT_L_Q (rbv);
            sr = s1 * s2;
            res = SEXT_L_Q (sr);
            if (((sr ^ res) & M64) != 0)                /* overflow? */
                arith_trap (TRAP_IOV, ir);
            break;

        case 0x60:                                      /* MULQ/V */
            res = uemul64 (R[ra], rbv, &t64);
            if (Q_GETSIGN(R[ra]))
                t64 = (t64 - rbv) & M64;
            if (Q_GETSIGN(rbv))
                t64 = (t64 - R[ra]) & M64;
            if (Q_GETSIGN (res)? (t64 != M64): (t64 != 0))
                arith_trap (TRAP_IOV, ir);
            break;

        default:
            res = R[rc];
            break;
            }

        if (rc != 31) R[rc] = res & M64;
        break;

/* FIX optional floating point set (14) */

    case OP_IFLT:                                       /* int to flt */
        if (!(arch_mask & AMASK_FIX)) ABORT (EXC_RSVI); /* EV56 or later */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        rc = I_GETRC (ir);                              /* get rc */
        fnc = I_GETFFNC (ir);                           /* get function */
        switch (fnc) {                                  /* case on function */

        case 0x04:                                      /* ITOFS */
            if (ir & (I_FRND|I_FTRP)) ABORT (EXC_RSVI);
            t32 = ((uint32) R[ra]) & M32;
            res = op_lds (t32);
            break;

        case 0x0A:                                      /* SQRTF */
            if (ir & I_F_VAXRSV) ABORT (EXC_RSVI);
            res = vax_sqrt (ir, DT_F);
            break;

        case 0x0B:                                      /* SQRTS */
            res = ieee_sqrt (ir, DT_S);
            break;

        case 0x14:                                      /* ITOFF */
            if (ir & (I_FRND|I_FTRP)) ABORT (EXC_RSVI);
            t32 = ((uint32) R[ra]) & M32;
            res = op_ldf (SWAP_VAXF (t32));
            break;

        case 0x24:                                      /* ITOFT */
            if (ir & (I_FRND|I_FTRP)) ABORT (EXC_RSVI);
            res = R[ra];
            break;

        case 0x2A:                                      /* SQRTG */
            if (ir & I_F_VAXRSV) ABORT (EXC_RSVI);
            res = vax_sqrt (ir, DT_G);
            break;

        case 0x2B:                                      /* SQRTT */
            res = ieee_sqrt (ir, DT_T);
            break;

        default:
            ABORT (EXC_RSVI);
            }

        if (rc != 31) FR[rc] = res & M64;
        break;

/* VAX and IEEE floating point operates - done externally */

    case OP_VAX:                                        /* VAX fp opr */
        if (ir & I_F_VAXRSV) ABORT (EXC_RSVI);          /* reserved */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        vax_fop (ir);
        break;

    case OP_IEEE:                                       /* IEEE fp opr */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        ieee_fop (ir);
        break;

/* Data type independent floating point (17) */

    case OP_FP:                                         /* other fp */
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        rc = I_GETRC (ir);                              /* get rc */
        fnc = I_GETFFNC (ir);                           /* get function */
        switch (fnc) {                                  /* case on function */

        case 0x10:                                      /* CVTLQ */
            res = ((FR[rb] >> 32) & 0xC0000000) | ((FR[rb] >> 29) & 0x3FFFFFFF);
            res = SEXT_L_Q (res);
            break;

        case 0x20:                                      /* CPYS */
            res = (FR[ra] & FPR_SIGN) | (FR[rb] & ~FPR_SIGN);
            break;

        case 0x21:                                      /* CPYSN */
            res = ((FR[ra] & FPR_SIGN) ^ FPR_SIGN) | (FR[rb] & ~FPR_SIGN);
            break;

        case 0x22:                                      /* CPYSE */
            res = (FR[ra] & (FPR_SIGN|FPR_EXP)) | (FR[rb] & ~(FPR_SIGN|FPR_EXP));
            break;

        case 0x24:                                      /* MT_FPCR */
            fpcr = ((uint32) (FR[ra] >> 32)) & ~FPCR_RAZ;
            res = FR[rc];
            break;

        case 0x25:                                      /* MF_FPCR */
            res = ((t_uint64) fpcr) << 32;
            break;

        case 0x2A:                                      /* FCMOVEQ */
            if ((FR[ra] & ~FPR_SIGN) == 0) res = FR[rb];
            else res = FR[rc];
            break;

        case 0x2B:                                      /* FCMOVNE */
            if ((FR[ra] & ~FPR_SIGN) != 0) res = FR[rb];
            else res = FR[rc];
            break;

        case 0x2C:                                      /* FCMOVLT */
            if (FR[ra] > FPR_SIGN) res = FR[rb];
            else res = FR[rc];
            break;

        case 0x2D:                                      /* FCMOVGE */
            if (FR[ra] <= FPR_SIGN) res = FR[rb];
            else res = FR[rc];
            break;

        case 0x2E:                                      /* FCMOVLE */
            if (FPR_GETSIGN (FR[ra]) || (FR[ra] == 0)) res = FR[rb];
            else res = FR[rc];
            break;

        case 0x2F:                                      /* FCMOVGT */
            if (!FPR_GETSIGN (FR[ra]) && (FR[ra] != 0)) res = FR[rb];
            else res = FR[rc];
            break;

        case 0x30:                                      /* CVTQL */
            res = ((FR[rb] & 0xC0000000) << 32) | ((FR[rb] & 0x3FFFFFFF) << 29);
            if (FPR_GETSIGN (FR[rb])?
                (FR[rb] < 0xFFFFFFFF80000000):
                (FR[rb] > 0x000000007FFFFFFF)) {
                fpcr = fpcr | FPCR_IOV | FPCR_INE | FPCR_SUM;
                if (ir & I_FTRP_V) arith_trap (TRAP_IOV, ir);
                }
            break;

        default:
            res = FR[rc];
            break;
            }

        if (rc != 31) FR[rc] = res & M64;
        break;

/* Barriers and misc (18)

   Alpha has a weak memory ordering model and an imprecise exception model;
   together, they require a wide variety of barrier instructions to guarantee
   memory coherency in multiprocessor systems, as well as backward compatible
   exception instruction semantics.

   The simulator is uniprocessor only, and has ordered memory accesses and
   precise exceptions.  Therefore, the barriers are all NOP's. */

    case OP_MISC:                                       /* misc */
        fnc = I_GETMDSP (ir);                           /* get function */
        switch (fnc) {                                  /* case on function */

        case 0xC000:                                    /* RPCC */
            PCC_L = PCC_L & M32;
            if (ra != 31) R[ra] = (((t_uint64) pcc_h) << 32) | ((t_uint64) PCC_L);
            break;

        case 0xE000:                                    /* RC */
            if (ra != 31) R[ra] = vax_flag;
            vax_flag = 0;
            break;

        case 0xF000:                                    /* RS */
            if (ra != 31) R[ra] = vax_flag;
            vax_flag = 1;
            break;

        default:
            break;
            }

        break;

/* Optional instruction sets (1C) */

    case OP_FLTI:                                       /* float to int */
        rc = I_GETRC (ir);                              /* get rc */
        if (ir & I_ILIT) rbv = I_GETLIT8 (ir);          /* literal? rbv = lit */
        else rbv = R[rb];                               /* no, rbv = R[rb] */
        fnc = I_GETIFNC (ir);                           /* get function */      
        switch (fnc) {                                  /* case on function */

        case 0x00:                                      /* SEXTB */
            if (!(arch_mask & AMASK_BWX)) ABORT (EXC_RSVI);
            res = SEXT_B_Q (rbv);
            break;

        case 0x01:                                      /* SEXTW */
            if (!(arch_mask & AMASK_BWX)) ABORT (EXC_RSVI);
            res = SEXT_W_Q (rbv);
            break;

        case 0x30:                                      /* CTPOP */
            if (!(arch_mask & AMASK_CIX)) ABORT (EXC_RSVI);
            for (res = 0; rbv != 0; res++) {
                rbv = rbv & ~(rbv & NEG_Q (rbv));
                }
            break;

        case 0x31:                                      /* PERR */
            if (!(arch_mask & AMASK_MVI)) ABORT (EXC_RSVI);
            for (i = 0, res = 0; i < 64; i = i + 8) {
                s32 = (uint32) (R[ra] >> i) & M8;
                t32 = (uint32) (rbv >> i) & M8;
                res = res + ((t_uint64) (s32 >= t32)? (s32 - t32): (t32 - s32));
                }
            break;

        case 0x32:                                      /* CTLZ */
            if (!(arch_mask & AMASK_CIX)) ABORT (EXC_RSVI);
            for (i = 0, res = 0; i < 64; i++) {
                if ((rbv >> (63 - i)) & 1) break;
                res = res + 1;
                }
            break;

        case 0x33:                                      /* CTTZ */
            if (!(arch_mask & AMASK_CIX)) ABORT (EXC_RSVI);
            for (i = 0, res = 0; i < 64; i++) {
                if ((rbv >> i) & 1) break;
                res = res + 1;
                }
            break;

        case 0x34:                                      /* UNPKBL */
            if (!(arch_mask & AMASK_MVI)) ABORT (EXC_RSVI);
            res = ((rbv & 0xFF00) << 24) | (rbv & 0xFF);
            break;

        case 0x35:                                      /* UNPKBW */
            if (!(arch_mask & AMASK_MVI)) ABORT (EXC_RSVI);
            res = ((rbv & 0xFF000000) << 24) | ((rbv & 0xFF0000) << 16) |
                ((rbv & 0xFF00) << 8) | (rbv & 0xFF);
            break;

        case 0x36:                                      /* PKWB */
            if (!(arch_mask & AMASK_MVI)) ABORT (EXC_RSVI);
            res = ((rbv >> 24) & 0xFF000000) | ((rbv >> 16) & 0xFF0000) |
                ((rbv >> 8) & 0xFF00) | (rbv & 0xFF);
            break;

        case 0x37:                                      /* PKLB */
            if (!(arch_mask & AMASK_MVI)) ABORT (EXC_RSVI);
            res = ((rbv >> 24) & 0xFF00) | (rbv & 0xFF);
            break;

        case 0x38:                                      /* MINSB8 */
            if (!(arch_mask & AMASK_MVI)) ABORT (EXC_RSVI);
            for (i = 0, res = 0; i < 8; i++) {
                s1 = SEXT_B_Q (R[ra] >> (i << 3));
                s2 = SEXT_B_Q (rbv >> (i << 3));
                res = res | (((s1 <= s2)? R[ra]: rbv) & byte_mask[i]);
                }
            break;

        case 0x39:                                      /* MINSW4 */
            if (!(arch_mask & AMASK_MVI)) ABORT (EXC_RSVI);
            for (i = 0, res = 0; i < 4; i++) {
                s1 = SEXT_W_Q (R[ra] >> (i << 4));
                s2 = SEXT_W_Q (rbv >> (i << 4));
                res = res | (((s1 <= s2)? R[ra]: rbv) & word_mask[i]);
                }
            break;

        case 0x3A:                                      /* MINUB8 */
            if (!(arch_mask & AMASK_MVI)) ABORT (EXC_RSVI);
            for (i = 0, res = 0; i < 8; i++) {
                s64 = R[ra] & byte_mask[i];
                t64 = rbv & byte_mask[i];
                res = res | ((s64 <= t64)? s64: t64);
                }
            break;

        case 0x3B:                                      /* MINUW4 */
            if (!(arch_mask & AMASK_MVI)) ABORT (EXC_RSVI);
            for (i = 0, res = 0; i < 4; i++) {
                s64 = R[ra] & word_mask[i];
                t64 = rbv & word_mask[i];
                res = res | ((s64 <= t64)? s64: t64);
                }
            break;

        case 0x3C:                                      /* MAXUB8 */
            if (!(arch_mask & AMASK_MVI)) ABORT (EXC_RSVI);
            for (i = 0, res = 0; i < 8; i++) {
                s64 = R[ra] & byte_mask[i];
                t64 = rbv & byte_mask[i];
                res = res | ((s64 >= t64)? s64: t64);
                }
            break;

        case 0x3D:                                      /* MAXUW4 */
            if (!(arch_mask & AMASK_MVI)) ABORT (EXC_RSVI);
            for (i = 0, res = 0; i < 4; i++) {
                s64 = R[ra] & word_mask[i];
                t64 = rbv & word_mask[i];
                res = res | ((s64 >= t64)? s64: t64);
                }
            break;

        case 0x3E:                                      /* MAXSB8 */
            if (!(arch_mask & AMASK_MVI)) ABORT (EXC_RSVI);
            for (i = 0, res = 0; i < 8; i++) {
                s1 = SEXT_B_Q (R[ra] >> (i << 3));
                s2 = SEXT_B_Q (rbv >> (i << 3));
                res = res | (((s1 >= s2)? R[ra]: rbv) & byte_mask[i]);
                }
            break;

        case 0x3F:                                      /* MAXSW4 */
            if (!(arch_mask & AMASK_MVI)) ABORT (EXC_RSVI);
            for (i = 0, res = 0; i < 4; i++) {
                s1 = SEXT_W_Q (R[ra] >> (i << 4));
                s2 = SEXT_W_Q (rbv >> (i << 4));
                res = res | (((s1 >= s2)? R[ra]: rbv) & word_mask[i]);
                }
            break;

        case 0x70:                                      /* FTOIT */
            if (!(arch_mask & AMASK_FIX)) ABORT (EXC_RSVI);
            if (fpen == 0) ABORT (EXC_FPDIS);           /* flt point disabled? */
            res = FR[ra];
            break;

        case 0x78:                                      /* FTOIS */
            if (!(arch_mask & AMASK_FIX)) ABORT (EXC_RSVI);
            if (fpen == 0) ABORT (EXC_FPDIS);           /* flt point disabled? */
            res = op_sts (FR[ra]);
            break;

        default:
            ABORT (EXC_RSVI);
            }

        if (rc != 31) R[rc] = res & M64;
        break;

/* PAL hardware functions */

    case OP_PAL19:
        reason = pal_19 (ir);
        intr_summ = pal_eval_intr (1);                  /* eval interrupts */
        break;

    case OP_PAL1B:
        reason = pal_1b (ir);
        intr_summ = pal_eval_intr (1);                  /* eval interrupts */
        break;

    case OP_PAL1D:
        reason = pal_1d (ir);
        intr_summ = pal_eval_intr (1);                  /* eval interrupts */
        break;

    case OP_PAL1E:
        reason = pal_1e (ir);
        intr_summ = pal_eval_intr (1);                  /* eval interrupts */
        break;

    case OP_PAL1F:
        reason = pal_1f (ir);
        intr_summ = pal_eval_intr (1);                  /* eval interrupts */
        break;

    case OP_PAL:                                        /* PAL code */
        fnc = I_GETPAL (ir);                            /* get function code */
        if (((fnc & 0x40) || (fnc >= 0xC0)) &&          /* out of range? */
            !mikasa_allow_extended_call_pal (fnc))
            ABORT (EXC_RSVI);
        reason = pal_proc_inst (fnc);                   /* processed externally */
        intr_summ = pal_eval_intr (1);                  /* eval interrupts */
        break;

    default:
        ABORT (EXC_RSVI);
        }                                               /* end case */
    if (trap_summ) {                                    /* any traps? */
        reason = pal_proc_trap (trap_summ);             /* process trap */
        trap_summ = 0;                                  /* clear trap reg */
        trap_mask = 0;
        intr_summ = pal_eval_intr (1);                  /* eval interrupts */
        }
    if (slow_trace && is_mikasa &&
        (inst_pc >= 0x1B940) && (inst_pc <= 0x1B954))
        sim_debug (MIKASA_DBG_TRACE, &mikasa_dev,
            "MIKASA CPU post pc=%llX next=%llX reason=%d r26=%llX "
            "r29=%llX sp=%llX\n",
            (unsigned long long) inst_pc, (unsigned long long) PC,
            reason, (unsigned long long) R[26],
            (unsigned long long) R[29], (unsigned long long) SP);
    }                                                   /* end while */
PCC_L = PCC_L & M32;
pcq_r->qptr = pcq_p;                                    /* update pc q ptr */
pc_align = ((uint32) PC) & 3;                           /* separate PC<1:0> */
PC = PC & 0xFFFFFFFFFFFFFFFC;
return reason;
}

/* Utility routines */

/* Byte zap function */

t_uint64 byte_zap (t_uint64 op, uint32 m)
{
int32 i;

m = m & 0xFF;                                           /* 8 bit mask */
for (i = 0; m != 0; m = m >> 1, i++) {
    if (m & 1) op = op & ~byte_mask[i];
    }
return op;
}

/* 64b * 64b unsigned multiply */

t_uint64 uemul64 (t_uint64 a, t_uint64 b, t_uint64 *hi)
{
t_uint64 ahi, alo, bhi, blo, rhi, rmid1, rmid2, rlo;

ahi = (a >> 32) & M32;
alo = a & M32;
bhi = (b >> 32) & M32;
blo = b & M32;
rhi = ahi * bhi;
rmid1 = ahi * blo;
rmid2 = alo * bhi;
rlo = alo * blo;
rhi = rhi + ((rmid1 >> 32) & M32) + ((rmid2 >> 32) & M32);
rmid1 = (rmid1 << 32) & M64;
rmid2 = (rmid2 << 32) & M64;
rlo = (rlo + rmid1) & M64;
if (rlo < rmid1) rhi = rhi + 1;
rlo = (rlo + rmid2) & M64;
if (rlo < rmid2) rhi = rhi + 1;
if (hi) *hi = rhi & M64;
return rlo;
}

/* 64b / 64b unsigned fraction divide */

t_uint64 ufdiv64 (t_uint64 dvd, t_uint64 dvr, uint32 prec, uint32 *sticky)
{
t_uint64 quo;
uint32 i;

quo = 0;                                                /* clear quotient */
for (i = 0; (i < prec) && dvd; i++) {                   /* divide loop */
    quo = quo << 1;                                     /* shift quo */
    if (dvd >= dvr) {                                   /* div step ok? */
        dvd = dvd - dvr;                                /* subtract */
        quo = quo + 1;                                  /* quo bit = 1 */
        }
    dvd = dvd << 1;                                     /* shift divd */
    }
quo = quo << (UF_V_NM - i + 1);                         /* shift quo */
if (sticky) *sticky = (dvd? 1: 0);                      /* set sticky bit */
return quo;                                             /* return quotient */
}

/* Set arithmetic trap */

void arith_trap (uint32 mask, uint32 ir)
{
uint32 rc = I_GETRC (ir);

trap_summ = trap_summ | mask;
if (ir & I_FTRP_S) trap_summ = trap_summ | TRAP_SWC;
if ((mask & TRAP_IOV) == 0) rc = rc + 32;
trap_mask = trap_mask | ((t_uint64) 1u << rc);
return;
}

static uint32 cpu_default_module (uint32 platform)
{
switch (platform) {
    case ALPHA_PLATFORM_MIKASA: return ALPHA_CPU_MIKASA_4_266;
    case ALPHA_PLATFORM_M300X: return ALPHA_CPU_M300X;
    default: return ALPHA_CPU_500AU;
    }
}

static void cpu_restore_model (REG *rptr, uint32 idx, t_value prev, t_value val)
{
/* Older snapshots save only MODEL. New snapshots restore MODULE after it. */
if (rptr->loc == &cpu_model)
    cpu_module = cpu_default_module ((uint32) val);
}

/* Reset */

t_stat cpu_reset (DEVICE *dptr)
{
mikasa_pcc_fraction = 0;
sim_vm_reg_update = &cpu_restore_model;
R[31] = 0;
FR[31] = 0;
pal_mode = 1;
/* EV4 keeps D-stream translation enabled even in PALmode. */
dmapen = (cpu_model == ALPHA_PLATFORM_M300X);
fpen = 1;
vax_flag = 0;
lock_flag = 0;
trap_summ = 0;
trap_mask = 0;
if (M == NULL) M = (t_uint64 *) calloc (((uint32) MEMSIZE) >> 3, sizeof (t_uint64));
if (M == NULL) return SCPE_MEM;
pcq_r = find_reg ("PCQ", NULL, dptr);
if (pcq_r) pcq_r->qptr = 0;
else return SCPE_IERR;
sim_brk_types = sim_brk_dflt = SWMASK ('E');
return SCPE_OK;
}

/* Bootstrap */

t_stat cpu_boot (int32 unitno, DEVICE *dptr)
{
switch (cpu_model) {

    case ALPHA_PLATFORM_M300X:
        return m300x_boot_firmware ();
    case ALPHA_PLATFORM_MIKASA:
        return mikasa_boot_rom (unitno);

    default:
        break;
        }
return SCPE_ARG;
}

/* CPU model */

const ALPHA_CPU_PROFILE *alpha_cpu_get_profile (void)
{
if (cpu_module < sizeof (cpu_profiles) / sizeof (cpu_profiles[0]) &&
    cpu_profiles[cpu_module].platform == cpu_model)
    return &cpu_profiles[cpu_module];
return &cpu_profiles[cpu_default_module (cpu_model)];
}

t_stat cpu_set_model (UNIT *uptr, int32 val, CONST char *cptr, void *desc)
{
const ALPHA_CPU_PROFILE *profile;

if ((val < 0) || ((size_t) val >= sizeof (cpu_profiles) / sizeof (cpu_profiles[0])))
    return SCPE_ARG;
if (val == ALPHA_CPU_M300X && MEMSIZE > (256u << 20))
    return sim_messagef (SCPE_ARG, "M300X supports at most 256 MB; reduce CPU memory first\n");
cpu_module = (uint32) val;
profile = &cpu_profiles[cpu_module];
if (cpu_model == ALPHA_PLATFORM_M300X || profile->platform == ALPHA_PLATFORM_M300X)
    dmapen = (profile->platform == ALPHA_PLATFORM_M300X);
cpu_model = profile->platform;
impl_ver = profile->implementation;
arch_mask = profile->architecture_mask;
return SCPE_OK;
}

t_stat cpu_show_model (FILE *st, UNIT *uptr, int32 val, CONST void *desc)
{
const ALPHA_CPU_PROFILE *profile = alpha_cpu_get_profile ();

fprintf (st, "%s%s (%s, %u Hz)\n", profile->name,
    (profile->platform == ALPHA_PLATFORM_MIKASA) ? " Mikasa" : "",
    profile->architecture, profile->frequency_hz);
return SCPE_OK;
}

/* Memory examine */

t_stat cpu_ex (t_value *vptr, t_addr addr, UNIT *uptr, int32 sw)
{
if (vptr == NULL) return SCPE_ARG;
if (sw & SWMASK ('V') && dmapen) {
    addr = trans_c (addr);
    if (addr == M64) return STOP_MME;
    }
if (ADDR_IS_MEM (addr)) {
    *vptr = ReadPQ (addr);
    return SCPE_OK;
    }
return SCPE_NXM;
}

/* Memory deposit */

t_stat cpu_dep (t_value val, t_addr addr, UNIT *uptr, int32 sw)
{
if (sw & SWMASK ('V') && dmapen) {
    addr = trans_c (addr);
    if (addr == M64) return STOP_MME;
    }
if (ADDR_IS_MEM (addr)) {
    WritePQ (addr, val);
    return SCPE_OK;
    }
return SCPE_NXM;
}

/* Memory allocation */

t_stat cpu_set_size (UNIT *uptr, int32 val, CONST char *cptr, void *desc)
{
t_uint64 mc = 0;
uint32 i, clim;
t_uint64 *nM = NULL;

if (cpu_model == ALPHA_PLATFORM_M300X && (uint32) val > (256u << 20))
    return sim_messagef (SCPE_ARG, "M300X supports at most 256 MB\n");
for (i = val; i < MEMSIZE; i = i + 8) mc = mc | M[i >> 3];
if ((mc != 0) && !get_yn ("Really truncate memory [N]?", FALSE))
    return SCPE_OK;
nM = (t_uint64 *) calloc (val >> 3, sizeof (t_uint64));
if (nM == NULL) return SCPE_MEM;
clim = (uint32) ((((uint32) val) < MEMSIZE)? val: MEMSIZE);
for (i = 0; i < clim; i = i + 8) nM[i >> 3] = M[i >>3];
free (M);
M = nM;
MEMSIZE = val;
return SCPE_OK;
}

/* Show virtual address */

t_stat cpu_show_virt (FILE *of, UNIT *uptr, int32 val, CONST void *desc)
{
t_stat r;
CONST char *cptr = (CONST char *) desc;
t_uint64 va, pa;

if (cptr) {
    DEVICE *dptr = find_dev_from_unit (uptr);
    if (dptr == NULL) return SCPE_IERR;
    va = get_uint (cptr, 16, M64, &r);
    if (r == SCPE_OK) {
        pa = trans_c (va);
        if (pa == M64) {
            fprintf (of, "Translation error\n");
            return SCPE_OK;
            }
        fputs ("Virtual ", of);
        fprint_val (of, va, 16, 64, PV_LEFT);
        fputs (" = physical ", of);
        fprint_val (of, pa, 16, 64, PV_LEFT);
        fputc ('\n', of);
        return SCPE_OK;
        }
    }
fprintf (of, "Invalid argument\n");
return SCPE_OK;
}

/* Set history */

t_stat cpu_set_hist (UNIT *uptr, int32 val, CONST char *cptr, void *desc)
{
uint32 i, lnt;
t_stat r;

if (cptr == NULL) {
    for (i = 0; i < hst_lnt; i++) hst[i].pc = 0;
    hst_p = 0;
    return SCPE_OK;
    }
lnt = (uint32) get_uint (cptr, 10, HIST_MAX, &r);
if ((r != SCPE_OK) || (lnt && (lnt < HIST_MIN))) return SCPE_ARG;
hst_p = 0;
if (hst_lnt) {
    free (hst);
    hst_lnt = 0;
    hst = NULL;
    }
if (lnt) {
    hst = (InstHistory *) calloc (lnt, sizeof (InstHistory));
    if (hst == NULL) return SCPE_MEM;
    hst_lnt = lnt;
    }
return SCPE_OK;
}

/* Print instruction trace */

t_stat cpu_fprint_one_inst (FILE *st, uint32 ir, t_uint64 pc, t_uint64 ra, t_uint64 rb)
{
uint32 op;
t_value sim_val;

static const int h_fmt[64] = {
    0,     0,     0,     0,     0,     0,     0,     0,
    H_MRF, H_MRF, H_MRF, H_MRF, H_MRF, H_MRF, H_MRF, H_MRF,
    H_IOP, H_IOP, H_IOP, H_IOP, H_FOP, H_FOP, H_FOP, H_FOP,
    0,     H_PAL, H_JMP, H_PAL, H_FOP, H_PAL, H_PAL, H_PAL,
    H_MRF, H_MRF, H_MRF, H_MRF, H_MRF, H_MRF, H_MRF, H_MRF,
    H_MRF, H_MRF, H_MRF, H_MRF, H_MRF, H_MRF, H_MRF, H_MRF,
    H_BRA, H_BRA, H_BRA, H_BRA, H_BRA, H_BRA, H_BRA, H_BRA,
    H_BRA, H_BRA, H_BRA, H_BRA, H_BRA, H_BRA, H_BRA, H_BRA
    };

pc = pc & ~HIST_PC;
fprint_val (st, pc, 16, 64, PV_RZRO);
fputc (' ', st);
op = I_GETOP (ir);                                      /* get opcode */
if (h_fmt[op] & H_A) fprint_val (st, ra, 16, 64, PV_RZRO);
else fputs ("                ", st);
fputc (' ', st);
if (h_fmt[op] & H_B) {                                  /* Rb? */
    t_uint64 rbv;
    if ((h_fmt[op] & H_B_LIT) && (ir & I_ILIT))
        rbv = I_GETLIT8 (ir);                           /* literal? rbv = lit */
    else rbv = rb;                                      /* no, rbv = R[rb] */
    fprint_val (st, rbv, 16, 64, PV_RZRO);
    }
else fputs ("                ", st);
fputc (' ', st);
if (h_fmt[op] & H_EA) {                                 /* ea? */
    t_uint64 ea;
    if (h_fmt[op] & H_EA_L16) ea = ir & M16;
    else if (h_fmt[op] & H_EA_B)
        ea = (pc + (SEXT_BDSP (I_GETBDSP (ir)) << 2)) & M64;
    else ea = (rb + SEXT_MDSP (I_GETMDSP (ir))) & M64;
    fprint_val (st, ea, 16, 64, PV_RZRO);
    }
else fputs ("                ", st);
fputc (' ', st);
if (pc & 4) sim_val = ((t_uint64) ir) << 32;
else sim_val = ir;
if ((fprint_sym (st, pc & ~03, &sim_val, &cpu_unit, SWMASK ('M'))) > 0)
    fprintf (st, "(undefined) %08X", ir);
fputc ('\n', st);                                       /* end line */
return SCPE_OK;
}

/* Show history */

t_stat cpu_show_hist (FILE *st, UNIT *uptr, int32 val, CONST void *desc)
{
int32 k, di, lnt;
CONST char *cptr = (CONST char *) desc;
t_stat r;
InstHistory *h;

if (hst_lnt == 0) return SCPE_NOFNC;                    /* enabled? */
if (cptr) {
    lnt = (int32) get_uint (cptr, 10, hst_lnt, &r);
    if ((r != SCPE_OK) || (lnt == 0)) return SCPE_ARG;
    }
else lnt = hst_lnt;
di = hst_p - lnt;                                       /* work forward */
if (di < 0) di = di + hst_lnt;
fprintf (st, "PC               Ra               Rb               IR\n\n");
for (k = 0; k < lnt; k++) {                             /* print specified */
    h = &hst[(++di) % hst_lnt];                         /* entry pointer */
    if (h->pc & HIST_PC) {                              /* instruction? */
        cpu_fprint_one_inst (st, h->ir, h->pc, h->ra, h->rb);
        }                                               /* end if */
    }                                                   /* end for */
return SCPE_OK;
}
