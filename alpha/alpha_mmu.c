/* alpha_mmu.c - Alpha memory management simulator

   Copyright (c) 2003-2006, Robert M Supnik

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

   This module contains the routines for

        ReadB,W,L,Q     -       read aligned virtual
        ReadAccL,Q      -       read aligned virtual, special access check
        ReadPB,W,L,Q    -       read aligned physical
        WriteB,W,L,Q    -       write aligned virtual
        WriteAccL,Q     -       write aligned virtual, special access check
        WritePB,W,L,Q   -       write aligned physical

   The TLB is organized for optimum lookups and is broken up into three fields:

        tag             VA<42:13> for an 8KB page system
        pte             PTE<31:0>, <31:16> are zero; FOE, FOR, FOW stored inverted
        pfn             PFN<31:0> left shifted by page size

   The inversion of FOE, FOR, FOW means that all checked bits must be one
   for a reference to proceed.

   All Alpha implementations provide support for a 43b superpage for Unix,
   and a 32b superpage for NT:

   43b superpage                0xFFFFFC0000000000:0xFFFFFDFFFFFFFFFF
   32b superpage                0xFFFFFFFF80000000:0xFFFFFFFFBFFFFFFF
*/

#include "alpha_defs.h"
#include "alpha_ev5_defs.h"
#include "alpha_ev4_state.h"
#include <stdlib.h>

/* getenv of the trace switches in the PAL and MMU code is asked millions of
   times a second: the answers are kept until the next RUN or CONTINUE. */
#define getenv(name)    alpha_getenv_cached (name)

extern t_uint64 trans_i (t_uint64 va);
extern t_uint64 trans_i_kind (t_uint64 va, uint32 *kind);
extern uint32 itlb_cm;
extern uint32 itlb_spage;
extern uint32 cm_eacc;
extern TLBENT i_mini_tlb;
extern void mikasa_mem_write (t_uint64 pa, t_uint64 dat, uint32 lnt);
extern void mikasa_debug_sysboot_image_write (t_uint64 va, t_uint64 pa,
    t_uint64 dat, uint32 size);
extern void mikasa_sysboot_post_image_write (t_uint64 va, t_uint64 pa,
    uint32 size);
extern void mikasa_trace_exec_init_boot_output_write (const char *source,
    t_uint64 va, t_uint64 pa, t_uint64 dat, uint32 size);
extern void mikasa_trace_exec_init_boot_output_read (const char *source,
    t_uint64 va, t_uint64 raw_pa, t_uint64 pa, t_uint64 dat, uint32 size);
extern void mikasa_trace_system_primitives_alloc_pfn_data_read (
    const char *source, t_uint64 va, t_uint64 raw_pa, t_uint64 pa,
    t_uint64 dat, uint32 size);
extern void mikasa_trace_sysboot_low_write (t_uint64 va, t_uint64 pa,
    t_uint64 dat, uint32 size);
extern void mikasa_sysboot_mirror_event_dispatch (t_uint64 va,
    t_uint64 pa, t_uint64 dat, uint32 size);
extern void mikasa_sysboot_mirror_sp32_alias_write (t_uint64 va,
    t_uint64 raw_pa, t_uint64 pa, uint32 size);
extern t_bool mikasa_sysboot_redirect_pfnmap_data (t_uint64 va,
    t_uint64 *pa);
extern t_bool mikasa_sysboot_redirect_system_data (t_uint64 va,
    t_uint64 *pa);
extern t_bool mikasa_sysboot_redirect_filecache_data (t_uint64 va,
    t_uint64 *pa);
extern t_bool mikasa_sysboot_redirect_low_image_data (t_uint64 va,
    t_uint64 *pa);
extern t_bool mikasa_sysboot_redirect_low_runtime_data (t_uint64 va,
    t_uint64 *pa);
extern void mikasa_sysboot_materialize_allocmap_pointer (t_uint64 va,
    t_uint64 pa, uint32 size);
extern void mikasa_remember_sysboot_low_va_mapping (t_uint64 va,
    t_uint64 pa, uint32 size);
extern void mikasa_sysboot_note_spt_window_write (t_uint64 va, t_uint64 pa,
    t_uint64 dat, uint32 size);
extern t_bool mikasa_protect_sysboot_low_alias_write (t_uint64 va,
    t_uint64 pa, uint32 size, t_uint64 dat);
extern t_bool mikasa_sysboot_read_shadow_descriptor (t_uint64 pc,
    t_uint64 va, t_uint64 current, t_uint64 *dat);
extern t_bool mikasa_phys_addr_is_platform_io (t_uint64 pa);

/* These SYSBOOT hooks begin with "if (mikasa_reference_boot_active) return;".
   Test that at the call site so a reference boot skips the calls on every
   store.  A macro name is not expanded again inside its own body, so each
   one still calls the function. */

#define mikasa_sysboot_mirror_event_dispatch(va,pa,dat,size) \
    ((void) (mikasa_reference_boot_active || \
    (mikasa_sysboot_mirror_event_dispatch (va, pa, dat, size), 0)))
#define mikasa_sysboot_mirror_sp32_alias_write(va,raw_pa,pa,size) \
    ((void) (mikasa_reference_boot_active || \
    (mikasa_sysboot_mirror_sp32_alias_write (va, raw_pa, pa, size), 0)))
#define mikasa_sysboot_materialize_allocmap_pointer(va,pa,size) \
    ((void) (mikasa_reference_boot_active || \
    (mikasa_sysboot_materialize_allocmap_pointer (va, pa, size), 0)))
#define mikasa_remember_sysboot_low_va_mapping(va,pa,size) \
    ((void) (mikasa_reference_boot_active || \
    (mikasa_remember_sysboot_low_va_mapping (va, pa, size), 0)))
#define mikasa_sysboot_note_spt_window_write(va,pa,dat,size) \
    ((void) (mikasa_reference_boot_active || \
    (mikasa_sysboot_note_spt_window_write (va, pa, dat, size), 0)))

extern t_uint64 *M;
extern t_uint64 PC;
extern t_uint64 R[32];
extern t_uint64 mikasa_pal_ptbr;
extern t_uint64 p1;
extern uint32 cpu_model;
extern uint32 pal_mode, dmapen;
extern uint32 cm_eacc, cm_racc, cm_wacc;
extern uint32 dtlb_spage, dtlb_cm;
extern TLBENT d_mini_tlb;
extern uint32 dtlb_asn, dtlb_nlu;
extern DTLB_VCACHE dvc[DVC_SIZE];
extern uint32 ir;

/* The TLB hit path of trans_d, inline.  After the same address checks in
   the same order, a data mini TLB miss that the data search cache (dvc)
   answers is completed here with exactly the side effects of the
   dtlb_search hit (mini TLB refill, replacement pointer update).  A mini
   TLB hit with access allowed returns the same address as trans_d, which
   has no side effects on that path.  Everything else goes to trans_d. */

#if defined (ALPHA_STATE_TRACE)
extern t_bool st_win;
extern void st_acc (t_uint64 va, t_uint64 pa);
#endif
static inline t_uint64 trans_d_fast0 (t_uint64 va, uint32 acc)
{
uint32 vpn = VA_GETVPN (va);
uint32 va_sext = VA_GETSEXT (va);

if (((va_sext == 0) || (va_sext == VA_M_SEXT)) &&
    !((dtlb_spage & SPEN_43) && (VPN_GETSP43 (vpn) == 2)) &&
    !((dtlb_spage & SPEN_32) && (VPN_GETSP32 (vpn) == 0x1FFE))) {
    if (vpn != d_mini_tlb.tag) {                        /* mini TLB miss? */
        DTLB_VCACHE *c = &dvc[vpn & (DVC_SIZE - 1)];

        if ((c->gen == dtlb_gen) && (c->vpn == vpn) &&
            (c->asn == dtlb_asn)) {                     /* search would hit */
            d_mini_tlb.tag = vpn;
            d_mini_tlb.pte = c->pte;
            d_mini_tlb.pfn = c->pfn;
            d_mini_tlb.gh_mask = 0;
            if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
                ((dtlb_nlu == c->idx) &&
                 !(ev4_state.abox_ipr_raw[14] & EV4_ABOX_DTB_RR)))
                dtlb_nlu = (c->idx + 1) % DTLB_SIZE;
            }
        }
    if ((vpn == d_mini_tlb.tag) && !(acc & ~d_mini_tlb.pte))
        return TLB_PHYS_ADDR (&d_mini_tlb, va);
    }
return trans_d (va, acc);
}

static inline t_uint64 trans_d_fast (t_uint64 va, uint32 acc)
{
t_uint64 r = trans_d_fast0 (va, acc);

#if defined (ALPHA_STATE_TRACE)
if (st_win)
    st_acc (va, r);
#endif
return r;
}

#define trans_d(va,acc) trans_d_fast (va, acc)
extern jmp_buf save_env;
extern UNIT cpu_unit;
extern DEVICE mikasa_dev;

#define MIKASA_DBG_PAL 0x0040
#define MIKASA_DBG_BOOT 0x0080
#define MIKASA_DBG_TRACE 0x0100

static uint32 mikasa_sysboot_table_write_trace = 0;
static uint32 mikasa_sysboot_table_vwrite_trace = 0;
static uint32 mikasa_exec_init_read_trace = 0;
static uint32 mikasa_sysboot_prim_write_trace = 0;
static uint32 mikasa_sysboot_kstack_trace = 0;
static uint32 mikasa_sysboot_event_write_trace = 0;
static uint32 mikasa_sysboot_pst_write_trace = 0;
static uint32 mikasa_nospts_pt_write_trace = 0;
static uint32 mikasa_nospts_low_write_trace = 0;
static uint32 mikasa_sync_lock_write_trace = 0;
static uint32 mikasa_spm_pdsc_write_trace = 0;
static uint32 mikasa_ldr_free_pt_write_trace = 0;
static uint32 mikasa_cpu_npp_write_trace = 0;
static t_uint64 mikasa_spm_stable_watch_base = 0;
static t_uint64 mikasa_spm_stable_watch_limit = 0;
static int mikasa_env_trace_ldr_free_pt_write = -1;
static int mikasa_env_trace_nospts = -1;
static int mikasa_env_trace_nospts_lowwrite = -1;
static int mikasa_env_trace_execinit_initcall = -1;
static int mikasa_env_trace_pal_stop = -1;
static int mikasa_env_trace_nospts_final = -1;
static uint32 mikasa_spm_acv_write_watch_trace = 0;

static t_bool trace_sync_lock_write;
static t_bool trace_spm_pdsc_write;
static t_bool trace_spm_stable_phys_write;
static t_bool trace_cpu_npp_write;
static t_bool trace_spm_acv_write;
static t_bool trace_write_watches;
static t_bool trace_mmg_alloc;

/* Quiet data path.  With the Mikasa reference boot active, no debug
   output open and no MIKASA_* environment variable set, the hooks in the
   virtual read and write routines below only test their conditions and
   return: the SYSBOOT redirects, shadows and repairs are off in a reference
   boot, and the trace hooks print only with sim_deb or a MIKASA_TRACE_*
   variable.  ReadL, ReadQ, WriteL, WriteQ, WritePL and WritePQ then skip
   them and go straight to memory; mikasa_mem_write is still called on every
   memory write.  Counters that limit debug output do not advance on this
   path. */

t_bool mikasa_mmu_quiet = FALSE;
t_bool mikasa_mmu_fast = FALSE;                         /* MMU_QUIET, kept current */
t_bool m300x_fast = FALSE;                              /* DEC 3000: fast loop allowed (no debug output) */
static t_bool mikasa_mmu_env_quiet = FALSE;

#define MMU_QUIET (mikasa_mmu_quiet && (sim_deb == NULL))

void mikasa_mmu_update_quiet (void)
{
mikasa_mmu_quiet = (cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    mikasa_reference_boot_active && mikasa_mmu_env_quiet;
/* sim_deb changes only from SCP, and sim_instr calls this at every start */
mikasa_mmu_fast = mikasa_mmu_quiet && (sim_deb == NULL);
m300x_fast = (cpu_model == ALPHA_PLATFORM_M300X) && (sim_deb == NULL);
#if defined (ALPHA_STATE_TRACE)
if (getenv ("ALPHA_M300X_PLAIN") != NULL)                    /* development: no fast loop */
    m300x_fast = FALSE;
#endif
}

static t_bool mikasa_env_has_prefix (const char *prefix)
{
extern char **environ;
size_t len = strlen (prefix);
char **ep;

for (ep = environ; (ep != NULL) && (*ep != NULL); ep++) {
    if (strncmp (*ep, prefix, len) == 0)
        return TRUE;
    }
return FALSE;
}

void mikasa_refresh_mmu_trace_flags (void)
{
trace_mmg_alloc = getenv ("MIKASA_TRACE_MMG_ALLOC") != NULL;
trace_sync_lock_write = getenv ("MIKASA_TRACE_SYNC_LOCK_WRITE") != NULL;
trace_spm_pdsc_write = getenv ("MIKASA_TRACE_SPM_PDSC_WRITE") != NULL;
trace_spm_stable_phys_write = getenv ("MIKASA_TRACE_SPM_STABLE_PHYS_WRITE") != NULL;
trace_cpu_npp_write = getenv ("MIKASA_TRACE_CPU_NPP_WRITE") != NULL;
trace_spm_acv_write = getenv ("MIKASA_TRACE_SPM_ACV_WRITE") != NULL;
trace_write_watches = trace_sync_lock_write || trace_spm_pdsc_write ||
    trace_spm_stable_phys_write || trace_cpu_npp_write || trace_spm_acv_write;
mikasa_mmu_env_quiet = !mikasa_env_has_prefix ("MIKASA_");
mikasa_mmu_update_quiet ();
}

static t_bool mikasa_cached_env_flag (int *cache, const char *name)
{
if (*cache < 0)
    *cache = (getenv (name) != NULL) ? 1 : 0;
return *cache != 0;
}

static t_bool mikasa_trace_range_overlap (t_uint64 base, t_uint64 limit,
    t_uint64 addr, uint32 size)
{
return (addr < limit) && ((addr + size) > base);
}

static t_bool mikasa_spm_acv_watch_pte (t_uint64 dat, t_uint64 *pte_pa)
{
t_uint64 page_pa;

if ((dat & PTE_V) == 0)
    return FALSE;
page_pa = (((dat >> PTE_V_PFN) & PFN_MASK) << VA_N_OFF);
if (pte_pa != NULL)
    *pte_pa = page_pa;
return (page_pa == 0x0000000001008000ULL) ||
    (page_pa == 0x0000000001461000ULL) ||
    (page_pa == 0x00000000014616000ULL) ||
    (page_pa == 0x000000003F416000ULL);
}

static void mikasa_trace_spm_acv_write_watch (const char *op, t_uint64 va,
    t_uint64 raw_pa, t_uint64 pa, t_uint64 dat, uint32 size)
{
t_uint64 pte_pa = 0;
t_bool pte_watch;
t_bool target_watch;
t_bool target_zero_watch;
t_bool target_match;

if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
    !trace_spm_acv_write || (mikasa_spm_acv_write_watch_trace >= 512))
    return;
target_watch = mikasa_trace_range_overlap (0x0000000001008058ULL,
    0x0000000001008060ULL, pa, size) ||
    mikasa_trace_range_overlap (0x00000000001A5380ULL,
    0x00000000001A5390ULL, pa, size) ||
    mikasa_trace_range_overlap (0x0000000001461058ULL,
    0x0000000001461060ULL, pa, size) ||
    mikasa_trace_range_overlap (0x00000000014616058ULL,
    0x00000000014616060ULL, pa, size) ||
    mikasa_trace_range_overlap (0x00000000014616D80ULL,
    0x00000000014616D88ULL, pa, size) ||
    mikasa_trace_range_overlap (0x000000003FA0A058ULL,
    0x000000003FA0A060ULL, pa, size) ||
    mikasa_trace_range_overlap (0x000000003F416058ULL,
    0x000000003F416060ULL, pa, size) ||
    (va == 0xFFFFFFFF80016058ULL) ||
    (va == 0xFFFFFFFF80016000ULL);
target_zero_watch = mikasa_trace_range_overlap (0x00000000001A5380ULL,
    0x00000000001A5390ULL, pa, size) ||
    mikasa_trace_range_overlap (0xFFFFFFFF812A5380ULL,
    0xFFFFFFFF812A5390ULL, va, size);
target_match = target_watch && ((dat != 0) || target_zero_watch);
pte_watch = (size == sizeof (t_uint64)) && mikasa_spm_acv_watch_pte (dat, &pte_pa);
if (!target_match && !pte_watch)
    return;
if (getenv ("MIKASA_TRACE_SPM_ACV_PTEWRITE") == NULL) {
    if (!target_match)
        return;
    pte_watch = FALSE;
    pte_pa = 0;
    }
sim_printf (
    "MIKASA SPM ACV write %s pc=%llX va=%llX raw_pa=%llX pa=%llX "
    "size=%u dat=%llX pte_watch=%u pte_pa=%llX target=%u "
    "dmap=%u dspage=%X dcm=%u ir=%08X r0=%llX r1=%llX r2=%llX "
    "r16=%llX r17=%llX r23=%llX r24=%llX ra=%llX pv=%llX gp=%llX "
    "sp=%llX\n",
    op, (unsigned long long) PC, (unsigned long long) va,
    (unsigned long long) raw_pa, (unsigned long long) pa, size,
    (unsigned long long) dat, pte_watch ? 1u : 0u,
    (unsigned long long) pte_pa, target_watch ? 1u : 0u,
    dmapen, dtlb_spage, dtlb_cm, ir, (unsigned long long) R[0],
    (unsigned long long) R[1], (unsigned long long) R[2],
    (unsigned long long) R[16], (unsigned long long) R[17],
    (unsigned long long) R[23], (unsigned long long) R[24],
    (unsigned long long) R[26], (unsigned long long) R[27],
    (unsigned long long) R[29], (unsigned long long) R[30]);
mikasa_spm_acv_write_watch_trace++;
return;
}

