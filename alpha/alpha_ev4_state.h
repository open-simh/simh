#ifndef ALPHA_EV4_STATE_H
#define ALPHA_EV4_STATE_H 1

#include "alpha_defs.h"

#define EV4_ABOX_DTB_RR (1u << 9)

typedef struct {
    uint32 ps_sw;
    uint32 hier;
    uint32 hier_cre;
    uint32 hier_pc0;
    uint32 hier_pc1;
    uint32 hier_sle;
    uint32 hirr_crr;
    uint32 hirr_pc0;
    uint32 hirr_pc1;
    uint32 hirr_slr;
    uint32 sirr;
    uint32 aster;
    uint32 sier;
    t_uint64 sl_rcv;
    t_uint64 sl_clr;
    t_uint64 sl_xmit;
    t_uint64 exc_addr;
    t_uint64 pal_base;
    t_uint64 pc;
    uint32 pc_align;
    uint32 pal_mode;
    uint32 itlb_cm;
    uint32 dtlb_cm;
    uint32 ipl;
    uint32 fpen;
    uint32 pcc_h;
    uint32 pcc_l;
    uint32 lock_flag;
    uint32 shadow_active;
    t_uint64 ibox_ipr_raw[32];
    t_uint64 abox_ipr_raw[32];
    t_uint64 paltemp_raw[32];
} EV4_SHARED_STATE;

extern EV4_SHARED_STATE ev4_state;

/* On an EV4 hit, protect the next victim without moving the pointer
   back to a recently used slot. Round-robin advances only on a fill.
   Other models retain their existing next-slot policy. */
static inline t_bool alpha_dtb_advance_on_hit (uint32 victim, uint32 hit)
{
return (cpu_model != ALPHA_PLATFORM_M300X && cpu_model != ALPHA_PLATFORM_MIKASA) ||
    (victim == hit && !(ev4_state.abox_ipr_raw[14] & EV4_ABOX_DTB_RR));
}

void ev4_sync_from_simh (void);
void ev4_sync_to_simh (void);
t_stat ev4_rei (void);

#endif /* ALPHA_EV4_STATE_H */
