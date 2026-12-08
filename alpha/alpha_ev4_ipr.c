#include "alpha_ev4_ipr.h"
#include "alpha_ev5_defs.h"
#include "alpha_ev4_state.h"

extern t_stat ev4_pal_19 (uint32 ir);
extern t_stat ev4_pal_1d (uint32 ir);
extern t_uint64 R[32];
extern t_uint64 ev5_excaddr, ev5_palbase;
extern t_uint64 ev5_itb_pte, ev5_itb_pte_temp;
extern t_uint64 ev5_dtb_pte, ev5_dtb_pte_temp;
extern t_uint64 ev5_va;
extern uint32 ev5_sirr, ev5_astrr, ev5_asten; extern const uint32 ast_map[4];
extern uint32 ev5_crd;
extern uint32 ev5_itb_tag, ev5_dtb_tag;
extern uint32 ev5_alt_mode;
extern uint32 ev5_mm_stat, ev5_va_lock;
extern uint32 ev5_mcsr;
extern t_uint64 ev5_icsr;
extern t_uint64 ev5_dc_test_tag;
extern uint32 pcc_h, pcc_enb;
extern uint32 int_req[IPL_HLVL];
extern uint32 mikasa_irq_mask;
extern uint32 cpu_model;
extern t_uint64 ev4_ps_read (void);
extern uint32 ev4_ps_write_mode (t_uint64 val);
extern t_uint64 ev4_read_icsr (void);
extern t_uint64 ev4_read_ibox_ipr (uint32 idx);
extern t_uint64 ev4_read_abox_ipr (uint32 idx);
extern t_uint64 ev4_hirr_bits (uint32 pins);
extern void ev4_write_icsr (t_uint64 val);
extern void ev4_write_ibox_ipr (uint32 idx, t_uint64 val);
extern void ev4_write_abox_ipr (uint32 idx, t_uint64 val);
extern t_uint64 ev5_paltemp[PALTEMP_SIZE];
extern t_uint64 itlb_read (void);
extern t_uint64 dtlb_read (void);
extern void tlb_ia (uint32 sw);
extern void tlb_is (t_uint64 va, uint32 flags);
extern uint32 itlb_cm, ev5_ipl;
extern uint32 trap_summ;
extern t_uint64 trap_mask;
extern void itlb_set_cm (uint32 cm);
extern void dtlb_set_cm (uint32 cm);
extern void mikasa_refresh_cpu_info (void);

extern uint32 fpen;
static uint32 ev4_hier, ev4_ps_sw;
static uint32 ev4_sier;

#define EV4_HIRR_HWR (1u << 1)
#define EV4_HIRR_SWR (1u << 2)
#define EV4_HIRR_ATR (1u << 3)
#define EV4_INTR_SOFT_READ_SHIFT 14
#define EV4_INTR_SOFT_WRITE_SHIFT 33
#define EV4_INTR_AST_READ_SHIFT 29
#define EV4_INTR_AST_WRITE_SHIFT 48

void ev4_ipr_reset (void)
{
ev4_hier = 0;
ev4_ps_sw = 0;
ev4_sier = 0;
if (cpu_model == ALPHA_PLATFORM_M300X)
    ev5_va_lock = 0;
}

#define EV4_ICCSR_W_V_ASN       47
#define EV4_ICCSR_W_M_ASN       0x3F
#define EV4_ICCSR_W_V_PCE       44
#define EV4_ICCSR_W_M_PCE       0x3
#define EV4_ICCSR_W_RES46       (((t_uint64) 1u) << 46)
#define EV4_ICCSR_W_RES43       (((t_uint64) 1u) << 43)
#define EV4_ICCSR_W_FPE         (((t_uint64) 1u) << 42)
#define EV4_ICCSR_W_MAP         (((t_uint64) 1u) << 41)
#define EV4_ICCSR_W_HWE         (((t_uint64) 1u) << 40)
#define EV4_ICCSR_W_DI          (((t_uint64) 1u) << 39)
#define EV4_ICCSR_W_BHE         (((t_uint64) 1u) << 38)
#define EV4_ICCSR_W_JSE         (((t_uint64) 1u) << 37)
#define EV4_ICCSR_W_BPE         (((t_uint64) 1u) << 36)
#define EV4_ICCSR_W_PIPE        (((t_uint64) 1u) << 35)
#define EV4_ICCSR_W_V_PCMUX1    32
#define EV4_ICCSR_W_M_PCMUX1    0x7
#define EV4_ICCSR_W_V_PCMUX0    8
#define EV4_ICCSR_W_M_PCMUX0    0xF
#define EV4_ICCSR_W_RES4        (((t_uint64) 1u) << 4)
#define EV4_ICCSR_W_PC0         (((t_uint64) 1u) << 3)
#define EV4_ICCSR_W_PC1         (((t_uint64) 1u) << 0)
#define EV4_ABOX_M_SPE_1        (((uint32) 1u) << 4)
#define EV4_ABOX_M_SPE_2        (((uint32) 1u) << 5)
#define EV4_ICCSR_W_RW          (((t_uint64) EV4_ICCSR_W_M_ASN << EV4_ICCSR_W_V_ASN) | \
                                 ((t_uint64) EV4_ICCSR_W_M_PCE << EV4_ICCSR_W_V_PCE) | \
                                 EV4_ICCSR_W_RES46 | EV4_ICCSR_W_RES43 | \
                                 EV4_ICCSR_W_FPE | EV4_ICCSR_W_MAP | EV4_ICCSR_W_HWE | \
                                 EV4_ICCSR_W_DI | EV4_ICCSR_W_BHE | EV4_ICCSR_W_JSE | \
                                 EV4_ICCSR_W_BPE | EV4_ICCSR_W_PIPE | \
                                 ((t_uint64) EV4_ICCSR_W_M_PCMUX1 << EV4_ICCSR_W_V_PCMUX1) | \
                                 ((t_uint64) EV4_ICCSR_W_M_PCMUX0 << EV4_ICCSR_W_V_PCMUX0) | \
                                 EV4_ICCSR_W_RES4 | EV4_ICCSR_W_PC0 | EV4_ICCSR_W_PC1)

