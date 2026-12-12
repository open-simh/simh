#ifndef ALPHA_M400_H
#define ALPHA_M400_H
#define M400_TC_RESET_ACTIVE (1u << 22)
#define M400_HX_SLOT 0x160000000ULL
void m400_reset (void);
void m400_configure_memory (void);
void m400_option_timeout (t_uint64 pa);
void m400_hx_irq (t_bool active);
uint32 m400_hx_request (void);
t_bool m400_hx_access (t_uint64 pa, uint32 length, t_uint64 *value, t_bool write);
t_stat m400_set_hxrom (UNIT *uptr, int32 enable, CONST char *cptr, void *desc);
t_bool m400_tc_access (t_uint64 pa, uint32 length, t_uint64 *value, t_bool write, uint32 requests);
t_bool m400_peripheral_address (t_uint64 *pa);
t_bool m400_scsi_page (t_uint64 bus, t_uint64 *pa, uint32 *span);
#endif
