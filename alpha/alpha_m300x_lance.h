#ifndef ALPHA_M300X_LANCE_H_
#define ALPHA_M300X_LANCE_H_

t_bool m300x_lance_read (t_uint64 dense, uint32 *value);
t_bool m300x_lance_write (t_uint64 dense, uint32 value, uint32 lanes);
uint32 m300x_lance_sir (void);
void m300x_lance_ack (uint32 value);
void m300x_lance_control (uint32 value);
void m300x_lance_reset (void);
void m300x_ioctl_irq (void);
void m300x_lance_dma_error (void);

#endif
