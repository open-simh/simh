#ifndef ALPHA_M300X_TCDS_H_
#define ALPHA_M300X_TCDS_H_

extern DEVICE tcds_dev;
void m300x_tcds_reset_controller (void);
t_bool m300x_tcds_access (t_uint64 pa, uint32 *value, t_bool write);
t_bool m300x_tcds_access_q (t_uint64 pa, uint32 *value, uint32 lanes, t_bool write);
t_bool m300x_tcds_irq (void);

#endif