void mikasa_trace_spm_stable_watch (t_uint64 base, uint32 bytes)
{
if ((base == 0) || (bytes == 0) || ((base + bytes) < base))
    return;
mikasa_spm_stable_watch_base = base;
mikasa_spm_stable_watch_limit = base + bytes;
return;
}

static t_bool mikasa_cpu_npp_write_match (t_uint64 addr, uint32 size)
{
return mikasa_trace_range_overlap (0xFFFFFFFF81C25780ULL,
    0xFFFFFFFF81C257A8ULL, addr, size) ||
    mikasa_trace_range_overlap (0xFFFFFFFF81C25980ULL,
    0xFFFFFFFF81C259A8ULL, addr, size) ||
    mikasa_trace_range_overlap (0xFFFFFFFF81C25B40ULL,
    0xFFFFFFFF81C25B80ULL, addr, size) ||
    mikasa_trace_range_overlap (0x0000000002825780ULL,
    0x00000000028257A8ULL, addr, size) ||
    mikasa_trace_range_overlap (0x0000000002825980ULL,
    0x00000000028259A8ULL, addr, size) ||
    mikasa_trace_range_overlap (0x0000000002825B40ULL,
    0x0000000002825B80ULL, addr, size) ||
    mikasa_trace_range_overlap (0x0000000013225780ULL,
    0x00000000132257A8ULL, addr, size) ||
    mikasa_trace_range_overlap (0x0000000013225980ULL,
    0x00000000132259A8ULL, addr, size) ||
    mikasa_trace_range_overlap (0x0000000013225B40ULL,
    0x0000000013225B80ULL, addr, size) ||
    mikasa_trace_range_overlap (0xFFFFFFFF82284B40ULL,
    0xFFFFFFFF82284B50ULL, addr, size) ||
    mikasa_trace_range_overlap (0x000000000184B40ULL,
    0x000000000184B50ULL, addr, size) ||
    mikasa_trace_range_overlap (0x0000000002284B40ULL,
    0x0000000002284B50ULL, addr, size) ||
    mikasa_trace_range_overlap (0xFFFFFFFF82285FD8ULL,
    0xFFFFFFFF82285FE8ULL, addr, size) ||
    mikasa_trace_range_overlap (0x000000000185FD8ULL,
    0x000000000185FE8ULL, addr, size) ||
    mikasa_trace_range_overlap (0x0000000002285FD8ULL,
    0x0000000002285FE8ULL, addr, size) ||
    mikasa_trace_range_overlap (0xFFFFFFFF8100A0B0ULL,
    0xFFFFFFFF8100A0C0ULL, addr, size) ||
    mikasa_trace_range_overlap (0xFFFFFFFF8100B870ULL,
    0xFFFFFFFF8100B890ULL, addr, size) ||
    mikasa_trace_range_overlap (0x000000000100A0B0ULL,
    0x000000000100A0C0ULL, addr, size) ||
    mikasa_trace_range_overlap (0x000000000100B870ULL,
    0x000000000100B890ULL, addr, size) ||
    mikasa_trace_range_overlap (0x000000000240A0B0ULL,
    0x000000000240A0C0ULL, addr, size) ||
    mikasa_trace_range_overlap (0x000000000240B870ULL,
    0x000000000240B890ULL, addr, size);
}

static void mikasa_trace_cpu_npp_write (const char *op, t_uint64 va,
    t_uint64 raw_pa, t_uint64 pa, t_uint64 dat, uint32 size)
{
t_uint64 oldq = 0;
t_uint64 qpa = pa & ~((t_uint64) 7);

if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
    (mikasa_cpu_npp_write_trace >= 4096) ||
    !trace_cpu_npp_write ||
    !sim_deb || ((mikasa_dev.dctrl & MIKASA_DBG_BOOT) == 0))
    return;
if (!mikasa_cpu_npp_write_match (va, size) &&
    !mikasa_cpu_npp_write_match (raw_pa, size) &&
    !mikasa_cpu_npp_write_match (pa, size))
    return;
if (ADDR_IS_MEM (qpa + sizeof (t_uint64) - 1))
    oldq = ReadPQ (qpa);
sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
    "MIKASA CPU NPP write %s pc=%llX ra=%llX va=%llX raw_pa=%llX "
    "pa=%llX size=%u dat=%llX oldq@%llX=%llX dmap=%u dspage=%X "
    "dcm=%u r0=%llX r1=%llX r2=%llX r3=%llX r4=%llX r5=%llX "
    "r16=%llX r17=%llX r18=%llX r19=%llX r20=%llX r21=%llX "
    "r22=%llX r25=%llX pv=%llX gp=%llX sp=%llX\n",
    op, (unsigned long long) PC, (unsigned long long) R[26],
    (unsigned long long) va, (unsigned long long) raw_pa,
    (unsigned long long) pa, size, (unsigned long long) dat,
    (unsigned long long) qpa, (unsigned long long) oldq, dmapen,
    dtlb_spage, dtlb_cm, (unsigned long long) R[0],
    (unsigned long long) R[1], (unsigned long long) R[2],
    (unsigned long long) R[3], (unsigned long long) R[4],
    (unsigned long long) R[5], (unsigned long long) R[16],
    (unsigned long long) R[17], (unsigned long long) R[18],
    (unsigned long long) R[19], (unsigned long long) R[20],
    (unsigned long long) R[21], (unsigned long long) R[22],
    (unsigned long long) R[25], (unsigned long long) R[27],
    (unsigned long long) R[29], (unsigned long long) R[30]);
mikasa_cpu_npp_write_trace++;
}

static t_bool mikasa_spm_pdsc_trace_match (t_uint64 addr, uint32 size)
{
return mikasa_trace_range_overlap (0xFFFFFFFF812A65E0ULL,
    0xFFFFFFFF812A6600ULL, addr, size) ||
    mikasa_trace_range_overlap (0xFFFFFFFF812A69D0ULL,
    0xFFFFFFFF812A69F0ULL, addr, size) ||
    mikasa_trace_range_overlap (0x012A65E0ULL, 0x012A6600ULL, addr, size) ||
    mikasa_trace_range_overlap (0x012A69D0ULL, 0x012A69F0ULL, addr, size) ||
    mikasa_trace_range_overlap (0x001A65E0ULL, 0x001A6600ULL, addr, size) ||
    mikasa_trace_range_overlap (0x001A69D0ULL, 0x001A69F0ULL, addr, size);
}

static t_bool mikasa_spm_stable_watch_trace_match (t_uint64 addr,
    uint32 size)
{
return (mikasa_spm_stable_watch_base != 0) &&
    mikasa_trace_range_overlap (mikasa_spm_stable_watch_base,
    mikasa_spm_stable_watch_limit, addr, size);
}

static void mikasa_trace_spm_pdsc_write (const char *op, t_uint64 va,
    t_uint64 raw_pa, t_uint64 pa, t_uint64 dat, uint32 size)
{
t_bool match;
t_bool trace_pdsc;
t_bool trace_stable;

if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
    (mikasa_spm_pdsc_write_trace >= 1024))
    return;
trace_pdsc = trace_spm_pdsc_write;
trace_stable = trace_spm_stable_phys_write;
if (!trace_pdsc && !trace_stable)
    return;
match = (trace_pdsc &&
    (mikasa_spm_pdsc_trace_match (va, size) ||
    mikasa_spm_pdsc_trace_match (raw_pa, size) ||
    mikasa_spm_pdsc_trace_match (pa, size))) ||
    (trace_stable &&
    (mikasa_spm_stable_watch_trace_match (va, size) ||
    mikasa_spm_stable_watch_trace_match (raw_pa, size) ||
    mikasa_spm_stable_watch_trace_match (pa, size)));
if (!match)
    return;
sim_printf (
    "MIKASA SPM PDSC write %s pc=%llX ra=%llX va=%llX raw_pa=%llX "
    "pa=%llX size=%u dat=%llX oldq=%llX dmap=%u dspage=%X dcm=%u "
    "r0=%llX r1=%llX r2=%llX r3=%llX r13=%llX r16=%llX r17=%llX "
    "r18=%llX r19=%llX r20=%llX r21=%llX r23=%llX pv=%llX "
    "gp=%llX sp=%llX\n",
    op, (unsigned long long) PC, (unsigned long long) R[26],
    (unsigned long long) va, (unsigned long long) raw_pa,
    (unsigned long long) pa, size, (unsigned long long) dat,
    ADDR_IS_MEM (pa & ~7ULL) ? (unsigned long long) M[(pa & ~7ULL) >> 3] : 0,
    dmapen, dtlb_spage, dtlb_cm,
    (unsigned long long) R[0], (unsigned long long) R[1],
    (unsigned long long) R[2], (unsigned long long) R[3],
    (unsigned long long) R[13],
    (unsigned long long) R[16], (unsigned long long) R[17],
    (unsigned long long) R[18], (unsigned long long) R[19],
    (unsigned long long) R[20], (unsigned long long) R[21],
    (unsigned long long) R[23], (unsigned long long) R[27],
    (unsigned long long) R[29], (unsigned long long) R[30]);
mikasa_spm_pdsc_write_trace++;
return;
}

static t_bool mikasa_ldr_free_pt_addr_match (t_uint64 addr, uint32 size)
{
return mikasa_trace_range_overlap (0xFFFFFFFF81286028ULL,
    0xFFFFFFFF81286038ULL, addr, size) ||
    mikasa_trace_range_overlap (0x00186028ULL, 0x00186038ULL, addr, size) ||
    mikasa_trace_range_overlap (0x01286028ULL, 0x01286038ULL, addr, size) ||
    mikasa_trace_range_overlap (0x00009910ULL, 0x00009920ULL, addr, size);
}

static void mikasa_trace_ldr_free_pt_write (const char *op, t_uint64 va,
    t_uint64 raw_pa, t_uint64 pa, t_uint64 dat, uint32 size)
{
t_bool addr_match;
t_uint64 oldq = 0;
t_uint64 qpa = pa & ~7ULL;

if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
    (mikasa_ldr_free_pt_write_trace >= 1024) ||
    !mikasa_cached_env_flag (&mikasa_env_trace_ldr_free_pt_write,
    "MIKASA_TRACE_LDR_FREE_PT_WRITE"))
    return;
addr_match = mikasa_ldr_free_pt_addr_match (va, size) ||
    mikasa_ldr_free_pt_addr_match (raw_pa, size) ||
    mikasa_ldr_free_pt_addr_match (pa, size);
if (!addr_match)
    return;
if (ADDR_IS_MEM (qpa))
    oldq = M[qpa >> 3];
sim_printf (
    "MIKASA LDR_FREE_PT write %s pc=%llX ra=%llX va=%llX raw_pa=%llX "
    "pa=%llX size=%u dat=%llX oldq=%llX dmap=%u dspage=%X "
    "dcm=%u r0=%llX r1=%llX r2=%llX r3=%llX r4=%llX r5=%llX r6=%llX "
    "r13=%llX r14=%llX r16=%llX r17=%llX r18=%llX r19=%llX r22=%llX "
    "r24=%llX r25=%llX pv=%llX gp=%llX sp=%llX\n",
    op, (unsigned long long) PC, (unsigned long long) R[26],
    (unsigned long long) va, (unsigned long long) raw_pa,
    (unsigned long long) pa, size, (unsigned long long) dat,
    (unsigned long long) oldq, dmapen, dtlb_spage, dtlb_cm,
    (unsigned long long) R[0],
    (unsigned long long) R[1], (unsigned long long) R[2],
    (unsigned long long) R[3], (unsigned long long) R[4],
    (unsigned long long) R[5], (unsigned long long) R[6],
    (unsigned long long) R[13], (unsigned long long) R[14],
    (unsigned long long) R[16], (unsigned long long) R[17],
    (unsigned long long) R[18], (unsigned long long) R[19],
    (unsigned long long) R[22], (unsigned long long) R[24],
    (unsigned long long) R[25], (unsigned long long) R[27],
    (unsigned long long) R[29], (unsigned long long) R[30]);
mikasa_ldr_free_pt_write_trace++;
}

static void mikasa_trace_sync_lock_write (const char *op, t_uint64 va,
    t_uint64 raw_pa, t_uint64 pa, t_uint64 dat, uint32 size)
{
const t_uint64 target_va = 0xFFFFFFFF81284D60ULL;
const t_uint64 target_pa = 0x184D60ULL;
const t_uint64 scrub = 0xEFEFEFEFEFEFEFEFULL;

if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
    (mikasa_sync_lock_write_trace >= 512) ||
    !trace_sync_lock_write)
    return;
if (!(((va <= target_va) && ((va + size) > target_va)) ||
      ((pa <= target_pa) && ((pa + size) > target_pa)) ||
      ((raw_pa <= target_pa) && ((raw_pa + size) > target_pa))))
    return;
if ((dat == 0) || (dat == scrub))
    return;
