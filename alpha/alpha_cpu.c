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
    ALPHA_CPU_M300X,
    ALPHA_CPU_M400,
    ALPHA_CPU_ES40_6_500
    };

static const ALPHA_CPU_PROFILE cpu_profiles[] = {
    [ALPHA_CPU_ES40_6_500] = {
        .name = "AlphaServer ES40 6/500",
        .architecture = "EV6/21264",
        .platform = ALPHA_PLATFORM_ES40,
        .implementation = IMPLV_EV6,
        .architecture_mask = AMASK_BWX | AMASK_FIX | AMASK_MVI | AMASK_PRC,
        .frequency_hz = 500000000
        },
    [ALPHA_CPU_M400] = {
        .name = "DEC 3000 Model 400",
        .architecture = "EV4/21064 profile",
        .platform = ALPHA_PLATFORM_M300X,
        .implementation = IMPLV_EV4,
        .frequency_hz = 133333333,
        .dc_stat_chip_id = 7
        },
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
t_stat cpu_set_cache (UNIT *uptr, int32 val, CONST char *cptr, void *desc);
t_stat cpu_show_cache (FILE *st, UNIT *uptr, int32 val, CONST void *desc);
t_stat cpu_set_jit (UNIT *uptr, int32 val, CONST char *cptr, void *desc);
t_stat cpu_show_jit (FILE *st, UNIT *uptr, int32 val, CONST void *desc);
t_stat cpu_set_hist (UNIT *uptr, int32 val, CONST char *cptr, void *desc);
t_stat cpu_show_model (FILE *st, UNIT *uptr, int32 val, CONST void *desc);
t_stat cpu_show_hist (FILE *st, UNIT *uptr, int32 val, CONST void *desc);
t_stat cpu_show_virt (FILE *of, UNIT *uptr, int32 val, CONST void *desc);
t_stat cpu_fprint_one_inst (FILE *st, uint32 ir, t_uint64 pc, t_uint64 ra, t_uint64 rb);
t_stat mikasa_boot_rom (int32 unitno);
extern uint32 itlb_cm, dtlb_cm;
extern uint32 itlb_spage;
extern uint32 cm_eacc;
extern IFETCH_CACHE ifc;
extern t_bool mikasa_boot_fetch_plain;
extern void mikasa_mmu_update_quiet (void);
extern t_uint64 trans_i (t_uint64 va);
extern uint32 mikasa_scc_scale;
extern t_uint64 mikasa_pcc_step;
#define mikasa_pcc_fraction (alpha_pcc_fx.w.frac)
extern DEVICE mikasa_dev;
extern t_bool mikasa_mmu_quiet;
extern t_bool mikasa_mmu_fast;
extern t_bool m300x_fast;
#if defined (ALPHA_STATE_TRACE)
extern t_bool st_win;
extern void st_acc (t_uint64 va, t_uint64 pa);
#define ST_ACC(va,pa) do { if (st_win) st_acc (va, pa); } while (0)
#else
#define ST_ACC(va,pa)
#endif
static t_bool es40_fast = FALSE;
#define FAST_MMU_OK (mikasa_mmu_fast || m300x_fast || es40_fast)
extern uint32 dtlb_spage;
extern uint32 cm_racc, cm_wacc;
extern UNIT cpu_unit;
extern TLBENT d_mini_tlb;
extern uint32 dtlb_asn, dtlb_nlu;
extern DTLB_VCACHE dvc[DVC_SIZE];
extern void mikasa_mem_write (t_uint64 pa, t_uint64 dat, uint32 lnt);
/* The slow paths call mikasa_mem_write only on the Mikasa. */
#define MEM_WRITE_HOOK(pa,dat,lnt) do { if (cpu_model == ALPHA_PLATFORM_MIKASA) mikasa_mem_write (pa, dat, lnt); } while (0)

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

if (es40_fast) {
    uint32 rights;
    if (!ev6_ram_page (va, acc, pa, &rights))
        return FALSE;
    ST_ACC (va, *pa);
    return TRUE;
    }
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
    if (alpha_dtb_advance_on_hit (dtlb_nlu, c->idx))
        dtlb_nlu = (c->idx + 1) % DTLB_SIZE;
    }
if (acc & ~d_mini_tlb.pte)
    return FALSE;
*pa = TLB_PHYS_ADDR (&d_mini_tlb, va);
ST_ACC (va, *pa);
return ADDR_IS_MEM (*pa);
}

#if defined (__GNUC__)
__attribute__ ((always_inline))
#endif
static inline t_bool fast_dpa (t_uint64 va, uint32 acc, t_uint64 *pa)
{
if (!FAST_MMU_OK)                                       /* quiet, no debug */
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
    MEM_WRITE_HOOK (pa, dat, L_LONG);
    return;
    }
WriteL (va, dat);
}

