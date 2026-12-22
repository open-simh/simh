/* alpha_ev6_pal.c - Alpha 21264 PALmode instructions and processor registers.

   Copyright (c) 2026, MIAI-MUSIF
   See LICENSE.txt for license terms.

   Register indices and instruction layouts follow the Alpha 21264/EV6
   Hardware Reference Manual, chapters 5 and 6. */

#include "alpha_defs.h"
#include "alpha_ev5_defs.h"

#define EV6_PA_MASK       0xFFFFFFFFFFFULL
#define EV6_PAL_BASE_MASK (EV6_PA_MASK & ~0x7FFFULL)
#define EV6_I_CTL_SDE     (1ULL << 7)
#define EV6_I_CTL_HWE     (1ULL << 12)
#define EV6_I_CTL_LINK23  (1ULL << 20)
#define EV6_I_CTL_CHIP_ID (0x3FULL << 24)
#define EV6_I_CTL_PASS25  (6ULL << 24)
#define EV6_I_CTL_VPTB    0xFFFFC0000000ULL
#define EV6_IER_MASK      (0x3FFFFFFULL << 13)
#define EV6_SIRR_MASK     (0x7FFFULL << 14)
#define EV6_PCTR_MASK     0xFFFFF3FFFFDFULL
#define EV6_VA_MASK       0xFFFFFFFFFFFFULL
#define EV6_TB_ENTRIES    128

enum {
    EV6_ITB_TAG = 0x00, EV6_ITB_PTE = 0x01,
    EV6_ITB_IAP = 0x02, EV6_ITB_IA = 0x03, EV6_ITB_IS = 0x04,
    EV6_EXC_ADDR = 0x06, EV6_IVA_FORM = 0x07, EV6_CM = 0x09, EV6_IER = 0x0A,
    EV6_IER_CM = 0x0B, EV6_SIRR = 0x0C, EV6_ISUM = 0x0D, EV6_HW_INT_CLR = 0x0E,
    EV6_EXC_SUM = 0x0F, EV6_PAL_BASE = 0x10, EV6_I_CTL = 0x11,
    EV6_IC_FLUSH_ASM = 0x12, EV6_IC_FLUSH = 0x13, EV6_PCTR_CTL = 0x14,
    EV6_I_STAT = 0x16, EV6_DTB_TAG0 = 0x20, EV6_DTB_PTE0 = 0x21,
    EV6_DTB_TAG1 = 0xA0, EV6_DTB_PTE1 = 0xA1, EV6_DTB_ASN0 = 0x25, EV6_DTB_ASN1 = 0xA5,
    EV6_DTB_ALT_MODE = 0x26, EV6_MM_STAT = 0x27, EV6_M_CTL = 0x28, EV6_DC_CTL = 0x29,
    EV6_DC_STAT = 0x2A, EV6_C_DATA = 0x2B, EV6_C_SHFT = 0x2C, EV6_M_FIX = 0x2D, EV6_VA = 0xC2,
    EV6_PCTX = 0x40, EV6_PCTX_LAST = 0x7F,
    EV6_DTB_IAP = 0xA2, EV6_DTB_IA = 0xA3, EV6_DTB_IS0 = 0x24,
    EV6_DTB_IS1 = 0xA4, EV6_CC = 0xC0, EV6_CC_CTL = 0xC1, EV6_VA_FORM = 0xC3,
    EV6_VA_CTL = 0xC4
    };

extern t_uint64 PC, R[32], pcq[PCQ_SIZE], p1;
extern int32 pcq_p;
extern uint32 pal_mode, itlb_cm, dtlb_cm, dmapen, pcc_h, pcc_enb, fpen, lock_flag;
extern uint32 ir;
extern uint32 itlb_spage, dtlb_spage;
extern uint32 mm_exc (uint32 missing);
extern jmp_buf save_env;
extern UNIT cpu_unit;

static t_uint64 ev6_pal_base, ev6_exc_addr, ev6_i_ctl, ev6_i_stat;
static t_uint64 ev6_dc_stat, ev6_c_data, ev6_ier, ev6_sirr, ev6_pctx;
static t_uint64 ev6_pctr_ctl;
static t_uint64 ev6_cbox_config;
static t_uint64 ev6_va, ev6_va_ctl, ev6_exc_sum, ev6_mm_stat;
static t_uint64 ev6_itb_tag, ev6_dtb_tag[2];
static t_uint64 ev6_dtb_pte;
static t_uint64 ev6_shadow[8];
static uint32 ev6_alt_mode;
static t_bool ev6_shadow_active;
static t_bool ev6_vpte_access;
static t_bool ev6_i_va48, ev6_d_va48;