sim_printf (
    "MIKASA SYNC LOCK write %s pc=%llX ra=%llX va=%llX raw_pa=%llX "
    "pa=%llX size=%u dat=%llX oldq=%llX dmap=%u dspage=%X dcm=%u "
    "r0=%llX r1=%llX r2=%llX r3=%llX r13=%llX r16=%llX r17=%llX "
    "r18=%llX r19=%llX r20=%llX r23=%llX r25=%llX pv=%llX "
    "r28=%llX gp=%llX sp=%llX\n",
    op, (unsigned long long) PC, (unsigned long long) R[26],
    (unsigned long long) va, (unsigned long long) raw_pa,
    (unsigned long long) pa, size, (unsigned long long) dat,
    ADDR_IS_MEM (pa & ~7ULL) ? (unsigned long long) M[(pa & ~7ULL) >> 3] : 0,
    dmapen, dtlb_spage, dtlb_cm,
    (unsigned long long) R[0], (unsigned long long) R[1],
    (unsigned long long) R[2], (unsigned long long) R[3],
    (unsigned long long) R[13],
    (unsigned long long) R[16], (unsigned long long) R[17],
    (unsigned long long) R[18], (unsigned long long) R[19],
    (unsigned long long) R[20], (unsigned long long) R[23],
    (unsigned long long) R[25],
    (unsigned long long) R[27], (unsigned long long) R[28],
    (unsigned long long) R[29], (unsigned long long) R[30]);
mikasa_sync_lock_write_trace++;
return;
}

static void mikasa_trace_write_watches (const char *op, t_uint64 va,
    t_uint64 raw_pa, t_uint64 pa, t_uint64 dat, uint32 size)
{
mikasa_trace_sync_lock_write (op, va, raw_pa, pa, dat, size);
mikasa_trace_spm_pdsc_write (op, va, raw_pa, pa, dat, size);
mikasa_trace_cpu_npp_write (op, va, raw_pa, pa, dat, size);
}

static void mikasa_trace_nospts_pt_write (const char *op, t_uint64 pa,
    t_uint64 dat, uint32 size)
{
if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
    (mikasa_nospts_pt_write_trace >= 512) ||
    !mikasa_cached_env_flag (&mikasa_env_trace_nospts,
    "MIKASA_TRACE_NOSPTS") ||
    (pa < 0x1E07800ULL) || (pa >= 0x1E07900ULL))
    return;
sim_printf (
    "MIKASA NOSPTS PT-write %s pc=%llX pa=%llX size=%u dat=%llX "
    "newq=%llX dmap=%u dspage=%X dcm=%u r0=%llX r1=%llX r2=%llX "
    "r3=%llX r4=%llX r5=%llX r6=%llX r7=%llX r8=%llX r9=%llX "
    "r14=%llX r17=%llX r18=%llX ra=%llX pv=%llX sp=%llX\n",
    op, (unsigned long long) PC, (unsigned long long) pa, size,
    (unsigned long long) dat,
    ADDR_IS_MEM (pa & ~7ULL) ? (unsigned long long) M[(pa & ~7ULL) >> 3] : 0,
    dmapen, dtlb_spage, dtlb_cm,
    (unsigned long long) R[0], (unsigned long long) R[1],
    (unsigned long long) R[2], (unsigned long long) R[3],
    (unsigned long long) R[4], (unsigned long long) R[5],
    (unsigned long long) R[6], (unsigned long long) R[7],
    (unsigned long long) R[8], (unsigned long long) R[9],
    (unsigned long long) R[14], (unsigned long long) R[17],
    (unsigned long long) R[18], (unsigned long long) R[26],
    (unsigned long long) R[27], (unsigned long long) R[30]);
mikasa_nospts_pt_write_trace++;
return;
}

static void mikasa_trace_nospts_low_write (const char *op, t_uint64 pa,
    t_uint64 dat, uint32 size)
{
t_uint64 low = dat & M32;
t_uint64 high = (dat >> 32) & M32;
t_bool match;

match = ((pa >= 0x2000ULL) && (pa < 0x2030ULL)) ||
    (dat == 0xF1ULL) || (low == 0xF1ULL) || (high == 0xF1ULL) ||
    (low == 0xFFE04E00ULL) || (high == 0xFFE04E00ULL) ||
    (low == 0xFFE04E08ULL) || (high == 0xFFE04E08ULL) ||
    (low == 0xFFE22000ULL) || (high == 0xFFE22000ULL);
if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
    (mikasa_nospts_low_write_trace >= 512) ||
    !mikasa_cached_env_flag (&mikasa_env_trace_nospts_lowwrite,
    "MIKASA_TRACE_NOSPTS_LOWWRITE") || !match)
    return;
sim_printf (
    "MIKASA NOSPTS LOWWRITE %s pc=%llX pa=%llX size=%u dat=%llX "
    "newq=%llX dmap=%u dspage=%X dcm=%u r0=%llX r1=%llX r2=%llX "
    "r3=%llX r4=%llX r5=%llX r6=%llX r7=%llX r8=%llX r9=%llX "
    "r10=%llX r13=%llX r14=%llX r15=%llX r16=%llX r17=%llX "
    "r18=%llX r24=%llX r25=%llX ra=%llX pv=%llX gp=%llX sp=%llX\n",
    op, (unsigned long long) PC, (unsigned long long) pa, size,
    (unsigned long long) dat,
    ADDR_IS_MEM (pa & ~7ULL) ? (unsigned long long) M[(pa & ~7ULL) >> 3] : 0,
    dmapen, dtlb_spage, dtlb_cm,
    (unsigned long long) R[0], (unsigned long long) R[1],
    (unsigned long long) R[2], (unsigned long long) R[3],
    (unsigned long long) R[4], (unsigned long long) R[5],
    (unsigned long long) R[6], (unsigned long long) R[7],
    (unsigned long long) R[8], (unsigned long long) R[9],
    (unsigned long long) R[10], (unsigned long long) R[13],
    (unsigned long long) R[14], (unsigned long long) R[15],
    (unsigned long long) R[16], (unsigned long long) R[17],
    (unsigned long long) R[18], (unsigned long long) R[24],
    (unsigned long long) R[25], (unsigned long long) R[26],
    (unsigned long long) R[27], (unsigned long long) R[29],
    (unsigned long long) R[30]);
mikasa_nospts_low_write_trace++;
}

static void mikasa_sysboot_redirect_data (t_uint64 va, t_uint64 *pa)
{
static uint32 mikasa_redirect_route_trace = 0;
t_uint64 in_pa;

/* Every redirect below requires the assisted SYSBOOT path. */
if (cpu_model != ALPHA_PLATFORM_MIKASA || !mikasa_sysboot_data_assists_active ())
    return;
if (mikasa_phys_addr_is_platform_io (*pa))
    return;
in_pa = *pa;
if (mikasa_sysboot_redirect_filecache_data (va, pa)) {
    if ((mikasa_redirect_route_trace < 128) &&
        ((va == 0xD0ULL) || (va == 0x46500410ULL)) &&
        (getenv ("MIKASA_TRACE_EXECINIT_ACV_WINDOW") != NULL)) {
        sim_printf ("MIKASA redirect route branch=filecache pc=%llX "
            "va=%llX in=%llX out=%llX ir=%08X r2=%llX r21=%llX "
            "r22=%llX r23=%llX\n",
            (unsigned long long) PC, (unsigned long long) va,
            (unsigned long long) in_pa, (unsigned long long) *pa, ir,
            (unsigned long long) R[2], (unsigned long long) R[21],
            (unsigned long long) R[22], (unsigned long long) R[23]);
        mikasa_redirect_route_trace++;
        }
    return;
    }
if (mikasa_sysboot_redirect_low_runtime_data (va, pa)) {
    if ((mikasa_redirect_route_trace < 128) &&
        ((va == 0xD0ULL) || (va == 0x46500410ULL)) &&
        (getenv ("MIKASA_TRACE_EXECINIT_ACV_WINDOW") != NULL)) {
        sim_printf ("MIKASA redirect route branch=low_runtime pc=%llX "
            "va=%llX in=%llX out=%llX ir=%08X r2=%llX r21=%llX "
            "r22=%llX r23=%llX\n",
            (unsigned long long) PC, (unsigned long long) va,
            (unsigned long long) in_pa, (unsigned long long) *pa, ir,
            (unsigned long long) R[2], (unsigned long long) R[21],
            (unsigned long long) R[22], (unsigned long long) R[23]);
        mikasa_redirect_route_trace++;
        }
    return;
    }
if (mikasa_sysboot_redirect_low_image_data (va, pa)) {
    if ((mikasa_redirect_route_trace < 128) &&
        ((va == 0xD0ULL) || (va == 0x46500410ULL)) &&
        (getenv ("MIKASA_TRACE_EXECINIT_ACV_WINDOW") != NULL)) {
        sim_printf ("MIKASA redirect route branch=low_image pc=%llX "
            "va=%llX in=%llX out=%llX ir=%08X r2=%llX r21=%llX "
            "r22=%llX r23=%llX\n",
            (unsigned long long) PC, (unsigned long long) va,
            (unsigned long long) in_pa, (unsigned long long) *pa, ir,
            (unsigned long long) R[2], (unsigned long long) R[21],
            (unsigned long long) R[22], (unsigned long long) R[23]);
        mikasa_redirect_route_trace++;
        }
    return;
    }
(void) mikasa_sysboot_redirect_system_data (va, pa);
if ((mikasa_redirect_route_trace < 128) &&
    ((va == 0xD0ULL) || (va == 0x46500410ULL)) &&
    (getenv ("MIKASA_TRACE_EXECINIT_ACV_WINDOW") != NULL) &&
    (*pa != in_pa)) {
    sim_printf ("MIKASA redirect route branch=system pc=%llX "
        "va=%llX in=%llX out=%llX ir=%08X r2=%llX r21=%llX "
        "r22=%llX r23=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) in_pa, (unsigned long long) *pa, ir,
        (unsigned long long) R[2], (unsigned long long) R[21],
        (unsigned long long) R[22], (unsigned long long) R[23]);
    mikasa_redirect_route_trace++;
    }
in_pa = *pa;
(void) mikasa_sysboot_redirect_pfnmap_data (va, pa);
if ((mikasa_redirect_route_trace < 128) &&
    ((va == 0xD0ULL) || (va == 0x46500410ULL)) &&
    (getenv ("MIKASA_TRACE_EXECINIT_ACV_WINDOW") != NULL) &&
    (*pa != in_pa)) {
    sim_printf ("MIKASA redirect route branch=pfnmap pc=%llX "
        "va=%llX in=%llX out=%llX ir=%08X r2=%llX r21=%llX "
        "r22=%llX r23=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) in_pa, (unsigned long long) *pa, ir,
        (unsigned long long) R[2], (unsigned long long) R[21],
        (unsigned long long) R[22], (unsigned long long) R[23]);
    mikasa_redirect_route_trace++;
    }
}

static void mikasa_debug_sysboot_kstack_access (const char *op, t_uint64 va,
    t_uint64 raw_pa, t_uint64 pa, t_uint64 dat, uint32 size)
{
t_uint64 low_va = va & M32;

if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
    !sim_deb || ((mikasa_dev.dctrl & MIKASA_DBG_BOOT) == 0) ||
    (mikasa_sysboot_kstack_trace >= 512) ||
    (low_va < 0x99947000ULL) || (low_va >= 0x99949000ULL))
    return;
if (!(((PC >= 0xFFFFFFFF82026000ULL) && (PC < 0xFFFFFFFF82026900ULL)) ||
    ((PC >= 0xFFFFFFFF99970000ULL) && (PC < 0xFFFFFFFF99974000ULL)) ||
    ((PC >= 0x0000000000015000ULL) && (PC < 0x0000000000016000ULL))))
    return;
sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
    "MIKASA MMU kstack %s pc=%llX va=%llX raw_pa=%llX pa=%llX "
    "dat=%llX size=%u r0=%llX r1=%llX r2=%llX r3=%llX r4=%llX "
    "r5=%llX r6=%llX r7=%llX r8=%llX r9=%llX r16=%llX r17=%llX "
    "r18=%llX r24=%llX r25=%llX ra=%llX pv=%llX gp=%llX sp=%llX\n",
    op, (unsigned long long) PC, (unsigned long long) va,
    (unsigned long long) raw_pa, (unsigned long long) pa,
    (unsigned long long) dat, size, (unsigned long long) R[0],
    (unsigned long long) R[1], (unsigned long long) R[2],
    (unsigned long long) R[3], (unsigned long long) R[4],
    (unsigned long long) R[5], (unsigned long long) R[6],
    (unsigned long long) R[7], (unsigned long long) R[8],
    (unsigned long long) R[9], (unsigned long long) R[16],
    (unsigned long long) R[17], (unsigned long long) R[18],
    (unsigned long long) R[24], (unsigned long long) R[25],
    (unsigned long long) R[26], (unsigned long long) R[27],
    (unsigned long long) R[29], (unsigned long long) R[30]);
mikasa_sysboot_kstack_trace++;
}

static void mikasa_debug_sysboot_event_write (const char *op, t_uint64 va,
    t_uint64 raw_pa, t_uint64 pa, t_uint64 dat, uint32 size)
{
t_uint64 low_va = va & M32;

if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
    !(sim_deb && ((mikasa_dev.dctrl & MIKASA_DBG_BOOT) != 0)) ||
    (mikasa_sysboot_event_write_trace >= 512))
    return;
if (!(((low_va >= 0xE140) && (low_va < 0xE150)) ||
    ((pa >= 0xD66140) && (pa < 0xD66150))))
    return;
sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
    "MIKASA SYSBOOT event-pair %s pc=%llX ra=%llX va=%llX raw_pa=%llX "
    "pa=%llX dat=%llX size=%u newq=%llX r0=%llX r1=%llX r2=%llX "
    "r3=%llX r4=%llX r5=%llX r6=%llX r16=%llX r17=%llX r18=%llX "
    "r19=%llX r20=%llX r21=%llX r26=%llX pv=%llX gp=%llX sp=%llX\n",
    op, (unsigned long long) PC, (unsigned long long) R[26],
    (unsigned long long) va, (unsigned long long) raw_pa,
    (unsigned long long) pa, (unsigned long long) dat, size,
    ADDR_IS_MEM (pa) ? (unsigned long long) M[pa >> 3] : 0,
    (unsigned long long) R[0], (unsigned long long) R[1],
    (unsigned long long) R[2], (unsigned long long) R[3],
    (unsigned long long) R[4], (unsigned long long) R[5],
    (unsigned long long) R[6], (unsigned long long) R[16],
    (unsigned long long) R[17], (unsigned long long) R[18],
    (unsigned long long) R[19], (unsigned long long) R[20],
    (unsigned long long) R[21], (unsigned long long) R[26],
    (unsigned long long) R[27], (unsigned long long) R[29],
    (unsigned long long) R[30]);
mikasa_sysboot_event_write_trace++;
}

static void mikasa_debug_sysboot_table_write (const char *op, t_uint64 pa,
    t_uint64 dat, t_uint64 newq)
{
extern t_uint64 PC;
extern t_uint64 R[32];
t_bool interesting = ((pa >= 0x60000) && (pa < 0x60200)) ||
    ((pa >= 0x1008000) && (pa < 0x1008200));

if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
    !interesting ||
    (PC >= 0x100000) ||
    (mikasa_sysboot_table_write_trace >= 2048))
    return;