#define EV4_ICCSR_R_V_ASN       28
#define EV4_ICCSR_R_V_PCE       44
#define EV4_ICCSR_R_RES34       (((t_uint64) 1u) << 34)
#define EV4_ICCSR_R_V_RES       24
#define EV4_ICCSR_R_FPE         (((t_uint64) 1u) << 23)
#define EV4_ICCSR_R_MAP         (((t_uint64) 1u) << 22)
#define EV4_ICCSR_R_HWE         (((t_uint64) 1u) << 21)
#define EV4_ICCSR_R_DI          (((t_uint64) 1u) << 20)
#define EV4_ICCSR_R_BHE         (((t_uint64) 1u) << 19)
#define EV4_ICCSR_R_JSE         (((t_uint64) 1u) << 18)
#define EV4_ICCSR_R_BPE         (((t_uint64) 1u) << 17)
#define EV4_ICCSR_R_PIPE        (((t_uint64) 1u) << 16)
#define EV4_ICCSR_R_V_PCMUX1    13
#define EV4_ICCSR_R_V_PCMUX0    9
#define EV4_ICCSR_R_PC1         (((t_uint64) 1u) << 2)
#define EV4_ICCSR_R_PC0         (((t_uint64) 1u) << 1)

t_bool ev4_icsr_hwe (void)
{
return (ev5_icsr & EV4_ICCSR_W_HWE) != 0;
}

t_uint64 ev4_read_icsr (void)
{
t_uint64 res = 0;

res |= ((ev5_icsr >> EV4_ICCSR_W_V_PCE) & EV4_ICCSR_W_M_PCE) <<
    EV4_ICCSR_R_V_PCE;
res |= ((ev5_icsr >> EV4_ICCSR_W_V_ASN) & EV4_ICCSR_W_M_ASN) <<
    EV4_ICCSR_R_V_ASN;
if (fpen)
    res |= EV4_ICCSR_R_FPE;
if (ev5_icsr & EV4_ICCSR_W_MAP)
    res |= EV4_ICCSR_R_MAP;
if (ev5_icsr & EV4_ICCSR_W_HWE)
    res |= EV4_ICCSR_R_HWE;
if (ev5_icsr & EV4_ICCSR_W_DI)
    res |= EV4_ICCSR_R_DI;
if (ev5_icsr & EV4_ICCSR_W_BHE)
    res |= EV4_ICCSR_R_BHE;
if (ev5_icsr & EV4_ICCSR_W_JSE)
    res |= EV4_ICCSR_R_JSE;
if (ev5_icsr & EV4_ICCSR_W_BPE)
    res |= EV4_ICCSR_R_BPE;
if (ev5_icsr & EV4_ICCSR_W_PIPE)
    res |= EV4_ICCSR_R_PIPE;
res |= ((ev5_icsr >> EV4_ICCSR_W_V_PCMUX1) & EV4_ICCSR_W_M_PCMUX1) <<
    EV4_ICCSR_R_V_PCMUX1;
res |= ((ev5_icsr >> EV4_ICCSR_W_V_PCMUX0) & EV4_ICCSR_W_M_PCMUX0) <<
    EV4_ICCSR_R_V_PCMUX0;
if (ev5_icsr & EV4_ICCSR_W_PC1)
    res |= EV4_ICCSR_R_PC1;
if (ev5_icsr & EV4_ICCSR_W_PC0)
    res |= EV4_ICCSR_R_PC0;
return res;
}

