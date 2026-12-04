/* DEC 3000 Model 300 series TURBOchannel interface.
   DEC 3000 AXP System Programmer's Manual, sections 3.2.1 to 3.2.4. */

#include "alpha_defs.h"

#define TC_IR       0x1E0000000ULL
#define TC_TCSR     0x1E0000008ULL
#define TC_MCR      0x1E0000010ULL
#define TC_LED      0x1E0000018ULL
#define TC_SLOT0    0x100000000ULL
#define TC_SLOT1    0x120000000ULL
#define TC_SLOT2    0x140000000ULL
#define TC_TIMEOUT  (1u << 29)

extern UNIT cpu_unit;

static uint32 ir, tcsr, led;

static void m300x_option_timeout (t_uint64 pa)
{
/* Latch the first failing option port until software acknowledges IR. */
if (pa >= TC_SLOT0 && pa < TC_SLOT2 && !(ir & TC_TIMEOUT)) {
    tcsr = pa < TC_SLOT1 ? 1 : 2;
    ir |= TC_TIMEOUT;
    }
}

t_bool m300x_read_io (t_uint64 pa, t_uint64 *value, uint32 length)
{
if (length == L_LONG) {
    switch (pa) {
        case TC_IR:   *value = ir; return TRUE;
        case TC_MCR:
            /* Install 64 MB pairs first. Empty and 16 MB pairs both read zero. */
            *value = MEMSIZE >= (256u << 20) ? 15 : (1u << (MEMSIZE >> 26)) - 1;
            return TRUE;
        case TC_TCSR: *value = tcsr; return TRUE;
        }
    }
m300x_option_timeout (pa);
return FALSE;
}

t_bool m300x_write_io (t_uint64 pa, t_uint64 value, uint32 length)
{
if (length == L_LONG) {
    switch (pa) {
        case TC_IR:
            ir &= ~(value & TC_TIMEOUT);
            return TRUE;
        case TC_LED:
            led = (value >> 16) & 0xFF;
            return TRUE;
        }
    }
m300x_option_timeout (pa);
return FALSE;
}

static t_stat m300x_reset (DEVICE *dptr)
{
ir = tcsr = led = 0;
return SCPE_OK;
}

static UNIT m300x_unit;

static REG m300x_reg[] = {
    { HRDATA (IR, ir, 32), REG_RO },
    { HRDATA (TCSR, tcsr, 5), REG_RO },
    { HRDATA (LED, led, 8), REG_RO },
    { NULL }
    };

DEVICE m300x_dev = {
    .name = "M300X", .units = &m300x_unit, .numunits = 1,
    .registers = m300x_reg, .aradix = 16,
    .awidth = 34, .aincr = 1, .dradix = 16, .dwidth = 32,
    .reset = m300x_reset
    };