typedef struct {
    t_uint64 vpn;
    uint32 pfn;
    uint32 pte;
    uint32 gh_mask;
    uint8 asn;
    } EV6_TB_ENTRY;

typedef struct {
    EV6_TB_ENTRY entries[EV6_TB_ENTRIES];
    t_uint64 candidates[EV6_TB_ENTRIES + 1][EV6_TB_ENTRIES / 64];
    uint32 next, last;
    uint8 asn;
    } EV6_TB;

static EV6_TB ev6_itb, ev6_dtb;

static void ev6_itb_changed (void)
{
++itlb_gen;
IFC_FAST_INVALIDATE ();
}

static t_bool ev6_tb_match (const EV6_TB *tb, const EV6_TB_ENTRY *entry, t_uint64 vpn)
{
return (entry->pte & PTE_V) && ((entry->pte & PTE_ASM) || entry->asn == tb->asn) &&
    (vpn & ~(t_uint64) entry->gh_mask) == entry->vpn;
}

/* The extra bucket holds granularity-hint mappings that can match more
   than one VPN. Search candidates in hardware slot order. Invalidations
   need only clear PTE_V since every candidate is checked again. */
static uint32 ev6_tb_bucket (const EV6_TB_ENTRY *entry)
{
return entry->gh_mask ? EV6_TB_ENTRIES : (uint32) entry->vpn & (EV6_TB_ENTRIES - 1);
}

static uint32 ev6_tb_search (const EV6_TB *tb, t_uint64 vpn)
{
uint32 bucket = (uint32) vpn & (EV6_TB_ENTRIES - 1);
uint32 i;

for (i = 0; i < EV6_TB_ENTRIES / 64; i++) {
    t_uint64 mask = tb->candidates[bucket][i] | tb->candidates[EV6_TB_ENTRIES][i];

    while (mask) {
#if defined (__GNUC__) || defined (__clang__)
        uint32 bit = (uint32) __builtin_ctzll (mask);
#else
        uint32 bit = 0;

        while (!(mask & (1ULL << bit)))
            ++bit;
#endif
        if (ev6_tb_match (tb, &tb->entries[i * 64 + bit], vpn))
            return i * 64 + bit;
        mask &= mask - 1;
        }
    }
return EV6_TB_ENTRIES;
}

static void ev6_tb_load (EV6_TB *tb, t_uint64 tag, t_uint64 pte)
{
EV6_TB_ENTRY *entry = &tb->entries[tb->next];
uint32 group = tb->next / 64;
t_uint64 bit = 1ULL << (tb->next % 64);

tb->candidates[ev6_tb_bucket (entry)][group] &= ~bit;
entry->gh_mask = (1u << (3 * PTE_GETGH (pte))) - 1;
entry->vpn = ((tag & EV6_VA_MASK) >> VA_N_OFF) & ~(t_uint64) entry->gh_mask;
entry->pfn = (uint32) (pte >> PTE_V_PFN) & ~entry->gh_mask;
entry->pte = ((uint32) pte & PTE_MASK) ^ (PTE_FOR | PTE_FOW | PTE_FOE);
entry->asn = tb->asn;
tb->candidates[ev6_tb_bucket (entry)][group] |= bit;
tb->last = tb->next;
tb->next = (tb->next + 1) % EV6_TB_ENTRIES;
if (tb == &ev6_itb)
    ev6_itb_changed ();
else ++dtlb_gen;
}

static void ev6_tb_invalidate (EV6_TB *tb, t_bool single, t_bool all, t_uint64 va)
{
t_uint64 vpn = (va & EV6_VA_MASK) >> VA_N_OFF;
uint32 i;

for (i = 0; i < EV6_TB_ENTRIES; i++) {
    EV6_TB_ENTRY *entry = &tb->entries[i];

    if (single ? ev6_tb_match (tb, entry, vpn) : (all || !(entry->pte & PTE_ASM)))
        entry->pte = 0;
    }
if (tb == &ev6_itb)
    ev6_itb_changed ();
else ++dtlb_gen;
}

/* Return the fault to the caller. A translated block must synchronize its
   PC and event count before the interpreter can deliver the exception. */
