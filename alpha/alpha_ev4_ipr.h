#ifndef ALPHA_EV4_IPR_H
#define ALPHA_EV4_IPR_H 1

#include "alpha_defs.h"

void ev4_ipr_reset (void);
t_stat ev4_hw_memory (uint32 ir, t_bool store);
t_stat ev4_pal_mfpr (uint32 ir);
t_stat ev4_pal_mtpr (uint32 ir);

#endif /* ALPHA_EV4_IPR_H */