void ev4_write_icsr (t_uint64 val)
{
ev5_icsr = val & EV4_ICCSR_W_RW;
itlb_set_spage ((val & EV4_ICCSR_W_MAP)? SPEN_43: 0);
fpen = (val & EV4_ICCSR_W_FPE)? 1: 0;
}

t_uint64 ev4_ps_read (void)
{
return (ev4_ps_sw & 0x7) |
    (((t_uint64) (itlb_cm & 3)) << 3) |
    (((t_uint64) (ev5_ipl & 0x1F)) << 8);
}

t_uint64 ev4_hirr_bits (uint32 pins)
{
return (((t_uint64) (pins & 0x38)) << 2) |
    (((t_uint64) (pins & 0x07)) << 10);
}

static uint32 ev4_m300x_irq_pins (void)
{
uint32 pins = 0;
uint32 i;

for (i = 0; i < IPL_HLVL; i++)
    if (int_req[i])
        pins |= 1u << i;
return pins;
}

uint32 ev4_m300x_intr_summary (void)
{
uint32 summary = 0;
uint32 ast_modes = ast_map[itlb_cm & 3];   /* uranus-2.0cache: AST of mode n is taken when n <= current mode (OpenVMS) */

if (ev4_m300x_irq_pins () & ev4_hier)
    summary |= EV4_HIRR_HWR;
if (ev5_sirr & ev4_sier)
    summary |= EV4_HIRR_SWR;
if ((ev4_sier & 2) && (ev5_astrr & ev5_asten & ast_modes))
    summary |= EV4_HIRR_ATR;
return summary;
}

static t_uint64 ev4_m300x_read_requests (void)
{
return ev4_hirr_bits (ev4_m300x_irq_pins ()) |
    ((t_uint64) ev5_sirr << EV4_INTR_SOFT_READ_SHIFT) |
    ((t_uint64) ev5_astrr << EV4_INTR_AST_READ_SHIFT) |
    ev4_m300x_intr_summary ();
}

static t_uint64 ev4_m300x_read_enables (void)
{
return ev4_hirr_bits (ev4_hier) |
    ((t_uint64) ev4_sier << EV4_INTR_SOFT_READ_SHIFT) |
    ((t_uint64) ev5_asten << EV4_INTR_AST_READ_SHIFT);
}

uint32 ev4_ps_write_mode (t_uint64 val)
{
return ((uint32) (val >> 3)) & 3;
}

/* DEC 21064/21064A HRM, sections 5.2.2, 5.3.1 and 5.3.2.
   On write PFN[33:13] occupies bits 52:32. On read it occupies
   bits 33:13. TB_CTL, rather than the PTE input, selects granularity. */
#define EV4_PFN_MASK 0x1FFFFFu
#define EV4_READ_ENABLES (PTE_KRE | PTE_ERE | PTE_SRE | PTE_URE)
#define EV4_WRITE_ENABLES (PTE_KWE | PTE_EWE | PTE_SWE | PTE_UWE)

static t_uint64 ev4_pte_input (t_uint64 value, t_bool instruction)
{
uint32 gh = ev4_state.abox_ipr_raw[0] & PTE_GH;
uint32 access = EV4_READ_ENABLES | PTE_ASM;

if (instruction) {
    if (gh != PTE_GH)
        gh = 0;
    }
else
    access |= EV4_WRITE_ENABLES | PTE_FOW | PTE_FOR;
return (value & ((t_uint64) EV4_PFN_MASK << PTE_V_PFN)) |
    (value & access) | gh | PTE_V;
}

static t_uint64 ev4_pte_readback (t_uint64 pte, t_bool instruction)
{
t_uint64 result = (((pte >> PTE_V_PFN) & EV4_PFN_MASK) << 13) |
    ((pte & EV4_READ_ENABLES) << 1);
if (pte & PTE_ASM)
    result |= ((t_uint64) 1 << 34);
if (!instruction)
    result |= ((pte & EV4_WRITE_ENABLES) >> 7) |
        ((pte & (PTE_FOW | PTE_FOR)) << 2);
return result;
}