static uint32 ev6_resolve (t_uint64 va, uint32 acc, t_bool instruction, uint32 mode,
    t_uint64 *pa, uint32 *rights)
{
EV6_TB *tb = instruction ? &ev6_itb : &ev6_dtb;
EV6_TB_ENTRY *entry = &tb->entries[tb->last];
t_bool va48 = instruction ? ev6_i_va48 : ev6_d_va48;
uint32 spage = instruction ? itlb_spage : dtlb_spage;
uint32 width = va48 ? 48 : 43;
uint32 access = instruction ? EXC_E : ((acc & PTE_FOW) ? EXC_W : EXC_R);
t_uint64 sign = va >> (width - 1);
t_uint64 vpn = (va & EV6_VA_MASK) >> VA_N_OFF;
t_uint64 physical;
uint32 i;

if (sign && sign != (1ULL << (65 - width)) - 1)
    return EXC_BVA + access;
if ((spage & SPEN_48) && (va >> 46) == 0x3FFFE)
    physical = va & EV6_PA_MASK;
else if ((spage & SPEN_43) && ((va >> 41) & 0x7F) == 0x7E) {
    physical = va & 0x1FFFFFFFFFFULL;
    if (physical & (1ULL << 40))
        physical |= 0xE0000000000ULL;
    }
else if ((spage & SPEN_32) && ((va >> 30) & 0x3FFFF) == 0x3FFFE)
    physical = va & SP32_MASK;
else {
    if (!ev6_tb_match (tb, entry, vpn)) {
        i = ev6_tb_search (tb, vpn);
        if (i == EV6_TB_ENTRIES)
            return EXC_TBM + access;
        tb->last = i;
        entry = &tb->entries[i];
        }
    if (acc & ~entry->pte)
        return mm_exc (acc & ~entry->pte) + access;
    *rights = entry->pte;
    *pa = ((t_uint64) (entry->pfn | (vpn & entry->gh_mask)) << VA_N_OFF) | VA_GETOFF (va);
    return 0;
    }
if (mode != MODE_K)
    return EXC_ACV + access;
*rights = ACC_R (MODE_K) | ACC_W (MODE_K) | ACC_E (MODE_K);
*pa = physical;
return 0;
}

/* Keep the full virtual page number, including the sign extension. Each
   entry represents one 8 KB slice even for a GH mapping or superpage. */
typedef struct {
    t_uint64 page, base, gen;
    uint32 rights, mode;
    } EV6_PAGE;

#define EV6_CACHE_SIZE 256
static EV6_PAGE ev6_icache[EV6_CACHE_SIZE], ev6_dcache[EV6_CACHE_SIZE];

static uint32 ev6_cached (t_uint64 va, uint32 acc, t_bool instruction, uint32 mode,
    t_uint64 *pa, uint32 *rights)
{
t_uint64 page = va >> VA_N_OFF;
t_uint64 gen = instruction ? itlb_gen : dtlb_gen;
/* The JIT indexes pages by their low byte. Use the next byte as
   well on a miss so 2 MiB strides do not evict both levels together. */
uint32 index = (uint32) (page ^ (page >> 8)) & (EV6_CACHE_SIZE - 1);
EV6_PAGE *entry = &(instruction ? ev6_icache : ev6_dcache)[index];
uint32 fault;

if (entry->gen == gen && entry->page == page && entry->mode == mode && !(acc & ~entry->rights)) {
    *pa = entry->base | VA_GETOFF (va);
    *rights = entry->rights;
    return 0;
    }
fault = ev6_resolve (va, acc, instruction, mode, pa, rights);
if (!fault) {
    entry->page = page;
    entry->base = *pa & ~(t_uint64) VA_M_OFF;
    entry->rights = *rights;
    entry->mode = mode;
    entry->gen = gen;
    }
return fault;
}

t_uint64 ev6_translate (t_uint64 va, uint32 acc, t_bool instruction, uint32 mode)
{
t_uint64 pa;
uint32 rights, fault;

/* HW_LD may use alternate mode or request only PTE_V. Include mode in
   the key so a kernel superpage hit cannot satisfy a user-mode probe. */
fault = ev6_cached (va, acc, instruction, mode, &pa, &rights);
if (fault)
    ABORT1 (va, fault);
return pa;
}

t_bool ev6_ram_page (t_uint64 va, uint32 acc, t_uint64 *pa, uint32 *rights)
{
return !ev6_cached (va, acc, FALSE, dtlb_cm, pa, rights) &&
    ADDR_IS_MEM (*pa | VA_M_OFF);
}

