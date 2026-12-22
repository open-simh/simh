#ifndef ALPHA_WSS_H
#define ALPHA_WSS_H

#include "alpha_defs.h"

extern DEVICE wss_dev;
extern DEVICE dva_dev;
t_bool alpha_dma_receive (uint32 channel, uint8 value, t_bool *terminal);
t_bool es40_isa_dma_write_byte (uint32 addr, uint8 value);
t_bool mikasa_pci_dma_write_byte (uint32 addr, uint8 value);
t_bool wss_io_read (uint32 port, uint8 *value);
t_bool wss_io_write (uint32 port, uint8 value);

/* Mikasa bus services used by the board. */
void mikasa_pic_set_irq (uint32 irq, t_bool asserted);
t_bool mikasa_pci_dma_read_byte (uint32 addr, uint8 *value);

#endif