t_uint64 ev4_read_ibox_ipr (uint32 idx)
{
switch (idx) {

    case 1:                                             /* ITB_PTE */
        ev5_itb_pte_temp = ev4_pte_readback (itlb_read (), TRUE);
        return 0;

    case 2:                                             /* ICCSR */
        return ev4_read_icsr ();

    case 3:                                             /* ITB_PTE_TEMP */
        return ev5_itb_pte_temp;

    case 4:                                             /* EXC_ADDR */
        return ev4_state.exc_addr;

    case 5:                                             /* SL_RCV */
        return 0;

    case 9:                                             /* PS */
        /* EV4 HRM 5.2.11: CM1 reads at bit 34, CM0 at bit 1. */
        if (cpu_model == ALPHA_PLATFORM_M300X)
            return ((t_uint64)(itlb_cm & 2) << 33) | ((itlb_cm & 1) << 1);
        return ev4_ps_read ();

    case 10:                                            /* EXC_SUM */
        return trap_summ & TRAP_SUMM_RW;

    case 11:                                            /* PAL_BASE */
        return ev5_palbase & 0x00000003FFFFC000;

    case 12:                                            /* HIRR */
        return cpu_model == ALPHA_PLATFORM_M300X ?
            ev4_m300x_read_requests () : mikasa_pal_live_hirr ();

    case 13:                                            /* SIRR */
        if (cpu_model == ALPHA_PLATFORM_M300X) return ev4_m300x_read_requests ();
        return ((t_uint64) (ev5_sirr & SIRR_M_SIRR)) << SIRR_V_SIRR;

    case 14:                                            /* ASTRR */
        if (cpu_model == ALPHA_PLATFORM_M300X) return ev4_m300x_read_requests ();
        return ev5_astrr & AST_MASK;

    case 16: {                                          /* HIER */
        t_uint64 res = ev4_hirr_bits (ev4_hier);

        if (cpu_model == ALPHA_PLATFORM_M300X) return ev4_m300x_read_enables ();
        return res;
        }

    case 17:                                            /* SIER */
        if (cpu_model == ALPHA_PLATFORM_M300X) return ev4_m300x_read_enables ();
        return 0;

    case 18:                                            /* ASTER */
        if (cpu_model == ALPHA_PLATFORM_M300X) return ev4_m300x_read_enables ();
        return ev5_asten & AST_MASK;

    default:
        return 0;
        }
}

t_uint64 ev4_read_abox_ipr (uint32 idx)
{
switch (idx) {

    case 0:                                             /* TB_CTL */
    case 14:                                            /* ABOX_CTL */
        return ev4_state.abox_ipr_raw[idx];

    case 2:                                             /* DTB_PTE */
        ev5_dtb_pte_temp = ev4_pte_readback (dtlb_read (), FALSE);
        return 0;

    case 3:                                             /* DTB_PTE_TEMP */
        return ev5_dtb_pte_temp;

    case 4:                                             /* MM_CSR */
        return ev5_mm_stat;

    case 5:                                             /* VA */
        ev5_va_lock = 0;
        return ev5_va;

    case 12:                                            /* DC_STAT/C_STAT CHIP_ID<2:0> */
        return alpha_cpu_get_profile ()->dc_stat_chip_id;

    case 16:                                            /* CC */
        return (((t_uint64) pcc_h) << 32) | ((t_uint64) PCC_L);

    default:
        return ev4_state.abox_ipr_raw[idx & 0x1F];
        }
}

void ev4_write_ibox_ipr (uint32 idx, t_uint64 val)
{
switch (idx) {

    case 0:                                             /* TB_TAG */
        ev5_itb_tag = VA_GETVPN (val);
        ev5_dtb_tag = VA_GETVPN (val);
        break;

    case 1:                                             /* ITB_PTE */
        ev5_itb_pte = ev4_pte_input (val, TRUE);
        itlb_load (ev5_itb_tag, ev5_itb_pte);
        break;

    case 2:                                             /* ICCSR */
        ev4_write_icsr (val);
        break;

    case 4:                                             /* EXC_ADDR */
        ev4_state.exc_addr = val;
        ev5_excaddr = val;
        break;

    case 6:                                             /* ITBZAP */
    case 7:                                             /* ITBASM */
    case 8:                                             /* ITBIS */
        /* On the 21064, ITBIS has the same effect as ITBZAP (HRM 5.2.10). */
        tlb_ia (cpu_model == ALPHA_PLATFORM_M300X && idx != 7 ?
            TLB_CI | TLB_CA : TLB_CI);
        break;

    case 9:                                             /* PS */
        if (cpu_model == ALPHA_PLATFORM_M300X) {
            tlb_set_cm (ev4_ps_write_mode (val));
            break;
            }
        ev4_ps_sw = ((uint32) val) & 0x7;
        itlb_set_cm (ev4_ps_write_mode (val));
        ev5_ipl = (((uint32) val) >> 8) & 0x1F;
        break;

    case 10:                                            /* EXC_SUM */
        trap_summ = 0;
        trap_mask = 0;
        break;

    case 11:                                            /* PAL_BASE */
        ev5_palbase = val & 0x00000003FFFFC000;
        break;

    case 13:                                            /* SIRR */
        ev5_sirr = (val >> (cpu_model == ALPHA_PLATFORM_M300X ?
            EV4_INTR_SOFT_WRITE_SHIFT : SIRR_V_SIRR)) & SIRR_M_SIRR;
        break;

    case 14:                                            /* ASTRR */
        if (cpu_model == ALPHA_PLATFORM_M300X) val >>= EV4_INTR_AST_WRITE_SHIFT;
        ev5_astrr = val & AST_MASK;
        break;

    case 16:                                            /* HIER */
        ev4_hier = (((uint32) val) >> 9) & 0x3F;
        break;

    case 17:                                            /* SIER */
        if (cpu_model == ALPHA_PLATFORM_M300X)
            ev4_sier = (val >> EV4_INTR_SOFT_WRITE_SHIFT) & SIRR_M_SIRR;
        break;

    case 18:                                            /* ASTER */
        if (cpu_model == ALPHA_PLATFORM_M300X) val >>= EV4_INTR_AST_WRITE_SHIFT;
        ev5_asten = val & AST_MASK;
        break;

    case 19:                                            /* SL_CLR */
    case 22:                                            /* SL_XMIT */
    default:
        break;
        }
}