/* EV6 shadows two contiguous groups of four integer registers. */
static SIM_INLINE void ev6_swap_shadow (t_uint64 *regs, t_uint64 *shadow)
{
t_uint64 saved[4];

memcpy (saved, regs, sizeof (saved));
memcpy (regs, shadow, sizeof (saved));
memcpy (shadow, saved, sizeof (saved));
}

static void ev6_set_pal_mode (uint32 mode)
{
t_bool shadow_active = mode && (ev6_i_ctl & EV6_I_CTL_SDE);

if (shadow_active != ev6_shadow_active) {
    ev6_swap_shadow (&R[4], &ev6_shadow[0]);
    ev6_swap_shadow (&R[20], &ev6_shadow[4]);
    ev6_shadow_active = shadow_active;
    }
pal_mode = mode;
dmapen = 1;                                            /* PALmode bypasses only the ITB */
}

/* The EV6 cycle counter and the RTC run independently of instruction
   throughput. Sample the low half on reads and simulator stops, and
   establish a new origin on CC_CTL writes and simulator restarts. */
void ev6_pcc_sync (t_bool restart)
{
static double start;
static t_uint64 last;
static uint32 base;
double now;

if (!pcc_enb || sim_step)
    return;
#if defined (__APPLE__) && defined (__aarch64__)
/* Darwin rounds CLOCK_MONOTONIC to microseconds. The SRM interrupt
   handler samples RPCC only a few instructions apart to detect a
   stalled counter. Use the high-resolution uptime clock between
   simulator restarts, which reset the origin below. */
now = (double) clock_gettime_nsec_np (CLOCK_UPTIME_RAW) * 1.0e-9;
#else
now = sim_timer_running_time ();
#endif
if (restart || now < start) {
    base = PCC_L;
    start = now;
    last = 0;
    }
else {
    t_uint64 ticks = (t_uint64) ((now - start) * alpha_cpu_get_profile ()->frequency_hz);

    /* Separate counter reads take at least one EV6 cycle, even if the
       host clock returns the same sample. Keep the original time base
       so the next distinct sample absorbs any extra cycles. */
    last = (ticks > last) ? ticks : last + 1;
    PCC_L = base + (uint32) last;
    }
}

void ev6_reset (t_uint64 pal_base)
{
memset (ev6_shadow, 0, sizeof (ev6_shadow));
memset (&ev6_itb, 0, sizeof (ev6_itb));
memset (&ev6_dtb, 0, sizeof (ev6_dtb));
ev6_shadow_active = FALSE;
ev6_pal_base = pal_base;
ev6_exc_addr = 0;
ev6_i_ctl = EV6_I_CTL_PASS25 | 6;
ev6_i_stat = ev6_dc_stat = ev6_c_data = ev6_ier = ev6_sirr = 0;
ev6_pctr_ctl = 0;
ev6_cbox_config = 0;
ev6_va = ev6_va_ctl = ev6_exc_sum = ev6_mm_stat = 0;
ev6_itb_tag = ev6_dtb_tag[0] = ev6_dtb_tag[1] = 0;
ev6_dtb_pte = 0;
ev6_pctx = 4;
ev6_alt_mode = MODE_K;
ev6_i_va48 = ev6_d_va48 = FALSE;
ev6_vpte_access = FALSE;
lock_flag = pcc_h = PCC_L = pcc_enb = 0;
fpen = 1;
alpha_pcc_update_add ();
tlb_ia (TLB_CI | TLB_CD | TLB_CA);
tlb_set_cm (MODE_K);
itlb_set_asn (0);
dtlb_set_asn (0);
itlb_set_spage (0);
dtlb_set_spage (0);
ev6_set_pal_mode (1);
}

static t_stat ev6_unimplemented (const char *name, t_uint64 operand)
{
return sim_messagef (STOP_NSPAL, "EV6: unimplemented %s %llX at PC %llX\n",
    name, (unsigned long long) operand, (unsigned long long) (PC - 4));
}

static t_uint64 ev6_va_form (t_uint64 va, t_uint64 vptb, t_bool va48, t_bool form32)
{
t_uint64 base_mask, page_mask;

if (va48)
    base_mask = page_mask = (1ULL << 43) - 1;
else if (form32) {
    base_mask = (1ULL << 30) - 1;
    page_mask = (1ULL << 22) - 1;
    }
else
    base_mask = page_mask = (1ULL << 33) - 1;
return (vptb & ~base_mask) | ((va >> 10) & page_mask & ~7ULL);
}

