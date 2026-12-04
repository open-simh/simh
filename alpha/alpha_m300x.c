/* DEC 3000 Model 300 series TURBOchannel interface.
   DEC 3000 AXP System Programmer's Manual, chapters 3, 7 and 8 and appendix A. */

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

static uint32 ir, tcsr, led, imr, ssr;

/* Integrated TCDS ASIC, channel A (Model 300 has one 53C94). */
#define TCDS_CIR    0x180040000ULL
#define TCDS_IMER   0x180040004ULL
#define TCDS_SDA0   0x180041000ULL
#define TCDS_DIC0   0x180041004ULL
static uint32 cir, imer, sda0, dic0;

#define IO_SSR      0x1A0040100ULL
#define SSR_SCC_RUN (1u << 11) /* Both SCCs share an active-low reset line. */
#define SSR_WRITABLE 0xFF19FFFFu
#define IO_SIR      0x1A0040110ULL
#define IO_IMR      0x1A0040120ULL
/* The DS1287A exposes 50 battery-backed bytes after its 14 RTC registers.
   Each byte occupies the low lane of one dense longword (manual 9.5.2.7). */
#define RTC_BASE    0x1A0200000ULL
#define RTC_VALID   (RTC_BASE + 13 * 4)
#define NVR_BASE    (RTC_BASE + 14 * 4)
static uint8 nvr[50];

static t_bool nvr_address (t_uint64 pa)
{
return pa >= NVR_BASE && pa < NVR_BASE + sizeof (nvr) * 4 && !(pa & 3);
}

#define SCC0        0x1A0100000ULL
#define SCC1        0x1A0180000ULL
#define SIR_SERIAL  (1u << 15)

/* Each integrated SCC has a printer/communications channel B followed by A.
   The controller drives byte lane 1 of each TURBOchannel longword. */
typedef struct {
    uint8 select, wr[16], rx;
    t_bool rx_full;
} M300X_SCC_CHANNEL;

static M300X_SCC_CHANNEL scc[2][2];

static t_uint64 dense_address (t_uint64 pa)
{
if ((pa & 0x110000000ULL) == 0x110000000ULL)
    return (pa & ~0x1FFFFFFFULL) | ((pa & 0xFFFFFFFULL) >> 1);
return pa;
}

static t_bool scc_access (t_uint64 pa, uint32 *data, t_bool write)
{
uint32 chip, channel, reg;
uint8 byte = *data >> 8;
M300X_SCC_CHANNEL *ch;
t_bool console;

if ((pa & ~15ULL) != SCC0 && (pa & ~15ULL) != SCC1)
    return FALSE;
if (pa & 3)
    return FALSE;
if (!(ssr & SSR_SCC_RUN)) {
    if (!write) *data = 0;
    return TRUE;
    }
chip = (pa & ~15ULL) == SCC1;
channel = (pa >> 3) & 1;
ch = &scc[chip][channel];
/* The Model 300 SRM serial console uses SCC0 channel B. */
console = chip == 0 && channel == 0;
reg = (pa & 4) ? 8 : ch->select;
if (!(pa & 4))
    ch->select = 0;
if (write) {
    if (reg == 0) {
        /* WR0 point-high command selects registers 8..15. */
        ch->select = byte & 7;
        if ((byte & 0x38) == 8)
            ch->select |= 8;
        }
    else if (reg == 8) {
        if (console && (ch->wr[5] & 8))
            sim_putchar (byte);
        }
    else if (reg == 9) {
        if (byte & 0x40) memset (&scc[chip][0], 0, sizeof (*ch));
        if (byte & 0x80) memset (&scc[chip][1], 0, sizeof (*ch));
        }
    else ch->wr[reg] = byte;
    }
else {
    byte = 0;
    if (console && (reg == 0 || reg == 8) && !ch->rx_full && (ch->wr[3] & 1)) {
        int32 key = sim_poll_kbd ();
        if (key >= SCPE_KFLAG) {
            ch->rx = key & 0xFF;
            ch->rx_full = TRUE;
            }
        }
    switch (reg) {
        case 0: byte = 4 | ch->rx_full; break; /* TX buffer empty, RX available */
        case 1: byte = 1; break;               /* all sent */
        case 8: byte = ch->rx_full ? ch->rx : 0; ch->rx_full = FALSE; break;
        case 12: case 13: case 15: byte = ch->wr[reg]; break;
        }
    *data = (uint32)byte << 8;
    }
return TRUE;
}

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
    uint32 data = 0;
    pa = dense_address (pa);
    if (nvr_address (pa)) {
        *value = nvr[(pa - NVR_BASE) / 4];
        return TRUE;
        }
    if (scc_access (pa, &data, FALSE)) {
        *value = data;
        return TRUE;
        }
    switch (pa) {
        case TCDS_CIR:  *value = cir | 0xF0; return TRUE; /* GPI: 25 MHz */
        case TCDS_IMER: *value = imer; return TRUE;
        case TCDS_SDA0: *value = sda0; return TRUE;
        case TCDS_DIC0: *value = dic0; return TRUE;
        case RTC_VALID: *value = 0x80; return TRUE; /* battery present */
        case IO_SSR:  *value = ssr; return TRUE;
        case IO_SIR:  *value = SIR_SERIAL; return TRUE;
        case IO_IMR:  *value = imr; return TRUE;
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
    uint32 data = (uint32)value;
    pa = dense_address (pa);
    if (nvr_address (pa)) {
        nvr[(pa - NVR_BASE) / 4] = (uint8)data;
        return TRUE;
        }
    if (scc_access (pa, &data, TRUE))
        return TRUE;
    switch (pa) {
        case TCDS_CIR:
            /* High half acknowledges pending interrupts by writing zero. */
            cir = (cir & data & 0xFFFF0000u) | (data & 0x0F0F);
            return TRUE;
        case TCDS_IMER: imer = data; return TRUE;
        case TCDS_SDA0: sda0 = data; return TRUE;
        case TCDS_DIC0: dic0 = data & 0xFF; return TRUE;
        case IO_SSR:
            if ((ssr & SSR_SCC_RUN) && !(data & SSR_SCC_RUN))
                memset (scc, 0, sizeof (scc));
            ssr = data & SSR_WRITABLE;
            return TRUE;
        case IO_IMR: imr = data; return TRUE;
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
ir = tcsr = led = imr = ssr = 0;
cir = imer = sda0 = dic0 = 0;
memset (scc, 0, sizeof (scc));
return SCPE_OK;
}

static UNIT m300x_unit;

static REG m300x_reg[] = {
    { BRDATA (NVR, nvr, 16, 8, sizeof (nvr)) },
    { HRDATA (SSR, ssr, 32), REG_RO },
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
