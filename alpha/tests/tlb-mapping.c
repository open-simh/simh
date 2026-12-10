/* From the SIMH root on Linux:
 * cc -I. -Ialpha -DUSE_INT64 -DUSE_ADDR64 -ffunction-sections -fdata-sections \
 *    alpha/tests/tlb-mapping.c alpha/alpha_ev5_tlb.c -Wl,--gc-sections -o /tmp/tlb-mapping
 */
#include "alpha_defs.h"
#include "alpha_ev5_defs.h"
#include "alpha_ev4_state.h"
#include <assert.h>

jmp_buf save_env;
uint32 cpu_model;
EV4_SHARED_STATE ev4_state;
/* The standalone test reads diagnostic settings directly from the host. */
char *alpha_getenv_cached (const char *name)
{
    return getenv (name);
}

/* The linked TLB module only uses SIMH logging on diagnostic paths. */
void sim_printf (const char *fmt, ...)
{
    va_list args;
    va_start (args, fmt);
    vfprintf (stderr, fmt, args);
    va_end (args);
}

int Fprintf (FILE *stream, const char *fmt, ...)
{
    va_list args;
    int count;
    va_start (args, fmt);
    count = vfprintf (stream, fmt, args);
    va_end (args);
    return count;
}
extern t_stat tlb_reset (DEVICE *);

static void check_mapping (TLBENT *(*load)(uint32, t_uint64),
    TLBENT *(*lookup)(uint32), void (*set_asn)(uint32), uint32 side)
{
    uint32 vpn = 0x42;
    t_uint64 pte = ((t_uint64) 0x182 << PTE_V_PFN) | PTE_V | PTE_KRE |
        (1u << PTE_V_GH);
    TLBENT *entry;

    tlb_reset (NULL);
    set_asn (3);
    load (0x100, pte);
    entry = load (vpn, pte);
    assert (TLB_PHYS_ADDR (entry, (t_uint64)vpn << VA_N_OFF) ==
        ((t_uint64)0x182 << VA_N_OFF));
    assert (lookup (0x40)->pfn == 0x180);
    assert (lookup (0x47)->pfn == 0x187);
    set_asn (4);
    assert (lookup (vpn) == NULL);
    load (vpn, pte);
    tlb_is ((t_uint64)0x44 << VA_N_OFF, side);
    assert (lookup (vpn) == NULL);
    set_asn (3);
    assert (lookup (vpn) != NULL);
    tlb_is ((t_uint64)vpn << VA_N_OFF, side);
    assert (lookup (vpn) == NULL);
    assert (lookup (0x100) != NULL);
}

/* A PAL retry revisits the same first page between two missing pages. */
static void check_dtb_retry (void)
{
    t_uint64 pte = PTE_V | PTE_KRE;
    tlb_reset (NULL);
    dtlb_load (1, pte);
    dtlb_load (2, pte);
    assert (dtlb_lookup (1));
    dtlb_load (3, pte);
    assert (dtlb_lookup (1));
    assert (dtlb_lookup (2));
    assert (dtlb_lookup (3));
}

static void check_dtb_victim (t_bool round_robin)
{
    uint32 i;
    t_uint64 pte = PTE_V | PTE_KRE;

    tlb_reset (NULL);
    ev4_state.abox_ipr_raw[14] = round_robin ? EV4_ABOX_DTB_RR : 0;
    for (i = 0; i < DTLB_SIZE; i++)
        dtlb_load (i, pte);
    assert (dtlb_lookup (0));
    dtlb_load (DTLB_SIZE, pte);
    assert ((dtlb_lookup (0) == NULL) == round_robin);
    assert ((dtlb_lookup (1) != NULL) == round_robin);
}

/* SCP can change a tag in place between refills. The next refill must
   restore lookup order and return the slot selected by PAL. */
static void check_refill_after_deposit (void)
{
    extern TLBENT dtlb[];
    t_uint64 pte = PTE_V | PTE_KRE;
    TLBENT *loaded;

    tlb_reset (NULL);
    dtlb_set_asn (0);
    dtlb_load (1, pte);
    dtlb_load (2, pte);
    dtlb_load (3, pte);
    dtlb[0].tag = 6;
    loaded = dtlb_load (4, pte);
    assert (loaded->idx == 3 && loaded->tag == 4);
    assert (dtlb_lookup (1) == NULL);
    assert (dtlb_lookup (2) && dtlb_lookup (3) && dtlb_lookup (6));
}

int main (void)
{
    cpu_model = ALPHA_MODEL_MIKASA_4_266;
    assert (alpha_sp43_address (0xFFFFFCFF12345678ULL) == 0x312345678ULL);
    cpu_model = ALPHA_MODEL_500AU;
    assert (alpha_sp43_address (0xFFFFFCFF12345678ULL) == 0xFF12345678ULL);
    check_mapping (itlb_load, itlb_lookup, itlb_set_asn, TLB_CI);
    check_mapping (dtlb_load, dtlb_lookup, dtlb_set_asn, TLB_CD);
    cpu_model = ALPHA_MODEL_MIKASA_4_266;
    check_dtb_retry ();
    check_dtb_victim (FALSE);
    check_dtb_victim (TRUE);
    check_refill_after_deposit ();
    return 0;
}