static t_uint64 ev6_intr_summary (void)
{
t_uint64 summary = (ev6_sirr | es40_interrupt_flags ()) & ev6_ier;

if (ev6_ier & (1u << 13)) {
    uint32 ast = (uint32) ((ev6_pctx >> 9) & (ev6_pctx >> 5));

    ast &= (2u << itlb_cm) - 1;
    summary |= ((ast & 3) << 3) | ((ast & 12) << 7);
    }
return summary;
}

uint32 ev6_eval_intr (uint32 flag)
{
return !(flag && pal_mode) && ev6_intr_summary () != 0;
}

t_stat ev6_interrupt (void)
{
ev6_exc_addr = PC | pal_mode;
ev6_exc_sum = 0;
PCQ_ENTRY;
PC = ev6_pal_base + 0x680;
ev6_set_pal_mode (1);
return SCPE_OK;
}

static t_stat ev6_read_ipr (uint32 index, t_uint64 *value)
{
if (index >= EV6_PCTX && index <= EV6_PCTX_LAST) {
    *value = ev6_pctx;
    return SCPE_OK;
    }
switch (index) {
    case EV6_EXC_ADDR: *value = ev6_exc_addr; break;
    case EV6_IVA_FORM:
        *value = ev6_va_form (ev6_exc_addr, ev6_i_ctl, ev6_i_va48, (ev6_i_ctl >> 16) & 1);
        break;
    case EV6_CM:
    case EV6_IER:
    case EV6_IER_CM:   *value = ev6_ier | ((t_uint64) itlb_cm << 3); break;
    case EV6_SIRR:     *value = ev6_sirr; break;
    case EV6_ISUM:     *value = ev6_intr_summary (); break;
    case EV6_EXC_SUM:  *value = ev6_exc_sum; break;
    case EV6_PAL_BASE: *value = ev6_pal_base; break;
    case EV6_I_CTL:    *value = ev6_i_ctl; break;
    case EV6_PCTR_CTL:
        *value = (ev6_pctr_ctl & (1ULL << 47)) ?
            ev6_pctr_ctl | 0xFFFF000000000000ULL : ev6_pctr_ctl;
        break;
    case EV6_I_STAT:   *value = ev6_i_stat; break;
    case EV6_MM_STAT:  *value = ev6_mm_stat; break;
    case EV6_DC_STAT:  *value = ev6_dc_stat; break;
    case EV6_C_DATA:   *value = ev6_c_data; break;
    case EV6_CC:
        ev6_pcc_sync (FALSE);
        *value = ((t_uint64) pcc_h << 32) | PCC_L;
        break;
    case EV6_VA:       *value = ev6_va; break;
    case EV6_VA_FORM:
        *value = ev6_va_form (ev6_va, ev6_va_ctl, ev6_d_va48, (ev6_va_ctl >> 2) & 1);
        break;
    default:           return ev6_unimplemented ("HW_MFPR index", index);
    }
return SCPE_OK;
}