void ev4_write_abox_ipr (uint32 idx, t_uint64 val)
{
switch (idx) {

    case 0:                                             /* TB_CTL */
        ev4_state.abox_ipr_raw[0] = val & PTE_GH;
        break;

    case 14:                                            /* ABOX_CTL */
        ev4_state.abox_ipr_raw[14] = val;
        ev5_mcsr = ((uint32) val) & MCSR_RW;
        dtlb_set_spage ((((uint32) val) & EV4_ABOX_M_SPE_1 ? SPEN_32 : 0) |
            (((uint32) val) & EV4_ABOX_M_SPE_2 ? SPEN_43 : 0));
        break;

    case 2:                                             /* DTB_PTE */
        ev5_dtb_pte = ev4_pte_input (val, FALSE);
        dtlb_load (ev5_dtb_tag, ev5_dtb_pte);
        break;

    case 6:                                             /* DTBZAP */
    case 7:                                             /* DTBASM */
    case 8:                                             /* DTBIS */
        /* DTBIS removes the selected page, including a kernel ASM mapping.
           DTBASM preserves ASM mappings and DTBZAP drops all entries. */
        if (cpu_model == ALPHA_PLATFORM_M300X && idx == 8)
            tlb_is (val, TLB_CD | TLB_CA);
        else
            tlb_ia (cpu_model == ALPHA_PLATFORM_M300X && idx == 6 ?
                TLB_CD | TLB_CA : TLB_CD);
        break;

    case 15:                                            /* ALT_MODE */
        ev5_alt_mode = ev4_ps_write_mode (val);
        break;

    case 16:                                            /* CC */
        pcc_h = (uint32) ((val >> 32) & M32);
        break;

    case 17:                                            /* CC_CTL */
        PCC_L = ((uint32) val) & (M32 & ~CC_CTL_MBZ);
        pcc_enb = (val & CC_CTL_ENB)? 1: 0;
        alpha_pcc_update_add ();
        break;

    case 21:                                            /* FLUSH_IC */
    case 23:                                            /* FLUSH_IC_ASM */
        break;

    default:
        ev4_state.abox_ipr_raw[idx & 0x1F] = val;
        break;
        }
}

static void ev4_flush_ic (void)
{
tlb_ia (TLB_CI | TLB_CA);
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_imb_boot_icache ();
}

static void ev4_flush_ic_asm (void)
{
tlb_ia (TLB_CI);
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_imb_boot_icache ();
}

static void ev4_itb_zap (void)
{
tlb_ia (TLB_CI | TLB_CA);
}

static void ev4_itb_asm (void)
{
tlb_ia (TLB_CI);
}

static void ev4_itb_is (t_uint64 va)
{
tlb_is (va, TLB_CI);
}

static void ev4_dtb_zap (void)
{
tlb_ia (TLB_CD | TLB_CA);
}

static void ev4_dtb_asm (void)
{
tlb_ia (TLB_CD);
}

static void ev4_dtb_is (t_uint64 va)
{
tlb_is (va, TLB_CD);
}

static void ev4_xtb_zap (void)
{
tlb_ia (TLB_CI | TLB_CD | TLB_CA);
}

static void ev4_xtb_asm (void)
{
tlb_ia (TLB_CI | TLB_CD);
}

static t_uint64 ev4_ps_pack (void)
{
    return ((t_uint64) (ev4_state.ps_sw & 0x7)) |
        (((t_uint64) (itlb_cm & 0x3)) << 3) |
        (((t_uint64) (ev5_ipl & 0x1F)) << 8);
}

