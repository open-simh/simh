/* alpha_tga.h - DECchip 21030 graphics interface

   Copyright (c) 2026, MIAI-MUSIF
   See LICENSE.txt for license terms.
*/
#ifndef ALPHA_TGA_H
#define ALPHA_TGA_H
#include "alpha_defs.h"

t_bool es40_tga_dma_pa (uint32 addr, t_uint64 *pa);
void tga_reset (UNIT *uptr, t_bool enabled);
t_stat tga_service (UNIT *uptr);
t_bool tga_irq (void);
t_uint64 tga_config_read (uint32 offset, uint32 length);
void tga_config_write (uint32 offset, t_uint64 value, uint32 length);
t_bool tga_access (uint32 addr, uint32 length, t_uint64 *value, t_bool write);

#endif