static t_stat ev6_write_ipr (uint32 index, t_uint64 value)
{
const t_uint64 dtb_mask = (0x7FFFFFFFULL << PTE_V_PFN) | (PTE_MASK & ~PTE_FOE);

if (index >= EV6_PCTX && index <= EV6_PCTX_LAST) {
    static const t_uint64 fields[] = {
        0xFFULL << 39, 0xFULL << 5, 0xFULL << 9, 2, 4
        };
    uint32 i;
    t_uint64 mask = 0;

    for (i = 0; i < sizeof (fields) / sizeof (fields[0]); ++i)
        if (index & (1u << i))
            mask |= fields[i];
    ev6_pctx = (ev6_pctx & ~mask) | (value & mask);
    fpen = (ev6_pctx >> 2) & 1;
    if (ev6_itb.asn != (uint8) (ev6_pctx >> 39)) {
        ev6_itb.asn = (uint8) (ev6_pctx >> 39);
        ev6_itb_changed ();
        }
    return SCPE_OK;
    }
switch (index) {
    case EV6_ITB_TAG: ev6_itb_tag = value & EV6_VA_MASK & ~((t_uint64) VA_M_OFF); break;
    case EV6_ITB_PTE:
        /* The ITB register carries the physical address in bits 43:13. */
        ev6_tb_load (&ev6_itb, ev6_itb_tag, ((value & EV6_PA_MASK) >> VA_N_OFF << PTE_V_PFN) |
            (value & (PTE_ASM | PTE_GH | PTE_URE | PTE_SRE | PTE_ERE | PTE_KRE)) | PTE_V);
        break;
    case EV6_DTB_TAG0: ev6_dtb_tag[0] = value & EV6_VA_MASK & ~((t_uint64) VA_M_OFF); break;
    case EV6_DTB_TAG1: ev6_dtb_tag[1] = value & EV6_VA_MASK & ~((t_uint64) VA_M_OFF); break;
    case EV6_DTB_PTE0:
        ev6_dtb_pte = (value & dtb_mask) | PTE_V;
        ev6_tb_load (&ev6_dtb, ev6_dtb_tag[0], ev6_dtb_pte);
        break;
    case EV6_DTB_PTE1:
        /* Both EV6 data pipes fill together. SIMH uses one shared DTB. */
        if (ev6_dtb_tag[1] != ev6_dtb_tag[0] || ((value & dtb_mask) | PTE_V) != ev6_dtb_pte)
            return ev6_unimplemented ("asymmetric DTB fill", value);
        break;
    case EV6_ITB_IAP: ev6_tb_invalidate (&ev6_itb, FALSE, FALSE, 0); break;
    case EV6_ITB_IA: ev6_tb_invalidate (&ev6_itb, FALSE, TRUE, 0); break;
    case EV6_ITB_IS: ev6_tb_invalidate (&ev6_itb, TRUE, FALSE, value); break;
    case EV6_DTB_IAP: ev6_tb_invalidate (&ev6_dtb, FALSE, FALSE, 0); break;
    case EV6_DTB_IA: ev6_tb_invalidate (&ev6_dtb, FALSE, TRUE, 0); break;
    case EV6_DTB_IS0:
    case EV6_DTB_IS1: ev6_tb_invalidate (&ev6_dtb, TRUE, FALSE, value); break;
    case EV6_CM: tlb_set_cm ((uint32) ((value >> 3) & 3)); break;
    case EV6_IER: ev6_ier = value & EV6_IER_MASK; break;
    case EV6_IER_CM:
        tlb_set_cm ((uint32) ((value >> 3) & 3));
        ev6_ier = value & EV6_IER_MASK;
        break;
    case EV6_SIRR: ev6_sirr = value & EV6_SIRR_MASK; break;
    case EV6_PAL_BASE: ev6_pal_base = value & EV6_PAL_BASE_MASK; break;
    case EV6_I_CTL:
        ev6_i_ctl = (value & (EV6_I_CTL_VPTB | 0x7F9FFFULL) & ~EV6_I_CTL_CHIP_ID) |
            EV6_I_CTL_PASS25;
        if (ev6_i_ctl & (1ULL << 47))
            ev6_i_ctl |= 0xFFFF000000000000ULL;
        ev6_set_pal_mode (pal_mode);
        /* Changing shadow registers does not change instruction mappings.
           Invalidate cached fetches when either address control changes. */
        if (ev6_i_va48 != ((value & (1u << 15)) != 0) ||
            itlb_spage != ((value >> 3) & 7)) {
            ev6_i_va48 = (value & (1u << 15)) != 0;
            itlb_set_spage ((uint32) ((value >> 3) & 7));
            }
        break;
    case EV6_IC_FLUSH:
    case EV6_IC_FLUSH_ASM:
        ev6_itb_changed ();
        break;
    case EV6_PCTR_CTL: ev6_pctr_ctl = value & EV6_PCTR_MASK; break;
    case EV6_I_STAT: ev6_i_stat &= ~value; break;
    case EV6_DC_STAT: ev6_dc_stat &= ~value; break;
    case EV6_DTB_ASN0:
    case EV6_DTB_ASN1:
        /* SIMH issues only one data access at a time through the shared DTB. */
        if (ev6_dtb.asn != (uint8) (value >> 56)) {
            ev6_dtb.asn = (uint8) (value >> 56);
            ++dtlb_gen;
            }
        break;
    case EV6_DTB_ALT_MODE: ev6_alt_mode = (uint32) value & 3; break;
    case EV6_C_DATA:
        /* Writes feed the 36-bit configuration chain, MSB first. */
        ev6_cbox_config = ((ev6_cbox_config << 6) | (value & 0x3F)) & 0xFFFFFFFFFULL;
        break;
    case EV6_C_SHFT:
        /* The error chain is empty in the cache model without parity or ECC faults. */
        if (value & 1)
            ev6_c_data = 0;
        break;
    case EV6_CC: pcc_h = (uint32) (value >> 32); break;
    case EV6_CC_CTL:
        PCC_L = (uint32) value & ~15u;
        pcc_enb = (uint32) (value >> 32) & 1;
        ev6_pcc_sync (TRUE);
        alpha_pcc_update_add ();
        break;
    case EV6_HW_INT_CLR:                              /* No external interrupt sources yet */
        break;
    case EV6_MM_STAT:
    case EV6_VA:
        /* PALcode uses HW_MTPR to these read-only IPRs as a scoreboard
           barrier. The write leaves the captured fault state intact. */
        break;
    case EV6_M_CTL:
        if (dtlb_spage != ((value >> 1) & 7)) {
            dtlb_set_spage ((uint32) ((value >> 1) & 7));
            ++dtlb_gen;
            }
        break;
    case EV6_VA_CTL:
        if (value & 1)
            return ev6_unimplemented ("big-endian mode", value);
        ev6_va_ctl = value;
        if (ev6_d_va48 != ((value & 2) != 0)) {
            ev6_d_va48 = (value & 2) != 0;
            ++dtlb_gen;
            }
        break;
    case EV6_DC_CTL:                                  /* The data cache is abstracted */
        break;
    case EV6_M_FIX:
        /* SRM clears this implementation-specific register on reset. */
        if (value)
            return ev6_unimplemented ("M_FIX write", value);
        break;
    default:
        return ev6_unimplemented ("HW_MTPR index", index);
    }
return SCPE_OK;
}