static inline void fast_write_q (t_uint64 va, t_uint64 dat)
{
t_uint64 pa;

if (!(va & 7) && fast_dpa (va, cm_wacc, &pa)) {
    M[pa >> 3] = dat;
    MEM_WRITE_HOOK (pa, dat, L_QUAD);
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
extern void tlb_order_dirty (void);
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
      NULL, "Enable wait-for-interrupt and OpenVMS or UNIX scheduler idle detection" },
    { MTAB_XTD|MTAB_VDV, 0, NULL, "NOIDLE", &sim_clr_idle, NULL,
      NULL, "Disable idle detection" },
    { MTAB_XTD|MTAB_VDV|MTAB_VALR|MTAB_NMO|MTAB_SHP, 0, "CACHE", "CACHE",
      &cpu_set_cache, &cpu_show_cache, NULL,
      "Decoded instruction cache of the fast loop: CACHE=ENABLE or CACHE=DISABLE (default)" },
    { MTAB_XTD|MTAB_VDV|MTAB_VALO, 1, "JIT", "JIT", &cpu_set_jit, &cpu_show_jit,
      "{=ENABLE|DISABLE}", "Enable (or with =DISABLE disable) the native JIT" },
    { MTAB_XTD|MTAB_VDV, 0, NULL, "NOJIT", &cpu_set_jit, NULL,
      NULL, "Disable the JIT (only the decoded instruction cache)" },
    { MTAB_XTD|MTAB_VDV, ALPHA_CPU_ES40_6_500, NULL, "ES40",
      &cpu_set_model, NULL, NULL, "Select experimental AlphaServer ES40 6/500" },
    { MTAB_XTD|MTAB_VDV, ALPHA_CPU_M400, NULL, "DEC3000-M400",
      &cpu_set_model, NULL, NULL, "Select experimental DEC 3000 Model 400" },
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

/* SIMH calibrates once a second.  Correct the phase between calibrations
   when instruction throughput changes, keeping one timer service per tick.
   Spread the correction over several ticks and leave PALcode time to run. */
int32 alpha_rtc_delay (ALPHA_RTC_PHASE *phase, uint32 rate, int32 timer)
{
int32 delay = sim_rtcn_calb (rate, timer);
double now, error, scale;

/* Slower rates can be SIMH's calibration source, which requires using
   the calibrated delay unchanged. */
if (rate <= 1000 || sim_step || delay <= 0) {
    phase->rate = 0;
    return delay > 0 ? delay : 1;
    }
now = sim_timer_running_time ();
if (rate != phase->rate || now < phase->deadline - 1.0 || now > phase->deadline + 2.0) {
    phase->deadline = now;
    phase->rate = rate;
    }
/* Express the phase error in ticks.  Multiply the delay when early and
   divide when late, so losing a few ticks cannot drive it to zero. */
error = (phase->deadline - now) * rate / 4.0;
phase->deadline += 1.0 / rate;
scale = error < 0 ? 1.0 / (1.0 - error) : 1.0 + error;
if (scale < 1.0 / 64)
    scale = 1.0 / 64;
if (scale > 32.0)
    scale = 32.0;
if (delay * scale > INT32_MAX)
    return INT32_MAX;
delay = (int32) (delay * scale + 0.5);
return delay > 0 ? delay : 1;
}

static void alpha_idle (uint32 timer, t_bool respect_ipl)
{
if (sim_idle_enab && !sim_step && !pal_eval_intr (respect_ipl)) {
    int32 skipped = sim_idle_until_event (timer);
    /* Preserve the free-running counter, including its fractional part. */
    if (skipped > 0)
        alpha_pcc_fx.q += alpha_pcc_add * (uint32)skipped;
    }
}

void mikasa_idle (t_bool respect_ipl)
{
alpha_idle (MIKASA_CLOCK_TMR, respect_ipl);
}

extern t_uint64 m300x_pcc_step;

static void alpha_scheduler_idle (void)
{
/* The fixed-clock mode schedules time in guest instructions. */
if (cpu_model == ALPHA_PLATFORM_M300X && m300x_pcc_step == 0)
    return;
alpha_idle (cpu_model == ALPHA_PLATFORM_M300X ? M300X_CLOCK_TMR :
    MIKASA_CLOCK_TMR, TRUE);
}

/* SCH$IDLE on these releases calls the idle hook before branching back.
   The final V7.3 forms branch directly after testing the idle mask. */
static const uint32 vms62_idle_prefix[] = {
    0xa2ee1750, 0x47ff0419, 0x46e50011, 0xe6200031,
    0xa74d0048, 0xa76d0050, 0x6b5a4000
    };
static const uint32 vms70_idle_prefix[] = {
    0xa2ee1740, 0x47ff0419, 0x46e50011, 0xe6200031,
    0xa74d0080, 0xa76d0088, 0x6b5a4000
    };
static const uint32 vms71_idle_prefix[] = {
    0xa2ee1740, 0x233f0000, 0x46e50011, 0xe620009a,
    0xa74d0080, 0xa76d0088, 0x6b5a4000, 0x47fe041e
    };
static const uint32 vms72_idle_prefix[] = {
    0xa37c1710, 0x47650011, 0xe620000a, 0xa74d0070,
    0xa76d0078, 0x6b5a4000
    };

static SIM_INLINE t_bool vms_idle_hook_branch (uint32 word)
{
return word == 0xc3ffff78 || word == 0xc3ffff76 ||
    word == 0xc3ffff6b || word == 0xc3ffff41;
}

static SIM_INLINE t_bool vms_idle_mask_branch (uint32 word)
{
return word == 0xf63fff79 || word == 0xf63fff89 || word == 0xf63fff8a ||
    word == 0xf63fff98 || word == 0xf63fff9e || word == 0xf63fffb4 ||
    word == 0xf61fffef;
}

/* V8.3 returns to polling when the run queue points to itself.
   V8.3 and V8.4 also poll the idle mask and a local flag. */
#define VMS_IDLE_BEQ  0xe65ffe61u
#define VMS83_IDLE_BLBC 0xe31fffd1u
#define VMS84_IDLE_BLBC 0xe35fff7bu
#define VMS_IDLE_BLBS 0xf39fffe8u

/* Keep only known scheduler back edges out of translated blocks. The
   interpreter checks the kernel instructions before allowing a wait. */
#define OSF12_BEQ     0xe71ffff5u
#define OSF30_BEQ     0xe51fffddu
#define OSF32_BEQ     0xe6ffffdau
#define DU32G_BEQ     0xe6ffffd9u
#define DU40_BEQ      0xe43fffd4u
#define DU40B_BEQ     0xe45fffd2u
#define DU40E_BEQ     0xe43fffcbu
#define TRU40F_BEQ    0xe45fffcau
#define TRU40G_BEQ    0xe45fffc7u
#define TRU50A_BEQ    0xe45fffc1u
#define TRU51_BEQ     0xe59fffceu
#define TRU51A_BEQ    0xe59fffc1u
#define TRU51B_BEQ    0xe59fffc6u

static SIM_INLINE t_bool alpha_idle_beq (uint32 word)
{
if ((word & 0x001ffe00) != 0x001ffe00)
    return FALSE;
return word == VMS_IDLE_BEQ || word == OSF12_BEQ || word == OSF30_BEQ ||
    word == OSF32_BEQ || word == DU32G_BEQ || word == DU40_BEQ ||
    word == DU40B_BEQ || word == DU40E_BEQ || word == TRU40F_BEQ ||
    word == TRU40G_BEQ || word == TRU50A_BEQ || word == TRU51_BEQ ||
    word == TRU51A_BEQ || word == TRU51B_BEQ;
}

static SIM_INLINE t_bool vms_idle_blbc (uint32 word)
{
return word == VMS83_IDLE_BLBC || word == VMS84_IDLE_BLBC;
}

static const uint32 vms731_idle_prefix[] = {
    0xf2200224, 0xa74dfeb0, 0xa31a16f8, 0x47050011
    };
static const uint32 vms732_idle_prefix[] = {
    0xa70dfec8, 0xa2f816f8, 0x46e50011, 0x43f10011
    };
static const uint32 vms82_idle_prefix[] = {
    0xa78dff48, 0xa37c5458, 0x47650011, 0x43f10011
    };
static const uint32 vms83_idle_prefix[] = {
    0xa78dff40, 0xa25c2178, 0xf25ffe65, 0xa2dc2cc8, 0x201c2cc8, 0x42c00532
    };
static const uint32 vms83_idle_mask_prefix[] = {
    0xa78dff40, 0xa77c5458, 0x47650018, 0x2ffe0000, 0xe70000a7,
    0x2ffe0000, 0x2ffe0000, 0x2ffe0000, 0xa74dffe0, 0xa31a0000
    };
static const uint32 vms84_idle_prefix[] = {
    0xa78f5468, 0x47e03416, 0x4ac50738, 0x47980018, 0xe7000023,
    0xa76d0080, 0xa35b0000, 0x2ffe0000
    };

/* Early OpenVMS AXP checks the idle bit in a byte or longword mask. */
static const uint32 vms10_idle_prefix[] = {
    0x48207798, 0x232e13d0, 0x43380017, 0x4420f016,
    0x2f170000, 0x4b1700d8, 0x4b16069c
    };
static const uint32 vms151_idle_prefix[] = {
    0x42fc0530, 0xea000054, 0xa36e16a8, 0x47610010
    };
static const uint32 vms61_idle_prefix[] = {
    0xa38e2258, 0xf7800048, 0xa36e1750, 0x47650011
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

/* Inspect only the already fetched kernel page, regardless of load address.
   DEC 3000 and ES40 run guest PALcode without setting the simulated PAL type. */
static t_bool alpha_idle_match (t_uint64 pc, uint32 pal, size_t offset,
                                const uint32 *prefix, size_t bytes)
{
t_uint64 pa;
size_t i;

if ((cpu_model != ALPHA_PLATFORM_MIKASA && cpu_model != ALPHA_PLATFORM_M300X &&
     cpu_model != ALPHA_PLATFORM_ES40) ||
    (cpu_model == ALPHA_PLATFORM_MIKASA && pal_type != pal) ||
    pal_mode || itlb_cm != MODE_K || VA_GETOFF (pc) < offset || bytes > offset)
    return FALSE;
pa = trans_i (pc);
if (!ADDR_IS_MEM (pa))
    return FALSE;
for (i = 0; i < bytes / sizeof (prefix[0]); ++i)
    if (ReadPL (pa - offset + i * 4) != prefix[i])
        return FALSE;
return TRUE;
}

static t_bool alpha_vms_idle_branch (t_uint64 pc, const uint32 *prefix, size_t bytes)
{
return alpha_idle_match (pc, PAL_VMS, bytes, prefix, bytes);
}

/* OSF/1 polls several queues before going around again. Early kernels
   test them just before the BEQ. Later kernels put the checks at the
   branch target and poll for other work before taking the back edge. */
static t_bool alpha_unix_idle_branch (t_uint64 pc, uint32 word)
{
static const uint32 osf12[] = {
    0xa50b0000, 0xf5000006, 0xa2cd0000, 0xf6c00004,
    0xa2e90000, 0xf6e00002, 0xa30c0000
    };
static const uint32 osf30[] = {
    0xa4ae0000, 0xf4a00008, 0xa0cf0000, 0xf4c00006, 0xa0eb0000,
    0xf4e00004, 0x221f3fff, 0x47d00100, 0xa1003d3c
    };
static const uint32 osf32[] = {
    0xa4ef0000, 0xf4e00008, 0xa10d0000, 0xf5000006, 0xa2cc0000,
    0xf6c00004, 0x221f3fff, 0x47d00100, 0xa2e03d3c
    };
static const uint32 du40[] = {
    0xa4490000, 0xf440003c, 0x47ff041f, 0xa06a0000, 0x221f3fff,
    0x47d00100, 0x24bd0000, 0xf4600036, 0xa08d0000
    };
static const uint32 du40b[] = {
    0xa43e0058, 0xa4410000, 0xf440003e, 0xa06b0000,
    0x221f3fff, 0x47d00100, 0x24bd0000, 0xf4600039, 0xa08d0000
    };
static const uint32 du40e[] = {
    0xa41e0058, 0xa4200000, 0xf4200046, 0xa04b0000, 0x221f3fff,
    0x47d00100, 0x249d0000, 0xf4400041, 0xa06e0000
    };
static const uint32 tru40f[] = {
    0xa0840000, 0xf4200042, 0xa04b0000, 0xf4400040, 0xa06e0000,
    0xf460003e, 0xa0003d1c, 0xf400003c
    };
static const uint32 tru40g[] = {
    0xa4200000, 0xa0840000, 0x47d00100, 0xf4200046, 0xa04b0000,
    0x453f0484, 0xf4400043, 0xa06e0000, 0xf4600041, 0xa0003d1c
    };
static const uint32 tru50[] = {
    0xa41e0050, 0xa47e0058, 0x221f7fff, 0xa4200000, 0x47d00100,
    0xa61e0060, 0xf4200044, 0xa04a0000, 0xf4400042, 0xa0630000,
    0xf4600040, 0xa0007ce4, 0xf400003e
    };
static const uint32 tru50a[] = {
    0xa41e0050, 0xa4200000, 0xf420004f, 0x2ffe0000, 0xa04a0000,
    0xa47e0058, 0x221f7fff, 0x47d00100, 0xf4400049, 0xa0630000
    };
static const uint32 tru51[] = {
    0xa41e0050, 0x221f7fff, 0xa4200000, 0xa41e0070, 0xf420005f,
    0xa0000000, 0xf400005d, 0xa41e0058, 0xa0000000, 0xf400005a
    };
static const uint32 tru51a[] = {
    0xa41e0050, 0xa43e0070, 0x221f7fff, 0xa45e0058, 0xa4000000,
    0xf400006e, 0xa0210000, 0x47d00100, 0xf420006b, 0xa0420000
    };
static const uint32 tru51b[] = {
    0xa41e0050, 0xa43e0070, 0x221f7fff, 0xa45e0058, 0xa47e0078,
    0xa4000000, 0xf4000061, 0xa0210000, 0xf420005f, 0xa0420000,
    0x47d00100, 0xa61e0060, 0xf440005b, 0xa0630000
    };
/* BEQ counts from the next instruction. Only backward branches
   selected by alpha_idle_beq reach this calculation. */
size_t back = (I_M_BDSP - I_GETBDSP (word)) * 4;

/* Both direct-mapped and pageable kernel text occur on Tru64. */
if ((pc >> 42) != (M64 >> 42))
    return FALSE;
switch (word) {
    case OSF12_BEQ:
        return !(R[8] | R[22] | R[23]) &&
            alpha_idle_match (pc, PAL_UNIX, sizeof (osf12), osf12, sizeof (osf12));
    case OSF30_BEQ:
        return !(R[5] | R[6] | R[7]) &&
            alpha_idle_match (pc, PAL_UNIX, sizeof (osf30), osf30, sizeof (osf30));
    case OSF32_BEQ:
    case DU32G_BEQ:
        return !(R[7] | R[8] | R[22]) &&
            alpha_idle_match (pc, PAL_UNIX, sizeof (osf32), osf32, sizeof (osf32));
    case DU40_BEQ:
        return alpha_idle_match (pc, PAL_UNIX, back, du40, sizeof (du40));
    case DU40B_BEQ:
        return alpha_idle_match (pc, PAL_UNIX, back, du40b, sizeof (du40b));
    case DU40E_BEQ:
        return alpha_idle_match (pc, PAL_UNIX, back, du40e, sizeof (du40e));
    case TRU40F_BEQ:
        return alpha_idle_match (pc, PAL_UNIX, back - 24, tru40f, sizeof (tru40f));
    case TRU40G_BEQ:
        /* 4.0G and 5.0 share the branch. Skip the relocated address
           setup at the start of the 4.0G loop. */
        return alpha_idle_match (pc, PAL_UNIX, back, tru50, sizeof (tru50)) ||
            alpha_idle_match (pc, PAL_UNIX, back - 16, tru40g, sizeof (tru40g));
    case TRU50A_BEQ:
        return alpha_idle_match (pc, PAL_UNIX, back, tru50a, sizeof (tru50a));
    case TRU51_BEQ:
        return alpha_idle_match (pc, PAL_UNIX, back, tru51, sizeof (tru51));
    case TRU51A_BEQ:
        return alpha_idle_match (pc, PAL_UNIX, back, tru51a, sizeof (tru51a));
    case TRU51B_BEQ:
        return alpha_idle_match (pc, PAL_UNIX, back, tru51b, sizeof (tru51b));
    }
return FALSE;
}

static t_bool vms_idle_hook_return (t_uint64 pc, uint32 word)
{
if (R[5] != 1)
    return FALSE;
switch (word) {
    case 0xc3ffff78:
        return R[26] == pc &&
            alpha_vms_idle_branch (pc, vms62_idle_prefix, sizeof (vms62_idle_prefix));
    case 0xc3ffff76:
        return R[26] == pc && R[17] == 1 && (R[23] & 1) &&
            alpha_vms_idle_branch (pc, vms70_idle_prefix, sizeof (vms70_idle_prefix));
    case 0xc3ffff6b:
        /* V7.1 and V7.1-2 execute BIS R31,R30,R30 after the return. */
        return R[26] == pc - 4 && R[17] == 1 && (R[23] & 1) &&
            alpha_vms_idle_branch (pc, vms71_idle_prefix, sizeof (vms71_idle_prefix));
    case 0xc3ffff41:
        return R[26] == pc && R[17] == 1 &&
            alpha_vms_idle_branch (pc, vms72_idle_prefix, sizeof (vms72_idle_prefix));
    }
return FALSE;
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
   cycle.  EV6 samples the running clock instead except when stepping.
   Adding n << 32 preserves the fractional part of the word. */

void alpha_pcc_update_add (void)
{
if (!pcc_enb || (cpu_model == ALPHA_PLATFORM_ES40 && !sim_step))
    alpha_pcc_add = 0;
else if (cpu_model == ALPHA_PLATFORM_MIKASA) {
    if (mikasa_pcc_step)
        alpha_pcc_add = mikasa_pcc_step;
    else alpha_pcc_add = ((t_uint64) (mikasa_scc_scale ? mikasa_scc_scale : 1)) << 32;
    }
else if (cpu_model == ALPHA_PLATFORM_M300X && m300x_pcc_step)
    alpha_pcc_add = m300x_pcc_step;
else alpha_pcc_add = ((t_uint64) 1) << 32;
}


/* JIT (release 5.0-jit).  With SET CPU JIT the fast loop of sim_instr
   translates hot runs of instructions into native code.  A run starts
   at an instruction that is the target of a taken branch or follows a
   store, once it has been reached JIT_HOT times; it holds integer
   operates, LDA, LDAH, LDQ_U, LDL, LDQ and conditional branches, and it
   stops before any other instruction, at the end of the page or after
   JIT_MAX_LEN instructions.  Everything else still runs in the fast loop
   or in the main loop, as without the JIT.

   The translated code does exactly what the fast loop does for the same
   instructions:
     - it is entered only from the fast loop, at the instruction of its
       first entry (whose word the fast loop has just checked), and only
       if the event counter allows all its instructions (fint >= len);
     - it compares the words of all its other instructions with memory
       first; if one differs it does nothing and the entry goes back to
       its fast loop handler (JIT_STALE), so code written by anyone is
       never run from an old translation;
     - operates are either translated directly (the common ones, same
       arithmetic as alpha_op_ialu/ilog/ishft) or call jit_opr, which
       runs alpha_op_ialu/ilog/ishft itself; R31 results are dropped and
       loads to R31 do nothing, as in the fast loop;
     - loads call jit_ld*, which use fast_dpa_mapped like the fast loop
       handlers; a load it cannot do returns JIT_SLOW, and the main loop
       runs that instruction as before;
     - it returns how many instructions it ran (k) and why it stopped;
       the fast loop then counts k instructions (sim_interval, PCC, PC,
       ir) and, for a taken branch, saves the PC in the PC queue and
       adds the displacement, as fast_beq and the others do.
   R is read and written in memory, never kept in host registers, so the
   helpers and the fast loop always see the current values.

   The code lives in one executable buffer.  When it is full, or the JIT
   is turned on or off, all translations and the decoded instruction
   cache are dropped together (fdec_free_all). */

#if defined (__GNUC__) && ((defined (__linux__) && (defined (__x86_64__) || defined (__aarch64__))) || \
    (defined (__APPLE__) && defined (__aarch64__))) && \
    defined (__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define ALPHA_JIT       1
#include <sys/mman.h>
#endif

static t_bool alpha_fast_cache = FALSE;
static t_bool cpu_jit = FALSE;                          /* SET CPU JIT */
static t_bool cpu_legacy_pal_jit = TRUE;                /* SET CPU JIT=PAL/NOPAL */

/* Detailed statistics of the JIT (ALPHA_JIT_STATS, for the development of
   the JIT only: they cost time): the extra lines of SHOW CPU JIT, and
   ALPHA_JIT_DUMP=file to write the code buffer for perf. */

#if defined (ALPHA_JIT_STATS) && defined (ALPHA_JIT)
#define JIT_STAT(x)     x
static t_uint64 jit_st_ent = 0, jit_st_k = 0, jit_st_why[8];       /* entries, instr, exits */
static t_uint64 jit_st_cold[8];                         /* ld, st, fill */
static t_uint64 jit_st_ep[16];                          /* epoch checks, flushes by field */
static t_uint64 jit_st_opr[3][128];                     /* jit_opr users: ialu, ilog, ishft */
static t_uint64 jit_st_slow[2][64];                     /* slow path instructions by pal_mode, opcode */
static t_uint64 jit_st_ldf[8];                          /* loads left: unaligned, address, superpage, DTLB miss, DTLB hit (no cache), access, not memory, EV6 fallback */
static t_uint64 jit_st_seq[2][64];                      /* sequential exits: next opcode, has a run */
static t_uint64 jit_st_xf[8];                           /* transfers: done, fetch, no run, other, same page, search cache, ReadI_page; ReadI_page of the fast loop */
#else
#define JIT_STAT(x)
#endif

#if defined (ALPHA_JIT)
static void jit_reset (void);
#endif

#if defined (ALPHA_STATE_TRACE)
/* Debug only: a hash of the architectural and TLB state at each event, to
   compare runs with and without the JIT (ALPHA_STATE_TRACE=file). */

extern TLBENT itlb[ITLB_SIZE], dtlb[DTLB_SIZE];

static void st_hash (t_uint64 *h, const void *p, size_t n)
{
const uint8 *b = (const uint8 *) p;

while (n--)
    *h = (*h ^ *b++) * 0x100000001B3ULL;
}

t_bool st_win = FALSE;                           /* instruction trace window */
static t_uint64 st_win_a = 1, st_win_b = 0;
static FILE *st_ifp = NULL;

void st_acc (t_uint64 va, t_uint64 pa)
{
if (st_ifp != NULL)
    fprintf (st_ifp, "A %llX %llX\n", (unsigned long long) va, (unsigned long long) pa);
}

static int st_ins (t_uint64 pc, uint32 w)
{
t_uint64 h = 0xCBF29CE484222325ULL;

st_hash (&h, R, sizeof (R));
fprintf (st_ifp, "I %llX %08X %016llx", (unsigned long long) pc, w, (unsigned long long) h);
if (getenv ("ALPHA_STATE_REGS") != NULL) {
    uint32 i;
    for (i = 0; i < 32; i++) fprintf (st_ifp, " %llX", (unsigned long long) R[i]);
    }
fprintf (st_ifp, "\n");
return 0;
}

static void alpha_state_trace (void)
{
static FILE *fp = NULL;
static t_bool tried = FALSE;
static uint32 n = 0;
t_uint64 h = 0xCBF29CE484222325ULL, v;

if (!tried) {
    const char *e = getenv ("ALPHA_STATE_TRACE");

    tried = TRUE;
    if (e != NULL)
        fp = fopen (e, "w");
    }
if (fp == NULL)
    return;
st_hash (&h, &PC, sizeof (PC));
st_hash (&h, R, sizeof (R));
v = alpha_pcc_fx.q;
st_hash (&h, &v, sizeof (v));
st_hash (&h, &pal_mode, sizeof (pal_mode));
st_hash (&h, &intr_summ, sizeof (intr_summ));
st_hash (&h, &trap_summ, sizeof (trap_summ));
st_hash (&h, &dtlb_nlu, sizeof (dtlb_nlu));
st_hash (&h, &itlb_nlu, sizeof (itlb_nlu));
st_hash (&h, &d_mini_tlb, sizeof (d_mini_tlb));
st_hash (&h, &i_mini_tlb, sizeof (i_mini_tlb));
st_hash (&h, dtlb, sizeof (dtlb));
st_hash (&h, itlb, sizeof (itlb));
if (getenv ("ALPHA_STATE_TRACE_SPLIT") != NULL) {
    t_uint64 h1 = 0xCBF29CE484222325ULL, h2 = h1, h3 = h1, h4 = h1, h5 = h1;

    st_hash (&h1, &PC, sizeof (PC));
    st_hash (&h1, R, sizeof (R));
    st_hash (&h2, &v, sizeof (v));
    st_hash (&h2, &pal_mode, sizeof (pal_mode));
    st_hash (&h2, &intr_summ, sizeof (intr_summ));
    st_hash (&h2, &trap_summ, sizeof (trap_summ));
    st_hash (&h3, &dtlb_nlu, sizeof (dtlb_nlu));
    st_hash (&h3, &itlb_nlu, sizeof (itlb_nlu));
    st_hash (&h3, &d_mini_tlb, sizeof (d_mini_tlb));
    st_hash (&h3, &i_mini_tlb, sizeof (i_mini_tlb));
    st_hash (&h4, dtlb, sizeof (dtlb));
    st_hash (&h5, itlb, sizeof (itlb));
    fprintf (fp, "S %u pcr=%08llx pcc=%08llx nlu=%08llx dtlb=%08llx itlb=%08llx PC=%llX\n", n, (unsigned long long) h1 & 0xFFFFFFFF,
        (unsigned long long) h2 & 0xFFFFFFFF, (unsigned long long) h3 & 0xFFFFFFFF, (unsigned long long) h4 & 0xFFFFFFFF,
        (unsigned long long) h5 & 0xFFFFFFFF, (unsigned long long) PC);
    }
{
    extern t_uint64 st_store_hash;
    if (getenv ("ALPHA_STATE_STORES") != NULL)
        fprintf (fp, "T %u %016llx\n", n, (unsigned long long) st_store_hash);
    }
fprintf (fp, "E %u %.0f %d %016llx\n", n++, sim_gtime (), sim_interval, (unsigned long long) h);
{
    static t_bool win_tried = FALSE;
    double g = sim_gtime ();

    if (!win_tried) {
        const char *e = getenv ("ALPHA_STATE_WIN");
        char nm[512];
        unsigned long long a, b;

        win_tried = TRUE;
        if ((e != NULL) && (sscanf (e, "%llu:%llu", &a, &b) == 2)) {
            st_win_a = a;
            st_win_b = b;
            snprintf (nm, sizeof (nm), "%s.ins", getenv ("ALPHA_STATE_TRACE"));
            st_ifp = fopen (nm, "w");
            }
        }
    st_win = (st_ifp != NULL) && (g >= (double) st_win_a) && (g < (double) st_win_b);
    }
}
#endif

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

static FAST_DEC **fdec_tab = NULL;                      /* by physical page */
static uint32 fdec_ntab = 0;
static uint32 fdec_used = 0;
static uint32 fdec_model;                              /* generated memory operations depend on the CPU */
static const t_uint64 *fdec_m = NULL;                   /* M of fdec_tab */

static void fdec_free_all (void)
{
uint32 i;

for (i = 0; i < fdec_ntab; i++) {
    free (fdec_tab[i]);
    fdec_tab[i] = NULL;
    }
fdec_used = 0;
#if defined (ALPHA_JIT)
jit_reset ();                                           /* nothing points at them */
#endif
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

if ((fdec_model == cpu_model) && (fdec_m == M) && (fdec_ntab == n) && ((fdec_tab != NULL) || (n == 0)))
    return;
fdec_free_all ();
free (fdec_tab);
fdec_tab = NULL;
fdec_ntab = 0;
fdec_model = cpu_model;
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


#if defined (ALPHA_JIT)

#if defined (__aarch64__)
#if defined (__APPLE__)
#include <pthread.h>
#else
#include <unistd.h>
static size_t jit_page_size;
#endif
#else
#include "alpha_jit_x64.h"
#endif

#define JIT_CODE_SIZE   (32u << 20)                     /* code buffer */
#if defined (__aarch64__)
#define JIT_COLD_SIZE   (4u << 20)                      /* block descriptors only */
#else
#define JIT_COLD_SIZE   (12u << 20)                     /* descriptors and cold stubs */
#endif
#define JIT_SHARED_SIZE 4096                            /* of it: start, shared code */
#define JIT_DATA_SIZE   (16u << 20)                     /* JIT_BLK, JIT_SITE */
#define JIT_MAX_LEN     64                              /* instr per run */
#ifndef JIT_HOT
#define JIT_HOT         32                              /* entries before */
#endif
#define JIT_NROWS       256                             /* data cache rows */
#define JIT_NEXT_SEQ    0                               /* go on at off */
#define JIT_NEXT_TAKEN  1                               /* go on at off, a run start */
#define JIT_FAR         2                               /* taken to off + rel */
#define JIT_SLOW        3                               /* main loop runs off */
#define JIT_STALE       4                               /* run at off: word changed */
#define JIT_STORE_OUT   5                               /* after a store: as fast_store_done */
#define JIT_ABS         6                               /* JMP: go on at abs */

/* What a run leaves in jit_st besides the reason (eax): the events left
   (r12), the page offset where the fast loop goes on, the word of the last
   instruction run (only if some ran), for JIT_FAR the branch displacement
   and for JIT_ABS the new PC.  The rest is the fast loop state when the
   chain of runs started, for the store helpers (jit_store) and the PC
   queue and link values.  The translated code reads it at [r15 - 128 + f]. */

typedef struct {
    uint32              rem;                            /* r12 at exit */
    uint32              off;
    uint32              ir;
    int32               rel;
    t_uint64            abs;
    t_uint64            pcbase;                         /* PC, page offset 0 */
    t_uint64            pclink;                         /* pcbase without bits 0-1 */
    t_uint64            pclow;                          /* bits 0-1 of pcbase */
    t_uint64            pcc0;                           /* fpcc */
    t_uint64            pccadd;                         /* fpcc_add */
    int32               fint0;                          /* fint */
    uint32              spage, racc, wacc;              /* fspage, fracc, fwacc */
    t_uint64            vpage;                          /* fvpage */
    const uint8         *fmem;                          /* fmem */
    uint32              moved;                          /* went on in another page: */
    t_uint64            pal_limit;                      /* physical RAM size, zero outside PALmode */
#if defined (__aarch64__)
    t_uint64            *ram;                           /* paired with pal_limit */
    TLBENT              *dmini;
    uint32              *nlu;
    const t_uint64      *abox14;
    uint32              *lock;
    const uint8 *const  *table;                         /* destination entries after a transfer */
#endif
    } JIT_STATE;                                        /* pcbase, vpage, fmem are its */

/* Data cache of the translated code: one row per virtual page the
   translated loads and stores have used, by the low bits of the page
   number.  A row says what the data mini TLB search cache would answer for
   the page, so a load or store that finds its row does inline what
   fast_dpa_mapped does: it refills the mini TLB from mini[] and applies the
   replacement pointer rule (rtag/wtag: the page key, address with the
   offset cleared, or all ones if loads/stores to the page cannot be done
   inline; bias: host address minus guest address; idx: TLB entry). */

typedef struct {
    t_uint64            rtag;                           /* +0 */
    t_uint64            wtag;                           /* +8 */
    t_uint64            bias;                           /* +16 */
    uint32              idx;                            /* +24 */
    uint32              pad;
    uint32              mini[4];                        /* +32: d_mini_tlb image */
    uint8               pad2[16];
    } JIT_ROW;

/* Epoch of the data cache rows: they hold only while the data TLB, the
   address space, the access rights and the store filter state of
   mikasa_mem_write are as when they were made. */

typedef struct {
    t_uint64            gen, qgen;
    uint32              asn, spage, racc, wacc, qmode;
    t_bool              dcok;
    t_uint64            qlo, qhi, msz;
    const void          *m;
    } JIT_EPOCH;

typedef struct {
    JIT_STATE           st;
    JIT_ROW             row[JIT_NROWS] __attribute__ ((aligned (64)));
    JIT_EPOCH           epoch;
    t_bool              valid;
    uint32              ndirty;
    uint8               dirty[JIT_NROWS];
    } JIT_CTX;

#if defined (__x86_64__)
/* R15 points at row[0]. JS addresses state at a fixed negative offset. */
typedef char jit_ctx_check[(sizeof (JIT_ROW) == 64 &&
    offsetof (JIT_CTX, row) == 128) ? 1 : -1];
#endif

/* Keep EV6 translations separate by access mode. A bank is checked
   against the live DTB generation before its rows can be reused. */
static JIT_CTX jit_banks[MODE_U + 1];
static JIT_CTX *jit_active = jit_banks;

#define jit_ctx         (*jit_active)

#define jit_st          (jit_ctx.st)
#define JS(f)           ((int) offsetof (JIT_STATE, f) - 128)
#define RD(n)           ((int) (((int) (n) - 16) * 8))  /* rbx = &R[16] */

#define JF_LD           1                               /* loads inline */
#define JF_ST           2                               /* stores inline */
#define JF_MIXED        4                               /* EV6 mixed-width RAM groups */

extern t_bool dtlb_peek (uint32 vpn, uint32 *pte, uint32 *pfn, uint32 *idx);
extern t_bool dtlb_jit_refill (uint32 vpn, uint32 acc);
extern uint32 mikasa_store_quiet_state (uint32 spage, t_uint64 *lo, t_uint64 *hi,
    t_uint64 *gen);
extern t_bool mikasa_store_quiet_matches (uint32 spage, uint32 mode,
    t_uint64 lo, t_uint64 hi, t_uint64 gen);
extern t_bool mikasa_store_page_quiet (uint32 mode, t_uint64 pa, t_uint64 lo,
    t_uint64 hi);

typedef uint32 (*JIT_TRAMP) (const uint8 *fmem, t_uint64 *r, int32 fint,
    const uint8 *entry, const JIT_ROW *rows);

typedef struct {
    const uint8         *chain;                         /* entry (from the fast loop too) */
    const void          *h;                             /* first instr handler */
    uint32              len;                            /* max instr run */
    uint32              w[1];                           /* words (len) */
    } JIT_BLK;

typedef struct jit_site {                               /* jmp rel32 to a run */
    uint8               *rel;                           /* not made yet */
    struct jit_site     *next;
    } JIT_SITE;

typedef struct {
    JIT_BLK             *blk[FDEC_PAGE_N];              /* by entry */
    const uint8         *ent[FDEC_PAGE_N];              /* the entry code of blk */
    JIT_SITE            *sites[FDEC_PAGE_N];            /* jumps waiting for it */
    uint16              cnt[FDEC_PAGE_N];               /* hits before */
    } JIT_PAGE;

/* EV6 ITB hits have no replacement side effects. Keep the validated fetch
   page and its dispatch table together. Entries in that table are checked
   on each transfer, including after a store replaces translated code. */
typedef struct {
    IFETCH_CACHE fetch;
    JIT_PAGE *page;
    } JIT_EV6_FETCH;

/* One cache line per slot. Pages 2 MiB apart use distinct slots. */
#define JIT_EV6_PAGES 512
static JIT_EV6_FETCH jit_ev6_fetch[JIT_EV6_PAGES] __attribute__ ((aligned (64)));

#define JIT_LEGACY_PAGES 256
typedef struct {
    t_uint64 cgen, vpage, pbase;
    t_uint64 *mem;
    JIT_PAGE *page;
    uint32 cm, eacc, spage, pte, pfn, idx;
    } JIT_LEGACY_FETCH;
static JIT_LEGACY_FETCH jit_legacy_fetch[JIT_LEGACY_PAGES] __attribute__ ((aligned (64)));

#define JIT_PAL_LOOPS 256
typedef struct {
    t_uint64 target, branch;
    uint32 visits;
    } JIT_PAL_LOOP;
static JIT_PAL_LOOP jit_pal_loop[JIT_PAL_LOOPS];

enum { SL_OPR, SL_LDQ_U, SL_LDL, SL_LDQ, SL_LDL_L, SL_LDQ_L, SL_STL, SL_STQ,
    SL_STQ_U, SL_STL_C, SL_STQ_C, SL_NLU, SL_XFAR, SL_XABS, SL_BWX, SL_RAM_ADDRESS, SL_N };

static uint8 *jit_code = NULL;                          /* the code buffer */
static uint8 *jit_hot = NULL, *jit_cold = NULL;         /* next free byte */
static uint8 *jit_data = NULL, *jit_data_ptr = NULL;
#if defined (__x86_64__)
static void **jit_slot = NULL;                          /* helper addresses (in jit_code) */
static JIT_TRAMP jit_tramp = NULL;
static uint8 *jit_x_common = NULL, *jit_pcq = NULL;
static int32 jd_pcqp, jd_pcq, jd_nlu, jd_raw14, jd_lock;  /* from &d_mini_tlb */
#endif
static JIT_PAGE **jit_tab = NULL;
static uint32 jit_ntab = 0;
static t_bool jit_flush_pending = FALSE;                /* buffer full */
static uint32 jit_flags = JF_LD | JF_ST;                /* ALPHA_JIT_FLAGS */
static uint32 jit_st_runs = 0, jit_st_ins = 0, jit_st_flush = 0;   /* SHOW CPU JIT */
static t_uint64 jit_st_bytes = 0, jit_st_cbytes = 0;

#define jit_ep          (jit_ctx.epoch)
#define jit_ep_valid    (jit_ctx.valid)
#define jit_dirty       (jit_ctx.dirty)
#define jit_ndirty      (jit_ctx.ndirty)
static t_bool jit_ep_ok = FALSE;                        /* jit_ep is the epoch of this run of the fast loop */
static t_bool jit_dc_ok = FALSE;                        /* rows allowed */

static void jit_rows_flush (void)
{
uint32 i;

if (jit_ndirty > JIT_NROWS) {                           /* all of them */
    for (i = 0; i < JIT_NROWS; i++)
        jit_ctx.row[i].rtag = jit_ctx.row[i].wtag = ~((t_uint64) 0);
    }
else {
    for (i = 0; i < jit_ndirty; i++)
        jit_ctx.row[jit_dirty[i]].rtag = jit_ctx.row[jit_dirty[i]].wtag =
            ~((t_uint64) 0);
    }
jit_ndirty = 0;
}

static void jit_rows_reset (void)
{
uint32 mode;

for (mode = 0; mode <= MODE_U; mode++) {
    jit_active = &jit_banks[mode];
#if defined (__aarch64__)
    jit_st.ram = M;
    jit_st.dmini = &d_mini_tlb;
    jit_st.nlu = &dtlb_nlu;
    jit_st.abox14 = &ev4_state.abox_ipr_raw[14];
    jit_st.lock = &lock_flag;
#endif
    jit_ep_valid = FALSE;
    jit_ndirty = JIT_NROWS + 1;
    jit_rows_flush ();
    }
jit_active = jit_banks;
jit_ep_ok = FALSE;
}

/* Record a newly usable row once per epoch. Replacing a colliding
   mapping does not require invalidating unrelated rows. */
static inline void jit_track_row (uint32 ri)
{
JIT_ROW *row = &jit_ctx.row[ri];

if (row->rtag == M64 && row->wtag == M64) {
    if (jit_ndirty == JIT_NROWS)
        jit_rows_flush ();
    jit_dirty[jit_ndirty++] = (uint8) ri;
    }
}

static inline t_bool jit_legacy_rows_allowed (void)
{
return ((cpu_model == ALPHA_MODEL_MIKASA_4_266) || (cpu_model == ALPHA_PLATFORM_M300X)) &&
    (d_mini_tlb.asn == 0) && (d_mini_tlb.idx == 0) && (d_mini_tlb.gh_mask == 0);
}

/* The epoch now, and whether it is the one the rows were made in. */

static void jit_epoch_now (JIT_EPOCH *e, uint32 spage, uint32 racc, uint32 wacc)
{
t_uint64 qlo = 0, qhi = 0;

e->dcok = es40_fast || jit_legacy_rows_allowed ();
e->qgen = 0;
if (!e->dcok)
    e->qmode = 0;
else if (es40_fast || cpu_model == ALPHA_PLATFORM_M300X) /* no store hooks */
    e->qmode = 1;
else e->qmode = mikasa_store_quiet_state (spage, &qlo, &qhi, &e->qgen);
e->qlo = qlo;
e->qhi = qhi;
e->gen = dtlb_gen;
e->asn = dtlb_asn;
e->spage = spage;
e->racc = racc;
e->wacc = wacc;
e->m = (const void *) M;
e->msz = (t_uint64) MEMSIZE;
}

/* Check the live legacy state without rebuilding the epoch on a hit. */
static t_bool jit_legacy_epoch_matches (uint32 spage)
{
if (!jit_ep_valid || jit_ep.gen != dtlb_gen || jit_ep.asn != dtlb_asn ||
    jit_ep.spage != spage ||
    jit_ep.m != M || jit_ep.msz != MEMSIZE || jit_ep.dcok != jit_legacy_rows_allowed ())
    return FALSE;
if (!jit_ep.dcok)
    return jit_ep.qmode == 0;
if (cpu_model == ALPHA_PLATFORM_M300X)
    return jit_ep.qmode == 1;
return mikasa_store_quiet_matches (spage, jit_ep.qmode,
    jit_ep.qlo, jit_ep.qhi, jit_ep.qgen);
}

/* An EV4 mode change can leave valid mappings in the DTB. Retain
   previously checked accesses only where the saved PTE permits them
   in the new mode. Adding an access always requires a checked refill. */
static void jit_rows_restrict (uint32 racc, uint32 wacc)
{
uint32 i, kept = 0;

for (i = 0; i < jit_ndirty; i++) {
    uint32 ri = jit_dirty[i];
    JIT_ROW *row = &jit_ctx.row[ri];
    uint32 pte = row->mini[3];

    if (racc & ~pte)
        row->rtag = M64;
    if (wacc & ~pte)
        row->wtag = M64;
    if (row->rtag != M64 || row->wtag != M64)
        jit_dirty[kept++] = (uint8) ri;
    }
jit_ndirty = kept;
}

/* Called before the fast loop enters translated code. */

static void jit_epoch_check (uint32 spage, uint32 racc, uint32 wacc)
{
JIT_EPOCH e;

JIT_STAT (jit_st_ep[0]++);
/* Short PAL runs often resume after a single IPR access. EV6 has no
   store hooks, and its DTB generation covers both ASNs and VA width.
   Changes to the model or backing RAM reset the translation cache. */
if (es40_fast) {
    if (jit_ep_valid && jit_ep.gen == dtlb_gen && jit_ep.racc == racc &&
        jit_ep.wacc == wacc && jit_ep.spage == spage)
        return;
    }
else if (jit_legacy_epoch_matches (spage)) {
    if (jit_ep.racc != racc || jit_ep.wacc != wacc) {
        jit_rows_restrict (racc, wacc);
        jit_ep.racc = racc;
        jit_ep.wacc = wacc;
        }
    return;
    }
jit_epoch_now (&e, spage, racc, wacc);
#if defined (ALPHA_JIT_STATS)
jit_st_ep[1]++;
if (!jit_ep_valid) jit_st_ep[2]++;
else {
    if (jit_ep.gen != e.gen) jit_st_ep[3]++;
    if (jit_ep.asn != e.asn) jit_st_ep[4]++;
    if (jit_ep.spage != e.spage) jit_st_ep[5]++;
    if ((jit_ep.racc != e.racc) || (jit_ep.wacc != e.wacc)) jit_st_ep[6]++;
    if (jit_ep.dcok != e.dcok) jit_st_ep[7]++;
    if (jit_ep.qmode != e.qmode) jit_st_ep[8]++;
    if (jit_ep.qgen != e.qgen) jit_st_ep[9]++;
    if ((jit_ep.qlo != e.qlo) || (jit_ep.qhi != e.qhi)) jit_st_ep[10]++;
    if ((jit_ep.m != e.m) || (jit_ep.msz != e.msz)) jit_st_ep[11]++;
    }
#endif
jit_rows_flush ();
jit_ep = e;
jit_ep_valid = TRUE;
jit_dc_ok = e.dcok;
}

/* Did something change the epoch since jit_epoch_check?  (The access rights
   and the superpage enables are compared by jit_store itself.) */

static t_bool jit_epoch_changed (void)
{
return !jit_legacy_epoch_matches (jit_ep.spage);
}

/* Drop all translations (called by fdec_free_all). */

static void jit_reset (void)
{
uint32 i;

memset (jit_ev6_fetch, 0, sizeof (jit_ev6_fetch));
memset (jit_legacy_fetch, 0, sizeof (jit_legacy_fetch));
memset (jit_pal_loop, 0, sizeof (jit_pal_loop));
for (i = 0; i < jit_ntab; i++) {
    free (jit_tab[i]);
    jit_tab[i] = NULL;
    }
if (jit_code != NULL) {
    jit_st_bytes += (t_uint64) (jit_hot - (jit_code + JIT_SHARED_SIZE));
    jit_st_cbytes += (t_uint64) (jit_cold - (jit_code + JIT_CODE_SIZE - JIT_COLD_SIZE));
    jit_hot = jit_code + JIT_SHARED_SIZE;
    jit_cold = jit_code + JIT_CODE_SIZE - JIT_COLD_SIZE;
    }
jit_st_flush++;
jit_data_ptr = jit_data;
jit_flush_pending = FALSE;
jit_rows_reset ();
}

/* A row for the page of ea, after fast_dpa_mapped found its translation
   (the data mini TLB has it).  The row says what dtlb_peek finds, only if
   that agrees with the mini TLB. */

static void jit_legacy_row_fill (t_uint64 ea)
{
uint32 vpn = VA_GETVPN (ea), pte, pfn, idx, ri = (uint32) ((ea >> VA_N_OFF) & (JIT_NROWS - 1));
t_uint64 pa_page;
JIT_ROW *r = &jit_ctx.row[ri];

if (!jit_dc_ok || !jit_ep_valid || (jit_ep.gen != dtlb_gen) ||
    (jit_ep.asn != dtlb_asn))
    return;
if ((d_mini_tlb.tag != vpn) || (d_mini_tlb.gh_mask != 0))
    return;
if (!dtlb_peek (vpn, &pte, &pfn, &idx) || (pte != d_mini_tlb.pte) ||
    (pfn != d_mini_tlb.pfn))
    return;
pa_page = ((t_uint64) pfn) << VA_N_OFF;
if (!ADDR_IS_MEM (pa_page + VA_M_OFF))                  /* all of it memory? */
    return;
jit_track_row (ri);
r->rtag = (((jit_ep.racc & ~pte) == 0) && (jit_flags & JF_LD))?
    (ea >> VA_N_OFF): ~((t_uint64) 0);
r->wtag = (((jit_ep.wacc & ~pte) == 0) && (jit_ep.qmode != 0) && (jit_flags & JF_ST) &&
    ((cpu_model == ALPHA_PLATFORM_M300X) ||
    mikasa_store_page_quiet (jit_ep.qmode, pa_page, jit_ep.qlo, jit_ep.qhi)))?
    (ea >> VA_N_OFF): ~((t_uint64) 0);
r->bias = (t_uint64) (uintptr_t) M + pa_page - (ea & ~((t_uint64) VA_M_OFF));
r->idx = idx;
r->mini[0] = vpn;                                       /* tag; asn, idx, gh_mask: 0 */
r->mini[1] = 0;
r->mini[2] = pfn;
r->mini[3] = pte;
JIT_STAT (jit_st_cold[2]++);
}

/* Helpers called by the translated code: the fast loop handlers' work. */

static void jit_opr (uint32 w)                          /* FAST_OPR */
{
uint32 rc = I_GETRC (w);
t_uint64 rbv = (w & I_ILIT)? I_GETLIT8 (w): R[I_GETRB (w)];

JIT_STAT (jit_st_opr[(I_GETOP (w) == OP_IALU)? 0: (I_GETOP (w) == OP_ILOG)? 1: 2][I_GETIFNC (w) & 127]++);
switch (I_GETOP (w)) {
    case OP_IALU:
        R[rc] = alpha_op_ialu (w, R[I_GETRA (w)], rbv, R[rc]) & M64;
        break;
    case OP_ILOG:
        R[rc] = alpha_op_ilog (w, R[I_GETRA (w)], rbv, R[rc]) & M64;
        break;
    default:
        R[rc] = alpha_op_ishft (w, R[I_GETRA (w)], rbv, R[rc]) & M64;
        break;
    }
}

#if defined (ALPHA_JIT_STATS)
static void jit_ld_why (t_uint64 va)                    /* why fast_dpa_mapped said no */
{
uint32 vpn = VA_GETVPN (va), sx = VA_GETSEXT (va), pte, pfn, idx;
DTLB_VCACHE *c = &dvc[vpn & (DVC_SIZE - 1)];

/* The legacy DTLB and mini TLB cannot explain an EV6 fallback. */
if (es40_fast)
    jit_st_ldf[7]++;
else if ((sx != 0) && (sx != VA_M_SEXT))
    jit_st_ldf[1]++;
else if (((dtlb_spage & SPEN_43) && (VPN_GETSP43 (vpn) == 2)) ||
    ((dtlb_spage & SPEN_32) && (VPN_GETSP32 (vpn) == 0x1FFE)))
    jit_st_ldf[2]++;
else if ((vpn != d_mini_tlb.tag) &&
    ((c->gen != dtlb_gen) || (c->vpn != vpn) || (c->asn != dtlb_asn))) {
    if (dtlb_peek (vpn, &pte, &pfn, &idx))
        jit_st_ldf[4]++;
    else jit_st_ldf[3]++;
    }
else if (cm_racc & ~((d_mini_tlb.tag == vpn)? d_mini_tlb.pte: c->pte))
    jit_st_ldf[5]++;
else jit_st_ldf[6]++;
}
#endif

/* fast_dpa_mapped, and when only the data search cache lacks the page (the
   DTLB has it, the access is allowed) the search that the main loop would
   make, then fast_dpa_mapped again: the page is the mini TLB page.  The run
   goes on where it would have left only to let the main loop search. */

static t_bool jit_dpa (t_uint64 ea, uint32 acc, t_uint64 *pa)
{
uint32 vpn, sx;

if (es40_fast) {
    t_uint64 page = ea >> VA_N_OFF;
    uint32 ri = (uint32) page & (JIT_NROWS - 1), rights;
    JIT_ROW *row = &jit_ctx.row[ri];

    if (!ev6_ram_page (ea, acc, pa, &rights))
        return FALSE;
    jit_track_row (ri);
    row->rtag = !(cm_racc & ~rights) && (jit_flags & JF_LD) ? page : M64;
    row->wtag = !(cm_wacc & ~rights) && (jit_flags & JF_ST) ? page : M64;
    row->bias = (t_uint64) (uintptr_t) M + *pa - ea;
    JIT_STAT (jit_st_cold[2]++);
    return TRUE;
    }
if (fast_dpa_mapped (ea, acc, dtlb_spage, pa)) {
    jit_legacy_row_fill (ea);
    return TRUE;
    }
vpn = VA_GETVPN (ea);
sx = VA_GETSEXT (ea);
if ((vpn == d_mini_tlb.tag) ||                          /* access, not memory */
    ((sx != 0) && (sx != VA_M_SEXT)) ||
    ((dtlb_spage & SPEN_43) && (VPN_GETSP43 (vpn) == 2)) ||
    ((dtlb_spage & SPEN_32) && (VPN_GETSP32 (vpn) == 0x1FFE)) ||
    !dtlb_jit_refill (vpn, acc))
    return FALSE;
if (!fast_dpa_mapped (ea, acc, dtlb_spage, pa))
    return FALSE;
jit_legacy_row_fill (ea);
return TRUE;
}

#if defined (__x86_64__)
/* Resolve a group address only when the entire page is RAM. */
static uint8 *jit_ram_address (t_uint64 ea, uint32 store)
{
t_uint64 pa;

if (!jit_dpa (ea, store ? cm_wacc : cm_racc, &pa))
    return NULL;
if (!es40_fast && (store || !ADDR_IS_MEM (pa | VA_M_OFF)))
    return NULL;
return (uint8 *) M + pa;
}

#endif

static uint32 jit_ldq_u (t_uint64 ea, uint32 ra)        /* fast_ldq_u */
{
t_uint64 pa;

ea = (ea & M64) & ~7;
if (!jit_dpa (ea, cm_racc, &pa)) {
    JIT_STAT (jit_ld_why (ea));
    return 0;
    }
R[ra] = M[pa >> 3];
JIT_STAT (jit_st_cold[0]++);
return 1;
}

static uint32 jit_ldl (t_uint64 ea, uint32 ra)          /* fast_ldl */
{
t_uint64 pa, dat;

ea = ea & M64;
if (ea & 3) {
    JIT_STAT (jit_st_ldf[0]++);
    return 0;
    }
if (!jit_dpa (ea, cm_racc, &pa)) {
    JIT_STAT (jit_ld_why (ea));
    return 0;
    }
dat = (pa & 4)? ((M[pa >> 3] >> 32) & M32): (M[pa >> 3] & M32);
R[ra] = SEXT_L_Q (dat);
JIT_STAT (jit_st_cold[0]++);
return 1;
}

static uint32 jit_ldq (t_uint64 ea, uint32 ra)          /* fast_ldq */
{
t_uint64 pa;

ea = ea & M64;
if (ea & 7) {
    JIT_STAT (jit_st_ldf[0]++);
    return 0;
    }
if (!jit_dpa (ea, cm_racc, &pa)) {
    JIT_STAT (jit_ld_why (ea));
    return 0;
    }
R[ra] = M[pa >> 3];
JIT_STAT (jit_st_cold[0]++);
return 1;
}

/* EV6 byte and word accesses use the same permission checks as longwords.
   Leave device references and unaligned words to the interpreter. */
static uint32 jit_bwx (t_uint64 ea, uint32 w)
{
uint32 op = I_GETOP (w), ra = I_GETRA (w);
t_bool store = op == OP_STB || op == OP_STW;
t_bool word = op == OP_LDWU || op == OP_STW;
t_uint64 pa, mask = word ? M16 : M8;
uint32 shift;

if ((word && (ea & 1)) || !jit_dpa (ea, store ? cm_wacc : cm_racc, &pa))
    return 0;
shift = (uint32) (pa & 7) * 8;
if (store)
    M[pa >> 3] = (M[pa >> 3] & ~(mask << shift)) | ((R[ra] & mask) << shift);
else R[ra] = (M[pa >> 3] >> shift) & mask;
JIT_STAT (jit_st_cold[store ? 1 : 0]++);
return 1;
}

/* Stores (fast_stl, fast_stq, fast_stq_u): n instructions of the run are
   done with this one, rem is the event counter of the chain (r12) before
   them, off is the page offset after it, w its word.  The state is written
   out as FAST_SYNC_OUT would (from the state when the chain started plus the
   instructions run) and mikasa_mem_write is called.  Returns 0 if the store
   cannot be done here (nothing done: the main loop runs it), 1 if the run
   can go on, 2 if it must leave as fast_store_done does: the call changed
   the state, or the fast loop conditions no longer hold. */

static uint32 jit_store (t_uint64 pa, t_uint64 dat, uint32 lnt, uint32 n,
    uint32 off, uint32 w, uint32 rem)
{
t_uint64 k = (t_uint64) ((int32) (jit_st.fint0 - (int32) rem)) + n;
t_uint64 pc = (jit_st.pcbase + off) & M64;
int32 si = jit_st.fint0 - (int32) k;
t_uint64 pcc = jit_st.pcc0 + k * jit_st.pccadd;

/* Only Mikasa has a store hook. Like an inline EV6 store, a completed
   EV6 RAM refill cannot change the event budget or translation state. */
if (es40_fast)
    return 1;
PC = pc;                                                /* FAST_SYNC_OUT */
sim_interval = si;
alpha_pcc_fx.q = pcc;
ir = w;
MEM_WRITE_HOOK (pa, dat, lnt);
if ((PC != pc) || (sim_interval != si) || (alpha_pcc_fx.q != pcc) ||
    (ir != w) || (alpha_pcc_add != jit_st.pccadd) ||
    pal_mode || (intr_summ != 0) || (trap_summ != 0) ||
    !FAST_MMU_OK || !dmapen ||
    (ifc_fast_vpage != jit_st.vpage) ||
    ((const uint8 *) ifc_fast_mem != jit_st.fmem) ||
    (dtlb_spage != jit_st.spage) || (cm_racc != jit_st.racc) ||
    (cm_wacc != jit_st.wacc) || jit_epoch_changed ()) {
    jit_ep_ok = FALSE;
    return 2;
    }
return 1;
}

static uint32 jit_stl (t_uint64 ea, uint32 ra, uint32 n, uint32 off,
    uint32 w, uint32 rem)
{
t_uint64 pa, dat;

ea = ea & M64;
if ((ea & 3) || !jit_dpa (ea, cm_wacc, &pa))
    return 0;
dat = R[ra] & M32;
if (pa & 4) M[pa >> 3] = (M[pa >> 3] & M32) | (dat << 32);
else M[pa >> 3] = (M[pa >> 3] & ~((t_uint64) M32)) | dat;
JIT_STAT (jit_st_cold[1]++);
return jit_store (pa, dat, L_LONG, n, off, w, rem);
}

static uint32 jit_stq (t_uint64 ea, uint32 ra, uint32 n, uint32 off,
    uint32 w, uint32 rem)
{
t_uint64 pa, dat;

ea = ea & M64;
if ((ea & 7) || !jit_dpa (ea, cm_wacc, &pa))
    return 0;
dat = R[ra];
M[pa >> 3] = dat;
JIT_STAT (jit_st_cold[1]++);
return jit_store (pa, dat, L_QUAD, n, off, w, rem);
}

static uint32 jit_stq_u (t_uint64 ea, uint32 ra, uint32 n, uint32 off,
    uint32 w, uint32 rem)
{
t_uint64 pa, dat;

ea = (ea & M64) & ~7;
if (!jit_dpa (ea, cm_wacc, &pa))
    return 0;
dat = R[ra];
M[pa >> 3] = dat;
JIT_STAT (jit_st_cold[1]++);
return jit_store (pa, dat, L_QUAD, n, off, w, rem);
}

/* LDL_L, LDQ_L: as jit_ldl, jit_ldq, and set the lock flag. */

static uint32 jit_ldl_l (t_uint64 ea, uint32 ra)
{
if (!jit_ldl (ea, ra))
    return 0;
lock_flag = 1;
return 1;
}

static uint32 jit_ldq_l (t_uint64 ea, uint32 ra)
{
if (!jit_ldq (ea, ra))
    return 0;
lock_flag = 1;
return 1;
}

/* STL_C, STQ_C: as the stores if the lock flag is set (then Ra = 1), else
   only Ra = 0; the lock flag is cleared.  Returns as jit_stl. */

static uint32 jit_stl_c (t_uint64 ea, uint32 ra, uint32 n, uint32 off,
    uint32 w, uint32 rem)
{
uint32 r;

if (lock_flag) {
    if ((r = jit_stl (ea, ra, n, off, w, rem)) == 0)
        return 0;
    if (ra != 31)
        R[ra] = 1;
    }
else {
    R[ra] = 0;
    r = 1;
    }
lock_flag = 0;
return r;
}

static uint32 jit_stq_c (t_uint64 ea, uint32 ra, uint32 n, uint32 off,
    uint32 w, uint32 rem)
{
uint32 r;

if (lock_flag) {
    if ((r = jit_stq (ea, ra, n, off, w, rem)) == 0)
        return 0;
    if (ra != 31)
        R[ra] = 1;
    }
else {
    R[ra] = 0;
    r = 1;
    }
lock_flag = 0;
return r;
}

/* A taken branch or a jump leaves the page (what the fast loop does at
   fast_newpage, then at the target).  The run at the target, if there is
   one, goes on from here without leaving the translated code: the page
   change is made as fast_newpage makes it (the same ReadI_page, so the
   ITLB, the mini TLB and the fetch cache are as the fast loop leaves them)
   and jit_st has the new page.  The helpers return the entry of the run
   and the new fmem, or NULL with nothing done but what ReadI_page did (it
   is not done again by the fast loop) and the translated code leaves.  rem
   is r12, the events left after the instruction. */

typedef struct {
    const uint8         *entry;
    const uint8         *fmem;
    } JIT_XRET;

/* AArch64 also needs the destination table for same-page branches.
   Keep the page already selected by the fetch instead of looking it up
   a second time from the physical address. */
static inline JIT_XRET jit_xfer_entry (const uint8 *entry, const uint8 *fmem,
    const JIT_PAGE *page)
{
JIT_XRET nx = { entry, fmem };

#if defined (__aarch64__)
jit_st.table = page->ent;
#else
(void) page;
#endif
return nx;
}

static t_bool jit_np_pre = FALSE;                       /* the fetch jit_xfer did */
static uint32 jit_np_ir = 0;                            /* for fast_newpage */

static JIT_XRET jit_xfer_lookup (t_uint64 target, uint32 rem)
{
JIT_XRET nx = { NULL, NULL };
int32 fint = (int32) rem;
const uint8 *nmem;
uintptr_t noff;
uint32 ppn, np_ir;
JIT_PAGE *pg;
const uint8 *ent;
t_bool legacy_hit = FALSE;

if (IFC_HIT (target) && (ifc.mem != NULL)) {
    JIT_STAT (jit_st_xf[4]++);
    }
else if (!es40_fast && itlb_xfer_page (target)) {
    legacy_hit = TRUE;
    JIT_STAT (jit_st_xf[5]++);
    }
else {
    t_uint64 k = (t_uint64) (uint32) (jit_st.fint0 - fint);

    t_uint64 gen = itlb_gen;

    PC = target;                                        /* as fast_newpage, for an exception */
    sim_interval = fint - 1;
    alpha_pcc_fx.q = jit_st.pcc0 + k * jit_st.pccadd + jit_st.pccadd;
    ir = jit_st.ir;
    if (!ReadI_page (target, &np_ir)) {                 /* not for the fast loop */
        jit_np_pre = TRUE;
        jit_np_ir = np_ir;
        JIT_STAT (jit_st_xf[1]++);
        return nx;
        }
    /* A full ITLB search also selects a new mini TLB entry and NLU.
       A mini TLB hit alone does not establish a replacement index. */
    legacy_hit = (ifc.kind == TRANS_I_TLB && gen != itlb_gen);
    JIT_STAT (jit_st_xf[6]++);
    }
nmem = (const uint8 *) ifc.mem;
noff = (uintptr_t) nmem - (uintptr_t) M;
if (((uintptr_t) nmem < (uintptr_t) M) || (noff & VA_M_OFF) ||
    ((noff >> VA_N_OFF) >= fdec_ntab) || (jit_ntab != fdec_ntab)) {
    JIT_STAT (jit_st_xf[3]++);
    return nx;
    }
ppn = (uint32) (noff >> VA_N_OFF);
pg = jit_tab[ppn];
if (legacy_hit) {
    JIT_LEGACY_FETCH *cache = &jit_legacy_fetch[ifc.vpage & (JIT_LEGACY_PAGES - 1)];

    cache->cgen = itlb_cgen;
    cache->vpage = ifc.vpage;
    cache->pbase = ifc.pbase;
    cache->mem = ifc.mem;
    cache->page = pg;
    cache->cm = ifc.cm;
    cache->eacc = ifc.eacc;
    cache->spage = ifc.spage;
    cache->pte = i_mini_tlb.pte;
    cache->pfn = i_mini_tlb.pfn;
    cache->idx = itlb_xfer_index (i_mini_tlb.tag);
    }
if (pg == NULL || fdec_tab[ppn] == NULL ||
    (ent = pg->ent[(((uint32) target) & (VA_M_OFF & ~3)) >> 2]) == NULL) {
    JIT_STAT (jit_st_xf[2]++);
    return nx;
    }
if (es40_fast) {
    JIT_EV6_FETCH *cache = &jit_ev6_fetch[ifc.vpage & (JIT_EV6_PAGES - 1)];

    /* Install only on a successful transfer. A miss at a colliding
       page must leave the current chain's fetch entry intact. */
    cache->fetch = ifc;
    cache->page = pg;
    }
else {
    ifc_fast_mem = ifc.mem;
    ifc_fast_vpage = ifc.vpage;
    jit_st.pclow = target & 3;
    jit_st.vpage = ifc.vpage;
    jit_st.fmem = nmem;
    }
return jit_xfer_entry (ent, nmem, pg);
}

static inline JIT_XRET jit_xfer_chain (t_uint64 target, JIT_XRET nx)
{
jit_st.pcbase = target & ~((t_uint64) (VA_M_OFF & ~3));
jit_st.pclink = target & ~(t_uint64) VA_M_OFF;
jit_st.moved = 1;
JIT_STAT (jit_st_xf[0]++);
return nx;
}

/* Keep the full translation call out of both hit paths. Save the
   destination of an indirect jump when translation ends the chain. */
static __attribute__ ((noinline)) JIT_XRET jit_xfer_slow (t_uint64 target,
    uint32 rem, t_bool absolute)
{
JIT_XRET nx = jit_xfer_lookup (target, rem);

if (nx.entry != NULL)
    return jit_xfer_chain (target, nx);
if (absolute)
    jit_st.abs = target;
return nx;
}

/* EV6 transfers within a chain need only the new code base and the entry
   point. The page cannot be remapped within a chain. Publish the final
   fetch page once on return to the interpreter. */
static inline __attribute__ ((always_inline)) JIT_XRET jit_xfer_impl (t_uint64 target,
    uint32 rem, t_bool absolute, t_bool ev6)
{
JIT_XRET nx = { NULL, NULL };

/* PAL instruction addresses are physical. A page crossing must never
   populate or use a virtual instruction cache entry. */
if (((int32) rem <= 0) || pal_mode || (!ev6 && !m300x_fast && !mikasa_boot_fetch_plain) || jit_flush_pending) {
    JIT_STAT (jit_st_xf[3]++);
    goto miss;
    }
if (ev6) {
    t_uint64 page = target >> VA_N_OFF;
    JIT_EV6_FETCH *cache = &jit_ev6_fetch[page & (JIT_EV6_PAGES - 1)];

    if (cache->fetch.gen == itlb_gen && cache->fetch.vpage == page &&
        cache->fetch.cm == itlb_cm) {
        JIT_STAT (jit_st_xf[5]++);
        nx.entry = cache->page->ent[(((uint32) target) & (VA_M_OFF & ~3)) >> 2];
        if (nx.entry == NULL) {
            ifc = cache->fetch;
            IFC_FAST_INVALIDATE ();
            JIT_STAT (jit_st_xf[2]++);
            goto miss;
            }
        return jit_xfer_chain (target, jit_xfer_entry (nx.entry,
            (const uint8 *) cache->fetch.mem, cache->page));
        }
    }
else {
    t_uint64 page = target >> VA_N_OFF;
    uint32 vpn = VA_GETVPN (target);
    JIT_LEGACY_FETCH *cache = &jit_legacy_fetch[page & (JIT_LEGACY_PAGES - 1)];

    /* A validated ITLB hit survives replacement of the mini TLB. Replay
       the search's mini TLB and NLU update only when it would search again. */
    if (cache->cgen == itlb_cgen && cache->vpage == page &&
        cache->cm == itlb_cm && cache->eacc == cm_eacc &&
        cache->spage == itlb_spage && vpn != i_mini_tlb.tag) {
        JIT_PAGE *pg = cache->page;

        if (pg == NULL)                                 /* may have been allocated since the lookup */
            cache->page = pg = jit_tab[cache->pbase >> VA_N_OFF];
        if (pg != NULL)
            nx.entry = pg->ent[(((uint32) target) & (VA_M_OFF & ~3)) >> 2];

        /* The fetch is valid even when there is no native block. Publish
           it once so the fast loop can resume at the target. */
        JIT_STAT (jit_st_xf[5]++);
        ifc.vpage = page;
        ifc.pbase = cache->pbase;
        ifc.mem = cache->mem;
        ifc.gen = itlb_select_xfer (vpn, cache->pte, cache->pfn, cache->idx);
        ifc.cm = cache->cm;
        ifc.eacc = cache->eacc;
        ifc.spage = cache->spage;
        ifc.tag = vpn;
        ifc.kind = TRANS_I_TLB;
        if (nx.entry == NULL) {
            IFC_FAST_INVALIDATE ();
            JIT_STAT (jit_st_xf[2]++);
            goto miss;
            }
        ifc_fast_mem = cache->mem;
        ifc_fast_vpage = page;
        jit_st.pclow = target & 3;
        jit_st.vpage = page;
        jit_st.fmem = (const uint8 *) cache->mem;
        return jit_xfer_chain (target, jit_xfer_entry (nx.entry, jit_st.fmem, pg));
        }
    }
return jit_xfer_slow (target, rem, absolute);
miss:
if (absolute)
    jit_st.abs = target;
return nx;
}

#if defined (__x86_64__)
static JIT_XRET jit_xfer_far (uint32 off, int32 rel, uint32 rem)
{
return jit_xfer_impl ((jit_st.pcbase + off + (t_uint64) (t_int64) rel) & M64, rem, FALSE, FALSE);
}

static JIT_XRET jit_ev6_xfer_far (uint32 off, int32 rel, uint32 rem)
{
return jit_xfer_impl ((jit_st.pcbase + off + (t_uint64) (t_int64) rel) & M64, rem, FALSE, TRUE);
}
#endif

static JIT_XRET jit_xfer_abs (t_uint64 target, uint32 rem)
{
return jit_xfer_impl (target, rem, TRUE, FALSE);
}

static JIT_XRET jit_ev6_xfer_abs (t_uint64 target, uint32 rem)
{
return jit_xfer_impl (target, rem, TRUE, TRUE);
}

/* Operate functions from FAST_*_FNCS and non-trapping multiplies. */

static t_bool jit_opr_ok (uint32 op, uint32 fnc)
{
static const uint8 ialu[] = { 0x00, 0x02, 0x09, 0x0B, 0x0F, 0x12, 0x1B,
    0x1D, 0x20, 0x22, 0x29, 0x2B, 0x2D, 0x32, 0x3B, 0x3D, 0x4D, 0x6D };
static const uint8 ilog[] = { 0x00, 0x08, 0x14, 0x16, 0x20, 0x24, 0x26,
    0x28, 0x40, 0x44, 0x46, 0x48, 0x61, 0x64, 0x66, 0x6C };
static const uint8 ishft[] = { 0x02, 0x06, 0x0B, 0x12, 0x16, 0x1B, 0x22,
    0x26, 0x2B, 0x30, 0x31, 0x32, 0x34, 0x36, 0x39, 0x3B, 0x3C, 0x52,
    0x57, 0x5A, 0x62, 0x67, 0x6A, 0x72, 0x77, 0x7A };
const uint8 *t;
size_t i, n;

if (op == OP_IMUL)
    return fnc == 0x00 || fnc == 0x20 || fnc == 0x30;
if (op == OP_IALU) t = ialu, n = sizeof (ialu);
else if (op == OP_ILOG) t = ilog, n = sizeof (ilog);
else t = ishft, n = sizeof (ishft);
for (i = 0; i < n; i++) {
    if (t[i] == fnc)
        return TRUE;
    }
return FALSE;
}

extern t_uint64 ev5_paltemp[PALTEMP_SIZE];

/* Can the translator take instruction w (as the fast loop would run it)? */

static t_bool jit_can (uint32 w)
{
uint32 op = I_GETOP (w);

switch (op) {
    case OP_PAL19: case OP_PAL1D:
        /* PAL_TEMP alone has no IPR side effects. A single MTPR can
           also select Ibox or Abox registers, so require an exact bank. */
        return pal_mode && m300x_fast && (w & 0xE0) == 0x80;
    case OP_PAL1B: case OP_PAL1F:
        if (!pal_mode)
            return FALSE;
        if (es40_fast)
            return !(w & 0xE000);
        if (cpu_model == ALPHA_PLATFORM_M300X)
            return (w & 0xE000) == 0x8000;               /* EV4 physical, unlocked */
        return mikasa_mmu_fast && op == OP_PAL1B &&
            !(w & (HW_LD_V | HW_LD_ALT | HW_LD_WCH | HW_LD_PTE | HW_LD_LCK));
    case OP_IMUL:                                       /* /V variants may trap */
        return jit_opr_ok (op, I_GETIFNC (w));
    case OP_IALU: case OP_ILOG: case OP_ISHFT:
        return jit_opr_ok (op, I_GETIFNC (w));
    case OP_LDA: case OP_LDAH: case OP_LDQ_U: case OP_LDL: case OP_LDQ:
        return TRUE;
    case OP_LDBU: case OP_LDWU: case OP_STB: case OP_STW:
        return es40_fast && (arch_mask & AMASK_BWX);
    case OP_BLBC: return !vms_idle_blbc (w);
    case OP_BEQ:  return !alpha_idle_beq (w);
    case OP_BLT: case OP_BLE:
    case OP_BLBS: return w != VMS_IDLE_BLBS;
    case OP_BGE: case OP_BGT:
        return TRUE;
    case OP_BNE:                                        /* not the idle ones */
        return !vms_idle_mask_branch (w);
    case OP_STL: case OP_STQ: case OP_STQ_U: case OP_JMP:
        return TRUE;
    case OP_BR: case OP_BSR:                            /* not the idle one */
        return !vms_idle_hook_branch (w);
    case OP_LDL_L: case OP_LDQ_L: case OP_STL_C: case OP_STQ_C:
        return TRUE;                                    /* as the main loop */
    case OP_MISC:                                       /* the barriers: NOPs */
        switch (I_GETMDSP (w)) {
        case 0x0000: case 0x0400: case 0x4000:          /* TRAPB, EXCB, MB */
        case 0x4400: case 0x8000: case 0xA000:          /* WMB, FETCH, FETCH_M */
            return TRUE;
        default:
            return FALSE;
            }
    default:
        return FALSE;
    }
}

/* Last instruction of a run: the next one is not reached in line. */

static t_bool jit_last (uint32 w)
{
switch (I_GETOP (w)) {
    case OP_JMP: case OP_BR: case OP_BSR:
        return TRUE;
    default:
        return FALSE;
    }
}

/* Stores: the words after one may have been written by it. */

static t_bool jit_isstore (uint32 w)
{
switch (I_GETOP (w)) {
    case OP_PAL1F:
    case OP_STB: case OP_STW:
    case OP_STL: case OP_STQ: case OP_STQ_U:
    case OP_STL_C: case OP_STQ_C:
        return TRUE;
    default:
        return FALSE;
    }
}

#if defined (__x86_64__)
/* Buffers, once.  The globals the translated code reaches from r14 must be
   within a signed 32 bit displacement of d_mini_tlb. */

static t_bool jit_disp (const void *a, int32 *d)
{
intptr_t x = (intptr_t) a - (intptr_t) &d_mini_tlb;

if ((x < -((intptr_t) 0x40000000)) || (x > ((intptr_t) 0x40000000)))
    return FALSE;
*d = (int32) x;
return TRUE;
}

#define JB1(a)          x1 (a)
#define JB2(a,b)        (x1 (a), x1 (b))
#define JB3(a,b,c)      (x1 (a), x1 (b), x1 (c))
#define JB4(a,b,c,d)    (x1 (a), x1 (b), x1 (c), x1 (d))

/* The code every run shares: the entry from C (rbx = R + 128, rbp = fmem,
   r12 = events left, r14 = &d_mini_tlb, r15 = the data cache rows, the
   run's chain entry in rcx), the exits (eax = why, esi = page offset; r12
   and esi go to jit_st), the PC queue push (edi = page offset of the
   branch; clobbers ecx, rsi; also sets ir to the word there) and the legacy
   mini TLB refill routine. */

static unsigned char *jit_xw[8];                        /* exits by reason */
static unsigned char *jit_refill = NULL;                /* mini TLB refill */

/* The data mini TLB refill and replacement pointer rule of
   fast_dpa_mapped on a mini TLB miss that the data search cache answers
   (the row has what the search cache would have).  In: rcx = row offset;
   out: nothing changed but the mini TLB and dtlb_nlu; clobbers esi, xmm0. */

static void jit_emit_refill (void)
{
unsigned char *a, *b, *c;

jit_refill = jp;
x_op2_m (0, 0x10, 0, X_R15, X_RCX, 0, 32);              /* movups xmm0, [row + 32] */
x_op2_m (0, 0x11, 0, X_R14, X_NOIDX, 0, 0);             /* movups [d_mini_tlb], xmm0 */
x_op_m (0, 0x8B, X_RSI, X_R15, X_RCX, 0, 24);           /* esi = TLB entry */
x_op_m (0, 0x3B, X_RSI, X_R14, X_NOIDX, 0, jd_nlu);     /* cmp esi, dtlb_nlu */
a = x_jcc8 (XC_NE);
x_rex (0, 0, X_NOIDX, X_R14, 0);                        /* test dword [raw14], RR */
x1 (0xF7);
x_mem (0, X_R14, X_NOIDX, 0, jd_raw14);
x4 (EV4_ABOX_DTB_RR);
b = x_jcc8 (XC_NE);
x_alu_ri (0, XA_ADD, X_RSI, 1);                         /* (idx + 1) % DTLB_SIZE */
x_alu_ri (0, XA_CMP, X_RSI, DTLB_SIZE);
c = x_jcc8 (XC_NE);
x_rr (0, 0x31, X_RSI, X_RSI);
x_patch8 (c, jp);
x_op_m (0, 0x89, X_RSI, X_R14, X_NOIDX, 0, jd_nlu);     /* dtlb_nlu = esi */
x_patch8 (a, jp);
x_patch8 (b, jp);
x_ret ();
}

static void jit_emit_shared (void)
{
uint32 i;

jit_slot[SL_RAM_ADDRESS] = (void *) jit_ram_address;
jit_slot[SL_BWX] = (void *) jit_bwx;
jit_slot[SL_OPR] = (void *) jit_opr;
jit_slot[SL_LDQ_U] = (void *) jit_ldq_u;
jit_slot[SL_LDL] = (void *) jit_ldl;
jit_slot[SL_LDQ] = (void *) jit_ldq;
jit_slot[SL_LDL_L] = (void *) jit_ldl_l;
jit_slot[SL_LDQ_L] = (void *) jit_ldq_l;
jit_slot[SL_STL] = (void *) jit_stl;
jit_slot[SL_STQ] = (void *) jit_stq;
jit_slot[SL_STQ_U] = (void *) jit_stq_u;
jit_slot[SL_STL_C] = (void *) jit_stl_c;
jit_slot[SL_STQ_C] = (void *) jit_stq_c;

jp = jit_code + 256;
jit_tramp = (JIT_TRAMP) (void *) jp;
x_push (X_RBX);
x_push (X_RBP);
x_push (X_R12);
x_push (X_R13);
x_push (X_R14);
x_push (X_R15);
x_alu_ri (1, XA_SUB, X_RSP, 8);
x_mov_rr (1, X_RBP, X_RDI);
x_op_m (1, 0x8D, X_RBX, X_RSI, X_NOIDX, 0, 128);        /* lea rbx, [rsi + 128] */
JB3 (0x4C, 0x63, 0xE2);                                 /* movsxd r12, edx */
x_mov_ri64 (X_R14, (unsigned long long) (uintptr_t) &d_mini_tlb);
x_mov_rr (1, X_R15, X_R8);                              /* fifth argument: active rows */
x_jmp_r (X_RCX);

while ((uintptr_t) jp & 15)
    x1 (0xCC);
jit_x_common = jp;
x_op_m (0, 0x89, X_R12, X_R15, X_NOIDX, 0, JS (rem));  /* jit_st.rem = r12d */
x_op_m (0, 0x89, X_RSI, X_R15, X_NOIDX, 0, JS (off));  /* jit_st.off = esi */
x_alu_ri (1, XA_ADD, X_RSP, 8);
x_pop (X_R15);
x_pop (X_R14);
x_pop (X_R13);
x_pop (X_R12);
x_pop (X_RBP);
x_pop (X_RBX);
x_ret ();

for (i = 0; i < 8; i++) {                               /* exits by reason */
    jit_xw[i] = jp;
    x_mov_ri32 (X_RAX, i);
    x_jmp_to (jit_x_common);
    }

while ((uintptr_t) jp & 15)
    x1 (0xCC);
jit_pcq = jp;                                           /* FAST_PCQ */
x_op_m (0, 0x8B, X_RCX, X_R14, X_NOIDX, 0, jd_pcqp);    /* ecx = (pcq_p - 1) & mask */
x_alu_ri (0, XA_SUB, X_RCX, 1);
x_alu_ri (0, XA_AND, X_RCX, PCQ_MASK);
x_op_m (0, 0x89, X_RCX, X_R14, X_NOIDX, 0, jd_pcqp);
x_op_m (1, 0x8B, X_RSI, X_R15, X_NOIDX, 0, JS (pcbase));
x_rr (1, 0x09, X_RSI, X_RDI);                           /* rsi |= rdi */
x_op_m (1, 0x89, X_RSI, X_R14, X_RCX, 3, jd_pcq);       /* pcq[ecx] = rsi */
x_op_m (0, 0x8B, X_RCX, X_RBP, X_RDI, 0, 0);            /* ir = the branch word */
x_op_m (0, 0x89, X_RCX, X_R15, X_NOIDX, 0, JS (ir));
x_ret ();

while ((uintptr_t) jp & 15)
    x1 (0xCC);
jit_emit_refill ();
if ((size_t) (jp - jit_code) > JIT_SHARED_SIZE) {
    fprintf (stderr, "JIT: shared code too big\n");
    abort ();
    }
}

#if defined (ALPHA_JIT_SELFTEST)
static void jit_selftest (void);
#endif

static t_bool jit_avx2 = FALSE;
#endif

static t_bool jit_init (void)
{
void *p;
const char *e;

if (jit_code != NULL)
    return TRUE;
#if defined (__aarch64__)
#if defined (__APPLE__)
/* Apple silicon uses a single MAP_JIT region. Only the translating
   thread switches it to write mode while publishing a block. */
p = mmap (NULL, JIT_CODE_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC,
    MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
if (p == MAP_FAILED)
    return FALSE;
#else
jit_page_size = (size_t) sysconf (_SC_PAGESIZE);
if (!jit_page_size || jit_page_size > JIT_COLD_SIZE ||
    (jit_page_size & (jit_page_size - 1)))
    return FALSE;
p = mmap (NULL, JIT_CODE_SIZE, PROT_READ | PROT_WRITE,
    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
if (p == MAP_FAILED)
    return FALSE;
if (mprotect (p, jit_page_size, PROT_READ | PROT_EXEC)) {
    munmap (p, JIT_CODE_SIZE);
    return FALSE;
    }
#endif
#else
if (!jit_disp (&pcq_p, &jd_pcqp) || !jit_disp (pcq, &jd_pcq) ||
    !jit_disp (&dtlb_nlu, &jd_nlu) || !jit_disp (&lock_flag, &jd_lock) ||
    !jit_disp (&ev4_state.abox_ipr_raw[14], &jd_raw14))
    return FALSE;
p = mmap (NULL, JIT_CODE_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC,
    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
if (p == MAP_FAILED)
    return FALSE;
jit_data = (uint8 *) malloc (JIT_DATA_SIZE);
if (jit_data == NULL) {
    munmap (p, JIT_CODE_SIZE);
    return FALSE;
    }
#if (__GNUC__ >= 5) || (defined (__clang__) && __clang_major__ >= 6)
jit_avx2 = __builtin_cpu_supports ("avx2") != 0;
#endif
jit_slot = (void **) p;
#endif
jit_code = (uint8 *) p;
jit_hot = jit_code + JIT_SHARED_SIZE;
jit_cold = jit_code + JIT_CODE_SIZE - JIT_COLD_SIZE;
jit_data_ptr = jit_data;
#if defined (__x86_64__)
jit_emit_shared ();
#endif
jit_rows_reset ();
if ((e = getenv ("ALPHA_JIT_FLAGS")) != NULL)
    jit_flags = (uint32) strtoul (e, NULL, 0);
#if defined (ALPHA_JIT_SELFTEST) && defined (__x86_64__)
if (getenv ("ALPHA_JIT_SELFTEST") != NULL)
    jit_selftest ();
#endif
return TRUE;
}

/* Translation page for physical page ppn (the fast loop page), or NULL. */

static JIT_PAGE *jit_page_get (uint32 ppn)
{
if (jit_ntab != fdec_ntab) {                            /* follow fdec_tab */
    jit_reset ();
    free (jit_tab);
    jit_tab = (JIT_PAGE **) calloc (fdec_ntab, sizeof (JIT_PAGE *));
    jit_ntab = (jit_tab != NULL)? fdec_ntab: 0;
    }
if (ppn >= jit_ntab)
    return NULL;
if (jit_tab[ppn] == NULL)
    jit_tab[ppn] = (JIT_PAGE *) calloc (1, sizeof (JIT_PAGE));
return jit_tab[ppn];
}

/* Consecutive loads or stores can share a checked RAM translation.
   Check the lowest address at the widest alignment and access the
   words in program order. A load changing the base must come last. */
typedef struct {
    uint32 first, end, size;
    int32 low, high;
    } JIT_GROUP;

static t_bool jit_memory_group (const JIT_BLK *b, uint32 i, JIT_GROUP *group)
{
uint32 w = b->w[i], op = I_GETOP (w), rb = I_GETRB (w), end;
t_bool store = op == OP_STL || op == OP_STQ;
uint32 size = (op == OP_STL || op == OP_LDL) ? 4 : 8;
uint32 alternate = op;
int32 low = (int32) SEXT_MDSP (I_GETMDSP (w)), high = low;

if (!store && op != OP_LDL && op != OP_LDQ)
    return FALSE;
if (!(jit_flags & (store ? JF_ST : JF_LD)))
    return FALSE;
if (es40_fast && (jit_flags & JF_MIXED))
    alternate = store ? (size == 4 ? OP_STQ : OP_STL) : (size == 4 ? OP_LDQ : OP_LDL);
for (end = i; end < b->len; end++) {
    uint32 next = b->w[end], next_op = I_GETOP (next);
    int32 d = (int32) SEXT_MDSP (I_GETMDSP (next));

    if ((next_op != op && next_op != alternate) || I_GETRB (next) != rb ||
        (!store && I_GETRA (next) == 31))
        break;
    if ((d > high ? d : high) - (d < low ? d : low) > (int32) VA_M_OFF)
        break;
    /* Check the lowest address once at the widest alignment. Keep every
       quadword at a multiple of eight relative to that address. */
    if ((d - low) & 3)
        break;
    if (d < low && size == 8 && ((d - low) & 7))
        break;
    if (next_op == OP_LDQ || next_op == OP_STQ) {
        if (d > low && ((d - low) & 7))
            break;
        size = 8;
        }
    if (d < low)
        low = d;
    if (d > high)
        high = d;
    if (!store && I_GETRA (next) == rb) {
        end++;
        break;
        }
    }
if (end < i + 2)
    return FALSE;
group->first = i;
group->end = end;
group->low = low;
group->high = high;
group->size = size;
return TRUE;
}

/* Displacement for the physical HW_LD/HW_ST forms accepted by jit_can. */
static int32 jit_pal_disp (uint32 w)
{
if (es40_fast || cpu_model == ALPHA_PLATFORM_M300X)
    return (int32) ((w & 0xFFF) ^ 0x800) - 0x800;
return (int32) SEXT_HW_LD_DSP (HW_LD_GETDSP (w));
}

#if defined (__aarch64__)
#include "alpha_jit_arm64.h"
#else
/* The translated code.  In it rbx = &R[16] (so that every R[n] is at
   [rbx + disp8]), rbp = fmem, r12 = the events left (the fast loop's fint
   less the instructions of the chain of runs done), r13 = fmem + run start
   + 128 (the run's words at [r13 + disp8]), r14 = &d_mini_tlb (the globals
   it reaches are at [r14 + disp32]) and r15 = the data cache rows (jit_st
   is just before them). RAX may carry a result to the next instruction,
   and RDI holds the host address during a group of loads or stores.
   The remaining caller-saved registers are scratch. The code a
   run only needs now and then (leaving it, the helpers) is made in the cold
   part of the buffer, so that the code that does run stays together.  r12
   is lowered by a run's instructions only when it chains or leaves. */

static unsigned char *jcold_save;

static void cold_begin (void) { jcold_save = jp; jp = jit_cold; }
static void cold_end (void) { jit_cold = jp; jp = jcold_save; }

/* Track RAX only within a straight-line block. Results are still
   written through to R so every helper, exit and fault sees precise state.
   The next instruction can reuse the value and, for comparisons, flags. */
#define J_NO_REG 32
static uint32 j_prev_reg = J_NO_REG, j_out_reg = J_NO_REG;
static uint32 j_prev_cc, j_out_cc;

static void xl (uint32 reg, uint32 r)                   /* mov reg, R[r] */
{
if (reg != X_RAX || r != j_prev_reg)
    x_op_m (1, 0x8B, reg, X_RBX, X_NOIDX, 0, RD (r));
}

static void xs (uint32 reg, uint32 r)                   /* mov R[r], reg */
{
x_op_m (1, 0x89, reg, X_RBX, X_NOIDX, 0, RD (r));
if (reg == X_RAX)
    j_out_reg = r;
}

/* rax = R[rb] + d (R31 reads as zero). */

static void j_ea (uint32 rb, int32 d)
{
if (rb == 31) {
    if (d >= 0)
        x_mov_ri32 (X_RAX, (uint32) d);
    else {
        JB3 (0x48, 0xC7, 0xC0);                         /* mov rax, simm32 */
        x4 ((uint32) d);
        }
    return;
    }
xl (X_RAX, rb);
if (d != 0)
    x_alu_ri (1, XA_ADD, X_RAX, d);
}

/* Leave the run: r12 -= sub, the offset to go on at, the last word if
   ir_ok, the displacement for JIT_FAR and JIT_STALE, and return why. */

static void j_exit (uint32 sub, uint32 off, t_bool ir_ok, uint32 ir,
    t_bool rel_ok, int32 rel, uint32 why)
{
if (sub != 0)
    x_alu_ri (0, XA_SUB, X_R12, (int) sub);
x_mov_ri32 (X_RSI, off);
if (ir_ok)
    x_mov_mi (0, X_R15, X_NOIDX, 0, JS (ir), ir);
if (rel_ok)
    x_mov_mi (0, X_R15, X_NOIDX, 0, JS (rel), (uint32) rel);
x_jmp_to (jit_xw[why]);
}

/* A cold stub that leaves before instruction i of the run b (at fo). */

static unsigned char *jc_exit_before (JIT_BLK *b, uint32 fo, uint32 i,
    uint32 why, t_bool rel_ok)
{
unsigned char *a;

cold_begin ();
a = jp;
j_exit (i, fo + 4 * i, i != 0, (i != 0)? b->w[i - 1]: 0, rel_ok, (int32) fo, why);
cold_end ();
return a;
}

/* rcx = second operand (literal or R[rb]). */

static void j_opb (uint32 w)
{
if (w & I_ILIT)
    x_mov_ri32 (X_RCX, I_GETLIT8 (w));
else xl (X_RCX, I_GETRB (w));
}

/* One operate with rc != 31: rax = R[ra], rcx = operand b, result in rax
   stored to R[rc].  Functions not done here call jit_opr. */

static t_bool j_opr (uint32 w)
{
uint32 op = I_GETOP (w), fnc = I_GETIFNC (w);
uint32 ra = I_GETRA (w), rb = I_GETRB (w), rc = I_GETRC (w);
t_bool lit = ((w & I_ILIT) != 0);
uint32 cc, alu = 0xFF;

if (op == OP_ILOG) {
    switch (fnc) {
    case 0x14: cc = XC_NE; goto cmov_lb;                /* CMOVLBS */
    case 0x16: cc = XC_E; goto cmov_lb;                 /* CMOVLBC */
    case 0x24: cc = XC_E; goto cmov;                    /* CMOVEQ */
    case 0x26: cc = XC_NE; goto cmov;                   /* CMOVNE */
    case 0x44: cc = XC_S; goto cmov;                    /* CMOVLT */
    case 0x46: cc = XC_NS; goto cmov;                   /* CMOVGE */
    case 0x64: cc = XC_LE; goto cmov;                   /* CMOVLE */
    case 0x66: cc = XC_G; goto cmov;                    /* CMOVGT */
    cmov:
        xl (X_RAX, ra);
        j_opb (w);
        xl (X_RDX, rc);
        JB3 (0x48, 0x85, 0xC0);                         /* test rax, rax */
        goto cmov_do;
    cmov_lb:
        xl (X_RAX, ra);
        j_opb (w);
        xl (X_RDX, rc);
        JB2 (0xA8, 0x01);                               /* test al, 1 */
    cmov_do:
        x1 (0x48);                                      /* cmovcc rdx, rcx */
        x1 (0x0F);
        x1 (0x40 | cc);
        x1 (0xD1);
        xs (X_RDX, rc);
        return TRUE;
    default:
        break;
        }
    }

/* Moves and the common two-operand forms, from memory or literal. */

switch ((op << 8) | fnc) {
    case (OP_IALU << 8) | 0x20: alu = XA_ADD; break;    /* ADDQ */
    case (OP_IALU << 8) | 0x29: alu = XA_SUB; break;    /* SUBQ */
    case (OP_ILOG << 8) | 0x00: alu = XA_AND; break;    /* AND */
    case (OP_ILOG << 8) | 0x20: alu = XA_OR; break;     /* BIS */
    case (OP_ILOG << 8) | 0x40: alu = XA_XOR; break;    /* XOR */
    default: break;
    }
if (alu != 0xFF) {
    if (((ra == 31) && ((alu == XA_ADD) || (alu == XA_OR) || (alu == XA_XOR))) ||
        (!lit && (rb == 31) && (alu != XA_AND))) {      /* a move */
        if ((ra == 31) && lit)
            x_mov_mi (1, X_RBX, X_NOIDX, 0, RD (rc), I_GETLIT8 (w));
        else {
            xl (X_RAX, (ra == 31)? rb: ra);
            xs (X_RAX, rc);
            }
        return TRUE;
        }
    xl (X_RAX, ra);
    if (lit)
        x_alu_ri (1, alu, X_RAX, (int) I_GETLIT8 (w));
    else x_op_m (1, (alu << 3) | 3, X_RAX, X_RBX, X_NOIDX, 0, RD (rb));
    xs (X_RAX, rc);
    return TRUE;
    }

xl (X_RAX, ra);
if (lit && op == OP_ISHFT && (fnc == 0x39 || fnc == 0x34 || fnc == 0x3C)) {
    /* The shift count is known when the block is translated. */
    x_shift_ri (1, fnc == 0x39 ? 4 : (fnc == 0x34 ? 5 : 7), X_RAX, I_GETLIT8 (w) & 63);
    xs (X_RAX, rc);
    return TRUE;
    }
j_opb (w);
switch ((op << 8) | fnc) {
    case (OP_IMUL << 8) | 0x00:                         /* MULL */
        JB3 (0x0F, 0xAF, 0xC1);                         /* imul eax, ecx */
        JB3 (0x48, 0x63, 0xC0);                         /* movsxd rax, eax */
        break;
    case (OP_IMUL << 8) | 0x20:                         /* MULQ */
        JB4 (0x48, 0x0F, 0xAF, 0xC1);                   /* imul rax, rcx */
        break;
    case (OP_IMUL << 8) | 0x30:                         /* UMULH */
        JB3 (0x48, 0xF7, 0xE1);                         /* mul rcx */
        x_mov_rr (1, X_RAX, X_RDX);
        break;

    case (OP_IALU << 8) | 0x00:                         /* ADDL */
        JB3 (0x48, 0x01, 0xC8); JB3 (0x48, 0x63, 0xC0); break;
    case (OP_IALU << 8) | 0x09:                         /* SUBL */
        JB3 (0x48, 0x29, 0xC8); JB3 (0x48, 0x63, 0xC0); break;
    case (OP_IALU << 8) | 0x22:                         /* S4ADDQ */
        JB4 (0x48, 0xC1, 0xE0, 0x02); JB3 (0x48, 0x01, 0xC8); break;
    case (OP_IALU << 8) | 0x32:                         /* S8ADDQ */
        JB4 (0x48, 0xC1, 0xE0, 0x03); JB3 (0x48, 0x01, 0xC8); break;
    case (OP_IALU << 8) | 0x2B:                         /* S4SUBQ */
        JB4 (0x48, 0xC1, 0xE0, 0x02); JB3 (0x48, 0x29, 0xC8); break;
    case (OP_IALU << 8) | 0x3B:                         /* S8SUBQ */
        JB4 (0x48, 0xC1, 0xE0, 0x03); JB3 (0x48, 0x29, 0xC8); break;
    case (OP_IALU << 8) | 0x02:                         /* S4ADDL */
        JB4 (0x48, 0xC1, 0xE0, 0x02); JB3 (0x48, 0x01, 0xC8);
        JB3 (0x48, 0x63, 0xC0); break;
    case (OP_IALU << 8) | 0x12:                         /* S8ADDL */
        JB4 (0x48, 0xC1, 0xE0, 0x03); JB3 (0x48, 0x01, 0xC8);
        JB3 (0x48, 0x63, 0xC0); break;
    case (OP_IALU << 8) | 0x0B:                         /* S4SUBL */
        JB4 (0x48, 0xC1, 0xE0, 0x02); JB3 (0x48, 0x29, 0xC8);
        JB3 (0x48, 0x63, 0xC0); break;
    case (OP_IALU << 8) | 0x1B:                         /* S8SUBL */
        JB4 (0x48, 0xC1, 0xE0, 0x03); JB3 (0x48, 0x29, 0xC8);
        JB3 (0x48, 0x63, 0xC0); break;
    case (OP_IALU << 8) | 0x2D: cc = XC_E; goto setcc;  /* CMPEQ */
    case (OP_IALU << 8) | 0x1D: cc = XC_B; goto setcc;  /* CMPULT */
    case (OP_IALU << 8) | 0x3D: cc = XC_BE; goto setcc; /* CMPULE */
    case (OP_IALU << 8) | 0x4D: cc = XC_L; goto setcc;  /* CMPLT */
    case (OP_IALU << 8) | 0x6D: cc = XC_LE;             /* CMPLE */
    setcc:
        j_out_cc = cc;
        JB3 (0x48, 0x39, 0xC8);                         /* cmp rax, rcx */
        JB3 (0x0F, 0x90 | cc, 0xC0);                    /* setcc al */
        JB3 (0x0F, 0xB6, 0xC0);                         /* movzx eax, al */
        break;
    case (OP_ILOG << 8) | 0x08:                         /* BIC */
        JB3 (0x48, 0xF7, 0xD1); JB3 (0x48, 0x21, 0xC8); break;
    case (OP_ILOG << 8) | 0x28:                         /* ORNOT */
        JB3 (0x48, 0xF7, 0xD1); JB3 (0x48, 0x09, 0xC8); break;
    case (OP_ILOG << 8) | 0x48:                         /* EQV */
        JB3 (0x48, 0xF7, 0xD1); JB3 (0x48, 0x31, 0xC8); break;
    case (OP_IALU << 8) | 0x0F:                         /* CMPBGE (SSE2) */
        JB4 (0x66, 0x48, 0x0F, 0x6E); x1 (0xC0);        /* movq xmm0, rax */
        JB4 (0x66, 0x48, 0x0F, 0x6E); x1 (0xC9);        /* movq xmm1, rcx */
        JB4 (0x66, 0x0F, 0xD8, 0xC8);                   /* psubusb xmm1, xmm0 */
        JB4 (0x66, 0x0F, 0xEF, 0xD2);                   /* pxor xmm2, xmm2 */
        JB4 (0x66, 0x0F, 0x74, 0xCA);                   /* pcmpeqb xmm1, xmm2 */
        JB4 (0x66, 0x0F, 0xD7, 0xC1);                   /* pmovmskb eax, xmm1 */
        JB3 (0x0F, 0xB6, 0xC0);                         /* movzx eax, al */
        break;
    case (OP_ISHFT << 8) | 0x0B:                        /* INSBL */
        JB3 (0xC1, 0xE1, 0x03); JB3 (0x0F, 0xB6, 0xC0); JB3 (0x48, 0xD3, 0xE0); break;
    case (OP_ISHFT << 8) | 0x1B:                        /* INSWL */
        JB3 (0xC1, 0xE1, 0x03); JB3 (0x0F, 0xB7, 0xC0); JB3 (0x48, 0xD3, 0xE0); break;
    case (OP_ISHFT << 8) | 0x2B:                        /* INSLL */
        JB3 (0xC1, 0xE1, 0x03); JB2 (0x89, 0xC0); JB3 (0x48, 0xD3, 0xE0); break;
    case (OP_ISHFT << 8) | 0x3B:                        /* INSQL */
        JB3 (0xC1, 0xE1, 0x03); JB3 (0x48, 0xD3, 0xE0); break;
    case (OP_ISHFT << 8) | 0x02:                        /* MSKBL */
        JB3 (0xC1, 0xE1, 0x03); x1 (0xBA); x4 (0xFF);   /* mov edx, 0xFF */
        goto msk;
    case (OP_ISHFT << 8) | 0x12:                        /* MSKWL */
        JB3 (0xC1, 0xE1, 0x03); x1 (0xBA); x4 (0xFFFF); /* mov edx, 0xFFFF */
        goto msk;
    case (OP_ISHFT << 8) | 0x22:                        /* MSKLL */
        JB3 (0xC1, 0xE1, 0x03); x1 (0xBA); x4 (0xFFFFFFFFu);
        goto msk;
    case (OP_ISHFT << 8) | 0x32:                        /* MSKQL */
        JB3 (0xC1, 0xE1, 0x03); JB3 (0x48, 0xC7, 0xC2); x4 (0xFFFFFFFFu);   /* mov rdx, -1 */
    msk:
        JB3 (0x48, 0xD3, 0xE2);                         /* shl rdx, cl */
        JB3 (0x48, 0xF7, 0xD2);                         /* not rdx */
        JB3 (0x48, 0x21, 0xD0);                         /* and rax, rdx */
        break;
    case (OP_ISHFT << 8) | 0x5A:                        /* EXTWH */
        JB3 (0xC1, 0xE1, 0x03); JB2 (0xF7, 0xD9);       /* shl ecx, 3; neg ecx */
        JB3 (0x48, 0xD3, 0xE0); JB3 (0x0F, 0xB7, 0xC0); break;
    case (OP_ISHFT << 8) | 0x6A:                        /* EXTLH */
        JB3 (0xC1, 0xE1, 0x03); JB2 (0xF7, 0xD9);
        JB3 (0x48, 0xD3, 0xE0); JB2 (0x89, 0xC0); break;
    case (OP_ISHFT << 8) | 0x7A:                        /* EXTQH */
        JB3 (0xC1, 0xE1, 0x03); JB2 (0xF7, 0xD9);
        JB3 (0x48, 0xD3, 0xE0); break;
    case (OP_ISHFT << 8) | 0x57:                        /* INSWH */
        JB3 (0xC1, 0xE1, 0x03); JB2 (0xF7, 0xD9);
        JB3 (0x0F, 0xB7, 0xC0); goto insh;
    case (OP_ISHFT << 8) | 0x67:                        /* INSLH */
        JB3 (0xC1, 0xE1, 0x03); JB2 (0xF7, 0xD9);
        JB2 (0x89, 0xC0); goto insh;
    case (OP_ISHFT << 8) | 0x77:                        /* INSQH */
        JB3 (0xC1, 0xE1, 0x03); JB2 (0xF7, 0xD9);
    insh:
        JB3 (0x48, 0xD3, 0xE8);                         /* shr rax, cl */
        JB3 (0xF6, 0xC1, 0x3F);                         /* test cl, 0x3F */
        x1 (0xB9); x4 (0);                              /* mov ecx, 0 */
        JB4 (0x48, 0x0F, 0x44, 0xC1); break;            /* cmovz rax, rcx */
    case (OP_ISHFT << 8) | 0x52:                        /* MSKWH */
        JB3 (0xC1, 0xE1, 0x03); JB2 (0xF7, 0xD9);
        x1 (0xBA); x4 (0xFFFF); goto mskh;              /* mov edx, 0xFFFF */
    case (OP_ISHFT << 8) | 0x62:                        /* MSKLH */
        JB3 (0xC1, 0xE1, 0x03); JB2 (0xF7, 0xD9);
        x1 (0xBA); x4 (0xFFFFFFFFu); goto mskh;
    case (OP_ISHFT << 8) | 0x72:                        /* MSKQH */
        JB3 (0xC1, 0xE1, 0x03); JB2 (0xF7, 0xD9);
        JB3 (0x48, 0xC7, 0xC2); x4 (0xFFFFFFFFu);       /* mov rdx, -1 */
    mskh:
        JB3 (0x48, 0xD3, 0xEA);                         /* shr rdx, cl */
        JB3 (0xF6, 0xC1, 0x3F);                         /* test cl, 0x3F */
        x1 (0xB9); x4 (0);                              /* mov ecx, 0 */
        JB4 (0x48, 0x0F, 0x44, 0xD1);                   /* cmovz rdx, rcx */
        JB3 (0x48, 0xF7, 0xD2);                         /* not rdx */
        JB3 (0x48, 0x21, 0xD0);                         /* and rax, rdx */
        break;
    case (OP_ISHFT << 8) | 0x39: JB3 (0x48, 0xD3, 0xE0); break;    /* SLL */
    case (OP_ISHFT << 8) | 0x34: JB3 (0x48, 0xD3, 0xE8); break;    /* SRL */
    case (OP_ISHFT << 8) | 0x3C: JB3 (0x48, 0xD3, 0xF8); break;    /* SRA */
    case (OP_ISHFT << 8) | 0x06:                        /* EXTBL */
        JB3 (0xC1, 0xE1, 0x03); JB3 (0x48, 0xD3, 0xE8); JB3 (0x0F, 0xB6, 0xC0); break;
    case (OP_ISHFT << 8) | 0x16:                        /* EXTWL */
        JB3 (0xC1, 0xE1, 0x03); JB3 (0x48, 0xD3, 0xE8); JB3 (0x0F, 0xB7, 0xC0); break;
    case (OP_ISHFT << 8) | 0x26:                        /* EXTLL */
        JB3 (0xC1, 0xE1, 0x03); JB3 (0x48, 0xD3, 0xE8); JB2 (0x89, 0xC0); break;
    case (OP_ISHFT << 8) | 0x36:                        /* EXTQL */
        JB3 (0xC1, 0xE1, 0x03); JB3 (0x48, 0xD3, 0xE8); break;
    case (OP_ISHFT << 8) | 0x30:                        /* ZAP */
    case (OP_ISHFT << 8) | 0x31:                        /* ZAPNOT */
        if (lit) {                                      /* constant mask */
            uint32 m = (fnc == 0x30)? I_GETLIT8 (w): (~I_GETLIT8 (w)) & 0xFF;

            x_mov_ri64 (X_RCX, byte_zap (M64, m));
            JB3 (0x48, 0x21, 0xC8);                     /* and rax, rcx */
            break;
            }
        /* fall through */
    default:                                            /* via jit_opr */
        x_mov_ri32 (X_RDI, w);
        x_call_slot (&jit_slot[SL_OPR]);
        return FALSE;
        }
xs (X_RAX, rc);
return TRUE;
}

#if defined (ALPHA_JIT_SELFTEST)

/* Test of the operate code: each function j_opr makes without a helper call
   is run on edge and pseudo-random operands, in the register and literal
   forms and with the registers the same, against the interpreter's integer
   operations. ALPHA_JIT_SELFTEST=1 runs it when the JIT is first started. */

static t_uint64 jst_rnd (void)
{
static t_uint64 x = 0x9E3779B97F4A7C15ULL;

x ^= x << 13;
x ^= x >> 7;
x ^= x << 17;
return x;
}

static void jit_selftest (void)
{
static const t_uint64 ev[] = { 0, 1, 2, 3, 7, 8, 0x3F, 0x40, 0x7F, 0x80, 0xFF,
    0x100, 0xFFFF, 0x10000, 0x7FFFFFFFULL, 0x80000000ULL, 0xFFFFFFFFULL,
    0x100000000ULL, 0x123456789ABCDEF0ULL, 0x7FFFFFFFFFFFFFFFULL,
    0x8000000000000000ULL, 0xFFFFFFFFFFFFFFFFULL, 0x0102030405060708ULL,
    0xFF00FF00FF00FF00ULL, 0x00FF00FF00FF00FFULL, 0x8000000080000000ULL,
    0xFFFFFFFF00000000ULL, 0xFFFFFFFFFFFFFFF8ULL, 0xFFFFFFFFFFFFFFC0ULL };
static const uint32 cfg[8][3] = { {1,2,3}, {1,1,3}, {1,2,1}, {1,2,2},
    {31,2,3}, {1,31,3}, {31,31,3}, {1,1,1} };
const uint32 nev = (uint32) (sizeof (ev) / sizeof (ev[0]));    /* nev + 100 <= 160 */
unsigned char *save = jp, *buf = jit_hot;
t_uint64 tr[32], av[96], bv[160];
uint32 opc[] = { OP_IALU, OP_ILOG, OP_ISHFT, OP_IMUL };
uint32 o, fnc, c, lit, i, j, na, nb, nfail = 0, nrun = 0, nfn = 0, nhelp = 0;

for (i = 0; i < nev; i++)
    av[i] = bv[i] = ev[i];
for (na = nev; na < nev + 40; na++)
    av[na] = jst_rnd ();
for (nb = nev, i = 0; i < 72; i++)
    bv[nb++] = i;
for (; nb < nev + 100; nb++)
    bv[nb] = jst_rnd ();
for (o = 0; o < sizeof (opc) / sizeof (opc[0]); o++) {
    for (fnc = 0; fnc < 128; fnc++) {
        t_bool any = FALSE;

        if (!jit_opr_ok (opc[o], fnc))
            continue;
        for (c = 0; c < 8; c++) {
            for (lit = 0; lit < 2; lit++) {
                uint32 ra = cfg[c][0], rb = cfg[c][1], rc = cfg[c][2], w;
                uint32 nbv = lit? 256: nb;

                if (lit && (rb != 2))                   /* no register b */
                    continue;
                w = (opc[o] << 26) | (ra << 21) | (fnc << 5) | rc;
                if (lit)
                    w = w | I_ILIT;                     /* literal set below */
                else w = w | (rb << 16);
                for (j = 0; j < nbv; j++) {
                    t_uint64 rav, rbv, rcv, want, got;
                    uint32 ww = lit? (w | (j << 13)): w;

                    if (j == 0) {                       /* make the code */
                        jp = buf;
                        x1 (0x53);                      /* push rbx */
                        JB3 (0x48, 0x89, 0xFB);         /* mov rbx, rdi */
                        if (!j_opr (ww)) {
                            nhelp++;
                            break;
                            }
                        x1 (0x5B);                      /* pop rbx */
                        x1 (0xC3);                      /* ret */
                        any = TRUE;
                        }
                    else if (lit) {                     /* literal in the word: new code */
                        jp = buf;
                        x1 (0x53);
                        JB3 (0x48, 0x89, 0xFB);
                        j_opr (ww);
                        x1 (0x5B);
                        x1 (0xC3);
                        }
                    for (i = 0; i < na; i++) {
                        memset (tr, 0, sizeof (tr));
                        tr[rc] = 0x0123456789ABCDEFULL;
                        if (ra != 31)
                            tr[ra] = av[i];
                        if (!lit && (rb != 31))
                            tr[rb] = (rb == ra)? av[i]: bv[j];
                        rav = (ra == 31)? 0: tr[ra];
                        rbv = lit? (t_uint64) j: ((rb == 31)? 0: tr[rb]);
                        rcv = tr[rc];
                        if (opc[o] == OP_IALU)
                            want = alpha_op_ialu (ww, rav, rbv, rcv) & M64;
                        else if (opc[o] == OP_ILOG)
                            want = alpha_op_ilog (ww, rav, rbv, rcv) & M64;
                        else if (opc[o] == OP_IMUL) {
                            if (fnc == 0x30)
                                uemul64 (rav, rbv, &want);
                            else if (fnc == 0x20)
                                want = uemul64 (rav, rbv, NULL);
                            else want = SEXT_L_Q (rav * rbv);
                            }
                        else want = alpha_op_ishft (ww, rav, rbv, rcv) & M64;
                        ((void (*) (t_uint64 *)) buf) (&tr[16]);
                        got = tr[rc];
                        nrun++;
                        if (got != want) {
                            if (nfail++ < 20)
                                fprintf (stderr, "JIT SELFTEST FAIL op %02X fnc %02X ra %u rb %u rc %u lit %u a %016llX b %016llX: %016llX, want %016llX\n",
                                    opc[o], fnc, ra, rb, rc, lit, (unsigned long long) rav,
                                    (unsigned long long) rbv, (unsigned long long) got,
                                    (unsigned long long) want);
                            }
                        }
                    }
                }
            }
        if (any)
            nfn++;
        }
    }
jp = save;
fprintf (stderr, "JIT SELFTEST: %u functions inline, %u cases, %u helper forms, %u failures\n",
    nfn, nrun, nhelp, nfail);
if (nfail != 0)
    exit (1);
}

#endif

/* The words of the run b (at fo) from instruction s to e, as they are when
   it was made, must still be the words in memory.  Four at a time with SSE2
   when the run is long enough to do the last group over words before the
   stretch, else one or two at a time.  If one differs the run is left
   before instruction s with JIT_STALE (rel: where the run starts). */

static void j_check (JIT_BLK *b, uint32 fo, uint32 s, uint32 e)
{
unsigned char *stale = jc_exit_before (b, fo, s, JIT_STALE, TRUE);
uint32 n = e - s + 1, j, c, st, nc;

/* For long stretches check eight words per vector. Overlap the
   last vector with its predecessor to stay within the checked range.
   The signed disp8 from R13 addresses all 64 words in a run. */
if (jit_avx2 && n >= 8) {
    for (j = s; j <= e; j += 8) {
        uint32 more = j != s;
        uint8 *pool = jit_cold;

        st = j + 7 > e ? e - 7 : j;
        memcpy (pool, &b->w[st], 32);
        jit_cold += 32;
        JB4 (0xC4, 0xC1, 0x7E, 0x6F);                  /* vmovdqu ymm, [r13 + disp8] */
        JB2 (more ? 0x4D : 0x45, (int) (4 * st) - 128);
        JB4 (0xC5, more ? 0xF5 : 0xFD, 0xEF, more ? 0x0D : 0x05); /* vpxor ymm, ymm, [pool] */
        x4 (0);
        x_patch32 (jp - 4, pool);
        if (more)
            JB4 (0xC5, 0xFD, 0xEB, 0xC1);              /* vpor ymm0, ymm0, ymm1 */
        }
    JB4 (0xC4, 0xE2, 0x7D, 0x17);
    x1 (0xC0);                                          /* vptest ymm0, ymm0 */
    JB3 (0xC5, 0xF8, 0x77);                             /* vzeroupper */
    x_jcc_to (XC_NE, stale);
    return;
    }
if ((n >= 3) && (b->len >= 4)) {
    nc = (n + 3) >> 2;
    for (c = 0; c < nc; c++) {
        uint8 *pool;

        st = s + 4 * c;
        if (st > (b->len - 4))
            st = b->len - 4;
        jit_cold = (uint8 *) (((uintptr_t) jit_cold + 15) & ~((uintptr_t) 15));
        pool = jit_cold;
        memcpy (pool, &b->w[st], 16);
        jit_cold = pool + 16;
        x_op2_m (0, 0x10, c? 1: 0, X_R13, X_NOIDX, 0, (int) (4 * st) - 128);
        JB3 (0x66, 0x0F, 0x76);                         /* pcmpeqd xmm, [pool] */
        x1 (0x05 | ((c? 1: 0) << 3));
        x4 (0);
        x_patch32 (jp - 4, pool);
        if (c != 0)
            JB4 (0x66, 0x0F, 0xDB, 0xC1);               /* pand xmm0, xmm1 */
        }
    JB4 (0x66, 0x0F, 0xD7, 0xC0);                       /* pmovmskb eax, xmm0 */
    x1 (0x3D);                                          /* cmp eax, 0xFFFF */
    x4 (0xFFFF);
    x_jcc_to (XC_NE, stale);
    return;
    }
for (j = s; j <= e; ) {
    if (j < e) {                                        /* two at a time */
        x_mov_ri64 (X_RAX, ((unsigned long long) b->w[j + 1] << 32) | b->w[j]);
        x_op_m (1, 0x39, X_RAX, X_R13, X_NOIDX, 0, (int) (4 * j) - 128);
        j = j + 2;
        }
    else {
        x_alu_mi (0, XA_CMP, X_R13, X_NOIDX, 0, (int) (4 * j) - 128,
            (int) b->w[j]);
        j = j + 1;
        }
    x_jcc_to (XC_NE, stale);
    }
}

/* Go on at page offset t: r12 -= add, ir = word if ir_ok, then jump to the
   run at t if there is one (now, or once it is made: JIT_SITE), else leave
   with why.  The run at t checks the event counter and its words itself. */

static void j_chain (JIT_PAGE *pg, JIT_BLK *self, uint32 self_fo,
    uint32 add, t_bool ir_ok, uint32 ir, uint32 t, uint32 why)
{
unsigned char *at, *fb;
JIT_SITE *s;

if (add != 0)
    x_alu_ri (0, XA_SUB, X_R12, (int) add);
if (ir_ok)
    x_mov_mi (0, X_R15, X_NOIDX, 0, JS (ir), ir);
at = x_jmp32 ();
cold_begin ();                                          /* for now: leave */
fb = jp;
x_mov_ri32 (X_RSI, t);
x_jmp_to (jit_xw[why]);
cold_end ();
x_patch32 (at, fb);
if (t == self_fo)
    x_patch32 (at, self->chain);
else if (pg->blk[t >> 2] != NULL)
    x_patch32 (at, pg->blk[t >> 2]->chain);
else if ((size_t) (jit_data + JIT_DATA_SIZE - jit_data_ptr) >= sizeof (JIT_SITE)) {
    s = (JIT_SITE *) jit_data_ptr;
    jit_data_ptr = jit_data_ptr + ((sizeof (JIT_SITE) + 15) & ~((size_t) 15));
    s->rel = at;
    s->next = pg->sites[t >> 2];
    pg->sites[t >> 2] = s;
    }
}

/* A taken branch of n instructions of the run (the last, at page offset
   off - 4) goes to off + rel in another page: r12 -= n, then jit_xfer_far
   (at once, jit_xfer says whether the fast loop would go on with a run
   there); if it found one, the code goes on in it with rbp the new fmem,
   else it leaves as JIT_FAR. */

static void j_xfar (uint32 n, uint32 off, int32 rel)
{
unsigned char *none;

x_alu_ri (0, XA_SUB, X_R12, (int) n);
x_mov_ri32 (X_RDI, off);
x_mov_ri32 (X_RSI, (uint32) rel);
x_mov_rr (0, X_RDX, X_R12);
x_call_slot (&jit_slot[SL_XFAR]);
JB3 (0x48, 0x85, 0xC0);                                 /* test rax, rax */
none = x_jcc32 (XC_E);
x_mov_rr (1, X_RBP, X_RDX);
x_jmp_r (X_RAX);
cold_begin ();
x_patch32 (none, jp);
j_exit (0, off, FALSE, 0, TRUE, rel, JIT_FAR);
cold_end ();
}

/* A direct branch back to the start can reuse the checked prefix until
   the first store. Device events (including DMA) run outside the chain.
   Keep the full entry budget test so an event always forces revalidation. */
static void j_direct (JIT_PAGE *pg, JIT_BLK *b, uint32 fo, uint32 i,
    unsigned char *loop_body, unsigned char *budget)
{
int32 rel = (int32) (SEXT_BDSP (I_GETBDSP (b->w[i])) << 2);
uint32 next = fo + 4 * (i + 1);
uint32 target = next + (uint32) rel;

if (loop_body && target == fo) {
    x_alu_ri (0, XA_SUB, X_R12, (int) (i + 1));
    x_alu_ri (0, XA_CMP, X_R12, (int) b->len);
    x_jcc_to (XC_GE, loop_body);
    x_jmp_to (budget);
    }
else if (target <= (VA_M_OFF & ~3))
    j_chain (pg, b, fo, i + 1, FALSE, 0, target, JIT_NEXT_TAKEN);
else j_xfar (i + 1, next, rel);
}

/* PC queue entry for a taken branch at page offset off (FAST_PCQ); also
   ir = the word of the branch. */

static void j_pcq (uint32 off)
{
x_mov_ri32 (X_RDI, off);
x_call_to (jit_pcq);
}

/* rax = the link value for the instruction at off: (PC + 4) & ~3. */

static void j_link (uint32 off)
{
x_op_m (1, 0x8B, X_RAX, X_R15, X_NOIDX, 0, JS (pclink));
x_alu_ri (1, XA_ADD, X_RAX, (int) (off + 4));
}

/* The instruction i of the run b (at fo) cannot run here: leave before it. */

static void j_slow (JIT_BLK *b, uint32 fo, uint32 i)
{
j_exit (i, fo + 4 * i, i != 0, (i != 0)? b->w[i - 1]: 0, FALSE, 0, JIT_SLOW);
}

/* Only validated RAM mappings get a tag. Preserve RAX on failure.
   A legacy store group patches its miss to individual checked stores. */
static unsigned char *j_ram_address (t_bool store, uint32 size,
    unsigned char *unaligned, unsigned char *miss)
{
unsigned char *patch = NULL;

if (size > 1) {
    JB2 (0xA8, size - 1);                               /* test al, alignment mask */
    x_jcc_to (XC_NE, unaligned);
    }
x_mov_rr (1, X_RDX, X_RAX);
x_shift_ri (1, 5, X_RDX, VA_N_OFF);
JB3 (0x0F, 0xB6, 0xCA);                                 /* movzx ecx, dl */
x_shift_ri (0, 4, X_RCX, 6);
x_op_m (1, 0x3B, X_RDX, X_R15, X_RCX, 0, store ? 8 : 0);
if (miss)
    x_jcc_to (XC_NE, miss);
else patch = x_jcc32 (XC_NE);
if (!es40_fast) {
    unsigned char *hit;

    x_alu_ri (0, XA_AND, X_RDX, VA_M_VPN);
    x_op_m (0, 0x3B, X_RDX, X_R14, X_NOIDX, 0, 0);      /* compare mini tag */
    hit = x_jcc8 (XC_E);
    x_call_to (jit_refill);
    x_patch8 (hit, jp);
    }
x_op_m (1, 0x03, X_RAX, X_R15, X_RCX, 0, 16);
return patch;
}

static void j_ram_memory (t_bool store, uint32 size, unsigned char *miss)
{
j_ram_address (store, size, miss, miss);
if (store) {
    if (size == 2)
        x1 (0x66);                                      /* operand size override */
    x_op_m (size == 8, size == 1 ? 0x88 : 0x89, X_R8, X_RAX, X_NOIDX, 0, 0);
    }
else if (size < 4)
    x_op2_m (0, size == 1 ? 0xB6 : 0xB7, X_RAX, X_RAX, X_NOIDX, 0, 0);
else x_op_m (1, size == 4 ? 0x63 : 0x8B, X_RAX, X_RAX, X_NOIDX, 0, 0);
}

static void j_load (JIT_BLK *b, uint32 fo, uint32 i, uint32 w);
static void j_store (JIT_BLK *b, uint32 fo, uint32 i, uint32 w);

/* A legacy group crossing a page or missing a writable tag falls
   back to individual checked accesses at the same fault boundaries. */
static uint32 j_memory_group (JIT_BLK *b, uint32 fo, uint32 i)
{
JIT_GROUP group;
uint32 j;
t_bool store = jit_isstore (b->w[i]);
unsigned char *slow, *hit, *cross = NULL, *store_miss = NULL;

if (!jit_memory_group (b, i, &group))
    return i;
slow = jc_exit_before (b, fo, i, JIT_SLOW, FALSE);
j_ea (I_GETRB (b->w[i]), group.low);
if (group.high != group.low) {
    x_mov_rr (0, X_RCX, X_RAX);
    x_alu_ri (0, XA_AND, X_RCX, VA_M_OFF);
    x_alu_ri (0, XA_CMP, X_RCX, VA_M_OFF - (group.high - group.low));
    if (es40_fast)
        x_jcc_to (XC_A, slow);
    else cross = x_jcc32 (XC_A);
    }
store_miss = j_ram_address (store, group.size, slow,
    store && !es40_fast ? NULL : jit_cold);
if (!store_miss) {
    hit = jp;
    cold_begin ();
    x_mov_rr (1, X_RDI, X_RAX);
    x_mov_ri32 (X_RSI, store);
    x_call_slot (&jit_slot[SL_RAM_ADDRESS]);
    JB3 (0x48, 0x85, 0xC0);                             /* test rax, rax */
    x_jcc_to (XC_E, slow);
    x_jmp_to (hit);
    cold_end ();
    }
x_mov_rr (1, X_RDI, X_RAX);
for (j = i; j < group.end; j++) {
    uint32 ra = I_GETRA (b->w[j]), access = I_GETOP (b->w[j]);
    int32 off = (int32) SEXT_MDSP (I_GETMDSP (b->w[j])) - group.low;

    if (store) {
        if (j != i)
            j_check (b, fo, j, j);                      /* previous store may have changed it */
        xl (X_R8, ra);
        x_op_m (access == OP_STQ, 0x89, X_R8, X_RDI, X_NOIDX, 0, off);
        }
    else {
        x_op_m (1, access == OP_LDQ ? 0x8B : 0x63, X_RAX, X_RDI, X_NOIDX, 0, off);
        xs (X_RAX, ra);
        }
    }
if (cross || store_miss) {
    unsigned char *done = x_jmp32 ();

    if (cross)
        x_patch32 (cross, jp);
    if (store_miss)
        x_patch32 (store_miss, jp);
    j_prev_reg = J_NO_REG;                              /* the range check used RAX */
    for (j = i; j < group.end; j++) {
        if (store) {
            if (j != i)
                j_check (b, fo, j, j);
            j_store (b, fo, j, b->w[j]);
            }
        else {
            j_load (b, fo, j, b->w[j]);
            j_prev_reg = j_out_reg;
            }
        }
    x_patch32 (done, jp);
    }
return group.end - 1;
}

/* Only plain, unlocked RAM transfers are eligible. The same code may
   be mapped outside PALmode, where the runtime limit is zero. Return
   before executing the instruction for privilege checks or device I/O. */
static void j_pal_physical (JIT_BLK *b, uint32 fo, uint32 i, uint32 w)
{
uint32 ra = I_GETRA (w);
t_bool quad = (w & 0x1000) != 0;

j_ea (I_GETRB (w), jit_pal_disp (w));
x_alu_ri (1, XA_AND, X_RAX, quad ? -8 : -4);
x_op_m (1, 0x3B, X_RAX, X_R15, X_NOIDX, 0, JS (pal_limit));
x_jcc_to (XC_AE, jit_cold);
cold_begin ();
j_slow (b, fo, i);
cold_end ();
x_mov_ri64 (X_RDX, (unsigned long long) (uintptr_t) M);
if (I_GETOP (w) == OP_PAL1F) {
    xl (X_R8, ra);
    x_op_m (quad, 0x89, X_R8, X_RDX, X_RAX, 0, 0);
    }
else if (ra != 31) {
    x_op_m (1, quad ? 0x8B : 0x63, X_RAX, X_RDX, X_RAX, 0, 0);
    xs (X_RAX, ra);
    }
}

static void j_bwx (JIT_BLK *b, uint32 fo, uint32 i, uint32 w)
{
uint32 op = I_GETOP (w), ra = I_GETRA (w);
t_bool store = op == OP_STB || op == OP_STW;
unsigned char *back, *failed;

if (!store && ra == 31)
    return;
j_ea (I_GETRB (w), (int32) SEXT_MDSP (I_GETMDSP (w)));
if (store)
    xl (X_R8, ra);
j_ram_memory (store, (op == OP_STW || op == OP_LDWU) ? 2 : 1, jit_cold);
if (!store)
    xs (X_RAX, ra);
back = jp;
cold_begin ();
x_mov_rr (1, X_RDI, X_RAX);
x_mov_ri32 (X_RSI, w);
x_call_slot (&jit_slot[SL_BWX]);
JB2 (0x85, 0xC0);
failed = x_jcc32 (XC_E);
if (!store)
    x_op_m (1, 0x8B, X_RAX, X_RBX, X_NOIDX, 0, RD (ra));
x_jmp_to (back);
x_patch32 (failed, jp);
j_slow (b, fo, i);
cold_end ();
}

/* A locked load establishes the reservation only after a successful
   access. The miss helper also sets it before returning the result. */

static void j_load (JIT_BLK *b, uint32 fo, uint32 i, uint32 w)
{
uint32 op = I_GETOP (w), ra = I_GETRA (w), rb = I_GETRB (w);
int32 d = (int32) SEXT_MDSP (I_GETMDSP (w));
unsigned char *jc, *back;
void **slot = (op == OP_LDQ_U)? &jit_slot[SL_LDQ_U]:
    ((op == OP_LDL)? &jit_slot[SL_LDL]: ((op == OP_LDQ)? &jit_slot[SL_LDQ]:
    ((op == OP_LDL_L)? &jit_slot[SL_LDL_L]: &jit_slot[SL_LDQ_L])));

j_ea (rb, d);
if (op == OP_LDQ_U)
    x_alu_ri (1, XA_AND, X_RAX, -8);
j_ram_memory (FALSE, (op == OP_LDL || op == OP_LDL_L) ? 4 : 8, jit_cold);
if (op == OP_LDL_L || op == OP_LDQ_L)
    x_mov_mi (0, X_R14, X_NOIDX, 0, jd_lock, 1);
xs (X_RAX, ra);
back = jp;
cold_begin ();
x_mov_rr (1, X_RDI, X_RAX);
x_mov_ri32 (X_RSI, ra);
x_call_slot (slot);
JB2 (0x85, 0xC0);                                       /* test eax, eax */
/* Keep the result available for the next instruction on both paths. */
jc = x_jcc32 (XC_E);
x_op_m (1, 0x8B, X_RAX, X_RBX, X_NOIDX, 0, RD (ra));
x_jmp_to (back);
x_patch32 (jc, jp);
j_slow (b, fo, i);
cold_end ();
}

/* A failed conditional store must not touch the target address. Let
   the helper handle that case and any translation or alignment miss.
   Leave the reservation intact until the checked write completes. */

static void j_store (JIT_BLK *b, uint32 fo, uint32 i, uint32 w)
{
uint32 op = I_GETOP (w), ra = I_GETRA (w), rb = I_GETRB (w);
int32 d = (int32) SEXT_MDSP (I_GETMDSP (w));
unsigned char *back, *jn;
void **slot = (op == OP_STL)? &jit_slot[SL_STL]:
    ((op == OP_STQ)? &jit_slot[SL_STQ]: ((op == OP_STQ_U)? &jit_slot[SL_STQ_U]:
    ((op == OP_STL_C)? &jit_slot[SL_STL_C]: &jit_slot[SL_STQ_C])));
t_bool locked = (op == OP_STL_C) || (op == OP_STQ_C);

j_ea (rb, d);
if (op == OP_STQ_U)
    x_alu_ri (1, XA_AND, X_RAX, -8);
if (locked) {
    x_alu_mi (0, XA_CMP, X_R14, X_NOIDX, 0, jd_lock, 0);
    x_jcc_to (XC_E, jit_cold);
    }
xl (X_R8, ra);
j_ram_memory (TRUE, (op == OP_STL || op == OP_STL_C) ? 4 : 8, jit_cold);
if (locked) {
    if (ra != 31)
        x_mov_mi (1, X_RBX, X_NOIDX, 0, RD (ra), 1);
    x_mov_mi (0, X_R14, X_NOIDX, 0, jd_lock, 0);
    }
back = jp;
cold_begin ();
x_mov_rr (1, X_RDI, X_RAX);                             /* the helper */
x_mov_ri32 (X_RSI, ra);
x_mov_ri32 (X_RDX, i + 1);
x_mov_ri32 (X_RCX, fo + 4 * i + 4);
x_mov_ri32 (X_R8, w);
x_mov_rr (0, X_R9, X_R12);
x_call_slot (slot);
x_alu_ri (0, XA_CMP, X_RAX, 1);
x_jcc_to (XC_E, back);
JB2 (0x85, 0xC0);                                       /* test eax, eax */
jn = x_jcc32 (XC_NE);
j_slow (b, fo, i);
x_patch32 (jn, jp);
x_jmp_to (jit_xw[JIT_STORE_OUT]);                       /* the state is out */
cold_end ();
}

/* Conditional branch on R[ra]: jump over the taken path if not taken. */

static unsigned char *j_cbr_test (uint32 w)
{
uint32 ra = I_GETRA (w);

if (ra == j_prev_reg && j_prev_cc) {
    /* SETcc, MOVZX and MOV preserve CMP flags. Skip the taken path
       directly when the previous Boolean result fails the branch test. */
    switch (I_GETOP (w)) {
        case OP_BLBC: case OP_BEQ: return x_jcc8 (j_prev_cc);
        case OP_BLBS: case OP_BNE: return x_jcc8 (j_prev_cc ^ 1);
        default: break;
        }
    }
switch (I_GETOP (w)) {
    case OP_BLBC: x_test_mb (X_RBX, X_NOIDX, 0, RD (ra), 1); return x_jcc8 (XC_NE);
    case OP_BLBS: x_test_mb (X_RBX, X_NOIDX, 0, RD (ra), 1); return x_jcc8 (XC_E);
    default: break;
    }
if (ra == j_prev_reg)
    x_rr (1, 0x85, X_RAX, X_RAX);
else x_alu_mi (1, XA_CMP, X_RBX, X_NOIDX, 0, RD (ra), 0);
switch (I_GETOP (w)) {
    case OP_BEQ: return x_jcc8 (XC_NE);
    case OP_BNE: return x_jcc8 (XC_E);
    case OP_BLT: return x_jcc8 (XC_GE);
    case OP_BGE: return x_jcc8 (XC_L);
    case OP_BLE: return x_jcc8 (XC_G);
    default: return x_jcc8 (XC_LE);                     /* BGT */
    }
}

#endif

/* Try a Mikasa PAL loop only after observing its backward branch.
   A loop containing an IPR operation or another unsupported instruction
   would leave native code on every iteration. Leave such loops in the
   interpreter. The translated block still checks its live instruction words. */
static t_bool jit_pal_loop_ready (const uint8 *fmem, t_uint64 target, t_uint64 branch)
{
uint32 fo = VA_GETOFF (target), end = VA_GETOFF (branch), i, w;
uint32 ppn = (uint32) (target >> VA_N_OFF);
JIT_PAL_LOOP *loop = &jit_pal_loop[((target >> 2) ^ ppn) & (JIT_PAL_LOOPS - 1)];
const JIT_PAGE *page = ppn < jit_ntab ? jit_tab[ppn] : NULL;

if (branch < target || branch - target >= 4 * JIT_MAX_LEN ||
    (branch >> VA_N_OFF) != ppn)
    return FALSE;                                      /* an event may have changed PC */
if (page && page->blk[fo >> 2])
    return page->blk[fo >> 2]->len >= ((end - fo) >> 2) + 1;
if (loop->target != target || loop->branch != branch) {
    loop->target = target;
    loop->branch = branch;
    loop->visits = 0;
    }
if (++loop->visits < JIT_HOT)
    return FALSE;
loop->visits = 0;
for (i = fo; i <= end; i += 4) {
    memcpy (&w, fmem + i, sizeof (w));
    if (!jit_can (w) || (i != end && jit_last (w)))
        return FALSE;
    }
return TRUE;
}

/* Translate the run that starts at offset fo of the page at fmem (pg is
   its translation page), whose first instruction has fast loop handler h.
   NULL if there is nothing to translate or no room (then
   jit_flush_pending asks for a flush). */

static JIT_BLK *jit_translate (JIT_PAGE *pg, const uint8 *fmem, uint32 fo,
    const void *h)
{
uint32 len, i, w;
#if defined (__x86_64__)
uint32 ra, t;
unsigned char *at, *budget, *loop_body = NULL;
JIT_SITE *s;
#endif
JIT_BLK *b;
size_t bsize;

for (len = 0; (len < JIT_MAX_LEN) && ((fo + 4 * len) <= (VA_M_OFF & ~3)); ) {
    memcpy (&w, fmem + fo + 4 * len, 4);
    if (!jit_can (w))
        break;
    len++;
    if (jit_last (w))
        break;
    }
if (len == 0)
    return NULL;
bsize = (sizeof (JIT_BLK) + len * sizeof (uint32) + 15) & ~((size_t) 15);
/* AArch64 checks the exact size after emission. On x86 leave room for
   both the grouped store and the individual inline fallback accesses. */
if (((size_t) (jit_code + JIT_CODE_SIZE - jit_cold) < (len * 200 + bsize + 1024))
#if defined (__x86_64__)
    || ((size_t) (jit_code + JIT_CODE_SIZE - JIT_COLD_SIZE - jit_hot) < (len * 192 + 1024))
    || ((size_t) (jit_data + JIT_DATA_SIZE - jit_data_ptr) < ((len + 2) * 16))
#endif
    ) {
    jit_flush_pending = TRUE;                           /* full: flush later */
    return NULL;
    }
jit_cold = (uint8 *) (((uintptr_t) jit_cold + 15) & ~((uintptr_t) 15));
#if defined (__APPLE__) && defined (__aarch64__)
/* Both the block descriptor and native instructions live in MAP_JIT. */
pthread_jit_write_protect_np (0);
#endif
b = (JIT_BLK *) jit_cold;
jit_cold = jit_cold + bsize;
b->h = h;
b->len = len;
for (i = 0; i < len; i++)
    memcpy (&b->w[i], fmem + fo + 4 * i, 4);

#if defined (__aarch64__)
t_bool emitted = a64_translate (pg, b, fo);
#if defined (__APPLE__)
pthread_jit_write_protect_np (1);
#endif
if (!emitted) {
    jit_cold = (uint8 *) b;
    return NULL;
    }
#else
jp = jit_hot;
/* Entry from the fast loop and from another run: the base of the words,
   and the events left must cover len. */

b->chain = jp;
x_op_m (1, 0x8D, X_R13, X_RBP, X_NOIDX, 0, (int) (fo + 128));
x_alu_ri (0, XA_CMP, X_R12, (int) len);
cold_begin ();
budget = jp;                                            /* events run out first */
x_mov_ri32 (X_RSI, fo);
x_jmp_to (jit_xw[JIT_NEXT_TAKEN]);
cold_end ();
x_jcc_to (XC_L, budget);

for (i = 0; i < len; i++) {                             /* the instructions */
    j_prev_reg = i != 0 ? j_out_reg : J_NO_REG;
    j_prev_cc = j_out_cc;
    j_out_reg = J_NO_REG;
    j_out_cc = 0;
    w = b->w[i];
    ra = I_GETRA (w);
    if ((i == 0) || jit_isstore (b->w[i - 1])) {        /* a stretch starts */
        uint32 e;

        for (e = i; ((e + 1) < len) && !jit_isstore (b->w[e]); e++)
            ;
        j_prev_reg = J_NO_REG;                          /* j_check may clobber RAX */
        j_check (b, fo, i, e);
        if (i == 0)
            loop_body = jp;
        }
    if (jit_isstore (w))
        loop_body = NULL;
    if (i + 1 < len && (I_GETOP (w) == OP_LDL || I_GETOP (w) == OP_LDQ ||
        I_GETOP (w) == OP_STL || I_GETOP (w) == OP_STQ)) {
        uint32 last = j_memory_group (b, fo, i);

        if (last != i) {
            i = last;
            continue;
            }
        }
    switch (I_GETOP (w)) {

    case OP_IALU: case OP_ILOG: case OP_ISHFT: case OP_IMUL:
        if (I_GETRC (w) != 31)                          /* else fast_nop */
            j_opr (w);
        break;

    case OP_LDA: case OP_LDAH: {
        int32 imm = (I_GETOP (w) == OP_LDA)? (int32) SEXT_MDSP (I_GETMDSP (w)):
            (int32) (I_GETMDSP (w) << 16);
        uint32 rb = I_GETRB (w);

        if (ra == 31)                                   /* fast_nop */
            break;
        if (rb == 31)
            x_mov_mi (1, X_RBX, X_NOIDX, 0, RD (ra), (uint32) imm);
        else if (!es40_fast && (rb == ra) && (imm != 0))
            x_alu_mi (1, XA_ADD, X_RBX, X_NOIDX, 0, RD (ra), imm);
        else if (rb != ra || imm != 0) {
            xl (X_RAX, rb);
            if (imm != 0)
                x_alu_ri (1, XA_ADD, X_RAX, imm);
            xs (X_RAX, ra);
            }
        break;
        }

    case OP_MISC:                                       /* barrier: nothing */
        break;

    case OP_LDBU: case OP_LDWU: case OP_STB: case OP_STW:
        j_bwx (b, fo, i, w);
        break;

    case OP_PAL19: case OP_PAL1D:
        /* A physical PAL page may also be mapped as virtual code. */
        x_alu_mi (1, XA_CMP, X_R15, X_NOIDX, 0, JS (pal_limit), 0);
        x_jcc_to (XC_E, jc_exit_before (b, fo, i, JIT_SLOW, FALSE));
        x_mov_ri64 (X_RDX, (uintptr_t) &ev5_paltemp[w & 31]);
        if (I_GETOP (w) == OP_PAL1D) {
            xl (X_RAX, ra);
            x_op_m (1, 0x89, X_RAX, X_RDX, X_NOIDX, 0, 0);
            }
        else if (ra != 31) {
            x_op_m (1, 0x8B, X_RAX, X_RDX, X_NOIDX, 0, 0);
            xs (X_RAX, ra);
            }
        break;

    case OP_PAL1B: case OP_PAL1F:
        j_pal_physical (b, fo, i, w);
        break;

    case OP_LDQ_U: case OP_LDL: case OP_LDQ: case OP_LDL_L: case OP_LDQ_L:
        if (ra == 31)                                   /* fast_nop */
            break;
        j_load (b, fo, i, w);
        break;

    case OP_STL: case OP_STQ: case OP_STQ_U:
    case OP_STL_C: case OP_STQ_C:
        j_store (b, fo, i, w);
        break;

    case OP_BR: case OP_BSR:                            /* fast_br, fast_bsr */
        if (ra != 31) {                                 /* Ra = PC after it */
            j_link (fo + 4 * i);
            xs (X_RAX, ra);
            }
        j_pcq (fo + 4 * i);
        j_direct (pg, b, fo, i, loop_body, budget);
        break;

    case OP_JMP: {                                      /* fast_jmp */
        unsigned char *far, *none, *nox;

        xl (X_RDX, I_GETRB (w));                        /* in case Ra = Rb */
        if (ra != 31) {
            j_link (fo + 4 * i);
            xs (X_RAX, ra);
            }
        x_alu_ri (1, XA_AND, X_RDX, -4);
        x_op_m (1, 0x0B, X_RDX, X_R15, X_NOIDX, 0, JS (pclow));    /* | PC & 3 */
        j_pcq (fo + 4 * i);
        x_alu_ri (0, XA_SUB, X_R12, (int) (i + 1));
        x_mov_rr (1, X_RAX, X_RDX);                     /* same page? */
        x_op_m (1, 0x33, X_RAX, X_R15, X_NOIDX, 0, JS (pcbase));
        x_shift_ri (1, 5, X_RAX, VA_N_OFF);
        far = x_jcc32 (XC_NE);
        x_mov_rr (0, X_RAX, X_RDX);                     /* keep the target for a miss */
        x_alu_ri (0, XA_AND, X_RAX, (int) (VA_M_OFF & ~3));
        x_mov_ri64 (X_RCX, (unsigned long long) (uintptr_t) &pg->ent[0]);
        x_op_m (1, 0x8B, X_RCX, X_RCX, X_RAX, 1, 0);    /* rcx = ent[off >> 2] */
        x_rr (1, 0x85, X_RCX, X_RCX);
        none = x_jcc32 (XC_E);
        x_jmp_r (X_RCX);
        cold_begin ();
        x_patch32 (far, jp);                            /* another page: as j_xfar */
        x_mov_rr (1, X_RDI, X_RDX);
        x_mov_rr (0, X_RSI, X_R12);
        x_call_slot (&jit_slot[SL_XABS]);
        JB3 (0x48, 0x85, 0xC0);                         /* test rax, rax */
        nox = x_jcc32 (XC_E);
        x_mov_rr (1, X_RBP, X_RDX);
        x_jmp_r (X_RAX);
        x_patch32 (none, jp);
        x_op_m (1, 0x89, X_RDX, X_R15, X_NOIDX, 0, JS (abs));
        x_patch32 (nox, jp);
        x_mov_ri32 (X_RSI, fo + 4 * i + 4);
        x_jmp_to (jit_xw[JIT_ABS]);
        cold_end ();
        break;
        }

    default: {                                          /* conditional branch */
        unsigned char *skip = j_cbr_test (w);

        j_pcq (fo + 4 * i);
        j_direct (pg, b, fo, i, loop_body, budget);
        if (!x_patch8 (skip, jp)) {
            fprintf (stderr, "JIT: branch too long\n");
            abort ();
            }
        break;
        }
        }
    }
j_prev_reg = J_NO_REG;
t = fo + 4 * len;                                       /* ran them all */
if (jit_last (b->w[len - 1]))                           /* it left already */
    ;
else if (t <= (VA_M_OFF & ~3))
    j_chain (pg, b, fo, len, TRUE, b->w[len - 1], t, JIT_NEXT_SEQ);
else if (!pal_mode && (es40_fast || m300x_fast || mikasa_boot_fetch_plain)) {
    /* Fall through the page boundary without recording a taken branch.
       The target fetch still observes the ITB and event deadline. */
    x_mov_mi (0, X_R15, X_NOIDX, 0, JS (ir), b->w[len - 1]);
    j_xfar (len, t, 0);
    }
else j_exit (len, t, TRUE, b->w[len - 1], FALSE, 0, JIT_NEXT_SEQ);
jit_hot = jp;
for (s = pg->sites[fo >> 2]; s != NULL; s = s->next)    /* jumps waiting */
    x_patch32 (s->rel, b->chain);
pg->sites[fo >> 2] = NULL;
#endif
jit_st_runs++;
jit_st_ins += len;
return b;
}

#endif                                                  /* ALPHA_JIT */

/* SET CPU JIT=ENABLE|DISABLE|PAL|NOPAL, SET CPU NOJIT */

static t_bool jit_opt (const char *s, const char *a)    /* s is a, any case */
{
while (*s && *a && (toupper ((unsigned char) *s) == *a))
    s++, a++;
return (*s == 0) && (*a == 0);
}

t_stat cpu_set_jit (UNIT *uptr, int32 val, CONST char *cptr, void *desc)
{
t_bool on = (val != 0), legacy_pal = cpu_legacy_pal_jit;

if ((cptr != NULL) && *cptr) {
    if (val == 0)
        return SCPE_ARG;
    if (jit_opt (cptr, "ENABLE") || jit_opt (cptr, "ENABLED") ||
        jit_opt (cptr, "ON"))
        on = TRUE;
    else if (jit_opt (cptr, "PAL") || jit_opt (cptr, "NOPAL")) {
        on = TRUE;
        legacy_pal = jit_opt (cptr, "PAL");
        }
    else if (jit_opt (cptr, "DISABLE") || jit_opt (cptr, "DISABLED") ||
        jit_opt (cptr, "OFF"))
        on = FALSE;
    else return SCPE_ARG;
    }
#if defined (ALPHA_JIT)
if (on && !jit_init ())
    return sim_messagef (SCPE_NOFNC, "JIT: no executable memory on this host\n");
#else
if (on)
    return sim_messagef (SCPE_NOFNC, "JIT: requires Linux (x86-64 or AArch64) or macOS (Apple silicon) with GCC or Clang\n");
#endif
if (on)
    alpha_fast_cache = TRUE;
if (on != cpu_jit || legacy_pal != cpu_legacy_pal_jit) {
    cpu_jit = on;
    cpu_legacy_pal_jit = legacy_pal;
    fdec_free_all ();                                   /* drop translations */
    }
return SCPE_OK;
}

t_stat cpu_show_jit (FILE *st, UNIT *uptr, int32 val, CONST void *desc)
{
fprintf (st, cpu_jit? "JIT": "NOJIT");
#if defined (ALPHA_JIT)
if (cpu_jit) {
    t_uint64 hb = jit_st_bytes + (t_uint64) (jit_hot - (jit_code + JIT_SHARED_SIZE));
    t_uint64 cb = jit_st_cbytes + (t_uint64) (jit_cold - (jit_code + JIT_CODE_SIZE - JIT_COLD_SIZE));

    fprintf (st, ": %u runs, %u instructions, code %u KB hot %u KB cold, %u flushes, %.1f bytes per instruction hot %.1f cold",
        jit_st_runs, jit_st_ins, (uint32) (hb >> 10), (uint32) (cb >> 10), jit_st_flush,
        jit_st_ins? ((double) hb) / jit_st_ins: 0.0, jit_st_ins? ((double) cb) / jit_st_ins: 0.0);
    if (cpu_model == ALPHA_MODEL_MIKASA_4_266 || cpu_model == ALPHA_PLATFORM_M300X)
        fprintf (st, ", PALcode %s", cpu_legacy_pal_jit ? "enabled" : "disabled");
#if defined (ALPHA_JIT_STATS)
    fprintf (st, "\nJITENT %llu entries, %llu instr; exits seq %llu taken %llu far %llu slow %llu stale %llu store %llu abs %llu",
        (unsigned long long) jit_st_ent, (unsigned long long) jit_st_k,
        (unsigned long long) jit_st_why[0], (unsigned long long) jit_st_why[1], (unsigned long long) jit_st_why[2],
        (unsigned long long) jit_st_why[3], (unsigned long long) jit_st_why[4], (unsigned long long) jit_st_why[5],
        (unsigned long long) jit_st_why[6]);
    fprintf (st, "\nJITXF done %llu fetch %llu norun %llu other %llu ifc %llu cache %llu readi %llu fastloop %llu",
        (unsigned long long) jit_st_xf[0], (unsigned long long) jit_st_xf[1],
        (unsigned long long) jit_st_xf[2], (unsigned long long) jit_st_xf[3],
        (unsigned long long) jit_st_xf[4], (unsigned long long) jit_st_xf[5],
        (unsigned long long) jit_st_xf[6], (unsigned long long) jit_st_xf[7]);
    fprintf (st, "\nJITLDF unal %llu addr %llu spage %llu dtlbmiss %llu dtlbhit %llu access %llu nomem %llu ev6 %llu",
        (unsigned long long) jit_st_ldf[0], (unsigned long long) jit_st_ldf[1], (unsigned long long) jit_st_ldf[2],
        (unsigned long long) jit_st_ldf[3], (unsigned long long) jit_st_ldf[4], (unsigned long long) jit_st_ldf[5],
        (unsigned long long) jit_st_ldf[6], (unsigned long long) jit_st_ldf[7]);
    {
    uint32 o, f, n;

    for (o = 0; o < 2; o++)
        for (f = 0, n = 0; f < 64; f++)
            if (jit_st_seq[o][f] > 20000) {
                if ((n++ % 8) == 0) fprintf (st, "\nJITSEQ%s", o? "RUN": "NORUN");
                fprintf (st, " %02X:%llu", f, (unsigned long long) jit_st_seq[o][f]);
                }
    }
    fprintf (st, "\nJITCOLD ld %llu st %llu fill %llu",
        (unsigned long long) jit_st_cold[0], (unsigned long long) jit_st_cold[1], (unsigned long long) jit_st_cold[2]);
    {
    uint32 o, f, n;

    for (o = 0; o < 3; o++)
        for (f = 0, n = 0; f < 128; f++)
            if (jit_st_opr[o][f] > 100000) {
                if ((n++ % 8) == 0) fprintf (st, "\nJITOPR%u", o);
                fprintf (st, " %02X:%llu", f, (unsigned long long) jit_st_opr[o][f]);
                }
    }
    {
    uint32 o, f, n;

    for (o = 0; o < 2; o++)
        for (f = 0, n = 0; f < 64; f++)
            if (jit_st_slow[o][f] > 20000) {
                if ((n++ % 8) == 0) fprintf (st, "\nJITSLOW%s", o? "PAL": "USR");
                fprintf (st, " %02X:%llu", f, (unsigned long long) jit_st_slow[o][f]);
                }
    }
    fprintf (st, "\nJITEPOCH checks %llu flushes %llu first %llu gen %llu asn %llu spage %llu acc %llu dcok %llu qmode %llu qgen %llu qrange %llu mem %llu",
        (unsigned long long) jit_st_ep[0], (unsigned long long) jit_st_ep[1], (unsigned long long) jit_st_ep[2],
        (unsigned long long) jit_st_ep[3], (unsigned long long) jit_st_ep[4], (unsigned long long) jit_st_ep[5],
        (unsigned long long) jit_st_ep[6], (unsigned long long) jit_st_ep[7], (unsigned long long) jit_st_ep[8],
        (unsigned long long) jit_st_ep[9], (unsigned long long) jit_st_ep[10], (unsigned long long) jit_st_ep[11]);
#endif
    }
#if defined (ALPHA_JIT_STATS)
if (cpu_jit && (getenv ("ALPHA_JIT_DUMP") != NULL)) {      /* for perf */
    FILE *df = fopen (getenv ("ALPHA_JIT_DUMP"), "wb");

    if (df != NULL) {
        fwrite (jit_code, 1, (size_t) (jit_hot - jit_code), df);
        fclose (df);
        }
    fprintf (st, "\nJITBASE %p %lu", (void *) jit_code, (unsigned long) (jit_hot - jit_code));
    }
#endif
#endif
return SCPE_OK;
}

t_stat cpu_set_cache (UNIT *uptr, int32 val, CONST char *cptr, void *desc)
{
if ((cptr == NULL) || (*cptr == 0))
    return SCPE_MISVAL;
if (MATCH_CMD (cptr, "ENABLE") == 0)
    alpha_fast_cache = TRUE;
else if (MATCH_CMD (cptr, "DISABLE") == 0) {
    alpha_fast_cache = FALSE;
    cpu_jit = FALSE;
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
    MEM_WRITE_HOOK (fpa, fdat, L_LONG);
    goto fast3_store_done;

fast3_stq:
    fea = FAST_MEM_EA;
    if ((fea & 7) || !fast_dpa_mapped (fea, fwacc, fspage, &fpa))
        goto fast3_exit_slow;
    FAST_COMMIT;
    fdat = R[ra];
    M[fpa >> 3] = fdat;
    FAST_SYNC_OUT;
    MEM_WRITE_HOOK (fpa, fdat, L_QUAD);
    goto fast3_store_done;

fast3_stq_u:
    fea = FAST_MEM_EA & ~7;
    if (!fast_dpa_mapped (fea, fwacc, fspage, &fpa))
        goto fast3_exit_slow;
    FAST_COMMIT;
    fdat = R[ra];
    M[fpa >> 3] = fdat;
    FAST_SYNC_OUT;
    MEM_WRITE_HOOK (fpa, fdat, L_QUAD);
    goto fast3_store_done;

fast3_jmp:                                           /* JMP, JSR, RET, JSR_CO */
    FAST_COMMIT;                                    /* trace hooks are off */
    FAST_PCQ;
    fdat = R[rb];                                   /* in case Ra = Rb */
    if (ra != 31) R[ra] = fpc & ~((t_uint64) 3);
    fpc = (fdat & ~((t_uint64) 3)) | (fpc & 3);
    FAST_NEXT;

fast3_br:                                            /* BR, BSR */
    if (vms_idle_hook_branch (w))                   /* VMS idle branch */
        goto fast3_exit_slow;
    FAST_COMMIT;
    FAST_PCQ;
    if (ra != 31) R[ra] = fpc & ~((t_uint64) 3);
    FAST_BRANCH;
    FAST_NEXT;

fast3_blbc:
    if (vms_idle_blbc (w)) goto fast3_exit_slow;
    FAST_COND_BR ((R[ra] & 1) == 0);

fast3_beq:
    if (alpha_idle_beq (w)) goto fast3_exit_slow;
    FAST_COND_BR (R[ra] == 0);

fast3_blt:
    FAST_COND_BR (R[ra] & Q_SIGN);

fast3_ble:
    FAST_COND_BR ((R[ra] == 0) || (R[ra] & Q_SIGN));

fast3_blbs:
    if (w == VMS_IDLE_BLBS) goto fast3_exit_slow;
    FAST_COND_BR ((R[ra] & 1) != 0);

fast3_bne:
    if (vms_idle_mask_branch (w))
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
        !FAST_MMU_OK || !dmapen ||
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

#if defined (ALPHA_JIT)
#define PAL_LOOP_BACKEDGE() do { \
    if (pal_mode && cpu_jit && cpu_legacy_pal_jit && cpu_model == ALPHA_PLATFORM_MIKASA && \
        PC <= inst_pc && (inst_pc - PC) < 4 * JIT_MAX_LEN && \
        (PC >> VA_N_OFF) == (inst_pc >> VA_N_OFF)) \
        pal_backedge = inst_pc; \
    } while (0)
#else
#define PAL_LOOP_BACKEDGE() do { } while (0)
#endif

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
t_uint64 pal_backedge;

tlb_order_dirty ();                                     /* SCP may have changed TLB entries */
alpha_getenv_flush ();
if (cpu_model == ALPHA_PLATFORM_MIKASA) {
    mikasa_refresh_trace_flags ();
    trace_jmp_post = getenv ("MIKASA_TRACE_JMP_POST") != NULL;
    trace_postinit = getenv ("MIKASA_TRACE_EXECINIT_POSTINIT_STDOUT") != NULL;
    trace_alloc = getenv ("MIKASA_TRACE_EXEC_ALLOC_CPU") != NULL;
    }
mikasa_mmu_update_quiet ();                             /* cpu_model may change */
PC = PC | pc_align;                                     /* put PC together */
if (cpu_model == ALPHA_PLATFORM_ES40)
    ev6_pcc_sync (TRUE);
abortval = setjmp (save_env);                           /* set abort hdlr */
if (abortval != 0) {                                    /* exception? */
    if (abortval < 0) {                                 /* SCP stop? */
        if (cpu_model == ALPHA_PLATFORM_ES40)
            ev6_pcc_sync (FALSE);
        PCC_L = PCC_L & M32;
        pcq_r->qptr = pcq_p;                            /* update pc q ptr */
        pc_align = ((uint32) PC) & 3;                   /* separate PC<1:0> */
        PC = PC & 0xFFFFFFFFFFFFFFFC;
        return -abortval;
        }
    reason = pal_proc_excp (abortval);                  /* pal processing */
    }
else reason = 0;
pal_backedge = M64;
tlb_set_cm (-1);                                        /* resync cm */
itlb_gen++;                                             /* console may have changed TLBs */
itlb_cgen++;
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
es40_fast = cpu_model == ALPHA_PLATFORM_ES40 && fast_loop_ok && alpha_fast_cache;
#if defined (ALPHA_JIT) && defined (__x86_64__)
/* Select the transfer helpers once per run. The JIT can be enabled
   before model selection and its shared code survives a CPU reset. */
if (jit_slot != NULL) {
    jit_slot[SL_XFAR] = (void *) (es40_fast ? jit_ev6_xfer_far : jit_xfer_far);
    jit_slot[SL_XABS] = (void *) (es40_fast ? jit_ev6_xfer_abs : jit_xfer_abs);
    }
#endif

intr_summ = pal_eval_intr (1);                          /* eval interrupts */

/* Main instruction loop */

while (reason == 0) {

    int32 i;
    uint32 op, ra, rb, rc, fnc, sc, s32, t32;
    t_uint64 inst_pc;
    t_int64 s1, s2, sr;
    t_uint64 ea, dsp, rbv, res, s64, t64;
    uint32 np_ir = 0;                                   /* fast_newpage: word ReadI_page read */
    t_bool np_pre = FALSE;                              /* np_ir is the fetch below */

    if ((sim_interval <= 0) | (intr_summ != 0) |        /* anything to do? */
        stop_check) {

        if (cpu_astop) {                                /* debug stop? */
            cpu_astop = 0;                              /* clear */
            reason = SCPE_STOP;                         /* stop simulation */
            break;
            }

        if (sim_interval <= 0) {                        /* chk clock queue */
#if defined (ALPHA_STATE_TRACE)
            alpha_state_trace ();
#endif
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
   pending interrupt, trace, debug, breakpoint or pre-instruction hook.
   PALcode uses physical instruction pages with mapped data accesses.
   Other execution uses the fast fetch page or a checked EV6 transfer.
   The platform must allow fast MMU access and have data mapping enabled.
   The loop keeps dtlb_spage, cm_racc and cm_wacc in registers.
   Each instruction is checked before it
   changes anything; one it cannot run whole (other opcode, unaligned or
   slow access, idle branch, page change) leaves the loop untouched and
   runs below as before.  Synchronize state around device stores and
   PAL hardware instructions, which can fault or reschedule events.

   Instructions are dispatched through the decoded instruction cache (see
   FAST_DEC): each entry goes straight to a handler made for its opcode
   and function (register or literal operand), with the instructions that
   do nothing (operates to R31, LDA and loads to R31) sent to fast_nop and
   the ones the loop does not run sent to fast_exit_slow.  An entry is
   used only if its word is the word fetched now; otherwise fast_decode
   fills it again.

   The loop dispatches with computed gotos (a GCC extension), repeated at
   the end of every instruction.  Other compilers skip the fast loop. */

#if defined (__GNUC__) && defined (__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    if (alpha_fast_cache && fast_loop_ok && (intr_summ == 0) &&
        FAST_MMU_OK && dmapen &&
        (pal_mode ? (cpu_jit && PC < MEMSIZE &&
         (es40_fast || (cpu_legacy_pal_jit && (m300x_fast || pal_backedge != M64)))) :
         (es40_fast || (PC >> VA_N_OFF) == ifc_fast_vpage))) {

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
        t_uint64 fvpage = ifc_fast_vpage;               /* the page; fast_newpage changes it */
        const uint8 *fmem = (const uint8 *) ifc_fast_mem;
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
#if defined (ALPHA_JIT)
        JIT_PAGE *fjpage = NULL;                        /* translations, or NULL */
        JIT_BLK *fjb;
        uint32 fjk, fjn;
        t_bool pal_probe = FALSE;

        if (jit_flush_pending)                          /* code buffer full */
            fdec_free_all ();
        jit_ep_ok = FALSE;                              /* a run of the fast loop */
#endif

        /* PAL entry has already selected the active registers in R.
           Mikasa can fetch a physical page from a firmware shadow. */
        if (pal_mode) {
            fvpage = fpc >> VA_N_OFF;
            fmoff = (uintptr_t) fvpage << VA_N_OFF;
            fmem = is_mikasa ? mikasa_pal_fetch_page (fmoff) : (const uint8 *) M + fmoff;
#if defined (ALPHA_JIT)
            if (is_mikasa && (!fmem || !jit_pal_loop_ready (fmem, fpc, pal_backedge)))
                goto fast_exit_slow;
#endif
            pal_backedge = M64;
            }
        /* After an event or HW_RET the first EV6 instruction may already
           cross a page. Use the usual checked fetch immediately, otherwise
           short sequences can miss the fast page on every trip. */
        if ((fpc >> VA_N_OFF) != fvpage) {
            if (fint <= 0)
                goto fast_exit_top;
            goto fast_newpage;
            }
        if ((fmem == NULL) || (!pal_mode && (uintptr_t) fmem < (uintptr_t) M) ||
            (fmoff & VA_M_OFF) || ((fmoff >> VA_N_OFF) >= fdec_ntab))
            goto fast_exit_slow;                        /* not a memory page */
        fdec = fdec_tab[fmoff >> VA_N_OFF];
        if ((fdec == NULL) &&
            ((fdec = fdec_alloc ((uint32) (fmoff >> VA_N_OFF), &&fast_decode)) == NULL))
            goto fast_exit_slow;
#if defined (ALPHA_JIT)
        if (cpu_jit)
            fjpage = jit_page_get ((uint32) (fmoff >> VA_N_OFF));
        if (pal_mode && is_mikasa && fjpage) {
            uint32 slot = VA_GETOFF (fpc) >> 2;

            if (!fjpage->blk[slot]) {
                fjpage->cnt[slot] = JIT_HOT - 1;
                pal_probe = TRUE;
                }
            }
#endif

#define FAST_NEXT       if (fint <= 0) goto fast_exit_top; \
                        if ((fpc >> VA_N_OFF) != fvpage) goto fast_newpage; \
                        fo = ((uint32) fpc) & (VA_M_OFF & ~3); \
                        memcpy (&w, fmem + fo, sizeof (w)); \
                        fe = (FAST_DEC *) (((uint8 *) fdec) + \
                            fo * (sizeof (FAST_DEC) / sizeof (w))); \
                        if (fe->w != w) goto fast_decode; \
                        goto *fe->h
#if defined (ALPHA_JIT)                                 /* at run starts */
#define FAST_NEXT_H     if (fint <= 0) goto fast_exit_top; \
                        if ((fpc >> VA_N_OFF) != fvpage) goto fast_newpage; \
                        fo = ((uint32) fpc) & (VA_M_OFF & ~3); \
                        memcpy (&w, fmem + fo, sizeof (w)); \
                        fe = (FAST_DEC *) (((uint8 *) fdec) + \
                            fo * (sizeof (FAST_DEC) / sizeof (w))); \
                        if (fe->w != w) goto fast_decode; \
                        if ((fjpage != NULL) && (fe->h != &&fast_jit)) \
                            goto fast_jit_count; \
                        goto *fe->h
                                                        /* the translation at fpc, if it is on the fast page and */
#define FAST_JIT_PROBE  if ((fjpage != NULL) && (fint > 0) && \
                            ((fpc >> VA_N_OFF) == fvpage)) { \
                            fo = ((uint32) fpc) & (VA_M_OFF & ~3); \
                            fjb = fjpage->blk[fo >> 2]; \
                            if ((fjb != NULL) && ((uint32) fint >= fjb->len)) \
                                goto fast_jit_run; \
                            }                           /* the events last (else as FAST_NEXT_H) */
#else
#define FAST_NEXT_H     FAST_NEXT
#define FAST_JIT_PROBE
#endif
#if defined (ALPHA_STATE_TRACE)
#define FAST_COMMIT     (st_win? st_ins (fpc, w): 0), fint = fint - 1, fpcc = fpcc + fpcc_add, \
                        fpc = (fpc + 4) & M64, fir = w
#else
#define FAST_COMMIT     fint = fint - 1, fpcc = fpcc + fpcc_add, \
                        fpc = (fpc + 4) & M64, fir = w
#endif
#define FAST_SYNC_OUT   PC = fpc, sim_interval = fint, \
                        alpha_pcc_fx.q = fpcc, ir = fir
#define FAST_PCQ        pcq[pcq_p = (pcq_p - 1) & PCQ_MASK] = (fpc - 4) & M64
#define FAST_IMM        ((t_uint64) (t_int64) fe->imm)
#define FAST_BRANCH     fpc = (fpc + FAST_IMM) & M64
#define FAST_RA         R[I_GETRA (w)]
#define FAST_COND_BR(c) FAST_COMMIT; \
                        if (c) { FAST_PCQ; FAST_BRANCH; FAST_NEXT_H; } \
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

        /* Resume translated code after an event or PAL transition.
           The block checks its words and the remaining event budget. */
        FAST_JIT_PROBE;
        FAST_NEXT_H;                                    /* counts run starts (JIT) */

        FAST_IALU_FNCS (FAST_OPR, ialu, r)
        FAST_IALU_FNCS (FAST_OPR, ialu, l)
        FAST_ILOG_FNCS (FAST_OPR, ilog, r)
        FAST_ILOG_FNCS (FAST_OPR, ilog, l)
        FAST_ISHFT_FNCS (FAST_OPR, ishft, r)
        FAST_ISHFT_FNCS (FAST_OPR, ishft, l)

    fast_call_pal:
        /* Keep reserved functions and pending traps on the ordinary path.
           ev6_call_pal checks privilege and selects the PAL shadow bank. */
        if (!es40_fast || trap_summ || (I_GETPAL (w) & ~0xBFu))
            goto fast_exit_slow;
        FAST_COMMIT;
        FAST_SYNC_OUT;
        reason = ev6_call_pal (I_GETPAL (w));
        continue;

    fast_pal_hw:
        /* Decoded pages can be shared with a virtual mapping. Leave
           privilege checks for non-PAL execution to the ordinary path. */
        if (!pal_mode || trap_summ || (!es40_fast && !m300x_fast))
            goto fast_exit_slow;
        FAST_COMMIT;
        FAST_SYNC_OUT;                                  /* faults see the advanced PC */
        if (es40_fast)
            reason = ev6_hw_instruction (w);
        else {
            switch (I_GETOP (w)) {
            case OP_PAL19: reason = pal_19 (w); break;
            case OP_PAL1B: reason = pal_1b (w); break;
            case OP_PAL1D: reason = pal_1d (w); break;
            case OP_PAL1E: reason = pal_1e (w); break;
            default:       reason = pal_1f (w); break;
                }
            }
        intr_summ = pal_mode ? 0 : pal_eval_intr (1);
        /* HW_RET changes the fetch from physical to virtual. Resume only
           after checking interrupts, and fetch through the virtual ITB even
           if the return address has the same page number as the PALcode. */
        if (es40_fast && !pal_mode && !reason && !intr_summ && dmapen &&
            fint > 0 && I_GETOP (w) == OP_PAL1E) {
            fpc = PC;
            goto fast_newpage;
            }
        if (reason || !pal_mode || PC != fpc || !dmapen)
            continue;
        /* IPR writes can change access rights, translations and counters.
           Device accesses can also reschedule the next event. */
        fint = sim_interval;
        fpcc = alpha_pcc_fx.q;
        fpcc_add = alpha_pcc_add;
        fspage = dtlb_spage;
        fracc = cm_racc;
        fwacc = cm_wacc;
#if defined (ALPHA_JIT)
        jit_ep_ok = FALSE;
#endif
        FAST_JIT_PROBE;
        FAST_NEXT_H;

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
        MEM_WRITE_HOOK (fpa, fdat, L_LONG);
        goto fast_store_done;

    fast_stq:
        fea = FAST_MEM_EA;
        if ((fea & 7) || !fast_dpa_mapped (fea, fwacc, fspage, &fpa))
            goto fast_exit_slow;
        FAST_COMMIT;
        fdat = FAST_RA;
        M[fpa >> 3] = fdat;
        FAST_SYNC_OUT;
        MEM_WRITE_HOOK (fpa, fdat, L_QUAD);
        goto fast_store_done;

    fast_stq_u:
        fea = FAST_MEM_EA & ~7;
        if (!fast_dpa_mapped (fea, fwacc, fspage, &fpa))
            goto fast_exit_slow;
        FAST_COMMIT;
        fdat = FAST_RA;
        M[fpa >> 3] = fdat;
        FAST_SYNC_OUT;
        MEM_WRITE_HOOK (fpa, fdat, L_QUAD);
        goto fast_store_done;

    fast_jmp:                                           /* JMP, JSR, RET, JSR_CO */
        FAST_COMMIT;                                    /* trace hooks are off */
        FAST_PCQ;
        fdat = R[I_GETRB (w)];                          /* in case Ra = Rb */
        if (I_GETRA (w) != 31) FAST_RA = fpc & ~((t_uint64) 3);
        fpc = (fdat & ~((t_uint64) 3)) | (fpc & 3);
        FAST_NEXT_H;

    fast_br:                                            /* BR, BSR to R31 */
        FAST_COMMIT;
        FAST_PCQ;
        FAST_BRANCH;
        FAST_NEXT_H;

    fast_bsr:                                           /* BR, BSR, Ra not 31 */
        FAST_COMMIT;
        FAST_PCQ;
        FAST_RA = fpc & ~((t_uint64) 3);
        FAST_BRANCH;
        FAST_NEXT_H;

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

#if defined (ALPHA_JIT)
    fast_jit_count:                                     /* fe: run start, no code */
        pal_probe = FALSE;
        if (++fjpage->cnt[fo >> 2] < JIT_HOT)
            goto *fe->h;
        fjpage->cnt[fo >> 2] = 0;
        fjb = jit_translate (fjpage, fmem, fo, fe->h);
        if (fjb == NULL) {
            uint32 fo2 = fo + 4;                        /* not one: the next? */
            FAST_DEC *fe2 = fe + 1;

            if ((fo2 <= (VA_M_OFF & ~3)) && (fe2->h != &&fast_jit) &&
                (memcmp (&fe2->w, fmem + fo2, 4) == 0) &&
                (fjpage->blk[fo2 >> 2] == NULL) &&
                ((fjb = jit_translate (fjpage, fmem, fo2, fe2->h)) != NULL)) {
                fjpage->blk[fo2 >> 2] = fjb;
                fjpage->ent[fo2 >> 2] = fjb->chain;
                fe2->h = &&fast_jit;
                }
            goto *fe->h;
            }
        fjpage->blk[fo >> 2] = fjb;
        fjpage->ent[fo >> 2] = fjb->chain;
        fe->h = &&fast_jit;
        /* fall through */

    fast_jit:                                           /* fe has a translation */
        fjb = fjpage->blk[fo >> 2];
        if ((uint32) fint < fjb->len)                   /* events before its end */
            goto *fjb->h;
    fast_jit_run:                                       /* fjb is the run at fo */
        /* Select the rows before filling the adjacent run state. */
        if (!jit_ep_ok) {
            jit_active = &jit_banks[es40_fast ? dtlb_cm : MODE_K];
            jit_epoch_check (fspage, fracc, fwacc);
            jit_ep_ok = TRUE;
            }
        jit_st.pcbase = fpc & ~((t_uint64) (VA_M_OFF & ~3));
        jit_st.pclink = jit_st.pcbase & ~((t_uint64) 3);
        jit_st.pclow = jit_st.pcbase & 3;
        jit_st.pcc0 = fpcc;
        jit_st.pccadd = fpcc_add;
        jit_st.fint0 = fint;
        jit_st.pal_limit = pal_mode ? MEMSIZE : 0;
        jit_st.spage = fspage;
        jit_st.racc = fracc;
        jit_st.wacc = fwacc;
        jit_st.vpage = fvpage;
        jit_st.fmem = fmem;
        jit_st.moved = 0;
#if defined (__aarch64__)
        if (jit_flush_pending)                          /* a page may no longer be executable */
            goto fast_exit_slow;
        fjk = a64_run (fmem, fjpage, fjb, fo, fint);
#else
        fjk = jit_tramp (fmem, R, fint, fjb->chain, jit_ctx.row);
#endif
        if (jit_st.moved) {                             /* went on in other pages: */
            jit_st.moved = 0;                           /* the fast page is the last */
            if (es40_fast) {
                JIT_EV6_FETCH *cache;

                fvpage = jit_st.pcbase >> VA_N_OFF;
                cache = &jit_ev6_fetch[fvpage & (JIT_EV6_PAGES - 1)];
                fmem = (const uint8 *) cache->fetch.mem;
                /* A failed transfer may already have fetched the next page. */
                if (fjk != JIT_FAR && fjk != JIT_ABS) {
                    ifc = cache->fetch;
                    ifc_fast_mem = ifc.mem;
                    ifc_fast_vpage = fvpage;
                    }
                }
            else {
                fvpage = jit_st.vpage;
                fmem = jit_st.fmem;
                }
            fmoff = (uintptr_t) fmem - (uintptr_t) M;
            fdec = fdec_tab[fmoff >> VA_N_OFF];
            fjpage = jit_tab[fmoff >> VA_N_OFF];
            }
        fjn = (uint32) (fint - (int32) jit_st.rem);     /* instructions run */
        JIT_STAT (jit_st_ent++);
        JIT_STAT (jit_st_why[fjk & 7]++);
        JIT_STAT (jit_st_k += fjn);
        if (fjk == JIT_STORE_OUT)                       /* state is in PC etc. */
            goto fast_store_done;
        if (fjn != 0) {                                 /* as FAST_COMMIT fjn times */
            fint = (int32) jit_st.rem;
            fpcc = fpcc + (t_uint64) fjn * fpcc_add;
            fir = jit_st.ir;
            }
        fpc = (jit_st.pcbase + jit_st.off) & M64;
#if defined (ALPHA_JIT_STATS)
        if (fjk == JIT_NEXT_SEQ)
            jit_st_seq[(fjpage->blk[(((uint32) fpc) & VA_M_OFF) >> 2] != NULL)][I_GETOP (((const uint32 *) fmem)[(((uint32) fpc) & VA_M_OFF) >> 2])]++;
#endif
        switch (fjk) {

        case JIT_NEXT_SEQ:                              /* next instruction */
            FAST_NEXT_H;

        case JIT_NEXT_TAKEN:                            /* after FAST_COND_BR */
            FAST_NEXT_H;

        case JIT_FAR:                                   /* to another page */
            fpc = (fpc + (t_uint64) (t_int64) jit_st.rel) & M64;
            FAST_JIT_PROBE;
            FAST_NEXT_H;

        case JIT_ABS:                                   /* after fast_jmp */
            fpc = jit_st.abs;
            FAST_JIT_PROBE;
            FAST_NEXT_H;

        case JIT_SLOW:                                  /* main loop runs it */
            goto fast_exit_slow;

        default:                                        /* JIT_STALE at fpc */
            fo = (uint32) jit_st.rel;                   /* drop the run there */
            fe = fdec + (fo >> 2);
            if (fjpage->blk[fo >> 2] != NULL) {
                if (fe->h == &&fast_jit)
                    fe->h = fjpage->blk[fo >> 2]->h;    /* back to the fast loop */
                fjpage->blk[fo >> 2] = NULL;
                fjpage->ent[fo >> 2] = NULL;
                }
            FAST_NEXT;
            }
#endif

    fast_decode:                                        /* fill entry fe for w */
        fe->w = w;
        fe->imm = 0;
        switch (I_GETOP (w)) {

        case OP_PAL19: case OP_PAL1B: case OP_PAL1D: case OP_PAL1E: case OP_PAL1F:
            fh = (es40_fast || m300x_fast) ? &&fast_pal_hw : &&fast_exit_slow;
            break;

        case OP_PAL:
            fh = es40_fast ? &&fast_call_pal : &&fast_exit_slow;
            break;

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
            if (vms_idle_hook_branch (w))                /* VMS idle branch */
                fh = &&fast_exit_slow;
            else fh = (I_GETRA (w) == 31)? &&fast_br: &&fast_bsr;
            break;

        case OP_BLBC:
            fh = vms_idle_blbc (w) ? &&fast_exit_slow : &&fast_blbc;
            goto fast_dec_br;
        case OP_BEQ:
            fh = alpha_idle_beq (w) ? &&fast_exit_slow : &&fast_beq;
            goto fast_dec_br;
        case OP_BLT:  fh = &&fast_blt;  goto fast_dec_br;
        case OP_BLE:  fh = &&fast_ble;  goto fast_dec_br;
        case OP_BLBS:
            fh = w == VMS_IDLE_BLBS ? &&fast_exit_slow : &&fast_blbs;
            goto fast_dec_br;
        case OP_BGE:  fh = &&fast_bge;  goto fast_dec_br;
        case OP_BGT:  fh = &&fast_bgt;  goto fast_dec_br;
        case OP_BNE:
            if (vms_idle_mask_branch (w))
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
#if defined (ALPHA_JIT)
        if (pal_probe)
            goto fast_jit_count;
#endif
        goto *fh;

    fast_store_done:                                    /* after the call */
#if defined (ALPHA_JIT)
        jit_ep_ok = FALSE;                              /* the store may have changed it */
#endif
        fpc = PC;                                       /* read state again */
        fint = sim_interval;
        fpcc = alpha_pcc_fx.q;
        fpcc_add = alpha_pcc_add;
        fir = ir;
        fspage = dtlb_spage;
        fracc = cm_racc;
        fwacc = cm_wacc;
        if (pal_mode || (intr_summ != 0) || (trap_summ != 0) ||
            !FAST_MMU_OK || !dmapen ||
            (ifc_fast_vpage != fvpage) ||
            ((const uint8 *) ifc_fast_mem != fmem))
            goto fast_exit_top;
        FAST_NEXT_H;

    fast_newpage:                                       /* fpc is not on the fast page */
        if (pal_mode)
            goto fast_exit_top;                         /* select the next physical page */
        /* The main loop does this for the first instruction on another
           page: it counts the instruction, fetches it with ReadI, which
           translates the page and makes it the fetch cache page, and takes
           the page as the fast fetch page at the next instruction.  Here
           the fast loop does the same fetch and goes on with the page.  An
           exception in it leaves the state the main loop has when ReadI
           runs: the instruction counted, ir not fetched yet. */
        if (!mikasa_boot_fetch_plain && !m300x_fast && !es40_fast)
            goto fast_exit_slow;
#if defined (ALPHA_JIT)
        if (jit_flush_pending)                          /* the entry frees all */
            goto fast_exit_slow;
        if (jit_np_pre) {                               /* jit_xfer did the fetch */
            jit_np_pre = FALSE;
            np_ir = jit_np_ir;
            np_pre = TRUE;
            goto fast_exit_slow;
            }
#endif
        if (!(IFC_HIT (fpc) && (ifc.mem != NULL)) && (es40_fast || !itlb_xfer_page (fpc))) {
            PC = fpc, sim_interval = fint - 1,
                alpha_pcc_fx.q = fpcc + fpcc_add, ir = fir;
            JIT_STAT (jit_st_xf[7]++);
            if (!ReadI_page (fpc, &np_ir)) {            /* not for the fast loop */
                np_pre = TRUE;                          /* the fetch below has it */
                goto fast_exit_slow;
                }
            }
        {
        const uint8 *nmem = (const uint8 *) ifc.mem;
        uintptr_t noff = (uintptr_t) nmem - (uintptr_t) M;
        FAST_DEC *nd;

        if (((uintptr_t) nmem < (uintptr_t) M) ||
            (noff & VA_M_OFF) || ((noff >> VA_N_OFF) >= fdec_ntab))
            goto fast_exit_slow;                        /* not a memory page */
        nd = fdec_tab[noff >> VA_N_OFF];
        if ((nd == NULL) &&
            ((nd = fdec_alloc ((uint32) (noff >> VA_N_OFF), &&fast_decode)) == NULL))
            goto fast_exit_slow;
        ifc_fast_mem = ifc.mem;                         /* as the main loop does */
        ifc_fast_vpage = ifc.vpage;
        fvpage = ifc.vpage;
        fmem = nmem;
        fmoff = noff;
        fdec = nd;
#if defined (ALPHA_JIT)
        fjpage = cpu_jit? jit_page_get ((uint32) (noff >> VA_N_OFF)): NULL;
#endif
        }
        FAST_JIT_PROBE;
        FAST_NEXT_H;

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
#undef FAST_NEXT_H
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

#if defined (__GNUC__) && defined (__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    if (!alpha_fast_cache && fast_loop_ok && !pal_mode && (intr_summ == 0) &&
        FAST_MMU_OK && dmapen &&
        ((PC >> VA_N_OFF) == ifc_fast_vpage)) {
        if (alpha_fast_loop3 ())                        /* 1: loop head */
            continue;
        }
#endif

    pal_backedge = M64;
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
    else if (pal_mode && !np_pre && !is_mikasa && (PC < MEMSIZE)) {
        t_uint64 iq = M[PC >> 3];                       /* PAL fetch: physical, as ReadI and ReadPL */

        ir = (PC & 4)? (uint32) (iq >> 32): (uint32) iq;
        }
    else ir = np_pre? np_ir: ReadI (PC);                /* get instruction */
#if defined (ALPHA_STATE_TRACE)
    if (st_win) st_ins (inst_pc, ir);
#endif
    op = I_GETOP (ir);                                  /* get opcode */
    JIT_STAT (jit_st_slow[pal_mode != 0][op]++);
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
        if (sim_idle_enab && vms_idle_hook_branch (ir) && vms_idle_hook_return (inst_pc, ir))
            alpha_scheduler_idle ();
        PCQ_ENTRY;
        if (ra != 31) R[ra] = PC & ~((t_uint64) 3);     /* save PC */
        dsp = I_GETBDSP (ir);
        PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;       /* branch */
        PAL_LOOP_BACKEDGE ();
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
            if (sim_idle_enab && ir == VMS83_IDLE_BLBC && R[5] == 1 && (R[27] & 1) && R[24] == 0 &&
                alpha_vms_idle_branch (inst_pc, vms83_idle_mask_prefix,
                                       sizeof (vms83_idle_mask_prefix)))
                alpha_scheduler_idle ();
            if (sim_idle_enab && ir == VMS84_IDLE_BLBC && R[5] == 0 && R[24] == 1 && (R[28] & 1) && R[26] == 0 &&
                alpha_vms_idle_branch (inst_pc, vms84_idle_prefix,
                                       sizeof (vms84_idle_prefix)))
                alpha_scheduler_idle ();
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            PAL_LOOP_BACKEDGE ();
            }
        break;

    case OP_BEQ:                                        /* BEQ */
        if (R[ra] == 0) {                               /* R == 0? */
            if (sim_idle_enab && alpha_idle_beq (ir) &&
                (ir == VMS_IDLE_BEQ ?
                 (R[22] == R[0] && alpha_vms_idle_branch (inst_pc, vms83_idle_prefix,
                                                          sizeof (vms83_idle_prefix))) :
                 alpha_unix_idle_branch (inst_pc, ir)))
                alpha_scheduler_idle ();
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            PAL_LOOP_BACKEDGE ();
            }
        break;

    case OP_BLT:                                        /* BLT */
        if (R[ra] & Q_SIGN) {                           /* R<63> == 1? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            PAL_LOOP_BACKEDGE ();
            }
        break;

    case OP_BLE:                                        /* BLE */
        if ((R[ra] == 0) || (R[ra] & Q_SIGN)) {         /* R == 0 || R<63> == 1? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            PAL_LOOP_BACKEDGE ();
            }
        break;

    case OP_BLBS:                                       /* BLBS */
        if ((R[ra] & 1) != 0) {                         /* R<0> == 1? */
            if (sim_idle_enab && ir == VMS_IDLE_BLBS && R[1] == 0 && R[5] == R[8] &&
                alpha_vms_idle_branch (inst_pc, vms10_idle_prefix,
                                       sizeof (vms10_idle_prefix)))
                alpha_scheduler_idle ();
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            PAL_LOOP_BACKEDGE ();
            }
        break;

    case OP_BNE:                                        /* BNE */
        if (R[ra] != 0) {                               /* R != 0? */
            if (sim_idle_enab && R[5] == 1 &&
                ((ir == 0xf63fff79 && R[17] == 1 && (R[27] & 1) &&
                  alpha_vms_idle_branch (inst_pc, vms61_idle_prefix,
                                         sizeof (vms61_idle_prefix))) ||
                 (ir == 0xf63fff9e && R[17] == 1 && (R[24] & 1) &&
                  alpha_vms_idle_branch (inst_pc, vms731_idle_prefix,
                                         sizeof (vms731_idle_prefix))) ||
                 (ir == 0xf63fff98 && R[17] == 1 && (R[23] & 1) &&
                  alpha_vms_idle_branch (inst_pc, vms732_idle_prefix,
                                         sizeof (vms732_idle_prefix))) ||
                 (ir == 0xf63fffb4 && R[17] == 1 && (R[27] & 1) &&
                  alpha_vms_idle_branch (inst_pc, vms82_idle_prefix,
                                         sizeof (vms82_idle_prefix))) ||
                 (ir == 0xf63fff8a && alpha_vms_idle_branch (inst_pc,
                    vms73_idle_prefix_8a, sizeof (vms73_idle_prefix_8a))) ||
                 (ir == 0xf63fff89 && R[17] == 1 && (R[23] & 1) &&
                  alpha_vms_idle_branch (inst_pc, vms73_idle_prefix_89,
                                          sizeof (vms73_idle_prefix_89)))))
                alpha_scheduler_idle ();
            if (sim_idle_enab && ir == 0xf61fffef && R[1] == 1 && R[16] == 1 &&
                (R[27] & 1) && alpha_vms_idle_branch (inst_pc, vms151_idle_prefix,
                                                      sizeof (vms151_idle_prefix)))
                alpha_scheduler_idle ();
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            PAL_LOOP_BACKEDGE ();
            }
        break;

    case OP_BGE:                                        /* BGE */
        if (!(R[ra] & Q_SIGN)) {                        /* R<63> == 0? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            PAL_LOOP_BACKEDGE ();
            }
        break;

    case OP_BGT:                                        /* BGT */
        if ((R[ra] != 0) && !(R[ra] & Q_SIGN)) {        /* R != 0 && R<63> == 0? */
            PCQ_ENTRY;
            dsp = I_GETBDSP (ir);
            PC = (PC + (SEXT_BDSP (dsp) << 2)) & M64;
            PAL_LOOP_BACKEDGE ();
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
        /* EV6 HRM 2.5: FP operates targeting F31 retire at decode,
           before the floating-disabled check.  MT_FPCR has no destination. */
        if (cpu_model == ALPHA_PLATFORM_ES40 && I_GETRC (ir) == 31)
            break;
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
        if (cpu_model == ALPHA_PLATFORM_ES40 && I_GETRC (ir) == 31)
            break;
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        vax_fop (ir);
        break;

    case OP_IEEE:                                       /* IEEE fp opr */
        if (cpu_model == ALPHA_PLATFORM_ES40 && I_GETRC (ir) == 31)
            break;
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
        ieee_fop (ir);
        break;

/* Data type independent floating point (17) */

    case OP_FP:                                         /* other fp */
        rc = I_GETRC (ir);
        fnc = I_GETIFNC (ir);
        if (cpu_model == ALPHA_PLATFORM_ES40 && rc == 31 && fnc != 0x24)
            break;
        if (fpen == 0) ABORT (EXC_FPDIS);               /* flt point disabled? */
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
            if (cpu_model == ALPHA_PLATFORM_ES40)
                ev6_pcc_sync (FALSE);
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
        reason = (cpu_model == ALPHA_PLATFORM_ES40) ? ev6_hw_instruction (ir) : pal_19 (ir);
        intr_summ = pal_mode? 0: pal_eval_intr (1);                  /* eval interrupts */
        break;

    case OP_PAL1B:
        reason = (cpu_model == ALPHA_PLATFORM_ES40) ? ev6_hw_instruction (ir) : pal_1b (ir);
        intr_summ = pal_mode? 0: pal_eval_intr (1);                  /* eval interrupts */
        break;

    case OP_PAL1D:
        reason = (cpu_model == ALPHA_PLATFORM_ES40) ? ev6_hw_instruction (ir) : pal_1d (ir);
        intr_summ = pal_mode? 0: pal_eval_intr (1);                  /* eval interrupts */
        break;

    case OP_PAL1E:
        reason = (cpu_model == ALPHA_PLATFORM_ES40) ? ev6_hw_instruction (ir) : pal_1e (ir);
        intr_summ = pal_mode? 0: pal_eval_intr (1);                  /* eval interrupts */
        break;

    case OP_PAL1F:
        reason = (cpu_model == ALPHA_PLATFORM_ES40) ? ev6_hw_instruction (ir) : pal_1f (ir);
        intr_summ = pal_mode? 0: pal_eval_intr (1);                  /* eval interrupts */
        break;

    case OP_PAL:                                        /* PAL code */
        fnc = I_GETPAL (ir);                            /* get function code */
        if (((fnc & 0x40) || (fnc >= 0xC0)) &&          /* out of range? */
            !mikasa_allow_extended_call_pal (fnc))
            ABORT (EXC_RSVI);
        reason = pal_proc_inst (fnc);                   /* processed externally */
        intr_summ = pal_mode? 0: pal_eval_intr (1);                  /* eval interrupts */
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
if (cpu_model == ALPHA_PLATFORM_ES40)
    ev6_pcc_sync (FALSE);
PCC_L = PCC_L & M32;
pcq_r->qptr = pcq_p;                                    /* update pc q ptr */
pc_align = ((uint32) PC) & 3;                           /* separate PC<1:0> */
PC = PC & 0xFFFFFFFFFFFFFFFC;
return reason;
}

#undef PAL_LOOP_BACKEDGE

/* getenv of the trace switches in the PAL and MMU code (those files map
   getenv to this) is asked millions of times a second: the answer for a name
   is kept until the next RUN or CONTINUE, when SET ENVIRONMENT takes effect. */

#define GETENV_N        512

static char *getenv_name[GETENV_N];
static char *getenv_val[GETENV_N];

char *alpha_getenv_cached (const char *name)
{
uint32 i = (uint32) (((uintptr_t) name >> 4) ^ ((uintptr_t) name >> 13)) & (GETENV_N - 1);

if ((getenv_name[i] == NULL) || (strcmp (getenv_name[i], name) != 0)) {
    free (getenv_name[i]);
    getenv_name[i] = strdup (name);
    getenv_val[i] = getenv (name);
    }
return getenv_val[i];
}

void alpha_getenv_flush (void)
{
uint32 i;

for (i = 0; i < GETENV_N; i++) {
    free (getenv_name[i]);
    getenv_name[i] = NULL;
    }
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
    case ALPHA_PLATFORM_ES40: return ALPHA_CPU_ES40_6_500;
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
/* EV4 and EV6 keep D-stream translation enabled in PALmode. */
dmapen = (cpu_model == ALPHA_PLATFORM_M300X || cpu_model == ALPHA_PLATFORM_ES40);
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
    case ALPHA_PLATFORM_ES40:
        return es40_boot_firmware ();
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

t_bool alpha_cpu_is_m400 (void)
{
return cpu_model == ALPHA_PLATFORM_M300X && cpu_module == ALPHA_CPU_M400;
}

static t_stat cpu_check_memory (uint32 model, t_uint64 bytes)
{
if (model == ALPHA_CPU_M400 && bytes > (512u << 20))
    return sim_messagef (SCPE_ARG, "Model 400 supports at most 512 MB\n");
if (model == ALPHA_CPU_M300X && bytes > (256u << 20))
    return sim_messagef (SCPE_ARG, "M300X supports at most 256 MB\n");
return SCPE_OK;
}

t_stat cpu_set_model (UNIT *uptr, int32 val, CONST char *cptr, void *desc)
{
const ALPHA_CPU_PROFILE *profile;

if ((val < 0) || ((size_t) val >= sizeof (cpu_profiles) / sizeof (cpu_profiles[0])))
    return SCPE_ARG;
if (cpu_check_memory (val, MEMSIZE) != SCPE_OK)
    return SCPE_ARG;
cpu_module = (uint32) val;
profile = &cpu_profiles[cpu_module];
if (cpu_model == ALPHA_PLATFORM_M300X || profile->platform == ALPHA_PLATFORM_M300X ||
    cpu_model == ALPHA_PLATFORM_ES40 || profile->platform == ALPHA_PLATFORM_ES40)
    dmapen = (profile->platform == ALPHA_PLATFORM_M300X || profile->platform == ALPHA_PLATFORM_ES40);
if (cpu_model != profile->platform &&
    (cpu_model == ALPHA_PLATFORM_ES40 || profile->platform == ALPHA_PLATFORM_ES40))
    tlb_ia (TLB_CI | TLB_CD | TLB_CA);
/* Both boards use timer 0. Release the previous clock before the new
   board registers its unit, even when SET CPU is used without RESET. */
if ((cpu_model == ALPHA_PLATFORM_M300X) != (profile->platform == ALPHA_PLATFORM_M300X)) {
    sim_register_clock_unit_tmr (NULL, M300X_CLOCK_TMR);
    if (profile->platform != ALPHA_PLATFORM_M300X)
        mikasa_clock_start ();
    }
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

if (cpu_check_memory (cpu_module, (uint32) val) != SCPE_OK)
    return SCPE_ARG;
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