sim_debug (MIKASA_DBG_PAL, &mikasa_dev,
    "MIKASA SYSBOOT class-table %s pc=%llX pa=%llX dat=%llX newq=%llX "
    "r16=%llX r17=%llX r18=%llX r19=%llX r20=%llX r21=%llX r22=%llX "
    "r26=%llX gp=%llX sp=%llX\n",
    op, (unsigned long long) PC, (unsigned long long) pa,
    (unsigned long long) dat, (unsigned long long) newq,
    (unsigned long long) R[16], (unsigned long long) R[17],
    (unsigned long long) R[18], (unsigned long long) R[19],
    (unsigned long long) R[20], (unsigned long long) R[21],
    (unsigned long long) R[22], (unsigned long long) R[26],
    (unsigned long long) R[29], (unsigned long long) R[30]);
mikasa_sysboot_table_write_trace++;
}

static void mikasa_debug_sysboot_prim_write (const char *op, t_uint64 pa,
    t_uint64 dat, t_uint64 newq)
{
if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
    !(sim_deb && ((mikasa_dev.dctrl & MIKASA_DBG_BOOT) != 0)) ||
    (mikasa_sysboot_prim_write_trace >= 512) ||
    (pa < 0x82ED30) || (pa >= 0x82EDA0))
    return;
if ((PC == 0) || (PC == 0x35CE0) ||
    ((PC >= 0x3B940) && (PC <= 0x3B960)))
    return;

sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
    "MIKASA SYSBOOT PRIM code %s pc=%llX ra=%llX pa=%llX dat=%llX "
    "newq=%llX r0=%llX r1=%llX r2=%llX r3=%llX r4=%llX r16=%llX "
    "r17=%llX r18=%llX r19=%llX r20=%llX r21=%llX r26=%llX "
    "r27=%llX gp=%llX sp=%llX\n",
    op, (unsigned long long) PC, (unsigned long long) R[26],
    (unsigned long long) pa, (unsigned long long) dat,
    (unsigned long long) newq, (unsigned long long) R[0],
    (unsigned long long) R[1], (unsigned long long) R[2],
    (unsigned long long) R[3], (unsigned long long) R[4],
    (unsigned long long) R[16], (unsigned long long) R[17],
    (unsigned long long) R[18], (unsigned long long) R[19],
    (unsigned long long) R[20], (unsigned long long) R[21],
    (unsigned long long) R[26], (unsigned long long) R[27],
    (unsigned long long) R[29], (unsigned long long) R[30]);
mikasa_sysboot_prim_write_trace++;
}

static void mikasa_debug_sysboot_table_vwrite (const char *op, t_uint64 va,
    t_uint64 pa, t_uint64 dat)
{
extern t_uint64 PC;
extern t_uint64 R[32];

if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
    (va < 0x60000) || (va >= 0x60200) ||
    (PC < 0x22000) || (PC >= 0x3C000) ||
    (mikasa_sysboot_table_vwrite_trace >= 1024))
    return;

sim_debug (MIKASA_DBG_PAL, &mikasa_dev,
    "MIKASA SYSBOOT class-table-v %s pc=%llX va=%llX pa=%llX dat=%llX "
    "r0=%llX r1=%llX r2=%llX r3=%llX r4=%llX r5=%llX r6=%llX r7=%llX "
    "r8=%llX r9=%llX r10=%llX r11=%llX r16=%llX r17=%llX r18=%llX "
    "r19=%llX r20=%llX r21=%llX r26=%llX gp=%llX sp=%llX\n",
    op, (unsigned long long) PC, (unsigned long long) va,
    (unsigned long long) pa, (unsigned long long) dat,
    (unsigned long long) R[0], (unsigned long long) R[1],
    (unsigned long long) R[2], (unsigned long long) R[3],
    (unsigned long long) R[4], (unsigned long long) R[5],
    (unsigned long long) R[6], (unsigned long long) R[7],
    (unsigned long long) R[8], (unsigned long long) R[9],
    (unsigned long long) R[10], (unsigned long long) R[11],
    (unsigned long long) R[16], (unsigned long long) R[17],
    (unsigned long long) R[18], (unsigned long long) R[19],
    (unsigned long long) R[20], (unsigned long long) R[21],
    (unsigned long long) R[26], (unsigned long long) R[29],
    (unsigned long long) R[30]);
mikasa_sysboot_table_vwrite_trace++;
}

static void mikasa_debug_exec_init_read (const char *op, t_uint64 va,
    t_uint64 raw_pa, t_uint64 pa, t_uint64 dat, uint32 size,
    t_bool have_pa, t_bool align_fault)
{
uint32 va_sext;
uint32 vpn;
uint32 sp32;

if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
    !(sim_deb && ((mikasa_dev.dctrl & MIKASA_DBG_BOOT) != 0)) ||
    (mikasa_exec_init_read_trace >= 256) ||
    (PC < 0xFFFFFFFF99961220u) ||
    (PC > 0xFFFFFFFF99961270u))
    return;

va_sext = VA_GETSEXT (va);
vpn = VA_GETVPN (va);
sp32 = VPN_GETSP32 (vpn);
sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
    "MIKASA EXEC_INIT data %s pc=%llX va=%llX raw_pa=%llX pa=%llX "
    "dat=%llX size=%u havepa=%u align=%u dmap=%u pal=%u dspage=%X "
    "dcm=%u sext=%X vpn=%X sp32=%X r2=%llX r3=%llX r4=%llX "
    "r5=%llX r6=%llX r7=%llX r8=%llX r9=%llX r10=%llX "
    "r24=%llX r26=%llX gp=%llX sp=%llX\n",
    op, (unsigned long long) PC, (unsigned long long) va,
    (unsigned long long) raw_pa, (unsigned long long) pa,
    (unsigned long long) dat, size, have_pa ? 1u : 0u,
    align_fault ? 1u : 0u, dmapen, pal_mode, dtlb_spage, dtlb_cm,
    va_sext, vpn, sp32, (unsigned long long) R[2],
    (unsigned long long) R[3], (unsigned long long) R[4],
    (unsigned long long) R[5], (unsigned long long) R[6],
    (unsigned long long) R[7], (unsigned long long) R[8],
    (unsigned long long) R[9], (unsigned long long) R[10],
    (unsigned long long) R[24], (unsigned long long) R[26],
    (unsigned long long) R[29], (unsigned long long) R[30]);
mikasa_exec_init_read_trace++;
}

static t_bool mikasa_trace_execinit_lowframe_enabled (void)
{
static int enabled = -1;

if (enabled < 0)
    enabled = getenv ("MIKASA_TRACE_EXECINIT_LOWFRAME") != NULL;
return enabled != 0;
}

static void mikasa_trace_execinit_lowframe_access (const char *op,
    t_uint64 va, t_uint64 raw_pa, t_uint64 pa, t_uint64 dat, uint32 size)
{
static uint32 trace_count = 0;
t_bool va_hit;
t_bool pa_hit;

if ((cpu_model != ALPHA_MODEL_MIKASA_4_266) ||
    !mikasa_trace_execinit_lowframe_enabled () ||
    (trace_count >= 512))
    return;

va_hit = (va >= 0xFFFFFFFFFFFFFC00ULL) &&
    (va < 0xFFFFFFFFFFFFFD80ULL);
pa_hit = (pa >= 0x1E07C00ULL) && (pa < 0x1E07D80ULL);
if (!va_hit && !pa_hit)
    return;

fprintf (stderr,
    "MIKASA EXEC_INIT lowframe %s pc=%llX ir=%08X va=%llX "
    "raw_pa=%llX pa=%llX dat=%llX size=%u dmap=%u dspage=%X "
    "dcm=%u r0=%llX r1=%llX r2=%llX r3=%llX r4=%llX r5=%llX "
    "r6=%llX r7=%llX r8=%llX r9=%llX r10=%llX r13=%llX "
    "r24=%llX r25=%llX r26=%llX r27=%llX gp=%llX sp=%llX\n",
    op, (unsigned long long) PC, ir, (unsigned long long) va,
    (unsigned long long) raw_pa, (unsigned long long) pa,
    (unsigned long long) dat, size, dmapen, dtlb_spage, dtlb_cm,
    (unsigned long long) R[0], (unsigned long long) R[1],
    (unsigned long long) R[2], (unsigned long long) R[3],
    (unsigned long long) R[4], (unsigned long long) R[5],
    (unsigned long long) R[6], (unsigned long long) R[7],
    (unsigned long long) R[8], (unsigned long long) R[9],
    (unsigned long long) R[10], (unsigned long long) R[13],
    (unsigned long long) R[24], (unsigned long long) R[25],
    (unsigned long long) R[26], (unsigned long long) R[27],
    (unsigned long long) R[29], (unsigned long long) R[30]);
trace_count++;
}

/* Read virtual aligned

   Inputs:
        va      =       virtual address
   Output:
        returned data, right justified
*/

t_uint64 ReadB (t_uint64 va)
{
t_uint64 pa;

if (dmapen) pa = trans_d (va, cm_racc);                 /* mapping on? */
else pa = va;
mikasa_sysboot_redirect_data (va, &pa);
return ReadPB (pa);
}

t_uint64 ReadW (t_uint64 va)
{
t_uint64 pa;

if (va & 1) ABORT1 (va, EXC_ALIGN);                     /* must be W aligned */
if (dmapen) pa = trans_d (va, cm_racc);                 /* mapping on? */
else pa = va;
mikasa_sysboot_redirect_data (va, &pa);
return ReadPW (pa);
}

t_uint64 ReadL (t_uint64 va)
{
static uint32 mikasa_spt_readl_trace = 0;
static uint32 mikasa_swpctx_readl_trace = 0;
static uint32 mikasa_swpctx_readl_pc_trace = 0;
static uint32 mikasa_exec_init_hwrpb_readl_trace = 0;
static uint32 mikasa_exec_init_iomap_readl_trace = 0;
static uint32 mikasa_exec_init_initcall_readl_trace = 0;
static uint32 mikasa_nospts_vpt_readl_trace = 0;
static uint32 mikasa_execinit_acv_readl_trace = 0;
t_uint64 pa;
t_uint64 raw_pa;
t_uint64 dat;

if (va & 3) {
    mikasa_debug_exec_init_read ("ReadL", va, 0, 0, 0, sizeof (uint32),
        FALSE, TRUE);
    ABORT1 (va, EXC_ALIGN);                             /* must be L aligned */
    }
if (MMU_QUIET) {                                        /* hooks idle? */
    if (dmapen) pa = trans_d (va, cm_racc);
    else pa = va;
    return ReadPL (pa);
    }
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (mikasa_execinit_acv_readl_trace < 128) &&
    ((va == 0xD0ULL) || (va == 0x46500410ULL)) &&
    (getenv ("MIKASA_TRACE_EXECINIT_ACV_WINDOW") != NULL)) {
    sim_printf (
        "MIKASA EXECINIT ACV ReadL-entry pc=%llX va=%llX dmap=%u "
        "dspage=%X dcm=%u ir=%08X r21=%llX r22=%llX r23=%llX "
        "gp=%llX sp=%llX\n",
        (unsigned long long) PC, (unsigned long long) va, dmapen,
        dtlb_spage, dtlb_cm, ir, (unsigned long long) R[21],
        (unsigned long long) R[22], (unsigned long long) R[23],
        (unsigned long long) R[29], (unsigned long long) R[30]);
    mikasa_execinit_acv_readl_trace++;
    }
if (dmapen) pa = trans_d (va, cm_racc);                 /* mapping on? */
else pa = va;
if (cpu_model == ALPHA_PLATFORM_M300X)
    return ReadPL (pa);
raw_pa = pa;
mikasa_sysboot_redirect_data (va, &pa);
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (mikasa_execinit_acv_readl_trace < 128) &&
    ((va == 0xD0ULL) || (va == 0x46500410ULL)) &&
    (getenv ("MIKASA_TRACE_EXECINIT_ACV_WINDOW") != NULL)) {
    sim_printf (
        "MIKASA EXECINIT ACV ReadL-map pc=%llX va=%llX raw_pa=%llX "
        "pa=%llX dmap=%u dspage=%X dcm=%u ir=%08X r21=%llX "
        "r22=%llX r23=%llX gp=%llX sp=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) raw_pa, (unsigned long long) pa, dmapen,
        dtlb_spage, dtlb_cm, ir, (unsigned long long) R[21],
        (unsigned long long) R[22], (unsigned long long) R[23],
        (unsigned long long) R[29], (unsigned long long) R[30]);
    mikasa_execinit_acv_readl_trace++;
    }
if (cpu_model == ALPHA_PLATFORM_MIKASA && !mikasa_reference_boot_active)
    mikasa_sysboot_materialize_allocmap_pointer (va, pa, sizeof (uint32));
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (PC >= 0xFFFFFFFF87C4AEA0ULL) &&
    (PC <= 0xFFFFFFFF87C4AEB0ULL) &&
    (getenv ("MIKASA_TRACE_EXEC_SCBB_LOAD") != NULL)) {
    sim_printf (
        "MIKASA EXEC_INIT SCBB ReadL pc=%llX va=%llX raw_pa=%llX "
        "pa=%llX dat=%08X r0=%llX r1=%llX r2=%llX r12=%llX "
        "r18=%llX ra=%llX gp=%llX sp=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) raw_pa, (unsigned long long) pa,
        (uint32) ReadPL (pa), (unsigned long long) R[0],
        (unsigned long long) R[1], (unsigned long long) R[2],
        (unsigned long long) R[12], (unsigned long long) R[18],
        (unsigned long long) R[26], (unsigned long long) R[29],
        (unsigned long long) R[30]);
    }
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT) &&
    (mikasa_exec_init_hwrpb_readl_trace < 16) &&
    ((PC == 0xFFFFFFFF86C3F72CULL) ||
     (PC == 0xFFFFFFFF86C3F730ULL) ||
     (PC == 0xFFFFFFFF86C3F734ULL))) {
    extern t_uint64 PC;
    extern t_uint64 R[32];
    extern t_uint64 mikasa_pal_ptbr;

    sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
        "MIKASA EXEC_INIT HWRPB ReadL pc=%llX va=%llX raw_pa=%llX "
        "pa=%llX dat=%08X ptbr=%llX r0=%llX r5=%llX r14=%llX "
        "r22=%llX r23=%llX r25=%llX ra=%llX gp=%llX sp=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) raw_pa, (unsigned long long) pa,
        (uint32) ReadPL (pa), (unsigned long long) mikasa_pal_ptbr,
        (unsigned long long) R[0], (unsigned long long) R[5],
        (unsigned long long) R[14], (unsigned long long) R[22],
        (unsigned long long) R[23], (unsigned long long) R[25],
        (unsigned long long) R[26], (unsigned long long) R[29],
        (unsigned long long) R[30]);
    mikasa_exec_init_hwrpb_readl_trace++;
    }
else if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT) &&
    (mikasa_swpctx_readl_pc_trace < 32) &&
    (PC >= 0x15380) && (PC <= 0x153A8)) {
    extern t_uint64 PC;
    extern t_uint64 R[32];
    extern t_uint64 mikasa_pal_ptbr;

    sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
        "MIKASA MMU SYSBOOT ReadL pc=%llX va=%llX raw_pa=%llX pa=%llX "
        "dat=%08X ptbr=%llX r5=%llX r8=%llX r10=%llX r16=%llX "
        "ra=%llX gp=%llX sp=%llX focused=1\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) raw_pa, (unsigned long long) pa,
        (uint32) ReadPL (pa), (unsigned long long) mikasa_pal_ptbr,
        (unsigned long long) R[5], (unsigned long long) R[8],
        (unsigned long long) R[10], (unsigned long long) R[16],
        (unsigned long long) R[26], (unsigned long long) R[29],
        (unsigned long long) R[30]);
    mikasa_swpctx_readl_pc_trace++;
    }