static void ev4_ps_unpack (t_uint64 val)
{
    uint32 ipl = (uint32) ((val >> 8) & 0x1F);
    uint32 cm = (((uint32) val) >> 3) & 0x3;

    ev4_state.ps_sw = ((uint32) val) & 0x7;
    ev4_state.ipl = ipl;
    ev5_ipl = ev4_state.ipl;
    itlb_set_cm (cm);
    dtlb_set_cm (cm);
    ev4_state.itlb_cm = cm;
    ev4_state.dtlb_cm = cm;
}

static void ev4_pt9_unpack_raw (t_uint64 val)
{
    uint32 ipl = (uint32) ((val >> 8) & 0x1F);
    uint32 cm = (((uint32) val) >> 3) & 0x3;

    ev4_state.ps_sw = (uint32) (val & 0x7);
    ev4_state.ipl = ipl;
    ev5_ipl = ipl;
    itlb_set_cm (cm);
    dtlb_set_cm (cm);
    ev4_state.itlb_cm = cm;
    ev4_state.dtlb_cm = cm;
}

static void ev4_apply_ptintmask (void)
{
    uint32 ipl = ev4_state.ipl & 0x7;
    uint32 mask = (uint32) ((ev4_state.paltemp_raw[22] >> (ipl * 8)) & 0xFF);

    ev4_state.hier = (mask >> 1) & 0x3F;
    ev4_state.hier_pc0 = mask & 0x01;
    ev4_state.hier_pc1 = (mask >> 7) & 0x01;
}

static t_stat ev4_ipr_mfpr_subset (uint32 ir, t_bool *handled)
{
uint32 fnc = I_GETMDSP (ir);
uint32 ra = I_GETRA (ir);
uint32 idx = fnc & 0x1F;
uint32 is_paltemp = fnc & 0x80;
uint32 is_abox = fnc & 0x40;
uint32 is_ibox = fnc & 0x20;
t_uint64 res = 0;

*handled = FALSE;
if (is_paltemp)
    switch (idx) {
        case 27:                                        /* pt27/WHAMI CPU id */
            mikasa_refresh_cpu_info ();
            res = ev4_state.paltemp_raw[idx];
            if (ra != 31)
                R[ra] = res & M64;
            *handled = TRUE;
            return SCPE_OK;
        case 2:                                         /* pt2_iccsr alias */
            res = ev4_state.paltemp_raw[2];
            if (ra != 31)
                R[ra] = res & M64;
            *handled = TRUE;
            return SCPE_OK;
        case 9:                                         /* pt9_ps alias */
            res = ev4_state.paltemp_raw[9];
            if (ra != 31)
                R[ra] = res & M64;
            *handled = TRUE;
            return SCPE_OK;
        case 22:                                        /* ptIntMask */
            res = ev4_state.paltemp_raw[22];
            if (ra != 31)
                R[ra] = res & M64;
            *handled = TRUE;
            return SCPE_OK;
        default:
            res = ev4_state.paltemp_raw[idx];
            if (ra != 31)
                R[ra] = res & M64;
            *handled = TRUE;
            return SCPE_OK;
        }
if (is_ibox) switch (idx) {
    case 9:                                             /* PS */
        res = ev4_ps_pack ();
        break;
    case 13:                                            /* SIRR */
        res = ((t_uint64) (ev4_state.sirr & SIRR_M_SIRR)) << SIRR_V_SIRR;
        break;
    case 12:                                            /* HIRR */
        res = mikasa_pal_live_hirr ();
        break;
    case 10:                                            /* EXC_SUM */
        res = trap_summ & TRAP_SUMM_RW;
        break;
    case 4:                                             /* EXC_ADDR */
        res = ev4_state.exc_addr;
        break;
    case 2:                                             /* ICCSR */
        res = ev4_read_icsr ();
        break;
    case 3:                                             /* ITB_PTE_TEMP */
        res = ev5_itb_pte_temp;
        break;
    case 1:                                             /* ITB_PTE */
        res = ev4_read_ibox_ipr (1);
        break;
    case 11:                                            /* PAL_BASE */
        res = ev4_state.pal_base & 0x00000003FFFFC000;
        break;
    case 16:                                            /* HIER */
        res = ev4_hirr_bits (ev4_state.hier) |
            (((t_uint64) (ev4_state.hier_cre & 1)) << 4) |
            (((t_uint64) (ev4_state.hier_pc0 & 1)) << 9) |
            (((t_uint64) (ev4_state.hier_pc1 & 1)) << 8) |
            (((t_uint64) (ev4_state.hier_sle & 1)) << 13);
        break;
    case 18:                                            /* ASTER */
        res = ev4_state.aster & AST_MASK;
        break;
    case 5:                                             /* SL_RCV */
        res = ev4_state.sl_rcv;
        break;
    case 17:                                            /* SIER */
        res = ev4_state.sier;
        break;
    case 14:                                            /* ASTRR */
        res = ev5_astrr & AST_MASK;
        break;
    default:
        res = ev4_state.ibox_ipr_raw[idx];
        break;
    }
if (is_abox) switch (idx) {
    case 0:                                             /* TB_CTL/DTB_CTL */
        res = ev4_state.abox_ipr_raw[idx];
        break;
    case 2:                                             /* DTB_PTE */
        res = ev4_read_abox_ipr (2);
        break;
    case 3:                                             /* DTB_PTE_TEMP */
        res = ev5_dtb_pte_temp;
        break;
    case 4:                                             /* MM_CSR */
        res = ev5_mm_stat;
        break;
    case 5:                                             /* VA */
        ev5_va_lock = 0;
        res = ev5_va;
        break;
    case 9:                                             /* BIU_ADDR */
    case 10:                                            /* BIU_STAT */
    case 11:                                            /* DC_ADDR */
    case 12:                                            /* DC_STAT */
    case 13:                                            /* FILL_ADDR */
    case 14:                                            /* ABOX_CTL */
    case 18:                                            /* BIU_CTL */
    case 19:                                            /* FILL_SYNDROME */
    case 20:                                            /* BC_TAG */
        res = ev4_read_abox_ipr (idx);
        break;
    case 16:                                            /* CC */
        res = (((t_uint64) pcc_h) << 32) | ((t_uint64) PCC_L);
        break;
    default:
        res = ev4_state.abox_ipr_raw[idx];
        break;
    }
if (!is_ibox && !is_abox)
    return SCPE_OK;
if (ra != 31)
    R[ra] = res & M64;
*handled = TRUE;
return SCPE_OK;
}

