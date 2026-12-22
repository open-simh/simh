#ifndef ALPHA_CIRRUS_H
#define ALPHA_CIRRUS_H

#include "alpha_defs.h"

void cirrus_reset (void);
t_bool cirrus_display_open (void);
t_stat cirrus_set_rom (UNIT *uptr, int32 val, CONST char *path, void *desc);
t_bool cirrus_rom_mapped (uint32 addr);
t_uint64 cirrus_rom_read (uint32 addr, uint32 bytes);
uint8 cirrus_io_read (uint32 port);
void cirrus_io_write (uint32 port, uint8 value);
t_bool cirrus_vram_offset (uint32 addr, uint32 *offset);
t_uint64 cirrus_vram_read (uint32 offset, uint32 bytes);
void cirrus_vram_write (uint32 offset, uint32 bytes, t_uint64 value);
void cirrus_refresh (DEVICE *dptr);

#endif