else if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT) &&
    (mikasa_swpctx_readl_trace < 32) &&
    (((va >= 0x400) && (va < 0x430)) ||
     (va == 0xD580) || (raw_pa == 0x414) || (raw_pa == 0xD58414))) {
    extern t_uint64 PC;
    extern t_uint64 R[32];
    extern t_uint64 mikasa_pal_ptbr;

    sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
        "MIKASA MMU SYSBOOT ReadL pc=%llX va=%llX raw_pa=%llX pa=%llX "
        "dat=%08X ptbr=%llX r5=%llX r8=%llX r10=%llX r16=%llX "
        "ra=%llX gp=%llX sp=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) raw_pa, (unsigned long long) pa,
        (uint32) ReadPL (pa), (unsigned long long) mikasa_pal_ptbr,
        (unsigned long long) R[5], (unsigned long long) R[8],
        (unsigned long long) R[10], (unsigned long long) R[16],
        (unsigned long long) R[26], (unsigned long long) R[29],
        (unsigned long long) R[30]);
    mikasa_swpctx_readl_trace++;
    }
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (mikasa_spt_readl_trace < 128) &&
    (((va >= 0x6400) && (va < 0x6500)) ||
     ((va >= 0x7200) && (va < 0x7340)) ||
     ((pa >= 0xD5E400) && (pa < 0xD5E500)) ||
     ((pa >= 0xD5F200) && (pa < 0xD5F340)))) {
    extern t_uint64 R[32];
    extern t_uint64 PC;

    sim_debug (MIKASA_DBG_PAL, &mikasa_dev, "MIKASA SPT ReadL pc=%llX va=%llX pa=%llX dat=%08X "
        "r0=%llX r1=%llX r2=%llX r3=%llX r9=%llX r26=%llX sp=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) pa, (uint32) ReadPL (pa),
        (unsigned long long) R[0], (unsigned long long) R[1],
        (unsigned long long) R[2], (unsigned long long) R[3],
        (unsigned long long) R[9], (unsigned long long) R[26],
        (unsigned long long) R[30]);
    mikasa_spt_readl_trace++;
    }
dat = ReadPL (pa);
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (mikasa_execinit_acv_readl_trace < 64) &&
    (PC >= 0xFFFFFFFF8201C4D8ULL) &&
    (PC <= 0xFFFFFFFF8201C4F0ULL) &&
    (getenv ("MIKASA_TRACE_EXECINIT_ACV_WINDOW") != NULL)) {
    t_uint64 raw_dat = ADDR_IS_MEM (raw_pa & ~((t_uint64) 3)) ?
        ReadPL (raw_pa & ~((t_uint64) 3)) : 0;

    sim_printf (
        "MIKASA EXECINIT ACV ReadL pc=%llX va=%llX raw_pa=%llX "
        "raw_l=%08X pa=%llX dat=%08X dmap=%u dspage=%X dcm=%u "
        "ir=%08X r21=%llX r22=%llX r23=%llX gp=%llX sp=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) raw_pa, (uint32) raw_dat,
        (unsigned long long) pa, (uint32) dat, dmapen, dtlb_spage,
        dtlb_cm, ir, (unsigned long long) R[21],
        (unsigned long long) R[22], (unsigned long long) R[23],
        (unsigned long long) R[29], (unsigned long long) R[30]);
    mikasa_execinit_acv_readl_trace++;
    }
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (mikasa_exec_init_initcall_readl_trace < 128) &&
    mikasa_cached_env_flag (&mikasa_env_trace_execinit_initcall,
    "MIKASA_TRACE_EXECINIT_INITCALL") &&
    (PC >= 0xFFFFFFFF874C8B00ULL) &&
    (PC <= 0xFFFFFFFF874C8CA0ULL)) {
    sim_printf (
        "MIKASA EXEC_INIT initcall ReadL pc=%llX va=%llX raw_pa=%llX "
        "pa=%llX dat=%08X dmap=%u dspage=%X dcm=%u r1=%llX r2=%llX "
        "r4=%llX r13=%llX r14=%llX r16=%llX r17=%llX r25=%llX "
        "ra=%llX pv=%llX gp=%llX sp=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) raw_pa, (unsigned long long) pa, (uint32) dat,
        dmapen, dtlb_spage, dtlb_cm, (unsigned long long) R[1],
        (unsigned long long) R[2], (unsigned long long) R[4],
        (unsigned long long) R[13], (unsigned long long) R[14],
        (unsigned long long) R[16], (unsigned long long) R[17],
        (unsigned long long) R[25], (unsigned long long) R[26],
        (unsigned long long) R[27], (unsigned long long) R[29],
        (unsigned long long) R[30]);
    mikasa_exec_init_initcall_readl_trace++;
    }
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT) &&
    (mikasa_exec_init_iomap_readl_trace < 64) &&
    (((PC >= 0xFFFFFFFF8103A140ULL) &&
      (PC <= 0xFFFFFFFF8103A158ULL)) ||
     ((PC >= 0xFFFFFFFF8003A140ULL) &&
      (PC <= 0xFFFFFFFF8003A158ULL)))) {
    sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
        "MIKASA EXEC_INIT IOMAP ReadL pc=%llX va=%llX raw_pa=%llX "
        "pa=%llX dat=%08X dmap=%u spage=%X r0=%llX r1=%llX r16=%llX "
        "r17=%llX r26=%llX pv=%llX gp=%llX sp=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) raw_pa, (unsigned long long) pa,
        (uint32) dat, dmapen, dtlb_spage,
        (unsigned long long) R[0], (unsigned long long) R[1],
        (unsigned long long) R[16], (unsigned long long) R[17],
        (unsigned long long) R[26], (unsigned long long) R[27],
        (unsigned long long) R[29], (unsigned long long) R[30]);
    mikasa_exec_init_iomap_readl_trace++;
    }
if (cpu_model == ALPHA_PLATFORM_MIKASA && sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT))
    mikasa_trace_exec_init_boot_output_read ("ReadL", va, raw_pa, pa, dat, sizeof (uint32));
if (trace_mmg_alloc && cpu_model == ALPHA_PLATFORM_MIKASA)
    mikasa_trace_system_primitives_alloc_pfn_data_read ("ReadL", va, raw_pa, pa, dat,
        sizeof (uint32));
	if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
	    (mikasa_nospts_vpt_readl_trace < 256) &&
	    mikasa_cached_env_flag (&mikasa_env_trace_nospts,
	    "MIKASA_TRACE_NOSPTS") &&
	    (va >= 0xFFFFFFFFFFFFF800ULL) &&
	    (va < 0xFFFFFFFFFFFFFA00ULL)) {
	    sim_printf (
	        "MIKASA NOSPTS ReadL pc=%llX va=%llX raw_pa=%llX pa=%llX "
	        "dat=%08X dmap=%u dspage=%X dcm=%u r2=%llX r3=%llX "
	        "r4=%llX r6=%llX r7=%llX r8=%llX r9=%llX r14=%llX "
	        "r17=%llX r18=%llX ra=%llX pv=%llX sp=%llX\n",
	        (unsigned long long) PC, (unsigned long long) va,
	        (unsigned long long) raw_pa, (unsigned long long) pa,
	        (uint32) dat, dmapen, dtlb_spage, dtlb_cm,
	        (unsigned long long) R[2], (unsigned long long) R[3],
	        (unsigned long long) R[4], (unsigned long long) R[6],
	        (unsigned long long) R[7], (unsigned long long) R[8],
	        (unsigned long long) R[9], (unsigned long long) R[14],
	        (unsigned long long) R[17], (unsigned long long) R[18],
	        (unsigned long long) R[26], (unsigned long long) R[27],
	        (unsigned long long) R[30]);
	    mikasa_nospts_vpt_readl_trace++;
	    }
	mikasa_debug_sysboot_kstack_access ("ReadL", va, raw_pa, pa, dat,
	    sizeof (uint32));
mikasa_debug_exec_init_read ("ReadL", va, raw_pa, pa, dat, sizeof (uint32),
    TRUE, FALSE);
return dat;
}

t_uint64 ReadQ (t_uint64 va)
{
	static uint32 mikasa_readq_trace = 0;
	static uint32 mikasa_sysboot_wrapper_readq_trace = 0;
	static uint32 mikasa_sysboot_pool_readq_trace = 0;
	static uint32 mikasa_sysboot_low_readq_trace = 0;
	static uint32 mikasa_exec_init_lp_readq_trace = 0;
	static uint32 mikasa_opdriver_cell_readq_trace = 0;
	static uint32 mikasa_exec_init_initcall_readq_trace = 0;
	static uint32 mikasa_spm_acv_readq_trace = 0;
t_uint64 pa;
t_uint64 raw_pa;
t_uint64 dat;
t_uint64 phys_dat;
t_uint64 shadow_dat = 0;
t_bool shadow_applied = FALSE;

if (va & 7) {
    mikasa_debug_exec_init_read ("ReadQ", va, 0, 0, 0, sizeof (t_uint64),
        FALSE, TRUE);
    ABORT1 (va, EXC_ALIGN);                             /* must be Q aligned */
    }
if (MMU_QUIET) {                                        /* hooks idle? */
    if (dmapen) pa = trans_d (va, cm_racc);
    else pa = va;
    return ReadPQ (pa);
    }
if (dmapen) pa = trans_d (va, cm_racc);                 /* mapping on? */
else pa = va;
if (cpu_model == ALPHA_PLATFORM_M300X)
    return ReadPQ (pa);
raw_pa = pa;
mikasa_sysboot_redirect_data (va, &pa);
dat = ReadPQ (pa);
phys_dat = dat;
	if ((cpu_model == ALPHA_PLATFORM_MIKASA) && !mikasa_reference_boot_active &&
	    mikasa_sysboot_read_shadow_descriptor (PC, va, dat, &shadow_dat)) {
	    dat = shadow_dat;
	    shadow_applied = TRUE;
	    }
	if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
	    (mikasa_spm_acv_readq_trace < 64) &&
	    (PC >= 0xFFFFFFFF8201DAE0ULL) &&
	    (PC <= 0xFFFFFFFF8201DB04ULL) &&
	    (va == 0xFFFFFFFF80016058ULL) &&
	    (getenv ("MIKASA_TRACE_SPM_ACV_READQ") != NULL)) {
	    t_uint64 raw_dat = ADDR_IS_MEM (raw_pa & ~7ULL) ?
	        ReadPQ (raw_pa & ~7ULL) : 0;
	    t_uint64 final_dat = ADDR_IS_MEM (pa & ~7ULL) ?
	        ReadPQ (pa & ~7ULL) : 0;

	    sim_printf (
	        "MIKASA SPM ACV ReadQ pc=%llX va=%llX raw_pa=%llX "
	        "raw_q=%llX pa=%llX pa_q=%llX phys=%llX dat=%llX "
	        "shadow=%u shadow_dat=%llX dmap=%u dspage=%X dcm=%u "
	        "ir=%08X r0=%llX r16=%llX r17=%llX r23=%llX r24=%llX "
	        "ra=%llX pv=%llX gp=%llX sp=%llX\n",
	        (unsigned long long) PC, (unsigned long long) va,
	        (unsigned long long) raw_pa, (unsigned long long) raw_dat,
	        (unsigned long long) pa, (unsigned long long) final_dat,
	        (unsigned long long) phys_dat, (unsigned long long) dat,
	        shadow_applied ? 1u : 0u, (unsigned long long) shadow_dat,
	        dmapen, dtlb_spage, dtlb_cm, ir,
	        (unsigned long long) R[0], (unsigned long long) R[16],
	        (unsigned long long) R[17], (unsigned long long) R[23],
	        (unsigned long long) R[24], (unsigned long long) R[26],
	        (unsigned long long) R[27], (unsigned long long) R[29],
	        (unsigned long long) R[30]);
	    mikasa_spm_acv_readq_trace++;
	    }
    mikasa_trace_execinit_lowframe_access ("ReadQ", va, raw_pa, pa, dat,
        sizeof (t_uint64));
	if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
	    (mikasa_exec_init_initcall_readq_trace < 128) &&
	    mikasa_cached_env_flag (&mikasa_env_trace_execinit_initcall,
	    "MIKASA_TRACE_EXECINIT_INITCALL") &&
	    (((PC >= 0xFFFFFFFF874C8B00ULL) &&
	      (PC <= 0xFFFFFFFF874C8CA0ULL)) ||
	     ((va >= 0xFFFFFFFFA05E0000ULL) &&
	      (va < 0xFFFFFFFFA05E0040ULL)) ||
	     ((pa >= 0x205E0000ULL) && (pa < 0x205E0040ULL)))) {
	    sim_printf (
	        "MIKASA EXEC_INIT initcall ReadQ pc=%llX va=%llX raw_pa=%llX "
	        "pa=%llX phys=%llX dat=%llX shadow=%u shadow_dat=%llX "
	        "dmap=%u dspage=%X dcm=%u r1=%llX r2=%llX r4=%llX "
	        "r13=%llX r14=%llX r16=%llX r17=%llX r25=%llX ra=%llX "
	        "pv=%llX gp=%llX sp=%llX\n",
	        (unsigned long long) PC, (unsigned long long) va,
	        (unsigned long long) raw_pa, (unsigned long long) pa,
	        (unsigned long long) phys_dat, (unsigned long long) dat,
	        shadow_applied ? 1u : 0u, (unsigned long long) shadow_dat,
	        dmapen, dtlb_spage, dtlb_cm, (unsigned long long) R[1],
	        (unsigned long long) R[2], (unsigned long long) R[4],
	        (unsigned long long) R[13], (unsigned long long) R[14],
	        (unsigned long long) R[16], (unsigned long long) R[17],
	        (unsigned long long) R[25], (unsigned long long) R[26],
	        (unsigned long long) R[27], (unsigned long long) R[29],
	        (unsigned long long) R[30]);
	    mikasa_exec_init_initcall_readq_trace++;
	    }
	if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
	    mikasa_cached_env_flag (&mikasa_env_trace_pal_stop,
	    "MIKASA_TRACE_PAL_STOP") &&
	    ((PC == 0xFFFFFFFF874C3050ULL) ||
	    (PC == 0xFFFFFFFF874C3054ULL)) &&
	    (va == 0xFFFFFFFF874D24D0ULL)) {
	    sim_printf ("MIKASA ReadQ final-slot pc=%llX va=%llX raw_pa=%llX "
	        "pa=%llX phys=%llX dat=%llX shadow=%u shadow_dat=%llX "
	        "dmap=%u spage=%X dcm=%u r13=%llX r26=%llX r27=%llX "
	        "r28=%llX sp=%llX\n",
	        (unsigned long long) PC, (unsigned long long) va,
	        (unsigned long long) raw_pa, (unsigned long long) pa,
	        (unsigned long long) phys_dat, (unsigned long long) dat,
	        shadow_applied ? 1u : 0u,
	        (unsigned long long) shadow_dat, dmapen, dtlb_spage, dtlb_cm,
	        (unsigned long long) R[13], (unsigned long long) R[26],
	        (unsigned long long) R[27], (unsigned long long) R[28],
	        (unsigned long long) R[30]);
	    }
	if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
	    mikasa_cached_env_flag (&mikasa_env_trace_nospts_final,
	    "MIKASA_TRACE_NOSPTS_FINAL") &&
	    (PC >= 0xFFFFFFFF874BFD50ULL) &&
	    (PC <= 0xFFFFFFFF874BFD8CULL) &&
	    ((va == ((R[13] + SEXT_W_Q (0xFD40)) & M64)) ||
	     (va == ((R[13] + SEXT_W_Q (0xFD48)) & M64)))) {
	    sim_printf ("MIKASA EXEC_INIT ReadQ slot pc=%llX va=%llX raw_pa=%llX "
	        "pa=%llX phys=%llX dat=%llX shadow=%u shadow_dat=%llX "
	        "r13=%llX r16=%llX r24=%llX r25=%llX r26=%llX r27=%llX sp=%llX "
	        "dmap=%u dspage=%X dcm=%u\n",
	        (unsigned long long) PC, (unsigned long long) va,
	        (unsigned long long) raw_pa, (unsigned long long) pa,
	        (unsigned long long) phys_dat, (unsigned long long) dat,
	        shadow_applied ? 1u : 0u, (unsigned long long) shadow_dat,
	        (unsigned long long) R[13], (unsigned long long) R[16],
	        (unsigned long long) R[24], (unsigned long long) R[25],
	        (unsigned long long) R[26], (unsigned long long) R[27],
	        (unsigned long long) R[30], dmapen, dtlb_spage, dtlb_cm);
	    }