static t_stat ev4_ipr_mtpr_subset (uint32 ir, t_bool *handled)
{
uint32 fnc = I_GETMDSP (ir);
uint32 ra = I_GETRA (ir);
uint32 idx = fnc & 0x1F;
uint32 is_paltemp = fnc & 0x80;
uint32 is_abox = fnc & 0x40;
uint32 is_ibox = fnc & 0x20;
t_uint64 val = R[ra];

*handled = FALSE;
if (is_paltemp)
    switch (idx) {
        case 2:                                         /* pt2_iccsr alias */
            ev4_write_icsr (val);
            ev4_state.paltemp_raw[2] = ev5_icsr;
            ev5_paltemp[idx] = ev4_state.paltemp_raw[2];
            *handled = TRUE;
            return SCPE_OK;
        case 9:                                         /* pt9_ps alias */
            {
            ev4_pt9_unpack_raw (val);
            ev4_apply_ptintmask ();
            ev4_state.paltemp_raw[9] = val;
            ev5_paltemp[idx] = val;
            *handled = TRUE;
            return SCPE_OK;
            }
        case 22:                                        /* ptIntMask */
            ev4_state.paltemp_raw[22] = val;
            ev5_paltemp[22] = val;
            ev4_apply_ptintmask ();
            *handled = TRUE;
            return SCPE_OK;
        default:
            ev4_state.paltemp_raw[idx] = val;
            ev5_paltemp[idx] = val;
            *handled = TRUE;
            return SCPE_OK;
        }
if (is_ibox) switch (idx) {
    case 9:                                             /* PS */
        {
        ev4_ps_unpack (val);
        ev4_apply_ptintmask ();
        break;
        }
    case 13:                                            /* SIRR */
        ev4_state.sirr = (((uint32) val) >> SIRR_V_SIRR) & SIRR_M_SIRR;
        break;
    case 12:                                            /* HIRR */
        /* W1C/W0C platform-dependent; preserve programmable shadow for now. */
        ev4_state.ibox_ipr_raw[idx] = val;
        break;
    case 14:                                            /* ASTRR */
        ev5_astrr = ((uint32) val) & AST_MASK;
        break;
    case 10:                                            /* EXC_SUM */
        trap_summ = 0;
        trap_mask = 0;
        break;
    case 4:                                             /* EXC_ADDR */
        ev4_state.exc_addr = val;
        ev5_excaddr = val;
        break;
    case 2:                                             /* ICCSR */
        ev4_write_icsr (val);
        break;
    case 11:                                            /* PAL_BASE */
        ev4_state.pal_base = val & 0x00000003FFFFC000;
        ev5_palbase = ev4_state.pal_base;
        if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
            mikasa_palbase_changed (ev5_palbase);
        break;
    case 0:                                             /* TB_TAG */
        ev5_itb_tag = VA_GETVPN (val);
        ev5_dtb_tag = VA_GETVPN (val);
        break;
    case 1:                                             /* ITB_PTE */
        ev4_write_ibox_ipr (1, val);
        break;
    case 6:                                             /* ITBZAP */
        ev4_itb_zap ();
        break;
    case 7:                                             /* ITBASM */
        ev4_itb_asm ();
        break;
    case 8:                                             /* ITBIS */
        ev4_itb_is (val);
        break;
    case 19:                                            /* SL_CLR */
        ev4_state.sl_clr = val;
        if ((val & (((t_uint64) 1) << 2)) == 0) {
            ev5_crd = 0;
            ev4_state.hirr_crr = 0;
            }
        if ((val & (((t_uint64) 1) << 8)) == 0)
            ev4_state.hirr_pc0 = 0;
        if ((val & (((t_uint64) 1) << 15)) == 0)
            ev4_state.hirr_pc1 = 0;
        if ((val & (((t_uint64) 1) << 32)) == 0)
            ev4_state.hirr_slr = 0;
        break;
    case 22:                                            /* SL_XMIT */
        ev4_state.sl_xmit = val;
        break;
    case 17:                                            /* SIER */
        ev4_state.sier = ((uint32) val) & 0xFFFF;
        break;
    case 16:                                            /* HIER */
        ev4_state.hier = (((uint32) val) >> 9) & 0x3F;
        ev4_state.hier_cre = (((uint32) val) >> 2) & 0x1;
        ev4_state.hier_pc0 = (((uint32) val) >> 8) & 0x1;
        ev4_state.hier_pc1 = (((uint32) val) >> 15) & 0x1;
        ev4_state.hier_sle = (uint32) ((val >> 32) & 0x1);
        break;
    case 18:                                            /* ASTER */
        ev4_state.aster = ((uint32) val) & AST_MASK;
        break;
    default:
        ev4_state.ibox_ipr_raw[idx] = val;
        break;
    }
if (is_abox) switch (idx) {
    case 0:                                             /* TB_CTL/DTB_CTL */
        ev4_write_abox_ipr (idx, val);
        break;
    case 2:                                             /* DTB_PTE */
        ev4_write_abox_ipr (2, val);
        break;
    case 6:                                             /* DTBZAP */
        ev4_dtb_zap ();
        break;
    case 7:                                             /* DTBASM */
        ev4_dtb_asm ();
        break;
    case 8:                                             /* DTBIS */
        ev4_dtb_is (val);
        break;
    case 15:                                            /* ALT_MODE */
        ev5_alt_mode = ev4_ps_write_mode (val);
        break;
    case 14:                                            /* ABOX_CTL */
        ev5_mcsr = ((uint32) val) & MCSR_RW;
        ev4_write_abox_ipr (idx, val);
        break;
    case 18:                                            /* BIU_CTL */
        ev4_write_abox_ipr (idx, val);
        break;
    case 20:                                            /* BC_TAG */
        ev5_dc_test_tag = val & DC_TEST_TAG_RW;
        ev4_state.abox_ipr_raw[idx] = val & DC_TEST_TAG_RW;
        break;
    case 21:                                            /* FLUSH_IC */
        ev4_flush_ic ();
        break;
    case 23:                                            /* FLUSH_IC_ASM */
        ev4_flush_ic_asm ();
        break;
    case 16:                                            /* CC */
        pcc_h = (uint32) ((val >> 32) & M32);
        break;
    case 17:                                            /* CC_CTL */
        PCC_L = ((uint32) val) & (M32 & ~CC_CTL_MBZ);
        pcc_enb = (val & CC_CTL_ENB)? 1: 0;
        alpha_pcc_update_add ();
        break;
    default:
        ev4_state.abox_ipr_raw[idx] = val;
        break;
    }
if (!is_ibox && !is_abox)
    return SCPE_OK;
*handled = TRUE;
return SCPE_OK;
}

t_stat ev4_pal_mfpr (uint32 ir)
{
t_bool handled = FALSE;
t_stat r = ev4_ipr_mfpr_subset (ir, &handled);

ev4_sync_from_simh ();
if ((r != SCPE_OK) || handled)
    return r;
ev5_sirr = ev4_state.sirr;
ev5_asten = ev4_state.aster;
ev4_sync_to_simh ();
return ev4_pal_19 (ir);
}

t_stat ev4_pal_mtpr (uint32 ir)
{
t_bool handled = FALSE;
t_stat r = ev4_ipr_mtpr_subset (ir, &handled);

ev4_sync_from_simh ();
if ((r != SCPE_OK) || handled)
    return r;
ev5_sirr = ev4_state.sirr;
ev5_asten = ev4_state.aster;
ev4_sync_to_simh ();
return ev4_pal_1d (ir);
}