/* HW_LD and HW_ST align the effective address down without an alignment trap. */
static t_stat ev6_hw_memory (uint32 instruction, t_bool store)
{
uint32 ra = I_GETRA (instruction);
uint32 type = (instruction >> 13) & 7;
t_bool quad = (instruction & 0x1000) != 0;
uint32 length = quad ? L_QUAD : L_LONG;
int32 displacement = (int32) ((instruction & 0xFFF) ^ 0x800) - 0x800;
t_uint64 address = R[I_GETRB (instruction)] + displacement;
t_uint64 value = R[ra];

address &= ~(quad ? 7ULL : 3ULL);
if (type <= 1)
    address &= EV6_PA_MASK;
else {
    uint32 access;
    uint32 mode = (type & 4) && (type & 2) ? ev6_alt_mode : dtlb_cm;

    if (store && type != 2 && type != 6)
        ABORT (EXC_RSVI);
    if (!store && type == 3)
        ABORT (EXC_RSVI);
    if (store)
        access = ACC_W (mode);
    else if (type == 2)
        access = ACC_R (MODE_K);
    else if (type & 1)
        access = ACC_M (mode);
    else if (type == 6)
        access = ACC_R (mode);
    else
        access = PTE_V;
    ev6_vpte_access = !store && type == 2;
    address = ev6_translate (address, access, FALSE, type == 2 ? MODE_K : mode);
    ev6_vpte_access = FALSE;
    }

if (store) {
    if (type != 1 || lock_flag) {
        if (ADDR_IS_MEM (address)) {
            if (quad)
                WritePQ (address, value);
            else
                WritePL (address, value);
            }
        else if (!WriteIO (address, value, length))
            return ev6_unimplemented ("physical write", address);
        }
    if (type == 1) {
        if (ra != 31)
            R[ra] = lock_flag;
        lock_flag = 0;
        }
    }
else {
    if (ADDR_IS_MEM (address))
        value = quad ? ReadPQ (address) : ReadPL (address);
    else if (!ReadIO (address, &value, length))
        return ev6_unimplemented ("physical read", address);
    if (ra != 31)
        R[ra] = quad ? value : SEXT_L_Q (value);
    if (type == 1)
        lock_flag = 1;
    }
return SCPE_OK;
}

t_stat ev6_hw_instruction (uint32 instruction)
{
uint32 ra = I_GETRA (instruction);
uint32 index = (instruction >> 8) & M8;
t_uint64 value = 0;
t_stat status;

if (!pal_mode && (itlb_cm != MODE_K || !(ev6_i_ctl & EV6_I_CTL_HWE)))
    ABORT (EXC_RSVI);
switch (I_GETOP (instruction)) {
    case OP_PAL19:
        status = ev6_read_ipr (index, &value);
        if (status == SCPE_OK && ra != 31)
            R[ra] = value;
        return status;
    case OP_PAL1B:
        return ev6_hw_memory (instruction, FALSE);
    case OP_PAL1D:
        return ev6_write_ipr (index, R[I_GETRB (instruction)]);
    case OP_PAL1E:
        value = R[I_GETRB (instruction)];
        PCQ_ENTRY;
        PC = value & ~3ULL;
        ev6_set_pal_mode ((uint32) value & 1);
        return SCPE_OK;
    case OP_PAL1F:
        return ev6_hw_memory (instruction, TRUE);
    default:
        ABORT (EXC_RSVI);
    }
return SCPE_IERR;
}