if (cpu_model == ALPHA_PLATFORM_MIKASA && sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT))
    mikasa_trace_exec_init_boot_output_read ("ReadQ", va, raw_pa, pa, dat, sizeof (t_uint64));
if (trace_mmg_alloc && cpu_model == ALPHA_PLATFORM_MIKASA)
    mikasa_trace_system_primitives_alloc_pfn_data_read ("ReadQ", va, raw_pa, pa, dat,
        sizeof (t_uint64));
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT) &&
    (mikasa_opdriver_cell_readq_trace < 128) &&
    ((va == 0xFFFFFFFF822A1E20ULL) || (pa == 0x022A1E20ULL))) {
    sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
        "MIKASA OPDRIVER cell ReadQ pc=%llX ra=%llX va=%llX "
        "raw_pa=%llX pa=%llX phys=%llX dat=%llX shadow=%u "
        "r0=%llX r1=%llX r2=%llX r3=%llX r9=%llX r16=%llX "
        "r17=%llX r18=%llX pv=%llX gp=%llX sp=%llX\n",
        (unsigned long long) PC, (unsigned long long) R[26],
        (unsigned long long) va, (unsigned long long) raw_pa,
        (unsigned long long) pa, (unsigned long long) phys_dat,
        (unsigned long long) dat, shadow_applied ? 1u : 0u,
        (unsigned long long) R[0], (unsigned long long) R[1],
        (unsigned long long) R[2], (unsigned long long) R[3],
        (unsigned long long) R[9], (unsigned long long) R[16],
        (unsigned long long) R[17], (unsigned long long) R[18],
        (unsigned long long) R[27], (unsigned long long) R[29],
        (unsigned long long) R[30]);
    mikasa_opdriver_cell_readq_trace++;
    }
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT) &&
    (mikasa_exec_init_lp_readq_trace < 16) &&
    (PC == 0xFFFFFFFF86C3F790ULL) &&
    (va == 0xFFFFFFFF86C533F0ULL)) {
    sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
        "MIKASA EXEC_INIT LP ReadQ pc=%llX va=%llX raw_pa=%llX "
        "pa=%llX phys=%llX dat=%llX shadow=%u shadow_dat=%llX "
        "dmap=%u spage=%X r14=%llX r26=%llX pv=%llX gp=%llX sp=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) raw_pa, (unsigned long long) pa,
        (unsigned long long) phys_dat, (unsigned long long) dat,
        shadow_applied ? 1u : 0u, (unsigned long long) shadow_dat,
        dmapen, dtlb_spage, (unsigned long long) R[14],
        (unsigned long long) R[26], (unsigned long long) R[27],
        (unsigned long long) R[29], (unsigned long long) R[30]);
    mikasa_exec_init_lp_readq_trace++;
    }
mikasa_debug_sysboot_kstack_access ("ReadQ", va, raw_pa, pa, dat,
    sizeof (t_uint64));
mikasa_debug_exec_init_read ("ReadQ", va, raw_pa, pa, dat, sizeof (t_uint64),
    TRUE, FALSE);
	    if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
	        sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT) &&
	        (mikasa_sysboot_low_readq_trace < 128) &&
	        (PC < 0x50000) && (va < 0x100)) {
	        sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
	            "MIKASA MMU SYSBOOT low ReadQ pc=%llX va=%llX raw_pa=%llX "
	            "pa=%llX dat=%llX r0=%llX r1=%llX r2=%llX r3=%llX "
	            "r4=%llX r8=%llX r10=%llX r16=%llX r17=%llX ra=%llX gp=%llX sp=%llX\n",
	            (unsigned long long) PC, (unsigned long long) va,
	            (unsigned long long) raw_pa, (unsigned long long) pa,
	            (unsigned long long) dat, (unsigned long long) R[0],
	            (unsigned long long) R[1], (unsigned long long) R[2],
	            (unsigned long long) R[3], (unsigned long long) R[4],
	            (unsigned long long) R[8], (unsigned long long) R[10],
	            (unsigned long long) R[16], (unsigned long long) R[17],
	            (unsigned long long) R[26], (unsigned long long) R[29],
	            (unsigned long long) R[30]);
	        mikasa_sysboot_low_readq_trace++;
	        }
	    if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
	        sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT) &&
	        (mikasa_sysboot_wrapper_readq_trace < 128) &&
        (PC >= 0x3AEE0) && (PC <= 0x3AF34)) {
    sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
        "MIKASA MMU SYSBOOT ReadQ pc=%llX va=%llX raw_pa=%llX "
        "pa=%llX dat=%llX ptbr=%llX r0=%llX r1=%llX r2=%llX "
        "r16=%llX r17=%llX r25=%llX ra=%llX pv=%llX gp=%llX sp=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) raw_pa, (unsigned long long) pa,
        (unsigned long long) dat,
        (unsigned long long) mikasa_pal_ptbr,
        (unsigned long long) R[0], (unsigned long long) R[1],
        (unsigned long long) R[2], (unsigned long long) R[16],
        (unsigned long long) R[17], (unsigned long long) R[25],
        (unsigned long long) R[26], (unsigned long long) R[27],
        (unsigned long long) R[29], (unsigned long long) R[30]);
        mikasa_sysboot_wrapper_readq_trace++;
        }
    if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
        sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT) &&
        (mikasa_sysboot_pool_readq_trace < 256) &&
        (PC < 0x50000) &&
        (((va >= 0xF0600) && (va < 0xF0800)) ||
         ((pa >= 0xE48600) && (pa < 0xE48800)))) {
        sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
            "MIKASA MMU SYSBOOT pool ReadQ pc=%llX va=%llX raw_pa=%llX "
            "pa=%llX dat=%llX r0=%llX r1=%llX r2=%llX r3=%llX "
            "r4=%llX r8=%llX r10=%llX r16=%llX r17=%llX ra=%llX gp=%llX sp=%llX\n",
            (unsigned long long) PC, (unsigned long long) va,
            (unsigned long long) raw_pa, (unsigned long long) pa,
            (unsigned long long) dat, (unsigned long long) R[0],
            (unsigned long long) R[1], (unsigned long long) R[2],
            (unsigned long long) R[3], (unsigned long long) R[4],
            (unsigned long long) R[8], (unsigned long long) R[10],
            (unsigned long long) R[16], (unsigned long long) R[17],
            (unsigned long long) R[26], (unsigned long long) R[29],
            (unsigned long long) R[30]);
        mikasa_sysboot_pool_readq_trace++;
        }
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (mikasa_readq_trace < 64) &&
    (((va >= 0x200E9FC0) && (va < 0x200EA020)) ||
     ((va >= 0x1320) && (va < 0x1360))))
    sim_debug (MIKASA_DBG_PAL, &mikasa_dev, "MIKASA MMU ReadQ va=%llX pa=%llX\n",
        (unsigned long long) va, (unsigned long long) pa);
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (mikasa_readq_trace < 64) &&
    (((va >= 0x200E9FC0) && (va < 0x200EA020)) ||
     ((va >= 0x1320) && (va < 0x1360))))
    mikasa_readq_trace++;
return dat;
}

/* Read with generalized access controls - used by PALcode */

t_uint64 ReadAccL (t_uint64 va, uint32 acc)
{
t_uint64 pa;

if (va & 3) ABORT1 (va, EXC_ALIGN);                     /* must be L aligned */
if (dmapen) pa = trans_d (va, acc);                     /* mapping on? */
else pa = va;
mikasa_sysboot_redirect_data (va, &pa);
return ReadPL (pa);
}

t_uint64 ReadAccQ (t_uint64 va, uint32 acc)
{
t_uint64 pa;

if (va & 7) ABORT1 (va, EXC_ALIGN);                     /* must be Q aligned */
if (dmapen) pa = trans_d (va, acc);                     /* mapping on? */
else pa = va;
mikasa_sysboot_redirect_data (va, &pa);
return ReadPQ (pa);
}

/* Read instruction */

/* Translation of the last page fetched outside PAL mode.  A TLB-derived
   entry is reused only while the instruction mini TLB still holds the same
   entry, so itlb_search side effects (mini TLB, NLU) are unchanged. */

IFETCH_CACHE ifc = { M64, 0, NULL, 0, 0, 0, 0, 0, TRANS_I_NOCACHE };

static t_uint64 trans_i_cached (t_uint64 va)
{
t_uint64 pa;
uint32 kind;

if (IFC_HIT (va))
    return ifc.pbase | VA_GETOFF (va);
pa = trans_i_kind (va, &kind);
IFC_FAST_INVALIDATE ();                                 /* ifc changes */
if (kind != TRANS_I_NOCACHE) {
    ifc.vpage = va >> VA_N_OFF;
    ifc.pbase = pa & ~((t_uint64) VA_M_OFF);
    ifc.mem = ADDR_IS_MEM (ifc.pbase + VA_M_OFF) ? &M[ifc.pbase >> 3] : NULL;
    ifc.gen = itlb_gen;
    ifc.cm = itlb_cm;
    ifc.eacc = cm_eacc;
    ifc.spage = itlb_spage;
    ifc.tag = i_mini_tlb.tag;
    ifc.kind = kind;
    }
else ifc.vpage = M64;
return pa;
}

uint32 ReadI (t_uint64 va)
{
t_uint64 pa;
uint32 insn;

if (!pal_mode) {                                        /* mapping on? */
    pa = trans_i_cached (va);
    if (sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_TRACE) &&
        cpu_model == ALPHA_PLATFORM_MIKASA)
        mikasa_trace_boot_fetch (va, pa);
    if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
        !mikasa_boot_fetch_plain && mikasa_read_boot_fetch_override (pa, &insn))
        return insn;
    }
else {
    if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
        mikasa_read_pal_rom_word (va, &insn))
        return insn;
    pa = va;
    }
if (ADDR_IS_MEM (pa))
    return alpha_ram_read_longword (M, pa);
return (uint32) ReadPL (pa);
}

/* The translation side of ReadI for the fast loop of sim_instr, for a fetch
   outside PAL mode when the instruction fetch uses unmodified RAM
   (mikasa_boot_fetch_plain).  Returns TRUE if the page is then the fetch
   cache page and in memory (the word is then in memory: nothing else of
   ReadI is needed); otherwise FALSE, with the word ReadI would return. */

t_bool ReadI_page (t_uint64 va, uint32 *insn)
{
t_uint64 pa = trans_i_cached (va);

if (IFC_HIT (va) && (ifc.mem != NULL))
    return TRUE;
*insn = (uint32) ReadPL (pa);
return FALSE;
}

/* Write virtual aligned

   Inputs:
        va      =       virtual address
        val     =       data to be written, right justified in 32b or 64b
   Output:
        none
*/

void WriteB (t_uint64 va, t_uint64 dat)
{
t_uint64 pa = dmapen ? trans_d (va, cm_wacc) : va;

WriteTranslatedB (va, pa, dat);
}

void WriteTranslatedB (t_uint64 va, t_uint64 raw_pa, t_uint64 dat)
{
t_uint64 pa = raw_pa;

mikasa_sysboot_redirect_data (va, &pa);
if (sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT) &&
    cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_trace_exec_init_boot_output_write ("WriteB", va, pa, dat,
        sizeof (uint8));
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (pa >= 0xD59320) && (pa < 0xD593A0))
    sim_debug (MIKASA_DBG_PAL, &mikasa_dev, "MIKASA MMU WriteB va=%llX pa=%llX dat=%llX\n",
        (unsigned long long) va, (unsigned long long) pa,
        (unsigned long long) dat);
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (pa >= 0xD778C0) && (pa < 0xD77900)) {
    extern t_uint64 PC;

    sim_debug (MIKASA_DBG_PAL, &mikasa_dev, "MIKASA SYSBOOT code WriteB pc=%llX va=%llX pa=%llX dat=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) pa, (unsigned long long) dat);
    }
mikasa_debug_sysboot_table_vwrite ("WriteB", va, pa, dat);
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_trace_sysboot_low_write (va, pa, dat, sizeof (uint8));
	if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
	    mikasa_protect_sysboot_low_alias_write (va, pa, sizeof (uint8), dat))
	    return;
if (trace_write_watches) {
    mikasa_trace_write_watches ("WriteB", va, raw_pa, pa, dat, sizeof (uint8));
    mikasa_trace_spm_acv_write_watch ("WriteB", va, raw_pa, pa, dat, sizeof (uint8));
    }
	WritePB (pa, dat);
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_sysboot_mirror_sp32_alias_write (va, raw_pa, pa, sizeof (uint8));
if (cpu_model == ALPHA_MODEL_MIKASA_4_266) {
    mikasa_remember_sysboot_low_va_mapping (va, pa, sizeof (uint8));
    mikasa_sysboot_post_image_write (va, pa, sizeof (uint8));
    mikasa_sysboot_materialize_allocmap_pointer (va, pa, sizeof (uint8));
    }
return;
}

void WriteW (t_uint64 va, t_uint64 dat)
{
t_uint64 pa;
t_uint64 raw_pa;

if (va & 1) ABORT1 (va, EXC_ALIGN);                     /* must be W aligned */
if (dmapen) pa = trans_d (va, cm_wacc);                 /* mapping on? */
else pa = va;
raw_pa = pa;
mikasa_sysboot_redirect_data (va, &pa);
if (sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT) &&
    cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_trace_exec_init_boot_output_write ("WriteW", va, pa, dat,
        sizeof (uint16));
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_debug_sysboot_image_write (va, pa, dat, sizeof (uint16));
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (pa >= 0xD59320) && (pa < 0xD593A0))
    sim_debug (MIKASA_DBG_PAL, &mikasa_dev, "MIKASA MMU WriteW va=%llX pa=%llX dat=%llX\n",
        (unsigned long long) va, (unsigned long long) pa,
        (unsigned long long) dat);
mikasa_debug_sysboot_table_vwrite ("WriteW", va, pa, dat);
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_trace_sysboot_low_write (va, pa, dat, sizeof (uint16));
	if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
	    mikasa_protect_sysboot_low_alias_write (va, pa, sizeof (uint16), dat))
	    return;
