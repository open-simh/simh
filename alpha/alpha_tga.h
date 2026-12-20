/* alpha_tga.h - DECchip 21030 graphics interface

   Copyright (c) 2026, MIAI-MUSIF
   See LICENSE.txt for license terms.
*/
#ifndef ALPHA_TGA_H
#define ALPHA_TGA_H
#include "alpha_defs.h"

typedef t_bool (*TGA_DMA_PA) (uint32 addr, t_uint64 *pa);
typedef void (*TGA_IRQ) (t_bool asserted);

void tga_reset (UNIT *uptr, TGA_DMA_PA translate, TGA_IRQ irq);
t_stat tga_service (UNIT *uptr);
t_bool tga_irq (void);
t_uint64 tga_config_read (uint32 offset, uint32 length);
void tga_config_write (uint32 offset, t_uint64 value, uint32 length);
t_bool tga_access (uint32 addr, uint32 bytes, t_uint64 *value, t_bool write);

#endif