t_stat ev6_call_pal (uint32 function)
{
uint32 link = (ev6_i_ctl & EV6_I_CTL_LINK23) ? 23 : 27;
t_uint64 return_pc = PC | pal_mode;

if (!(function & 0x80) && itlb_cm != MODE_K)
    ABORT (EXC_RSVI);
ev6_set_pal_mode (1);
R[link] = return_pc;
PCQ_ENTRY;
PC = ev6_pal_base + (function & 0x80 ? 0x3000 : 0x2000) + ((function & 0x3F) << 6);
return SCPE_OK;
}

t_stat ev6_exception (uint32 reason)
{
t_bool data_miss = reason == EXC_TBM + EXC_R || reason == EXC_TBM + EXC_W;
t_bool double_miss = ev6_vpte_access && data_miss;
t_bool memory_fault = reason >= EXC_TBM;
t_bool data_fault = memory_fault && (reason & 3) != EXC_E;
uint32 op = I_GETOP (ir);
uint32 offset;

ev6_vpte_access = FALSE;
ev6_exc_addr = ((data_fault || reason == EXC_ALIGN || reason == EXC_RSVI || reason == EXC_FPDIS) ?
    PC - 4 : PC) | pal_mode;
/* EV6 Hardware Reference Manual, table 6-8. PALcode handles the fault. */
if (double_miss)
    offset = ev6_i_va48 ? 0x180 : 0x100;
else if (data_fault || reason == EXC_ALIGN) {
    uint32 flags = (reason & 3) == EXC_W;

    if (reason == EXC_ALIGN) {
        switch (op) {
            case OP_STW: case OP_STL: case OP_STQ: case OP_STL_C: case OP_STQ_C:
            case OP_STF: case OP_STG: case OP_STS: case OP_STT:
                flags = 1;
                break;
            }
        offset = 0x280;
        }
    else if (data_miss)
        offset = 0x300;
    else {
        if ((reason & ~3u) == EXC_FOX)
            flags |= flags ? 8 : 4;
        else
            flags |= 2;
        offset = 0x380;
        }
    if (op == OP_PAL1B)
        op = 3;
    if (op == OP_PAL1F)
        op = 7;
    ev6_va = p1;
    ev6_mm_stat = (op << 4) | flags;
    ev6_exc_sum = I_GETRA (ir) << 8;
    }
else if (reason == EXC_TBM + EXC_E)
    offset = 0x580;
else if (memory_fault) {
    ev6_exc_sum = 0;                                    /* EXC_ADDR holds the faulting fetch address */
    offset = 0x480;
    }
else if (reason == EXC_RSVI || reason == EXC_RSVO)
    offset = 0x400;
else if (reason == EXC_FPDIS)
    offset = 0x200;
else
    return sim_messagef (STOP_NSPAL, "EV6: unimplemented exception %X at PC %llX\n",
        reason, (unsigned long long) (ev6_exc_addr & ~3ULL));
PCQ_ENTRY;
PC = ev6_pal_base + offset;
ev6_set_pal_mode (1);
return SCPE_OK;
}

/* EV6 HRM, tables 5-9 and 6-8. ARITH is precise. PALcode advances
   EXC_ADDR after collecting the destination register and FPCR flags. */
t_stat ev6_trap (uint32 summ)
{
uint32 op = I_GETOP (ir);

ev6_exc_addr = (PC - 4) | pal_mode;
ev6_exc_sum = I_GETRC (ir) << 8;
if (op == OP_IALU || op == OP_IMUL)
    ev6_exc_sum |= 0x80 | TRAP_IOV;                     /* Ebox, no FPCR update */
else {
    uint32 flags = summ & (TRAP_SUMM_RW & ~TRAP_SWC);

    ev6_exc_sum |= flags | ((t_uint64) flags << 41);
    if (ir & I_FTRP_S)                                  /* Fbox /S qualifier */
        ev6_exc_sum |= TRAP_SWC;
    if (summ & TRAP_IOV)                                /* SET_IOV sign extends */
        ev6_exc_sum |= ~EV6_VA_MASK;
    }
PCQ_ENTRY;
PC = ev6_pal_base + 0x600;
ev6_set_pal_mode (1);
return SCPE_OK;
}