if (trace_write_watches) {
    mikasa_trace_write_watches ("WriteW", va, raw_pa, pa, dat, sizeof (uint16));
    mikasa_trace_spm_acv_write_watch ("WriteW", va, raw_pa, pa, dat, sizeof (uint16));
    }
	WritePW (pa, dat);
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_sysboot_mirror_sp32_alias_write (va, raw_pa, pa, sizeof (uint16));
if (cpu_model == ALPHA_MODEL_MIKASA_4_266) {
    mikasa_remember_sysboot_low_va_mapping (va, pa, sizeof (uint16));
    mikasa_sysboot_post_image_write (va, pa, sizeof (uint16));
    mikasa_sysboot_materialize_allocmap_pointer (va, pa, sizeof (uint16));
    }
return;
}

void WriteL (t_uint64 va, t_uint64 dat)
{
static uint32 mikasa_writel_trace = 0;
static uint32 mikasa_exec_init_error_writel_trace = 0;
static uint32 mikasa_exec_init_initcall_writel_trace = 0;
t_uint64 pa;
t_uint64 raw_pa;

if (va & 3) ABORT1 (va, EXC_ALIGN);                     /* must be L aligned */
if (dmapen) pa = trans_d (va, cm_wacc);                 /* mapping on? */
else pa = va;
if (MMU_QUIET) {                                        /* hooks idle? */
    WritePL (pa, dat);
    return;
    }
raw_pa = pa;
mikasa_sysboot_redirect_data (va, &pa);
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (mikasa_sysboot_pst_write_trace < 128) &&
    ((((va >= 0xFFFFFFFF80D0A000ULL) &&
       (va < 0xFFFFFFFF80D0A300ULL)) ||
      ((pa >= 0xEA000) && (pa < 0xEA300)) ||
      ((raw_pa >= 0xD0A000) && (raw_pa < 0xD0A300))))) {
    extern t_uint64 PC;
    extern t_uint64 R[32];

    sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
        "MIKASA SYSBOOT PST WriteL pc=%llX va=%llX raw_pa=%llX "
        "pa=%llX dat=%llX r1=%llX r5=%llX r26=%llX r27=%llX "
        "r28=%llX sp=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) raw_pa, (unsigned long long) pa,
        (unsigned long long) dat, (unsigned long long) R[1],
        (unsigned long long) R[5], (unsigned long long) R[26],
        (unsigned long long) R[27], (unsigned long long) R[28],
        (unsigned long long) R[30]);
    mikasa_sysboot_pst_write_trace++;
    }
if (sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT) &&
    cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_trace_exec_init_boot_output_write ("WriteL", va, pa, dat,
        sizeof (uint32));
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (mikasa_exec_init_initcall_writel_trace < 128) &&
    mikasa_cached_env_flag (&mikasa_env_trace_execinit_initcall,
    "MIKASA_TRACE_EXECINIT_INITCALL") &&
    ((((PC >= 0xFFFFFFFF874C8B00ULL) &&
      (PC <= 0xFFFFFFFF874C8CA0ULL)) &&
      (((va >= 0xD400ULL) && (va < 0xD520ULL)) ||
       ((pa >= 0xD400ULL) && (pa < 0xD520ULL)))) ||
     ((va >= 0xFFFFFFFFA05E0000ULL) &&
      (va < 0xFFFFFFFFA05E0040ULL)) ||
     ((pa >= 0x205E0000ULL) && (pa < 0x205E0040ULL)))) {
    sim_printf (
        "MIKASA EXEC_INIT initcall WriteL pc=%llX va=%llX raw_pa=%llX "
        "pa=%llX dat=%08X dmap=%u dspage=%X dcm=%u r1=%llX r2=%llX "
        "r4=%llX r13=%llX r14=%llX r16=%llX r17=%llX r25=%llX "
        "ra=%llX pv=%llX gp=%llX sp=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) raw_pa, (unsigned long long) pa, (uint32) dat,
        dmapen, dtlb_spage, dtlb_cm, (unsigned long long) R[1],
        (unsigned long long) R[2], (unsigned long long) R[4],
        (unsigned long long) R[13], (unsigned long long) R[14],
        (unsigned long long) R[16], (unsigned long long) R[17],
        (unsigned long long) R[25], (unsigned long long) R[26],
        (unsigned long long) R[27], (unsigned long long) R[29],
        (unsigned long long) R[30]);
    mikasa_exec_init_initcall_writel_trace++;
    }
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_debug_sysboot_image_write (va, pa, dat, sizeof (uint32));
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (mikasa_exec_init_error_writel_trace < 64) &&
    ((((va >= 0xFFFFFFFF9998B9C0ULL) && (va < 0xFFFFFFFF9998B9D0ULL)) ||
      ((pa >= 0x1E5B9C0) && (pa < 0x1E5B9D0))))) {
    extern t_uint64 R[32];
    extern t_uint64 PC;

    sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
        "MIKASA EXEC_INIT error-block WriteL pc=%llX ra=%llX va=%llX raw_pa=%llX pa=%llX "
        "dat=%llX r0=%llX r1=%llX r12=%llX r14=%llX r16=%llX r17=%llX "
        "r18=%llX r19=%llX r20=%llX r27=%llX sp=%llX\n",
        (unsigned long long) PC,
        (unsigned long long) R[26],
        (unsigned long long) va,
        (unsigned long long) raw_pa,
        (unsigned long long) pa,
        (unsigned long long) dat,
        (unsigned long long) R[0],
        (unsigned long long) R[1],
        (unsigned long long) R[12],
        (unsigned long long) R[14],
        (unsigned long long) R[16],
        (unsigned long long) R[17],
        (unsigned long long) R[18],
        (unsigned long long) R[19],
        (unsigned long long) R[20],
        (unsigned long long) R[27],
        (unsigned long long) R[30]);
    mikasa_exec_init_error_writel_trace++;
    }
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    (mikasa_writel_trace < 128) &&
    (((va >= 0x200E9FC0) && (va < 0x200EA020)) ||
     ((va >= 0x1320) && (va < 0x1360)) ||
     ((pa >= 0xD59320) && (pa < 0xD593A0)) ||
     ((pa >= 0xD655B0) && (pa < 0xD65630)) ||
     ((pa >= 0xD778C0) && (pa < 0xD77900)))) {
    extern t_uint64 R[32];
    extern t_uint64 PC;

    sim_debug (MIKASA_DBG_PAL, &mikasa_dev, "MIKASA MMU WriteL pc=%llX ra=%llX va=%llX pa=%llX "
        "dat=%llX r16=%llX r17=%llX r18=%llX r19=%llX r20=%llX "
        "r27=%llX\n",
        (unsigned long long) PC,
        (unsigned long long) R[26],
        (unsigned long long) va, (unsigned long long) pa,
        (unsigned long long) dat, (unsigned long long) R[16],
        (unsigned long long) R[17], (unsigned long long) R[18],
        (unsigned long long) R[19], (unsigned long long) R[20],
        (unsigned long long) R[27]);
    mikasa_writel_trace++;
    }
mikasa_debug_sysboot_table_vwrite ("WriteL", va, pa, dat);
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_trace_sysboot_low_write (va, pa, dat, sizeof (uint32));
mikasa_debug_sysboot_kstack_access ("WriteL", va, raw_pa, pa, dat,
    sizeof (uint32));
	if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
	    mikasa_protect_sysboot_low_alias_write (va, pa, sizeof (uint32), dat))
	    return;
if (trace_write_watches) {
    mikasa_trace_write_watches ("WriteL", va, raw_pa, pa, dat, sizeof (uint32));
    }
mikasa_trace_ldr_free_pt_write ("WriteL", va, raw_pa, pa, dat,
    sizeof (uint32));
mikasa_trace_execinit_lowframe_access ("WriteL", va, raw_pa, pa, dat,
    sizeof (uint32));
mikasa_trace_spm_acv_write_watch ("WriteL", va, raw_pa, pa, dat,
    sizeof (uint32));
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    mikasa_cached_env_flag (&mikasa_env_trace_nospts,
    "MIKASA_TRACE_NOSPTS") &&
    (pa >= 0x1E07800ULL) && (pa < 0x1E07900ULL)) {
    sim_printf (
        "MIKASA NOSPTS PT-vwrite WriteL pc=%llX va=%llX raw_pa=%llX "
        "pa=%llX dat=%llX r0=%llX r1=%llX r2=%llX r3=%llX r4=%llX "
        "r5=%llX r6=%llX r7=%llX r8=%llX r9=%llX ra=%llX pv=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) raw_pa, (unsigned long long) pa,
        (unsigned long long) dat, (unsigned long long) R[0],
        (unsigned long long) R[1], (unsigned long long) R[2],
        (unsigned long long) R[3], (unsigned long long) R[4],
        (unsigned long long) R[5], (unsigned long long) R[6],
        (unsigned long long) R[7], (unsigned long long) R[8],
        (unsigned long long) R[9], (unsigned long long) R[26],
        (unsigned long long) R[27]);
    }
WritePL (pa, dat);
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_sysboot_note_spt_window_write (va, pa, dat, sizeof (uint32));
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_sysboot_mirror_sp32_alias_write (va, raw_pa, pa, sizeof (uint32));
mikasa_debug_sysboot_event_write ("WriteL", va, raw_pa, pa, dat,
    sizeof (uint32));
if (cpu_model == ALPHA_MODEL_MIKASA_4_266) {
    mikasa_remember_sysboot_low_va_mapping (va, pa, sizeof (uint32));
    mikasa_sysboot_post_image_write (va, pa, sizeof (uint32));
    mikasa_sysboot_materialize_allocmap_pointer (va, pa, sizeof (uint32));
    }
return;
}

void WriteQ (t_uint64 va, t_uint64 dat)
{
static uint32 mikasa_writeq_trace = 0;
static uint32 mikasa_sysboot_pool_writeq_trace = 0;
static uint32 mikasa_exec_init_error_writeq_trace = 0;
static uint32 mikasa_opdriver_cell_writeq_trace = 0;
static uint32 mikasa_exec_init_initcall_writeq_trace = 0;
t_uint64 pa;
t_uint64 raw_pa;

if (va & 7) ABORT1 (va, EXC_ALIGN);                     /* must be Q aligned */
if (dmapen) pa = trans_d (va, cm_wacc);                 /* mapping on? */
else pa = va;
if (MMU_QUIET) {                                        /* hooks idle? */
    WritePQ (pa, dat);
    return;
    }
raw_pa = pa;
mikasa_sysboot_redirect_data (va, &pa);
    if (sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT) &&
        cpu_model == ALPHA_MODEL_MIKASA_4_266)
        mikasa_trace_exec_init_boot_output_write ("WriteQ", va, pa, dat,
            sizeof (t_uint64));
    if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
        (mikasa_exec_init_initcall_writeq_trace < 128) &&
        mikasa_cached_env_flag (&mikasa_env_trace_execinit_initcall,
        "MIKASA_TRACE_EXECINIT_INITCALL") &&
        ((((PC >= 0xFFFFFFFF874C8B00ULL) &&
          (PC <= 0xFFFFFFFF874C8CA0ULL)) &&
          (((va >= 0xD400ULL) && (va < 0xD520ULL)) ||
           ((pa >= 0xD400ULL) && (pa < 0xD520ULL)))) ||
         ((va >= 0xFFFFFFFFA05E0000ULL) &&
          (va < 0xFFFFFFFFA05E0040ULL)) ||
         ((pa >= 0x205E0000ULL) && (pa < 0x205E0040ULL)))) {
        sim_printf (
            "MIKASA EXEC_INIT initcall WriteQ pc=%llX va=%llX raw_pa=%llX "
            "pa=%llX dat=%llX dmap=%u dspage=%X dcm=%u r1=%llX "
            "r2=%llX r4=%llX r13=%llX r14=%llX r16=%llX r17=%llX "
            "r25=%llX ra=%llX pv=%llX gp=%llX sp=%llX\n",
            (unsigned long long) PC, (unsigned long long) va,
            (unsigned long long) raw_pa, (unsigned long long) pa,
            (unsigned long long) dat, dmapen, dtlb_spage, dtlb_cm,
            (unsigned long long) R[1], (unsigned long long) R[2],
            (unsigned long long) R[4], (unsigned long long) R[13],
            (unsigned long long) R[14], (unsigned long long) R[16],
            (unsigned long long) R[17], (unsigned long long) R[25],
            (unsigned long long) R[26], (unsigned long long) R[27],
            (unsigned long long) R[29], (unsigned long long) R[30]);
        mikasa_exec_init_initcall_writeq_trace++;
        }
    if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
        mikasa_debug_sysboot_image_write (va, pa, dat, sizeof (t_uint64));
    if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
        (mikasa_exec_init_error_writeq_trace < 64) &&
        ((((va >= 0xFFFFFFFF9998B9C0ULL) && (va < 0xFFFFFFFF9998B9D0ULL)) ||
          ((pa >= 0x1E5B9C0) && (pa < 0x1E5B9D0))))) {
        extern t_uint64 R[32];
        extern t_uint64 PC;

        sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
            "MIKASA EXEC_INIT error-block WriteQ pc=%llX ra=%llX va=%llX raw_pa=%llX pa=%llX "
            "dat=%llX r0=%llX r1=%llX r12=%llX r14=%llX r16=%llX r17=%llX "
            "r18=%llX r19=%llX r20=%llX r27=%llX sp=%llX\n",
            (unsigned long long) PC,
            (unsigned long long) R[26],
            (unsigned long long) va,
            (unsigned long long) raw_pa,
            (unsigned long long) pa,
            (unsigned long long) dat,
            (unsigned long long) R[0],
            (unsigned long long) R[1],
            (unsigned long long) R[12],
            (unsigned long long) R[14],
            (unsigned long long) R[16],
            (unsigned long long) R[17],
            (unsigned long long) R[18],
            (unsigned long long) R[19],
            (unsigned long long) R[20],
            (unsigned long long) R[27],
            (unsigned long long) R[30]);
        mikasa_exec_init_error_writeq_trace++;
        }
    if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
        sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT) &&
        (mikasa_sysboot_pool_writeq_trace < 256) &&
        (PC < 0x50000) &&
        (((va >= 0xF0600) && (va < 0xF0800)) ||
         ((pa >= 0xE48600) && (pa < 0xE48800)))) {
        sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
            "MIKASA MMU SYSBOOT pool WriteQ pc=%llX ra=%llX va=%llX "
            "pa=%llX dat=%llX r0=%llX r1=%llX r2=%llX r3=%llX "
            "r4=%llX r8=%llX r10=%llX r16=%llX r17=%llX gp=%llX sp=%llX\n",
            (unsigned long long) PC, (unsigned long long) R[26],
            (unsigned long long) va, (unsigned long long) pa,
            (unsigned long long) dat, (unsigned long long) R[0],
            (unsigned long long) R[1], (unsigned long long) R[2],
            (unsigned long long) R[3], (unsigned long long) R[4],
            (unsigned long long) R[8], (unsigned long long) R[10],
            (unsigned long long) R[16], (unsigned long long) R[17],
            (unsigned long long) R[29], (unsigned long long) R[30]);
        mikasa_sysboot_pool_writeq_trace++;
        }
    if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
        (mikasa_writeq_trace < 128) &&
        (((va >= 0x200E9FC0) && (va < 0x200EA020)) ||
         ((va >= 0x1320) && (va < 0x1360)) ||
         ((pa >= 0xD58B40) && (pa < 0xD58B60)) ||
		     ((pa >= 0xD59320) && (pa < 0xD593A0)) ||
		     ((pa >= 0xD655B0) && (pa < 0xD65630)) ||
		     ((pa >= 0xD778C0) && (pa < 0xD77900)))) {
    extern t_uint64 R[32];
    extern t_uint64 PC;
    sim_debug (MIKASA_DBG_BOOT, &mikasa_dev, "MIKASA MMU WriteQ pc=%llX ra=%llX va=%llX pa=%llX "
        "dat=%llX r16=%llX r17=%llX r18=%llX r19=%llX r20=%llX "
        "r27=%llX\n",
        (unsigned long long) PC,
        (unsigned long long) R[26],
        (unsigned long long) va, (unsigned long long) pa,
        (unsigned long long) dat, (unsigned long long) R[16],
        (unsigned long long) R[17], (unsigned long long) R[18],
        (unsigned long long) R[19], (unsigned long long) R[20],
        (unsigned long long) R[27]);
    mikasa_writeq_trace++;
    }
mikasa_debug_sysboot_table_vwrite ("WriteQ", va, pa, dat);
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_trace_sysboot_low_write (va, pa, dat, sizeof (t_uint64));
mikasa_debug_sysboot_kstack_access ("WriteQ", va, raw_pa, pa, dat,
    sizeof (t_uint64));
	if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
	    mikasa_protect_sysboot_low_alias_write (va, pa, sizeof (t_uint64), dat))
	    return;
if (trace_write_watches) {
    mikasa_trace_write_watches ("WriteQ", va, raw_pa, pa, dat, sizeof (t_uint64));
    }
mikasa_trace_ldr_free_pt_write ("WriteQ", va, raw_pa, pa, dat,
    sizeof (t_uint64));
mikasa_trace_execinit_lowframe_access ("WriteQ", va, raw_pa, pa, dat,
    sizeof (t_uint64));
if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    mikasa_cached_env_flag (&mikasa_env_trace_nospts,
    "MIKASA_TRACE_NOSPTS") &&
    (pa >= 0x1E07800ULL) && (pa < 0x1E07900ULL)) {
    sim_printf (
        "MIKASA NOSPTS PT-vwrite WriteQ pc=%llX va=%llX raw_pa=%llX "
        "pa=%llX dat=%llX r0=%llX r1=%llX r2=%llX r3=%llX r4=%llX "
        "r5=%llX r6=%llX r7=%llX r8=%llX r9=%llX ra=%llX pv=%llX\n",
        (unsigned long long) PC, (unsigned long long) va,
        (unsigned long long) raw_pa, (unsigned long long) pa,
        (unsigned long long) dat, (unsigned long long) R[0],
        (unsigned long long) R[1], (unsigned long long) R[2],
        (unsigned long long) R[3], (unsigned long long) R[4],
        (unsigned long long) R[5], (unsigned long long) R[6],
        (unsigned long long) R[7], (unsigned long long) R[8],
        (unsigned long long) R[9], (unsigned long long) R[26],
        (unsigned long long) R[27]);
    }
    if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
    sim_deb && (mikasa_dev.dctrl & MIKASA_DBG_BOOT) &&
    (mikasa_opdriver_cell_writeq_trace < 128) &&
    ((va == 0xFFFFFFFF822A1E20ULL) || (pa == 0x022A1E20ULL))) {
    sim_debug (MIKASA_DBG_BOOT, &mikasa_dev,
        "MIKASA OPDRIVER cell WriteQ pc=%llX ra=%llX va=%llX "
        "raw_pa=%llX pa=%llX old=%llX dat=%llX r0=%llX r1=%llX "
        "r2=%llX r3=%llX r9=%llX r16=%llX r17=%llX r18=%llX "
        "pv=%llX gp=%llX sp=%llX\n",
        (unsigned long long) PC, (unsigned long long) R[26],
        (unsigned long long) va, (unsigned long long) raw_pa,
        (unsigned long long) pa, (unsigned long long) ReadPQ (pa),
        (unsigned long long) dat, (unsigned long long) R[0],
        (unsigned long long) R[1], (unsigned long long) R[2],
        (unsigned long long) R[3], (unsigned long long) R[9],
        (unsigned long long) R[16], (unsigned long long) R[17],
        (unsigned long long) R[18], (unsigned long long) R[27],
        (unsigned long long) R[29], (unsigned long long) R[30]);
    mikasa_opdriver_cell_writeq_trace++;
    }
mikasa_trace_spm_acv_write_watch ("WriteQ", va, raw_pa, pa, dat,
    sizeof (t_uint64));
WritePQ (pa, dat);
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_sysboot_note_spt_window_write (va, pa, dat, sizeof (t_uint64));
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_sysboot_mirror_sp32_alias_write (va, raw_pa, pa,
        sizeof (t_uint64));
mikasa_debug_sysboot_event_write ("WriteQ", va, raw_pa, pa, dat,
    sizeof (t_uint64));
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_sysboot_mirror_event_dispatch (va, pa, dat,
        sizeof (t_uint64));
if (cpu_model == ALPHA_MODEL_MIKASA_4_266) {
    mikasa_remember_sysboot_low_va_mapping (va, pa, sizeof (t_uint64));
    mikasa_sysboot_post_image_write (va, pa, sizeof (t_uint64));
    mikasa_sysboot_materialize_allocmap_pointer (va, pa, sizeof (t_uint64));
    }
return;
}

/* Write with generalized access controls - used by PALcode */

void WriteAccL (t_uint64 va, t_uint64 dat, uint32 acc)
{
t_uint64 pa;
t_uint64 raw_pa;

if (va & 3) ABORT1 (va, EXC_ALIGN);                     /* must be L aligned */
if (dmapen) pa = trans_d (va, acc);                     /* mapping on? */
else pa = va;
raw_pa = pa;
mikasa_sysboot_redirect_data (va, &pa);
mikasa_trace_spm_acv_write_watch ("WriteAccL", va, raw_pa, pa, dat,
    sizeof (uint32));
WritePL (pa, dat);
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_sysboot_mirror_sp32_alias_write (va, raw_pa, pa, sizeof (uint32));
return;
}

void WriteAccQ (t_uint64 va, t_uint64 dat, uint32 acc)
{
t_uint64 pa;
t_uint64 raw_pa;

if (va & 7) ABORT1 (va, EXC_ALIGN);                     /* must be Q aligned */
if (dmapen) pa = trans_d (va, acc);                     /* mapping on? */
else pa = va;
raw_pa = pa;
mikasa_sysboot_redirect_data (va, &pa);
mikasa_trace_spm_acv_write_watch ("WriteAccQ", va, raw_pa, pa, dat,
    sizeof (t_uint64));
WritePQ (pa, dat);
if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
    mikasa_sysboot_mirror_sp32_alias_write (va, raw_pa, pa,
        sizeof (t_uint64));
return;
}

/* Read and write physical aligned - access point to I/O */

INLINE t_uint64 ReadPB (t_uint64 pa)
{
t_uint64 val;

if (ADDR_IS_MEM (pa)) {
    uint32 bo = ((uint32) pa) & 07;
    return (((M[pa >> 3] >> (bo << 3))) & M8);
    }
if (ReadIO (pa, &val, L_BYTE)) return val;
return 0;
}

INLINE t_uint64 ReadPW (t_uint64 pa)
{
t_uint64 val;

if (ADDR_IS_MEM (pa)) {
    uint32 bo = ((uint32) pa) & 06;
    return (((M[pa >> 3] >> (bo << 3))) & M16);
    }
if (ReadIO (pa, &val, L_WORD)) return val;
return 0;
}

INLINE t_uint64 ReadPL (t_uint64 pa)
{
t_uint64 val;

if (ADDR_IS_MEM (pa))
    return alpha_ram_read_longword (M, pa);
if (ReadIO (pa, &val, L_LONG)) return val;
return 0;
}

INLINE t_uint64 ReadPQ (t_uint64 pa)
{
t_uint64 val;

if (ADDR_IS_MEM (pa)) return M[pa >> 3];
if (ReadIO (pa, &val, L_QUAD)) return val;
return 0;
}

INLINE void WritePB (t_uint64 pa, t_uint64 dat)
{
dat = dat & M8;
if (ADDR_IS_MEM (pa)) {
    if (trace_write_watches) {
        mikasa_trace_write_watches ("WritePB", pa, pa, pa, dat, sizeof (uint8));
        mikasa_trace_spm_acv_write_watch ("WritePB", pa, pa, pa, dat, sizeof (uint8));
        }
	    uint32 bo = ((uint32) pa) & 07;
	    M[pa >> 3] = (M[pa >> 3] & ~(((t_uint64) M8) << (bo << 3))) |
	        (dat << (bo << 3));
	    mikasa_trace_nospts_pt_write ("WritePB", pa, dat, sizeof (uint8));
	    mikasa_debug_sysboot_table_write ("WritePB", pa, dat, M[pa >> 3]);
    mikasa_debug_sysboot_prim_write ("WritePB", pa, dat, M[pa >> 3]);
    if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
        (pa >= 0xD778C0) && (pa < 0xD77900)) {
        extern t_uint64 PC;
        extern t_uint64 R[32];

        sim_debug (MIKASA_DBG_PAL, &mikasa_dev, "MIKASA SYSBOOT code WritePB pc=%llX pa=%llX dat=%llX "
            "newq=%llX r16=%llX r17=%llX r21=%llX r26=%llX r27=%llX "
            "sp=%llX\n",
            (unsigned long long) PC, (unsigned long long) pa,
            (unsigned long long) dat, (unsigned long long) M[pa >> 3],
            (unsigned long long) R[16], (unsigned long long) R[17],
            (unsigned long long) R[21], (unsigned long long) R[26],
            (unsigned long long) R[27], (unsigned long long) R[30]);
        }
	    if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
	        mikasa_mem_write (pa, dat, L_BYTE);
	    }
else WriteIO (pa, dat, L_BYTE);
return;
}

INLINE void WritePW (t_uint64 pa, t_uint64 dat)
{
dat = dat & M16;
if (ADDR_IS_MEM (pa)) {
    if (trace_write_watches) {
        mikasa_trace_write_watches ("WritePW", pa, pa, pa, dat, sizeof (uint16));
        mikasa_trace_spm_acv_write_watch ("WritePW", pa, pa, pa, dat, sizeof (uint16));
        }
	    uint32 bo = ((uint32) pa) & 07;
	    M[pa >> 3] = (M[pa >> 3] & ~(((t_uint64) M16) << (bo << 3))) |
	        (dat << (bo << 3));
	    mikasa_trace_nospts_pt_write ("WritePW", pa, dat, sizeof (uint16));
	    mikasa_debug_sysboot_table_write ("WritePW", pa, dat, M[pa >> 3]);
    mikasa_debug_sysboot_prim_write ("WritePW", pa, dat, M[pa >> 3]);
	    if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
	        mikasa_mem_write (pa, dat, L_WORD);
	    }
else WriteIO (pa, dat, L_WORD);
return;
}

INLINE void WritePL (t_uint64 pa, t_uint64 dat)
{
dat = dat & M32;
if (ADDR_IS_MEM (pa) && MMU_QUIET) {                    /* hooks idle? */
    if (pa & 4) M[pa >> 3] = (M[pa >> 3] & M32) | (dat << 32);
    else M[pa >> 3] = (M[pa >> 3] & ~((t_uint64) M32)) | dat;
    mikasa_mem_write (pa, dat, L_LONG);
    return;
    }
if (ADDR_IS_MEM (pa)) {
    if (trace_write_watches) {
        mikasa_trace_write_watches ("WritePL", pa, pa, pa, dat, sizeof (uint32));
        mikasa_trace_spm_acv_write_watch ("WritePL", pa, pa, pa, dat, sizeof (uint32));
        }
	    if (pa & 4) M[pa >> 3] = (M[pa >> 3] & M32) |
	        (dat << 32);
	    else M[pa >> 3] = (M[pa >> 3] & ~((t_uint64) M32)) | dat;
	    mikasa_trace_nospts_pt_write ("WritePL", pa, dat, sizeof (uint32));
	    mikasa_trace_nospts_low_write ("WritePL", pa, dat,
	        sizeof (uint32));
	    mikasa_debug_sysboot_table_write ("WritePL", pa, dat, M[pa >> 3]);
    mikasa_debug_sysboot_prim_write ("WritePL", pa, dat, M[pa >> 3]);
    if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
        (pa >= 0xD778C0) && (pa < 0xD77900)) {
        extern t_uint64 PC;
        extern t_uint64 R[32];

        sim_debug (MIKASA_DBG_PAL, &mikasa_dev, "MIKASA SYSBOOT code WritePL pc=%llX pa=%llX dat=%llX "
            "newq=%llX r16=%llX r17=%llX r21=%llX r26=%llX r27=%llX "
            "sp=%llX\n",
            (unsigned long long) PC, (unsigned long long) pa,
            (unsigned long long) dat, (unsigned long long) M[pa >> 3],
            (unsigned long long) R[16], (unsigned long long) R[17],
            (unsigned long long) R[21], (unsigned long long) R[26],
            (unsigned long long) R[27], (unsigned long long) R[30]);
        }
	    if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
	        mikasa_debug_sysboot_event_write ("WritePL", pa, pa, pa, dat,
	            sizeof (uint32));
	    if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
	        mikasa_mem_write (pa, dat, L_LONG);
	    }
else WriteIO (pa, dat, L_LONG);
return;
}

INLINE void WritePQ (t_uint64 pa, t_uint64 dat)
{
if (ADDR_IS_MEM (pa) && MMU_QUIET) {                    /* hooks idle? */
    M[pa >> 3] = dat;
    mikasa_mem_write (pa, dat, L_QUAD);
    return;
    }
		if (ADDR_IS_MEM (pa)) {
    if (trace_write_watches) {
        mikasa_trace_write_watches ("WritePQ", pa, pa, pa, dat, sizeof (t_uint64));
        mikasa_trace_spm_acv_write_watch ("WritePQ", pa, pa, pa, dat, sizeof (t_uint64));
        }
		    M[pa >> 3] = dat;
	    mikasa_trace_execinit_lowframe_access ("WritePQ", pa, pa, pa, dat,
	        sizeof (t_uint64));
	    mikasa_trace_nospts_pt_write ("WritePQ", pa, dat, sizeof (t_uint64));
	    mikasa_trace_nospts_low_write ("WritePQ", pa, dat,
	        sizeof (t_uint64));
	    mikasa_debug_sysboot_table_write ("WritePQ", pa, dat, M[pa >> 3]);
    mikasa_debug_sysboot_prim_write ("WritePQ", pa, dat, M[pa >> 3]);
    if ((cpu_model == ALPHA_MODEL_MIKASA_4_266) &&
        (pa >= 0xD778C0) && (pa < 0xD77900)) {
        extern t_uint64 PC;
        extern t_uint64 R[32];

        sim_debug (MIKASA_DBG_PAL, &mikasa_dev, "MIKASA SYSBOOT code WritePQ pc=%llX pa=%llX dat=%llX "
            "r16=%llX r17=%llX r21=%llX r26=%llX r27=%llX sp=%llX\n",
            (unsigned long long) PC, (unsigned long long) pa,
            (unsigned long long) dat, (unsigned long long) R[16],
            (unsigned long long) R[17], (unsigned long long) R[21],
            (unsigned long long) R[26], (unsigned long long) R[27],
            (unsigned long long) R[30]);
        }
	    if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
	        mikasa_debug_sysboot_event_write ("WritePQ", pa, pa, pa, dat,
	            sizeof (t_uint64));
	    if (cpu_model == ALPHA_MODEL_MIKASA_4_266)
	        mikasa_mem_write (pa, dat, L_QUAD);
	    }
else WriteIO (pa, dat, L_QUAD);
return;
}

