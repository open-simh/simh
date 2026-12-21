/* DEC 3000 Model 300 series TURBOchannel interface.
   DEC 3000 AXP System Programmer's Manual, chapters 3, 7 and 8 and appendix A. */

#include "alpha_defs.h"
#include "alpha_ev4_ipr.h"
#include "alpha_ev5_defs.h"
#include "../VAX/vax_lk.h"
#include "../VAX/vax_vs.h"
#include <time.h>
#include "alpha_m300x_tcds.h"
#include "alpha_m400.h"
#include "alpha_m300x_lance.h"

#define TC_IR       0x1E0000000ULL
#define TC_TCSR     0x1E0000008ULL
#define TC_MCR      0x1E0000010ULL
#define TC_LED      0x1E0000018ULL
#define TC_SLOT0    0x100000000ULL
#define TC_SLOT1    0x120000000ULL
#define TC_SLOT2    0x140000000ULL
#define TC_SLOT4    0x180000000ULL
#define TC_TIMEOUT  (1u << 29)
#define TC_ERROR_PIN 4
#define TC_ERROR_SRC 0x80000000u
#define TC_IR_IOCTL (1u << 4)
#define TC_IRQ_PIN  3
#define TC_IRQ_IOCTL 0x40000000u

extern UNIT cpu_unit;
extern uint32 lock_flag;

static uint32 ir, tcsr, led, imr, ssr;

#define IO_REG_BASE 0x1A0040000ULL
#define IO_SSR      (IO_REG_BASE + 0x100)
#define IO_FEPROM   0x1A0000000ULL
#define M300X_FLASH_SIZE 0x40000
#define M300X_SYS_ROM 0x01000170u /* EV4-P3 */
#define M300X_IO_ROM  0x01010170u
#define SSR_ROM_SYS (1u << 9)
#define SSR_ROM_ALT (1u << 7)
#define SSR_ROM_BYTE (1u << 26)
#define SSR_ROM_BYTE_SHIFT 24
#define SSR_SCC_RUN (1u << 11) /* Both SCCs share an active-low reset line. */
#define SSR_ISDN_RUN (1u << 12)
#define SSR_ISDN_RX_DMA (1u << 19)
#define SSR_ISDN_TX_DMA (1u << 20)
#define SSR_SCC_RX_DMA (1u << 30)
#define SSR_SCC_TX_DMA (1u << 31)
#define SSR_WRITABLE 0xFF19FFFFu
#define IO_SIR      0x1A0040110ULL
#define IO_IMR      0x1A0040120ULL
#define SIR_ISDN_DMA_ERROR (1u << 20)
#define SIR_ISDN_RX_RELOAD (1u << 21)
#define SIR_ISDN_TX_RELOAD (1u << 22)
#define SIR_SCC_RX_OVERRUN (1u << 28)
#define SIR_SCC_RX_HALF    (1u << 29)
#define SIR_SCC_TX_ERROR (1u << 30)
#define SIR_SCC_TX_END   (1u << 31)
/* The DS1287A exposes 50 battery-backed bytes after its 14 RTC registers.
   Each byte occupies the low lane of one dense longword (manual 9.5.2.7). */
#define RTC_BASE    0x1A0200000ULL
#define NVR_BASE    (RTC_BASE + 14 * 4)
static uint8 nvr[50];
static t_bool nvr_initialized;

static void m300x_init_nvram (void)
{
/* SRM V7.0 initializes the same battery signature (RTC 0x1e-0x21)
   and console defaults on the 300X and 400. Seed only a new battery. */
static const uint8 defaults[sizeof (nvr)] = {
    [0x00] = 0x77, [0x01] = 0x7f, [0x05] = 0x7f, [0x06] = 0x7f,
    [0x10] = 0x55, [0x11] = 0xaa, [0x12] = 0x33, [0x13] = 0x0f,
    [0x17] = 0x20, [0x20] = 0xb4, [0x21] = 0x3f
    };
memcpy (nvr, defaults, sizeof (nvr));
nvr_initialized = TRUE;
}

/* The RTC divider uses the same simulated cycles as the M300X RPCC. */
#define RTC_CSRA    10
#define RTC_CSRB    11
#define RTC_CSRC    12
#define RTC_CSRD    13
#define RTC_SET     0x80
#define RTC_UIP     0x80
#define RTC_IRQF    0x80
#define RTC_PF      0x40
#define RTC_AF      0x20
#define RTC_UF      0x10
#define RTC_SQWE    0x08
#define RTC_BINARY  0x04
#define RTC_24H     0x02
#define RTC_IRQ_PIN 1
#define RTC_IRQ_SRC 0x80000000u

extern uint32 int_req[IPL_HLVL];
extern uint32 intr_summ;
#define SCC_WORKSTATION_RX_UNIT 11
#define ISDN_FRAME_UNIT 13
#define M400_TC_RESET_UNIT 14
#define ISDN_DLC_UNIT 15
static UNIT m300x_unit[ISDN_DLC_UNIT + 1];
static uint8 rtc[14] = { [RTC_CSRA] = 0x26, [RTC_CSRB] = RTC_24H, [RTC_CSRD] = 0x80 };
static double rtc_second, rtc_periodic;

/* The guest clock follows host time unless ALPHA_M300X_FIXED is set.
   In real-time mode the RTC service is
   scheduled with the calibrated SIMH timer (sim_rtcn_calb) and the cycle
   counter step is set so that PCC advances at the CPU frequency in real
   time. */
t_uint64 m300x_pcc_step = 0;
static t_bool m300x_rt = FALSE;
static time_t rt_last_sec;
static double rt_deadline;
static uint32 rt_rate;
extern void m300x_sfb_clock (double cycles_per_instruction);
static t_bool rtc_initialized;
static enum { RTC_LOCAL, RTC_UTC, RTC_OSF } m300x_rtc_mode = RTC_LOCAL;

static t_stat m300x_set_rtc (UNIT *uptr, int32 val, CONST char *cptr, void *desc)
{
if (cptr && !strcmp (cptr, "OSF"))
    m300x_rtc_mode = RTC_OSF;
else if (cptr && !strcmp (cptr, "UTC"))
    m300x_rtc_mode = RTC_UTC;
else if (cptr && !strcmp (cptr, "LOCAL"))
    m300x_rtc_mode = RTC_LOCAL;
else
    return SCPE_ARG;
return SCPE_OK;
}

static t_stat m300x_show_rtc (FILE *stream, UNIT *uptr, int32 val, CONST void *desc)
{
fprintf (stream, "RTC=%s", m300x_rtc_mode == RTC_OSF ? "OSF" :
    m300x_rtc_mode == RTC_UTC ? "UTC" : "LOCAL");
return SCPE_OK;
}

static uint8 rtc_encode (int value)
{
return (rtc[RTC_CSRB] & RTC_BINARY) ? value : ((value / 10) << 4) | (value % 10);
}

static int rtc_decode (uint8 value)
{
return (rtc[RTC_CSRB] & RTC_BINARY) ? value : 10 * (value >> 4) + (value & 15);
}

static void rtc_set_calendar (const struct tm *tm)
{
rtc[0] = rtc_encode (tm->tm_sec);
rtc[2] = rtc_encode (tm->tm_min);
rtc[4] = (rtc[RTC_CSRB] & RTC_24H) ? rtc_encode (tm->tm_hour) :
    rtc_encode ((tm->tm_hour + 11) % 12 + 1) | (tm->tm_hour >= 12 ? 0x80 : 0);
rtc[6] = rtc_encode (tm->tm_wday + 1);
rtc[7] = rtc_encode (tm->tm_mday);
rtc[8] = rtc_encode (tm->tm_mon + 1);
rtc[9] = rtc_encode ((tm->tm_year + 100 - (m300x_rtc_mode == RTC_OSF ? 52 : 0)) % 100);
}

static void rtc_advance_calendar (t_uint64 elapsed)
{
static const int month_days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
int year = rtc_decode (rtc[9]), month = rtc_decode (rtc[8]);
int day = rtc_decode (rtc[7]), weekday = rtc_decode (rtc[6]);
int hour = rtc_decode (rtc[4] & 0x7F), minute = rtc_decode (rtc[2]);
int second = rtc_decode (rtc[0]);
uint32 days, seconds;

if (year > 99 || month < 1 || month > 12 || day < 1 || day > 31)
    return;
if (!(rtc[RTC_CSRB] & RTC_24H))
    hour = hour % 12 + ((rtc[4] & 0x80) ? 12 : 0);
elapsed += (hour * 60 + minute) * 60 + second;
seconds = (uint32)(elapsed % 86400);
elapsed /= 86400;
hour = seconds / 3600;
rtc[0] = rtc_encode (seconds % 60);
rtc[2] = rtc_encode ((seconds / 60) % 60);
rtc[4] = (rtc[RTC_CSRB] & RTC_24H) ? rtc_encode (hour) :
    rtc_encode ((hour + 11) % 12 + 1) | (hour >= 12 ? 0x80 : 0);
if (!elapsed)
    return;
if (weekday >= 1 && weekday <= 7)
    rtc[6] = rtc_encode (1 + (weekday - 1 + (int)(elapsed % 7)) % 7);
/* The two-digit Dallas calendar repeats after 100 years (25 leap days).
   It has no host time zone or daylight-saving transition. */
days = (uint32)(elapsed % 36525) + day - 1;
for (;;) {
    uint32 length = month_days[month - 1] + (month == 2 && !(year % 4));
    if (days < length)
        break;
    days -= length;
    if (++month > 12) {
        month = 1;
        year = (year + 1) % 100;
        }
    }
rtc[7] = rtc_encode (days + 1);
rtc[8] = rtc_encode (month);
rtc[9] = rtc_encode (year);
}

static t_bool rtc_alarm_match (uint32 reg)
{
return (rtc[reg + 1] & 0xC0) == 0xC0 || rtc[reg] == rtc[reg + 1];
}

static uint32 rtc_periodic_hz (void)
{
uint32 rate = rtc[RTC_CSRA] & 15;

if (rate == 0)
    return 0;
if (rate < 3)
    rate += 7;
return 32768u >> (rate - 1);
}

static void rtc_update_irq (void)
{
rtc[RTC_CSRC] &= ~RTC_IRQF;
int_req[RTC_IRQ_PIN] &= ~RTC_IRQ_SRC;
if (rtc[RTC_CSRC] & rtc[RTC_CSRB] & (RTC_PF | RTC_AF | RTC_UF)) {
    rtc[RTC_CSRC] |= RTC_IRQF;
    if (cpu_model == ALPHA_PLATFORM_M300X)
        int_req[RTC_IRQ_PIN] |= RTC_IRQ_SRC;
    }
}

/* SIMH calibrates once a second.  Correct the phase between calibrations
   when instruction throughput changes, keeping one timer service per tick.
   Spread the correction over several ticks and leave PALcode time to run. */
static int32 rtc_realtime_delay (uint32 rate)
{
int32 delay = sim_rtcn_calb (rate, M300X_CLOCK_TMR);
double now, error, scale;

/* Slower rates can be SIMH's calibration source, which requires using
   the calibrated delay unchanged. */
if (rate <= 1000 || sim_step || delay <= 0) {
    rt_rate = 0;
    return delay > 0 ? delay : 1;
    }
now = sim_timer_running_time ();
if (rate != rt_rate || now < rt_deadline - 1.0 || now > rt_deadline + 2.0) {
    rt_deadline = now;
    rt_rate = rate;
    }
/* Express the phase error in ticks.  Multiply the delay when early and
   divide when late, so losing a few ticks cannot drive it to zero. */
error = (rt_deadline - now) * rate / 4.0;
rt_deadline += 1.0 / rate;
scale = error < 0 ? 1.0 / (1.0 - error) : 1.0 + error;
if (scale < 1.0 / 64)
    scale = 1.0 / 64;
if (scale > 32.0)
    scale = 32.0;
if (delay * scale > INT32_MAX)
    return INT32_MAX;
delay = (int32) (delay * scale + 0.5);
return delay > 0 ? delay : 1;
}

static t_stat m300x_rtc_svc (UNIT *uptr)
{
double now = sim_gtime ();
double clock = alpha_cpu_get_profile ()->frequency_hz;
uint32 hz = rtc_periodic_hz ();
double next;

if (cpu_model != ALPHA_PLATFORM_M300X || (rtc[RTC_CSRA] & 0x70) != 0x20) {
    rtc_update_irq ();
    return SCPE_OK;
    }
if (m300x_rt) {
    time_t t = time (NULL);
    uint32 service_hz = hz? hz: 64;
    int32 delay;

    if (t != rt_last_sec) {
        rt_last_sec = t;
        if (!(rtc[RTC_CSRB] & RTC_SET)) {
            rtc_advance_calendar (1);
            rtc[RTC_CSRC] |= RTC_UF;
            if (rtc_alarm_match (0) && rtc_alarm_match (2) && rtc_alarm_match (4))
                rtc[RTC_CSRC] |= RTC_AF;
            }
        }
    if (hz)
        rtc[RTC_CSRC] |= RTC_PF;
    rtc_update_irq ();
    delay = rtc_realtime_delay (service_hz);
    if (delay > 0)
        m300x_pcc_step = ((t_uint64) alpha_cpu_get_profile ()->frequency_hz << 32) /
            ((t_uint64) service_hz * (uint32) delay);
    m300x_sfb_clock (m300x_pcc_step / 4294967296.0);
    alpha_pcc_update_add ();
    return sim_activate (uptr, delay);
    }
if (now >= rtc_second) {
    rtc_second += clock;
    if (!(rtc[RTC_CSRB] & RTC_SET)) {
        rtc_advance_calendar (1);
        rtc[RTC_CSRC] |= RTC_UF;
        if (rtc_alarm_match (0) && rtc_alarm_match (2) && rtc_alarm_match (4))
            rtc[RTC_CSRC] |= RTC_AF;
        }
    }
next = rtc_second;
if (hz) {
    if (now >= rtc_periodic) {
        rtc_periodic += clock / hz;
        rtc[RTC_CSRC] |= RTC_PF;
        }
    if (rtc_periodic < next)
        next = rtc_periodic;
    }
rtc_update_irq ();
return sim_activate (uptr, (int32) (next - now) + 1);
}

static void rtc_start (t_bool restart)
{
double clock = alpha_cpu_get_profile ()->frequency_hz;
uint32 hz = rtc_periodic_hz ();

if (!rtc_initialized) {
    time_t now = time (NULL);
    const struct tm *tm = m300x_rtc_mode == RTC_LOCAL ? localtime (&now) : gmtime (&now);
    /* Seed only a fresh battery. Saved calendars retain the guest's format. */
    if (m300x_rtc_mode != RTC_LOCAL)
        rtc[RTC_CSRB] |= RTC_BINARY;
    if (tm)
        rtc_set_calendar (tm);
    rtc_initialized = TRUE;
    }
/* Attaching a battery before selecting the model must not claim timer 0. */
if (cpu_model != ALPHA_PLATFORM_M300X)
    return;
if (restart && !m300x_rt)
    sim_cancel (&m300x_unit[0]);
if (m300x_rt) {
    if (!sim_is_active (&m300x_unit[0])) {
        rt_last_sec = time (NULL);
        rt_rate = 0;
        sim_activate (&m300x_unit[0], sim_rtcn_init_unit (&m300x_unit[0],
            (int32) (clock / (hz? hz: 64)), M300X_CLOCK_TMR));
        }
    }
else if (!sim_is_active (&m300x_unit[0])) {
    double now = sim_gtime ();
    rtc_second = now + clock;
    rtc_periodic = now + (hz ? clock / hz : 0);
    m300x_rtc_svc (&m300x_unit[0]);
    }
}

static uint8 rtc_read (uint32 reg)
{
uint8 value;

rtc_start (FALSE);
value = rtc[reg];
if (!m300x_rt && reg == RTC_CSRA && (value & 0x70) == 0x20 && !(rtc[RTC_CSRB] & RTC_SET) &&
    rtc_second - sim_gtime () <= alpha_cpu_get_profile ()->frequency_hz * 0.000244)
    value |= RTC_UIP;
if (reg == RTC_CSRC) {
    rtc[RTC_CSRC] = 0;
    rtc_update_irq ();
    }
return value;
}

static void rtc_write (uint32 reg, uint8 value)
{
rtc_start (FALSE);
if (reg == RTC_CSRA) {
    rtc[reg] = value & ~RTC_UIP;
    rtc_start (TRUE);
    }
else if (reg < RTC_CSRC) {
    rtc[reg] = value;
    rtc_update_irq ();
    }
}

#define SCC0        0x1A0100000ULL
#define SCC1        0x1A0180000ULL
/* The shared LK201 and VSXXX models exchange bytes on SCC channel A. */
extern DEVICE lk_dev, vs_dev;
extern void m300x_sfb_reset (UNIT *uptr, UNIT *display);
extern t_stat m300x_display_service (UNIT *uptr);
extern t_stat m300x_set_display (UNIT *, int32, CONST char *, void *);
extern t_stat m300x_sfb_vblank (UNIT *uptr);
extern t_bool m300x_sfb_access (t_uint64 pa, uint32 length, t_uint64 *value, t_bool write);
#define SIR_SERIAL  (alpha_cpu_is_m400 () ? (1u << 3) : (1u << 15))

/* Each integrated SCC has a printer/communications channel B followed by A.
   The controller drives byte lane 1 of each TURBOchannel longword. */
typedef struct {
    uint8 select, wr[16], rx;
    t_bool rx_full;
    t_bool tx_ip;       /* uranus-2.0cache: TxIP latch, set when a character has been sent */
} M300X_SCC_CHANNEL;

static M300X_SCC_CHANNEL scc[2][2];
static uint32 scc_tx_ptr[2], scc_rx_ptr[2], scc_dma_status;
static uint32 ioctl_aux[0x1A];
static uint32 isdn_dma_status;

static uint8 m300x_rom_byte (uint32 descriptor, uint32 offset);

static uint8 scc_pending (uint32 chip)
{
uint32 channel;
uint8 pending = 0;
for (channel = 0; channel < 2; channel++) {
    M300X_SCC_CHANNEL *ch = &scc[chip][channel];
    if (ch->rx_full && (ch->wr[1] & 0x18) == 0x10)
        pending |= channel ? 0x20 : 0x04;
    /* uranus-2.0cache: OpenVMS drives the console by transmit interrupts. */
    if ((ch->wr[1] & 2) && ch->tx_ip)
        pending |= channel ? 0x10 : 0x02;
    }
return pending;
}

/* uranus-2.0cache: RR2 read through channel B returns the vector in WR2 with
   the status of the highest priority interrupt in V3-V1 (V6-V4 when WR9
   selects status high); 011 when nothing is pending. OpenVMS decodes the
   interrupt source from these bits. */
static uint8 scc_rr2 (uint32 chip)
{
uint8 vector = scc[chip][0].wr[2], pending = scc_pending (chip), code = 3;

if (pending & 0x20) code = 6;           /* channel A receive */
else if (pending & 0x10) code = 4;      /* channel A transmit */
else if (pending & 0x08) code = 5;      /* channel A external/status */
else if (pending & 0x04) code = 2;      /* channel B receive */
else if (pending & 0x02) code = 0;      /* channel B transmit */
else if (pending & 0x01) code = 1;      /* channel B external/status */
if (scc[chip][1].wr[9] & 0x10)
    return (vector & 0x8F) | ((code & 4) ? 0x10 : 0) | ((code & 2) ? 0x20 : 0) |
        ((code & 1) ? 0x40 : 0);
return (vector & 0xF1) | (code << 1);
}

/* Convert peripheral times to instruction intervals using the same Q32
   calibration as RPCC. Fixed mode uses one cycle per instruction. */
static double m300x_cycles_to_instructions (double cycles)
{
if (m300x_rt && m300x_pcc_step)
    cycles *= 4294967296.0 / m300x_pcc_step;
return cycles;
}

static uint32 scc_baud_rate (const M300X_SCC_CHANNEL *ch)
{
uint32 rate = 9600, divider, multiplier;

/* SCC BRG driven by the IOCTL's 7.3728 MHz peripheral clock. */
if ((ch->wr[11] & 0x18) == 0x10 && (ch->wr[14] & 1)) {
    static const uint32 clock_multiplier[] = { 1, 16, 32, 64 };
    divider = ch->wr[12] | ((uint32)ch->wr[13] << 8);
    multiplier = clock_multiplier[ch->wr[4] >> 6];
    rate = 7372800u / (2 * (divider + 2) * multiplier);
    }
return rate ? rate : 1;
}

/* One character time at the programmed rate, in instructions. A transmitter
   needs that long to send a character, so TxIP comes back only after the
   driver has finished with the interrupt that wrote the character. */
static int32 scc_char_time (const M300X_SCC_CHANNEL *ch)
{
double clock = alpha_cpu_get_profile ()->frequency_hz;
double cycles = 10.0 * clock / scc_baud_rate (ch);
double instr;

/* Bound the frame in CPU cycles before converting to instructions. */
if (cycles < 20000.0)
    cycles = 20000.0;
if (cycles > 2000000.0)
    cycles = 2000000.0;
instr = m300x_cycles_to_instructions (cycles);
return instr < 1 ? 1 : (instr > INT32_MAX / 2 ? INT32_MAX / 2 : (int32)instr);
}

static t_stat m300x_scc_txint_svc (UNIT *uptr)
{
uint32 index = (uint32)(uptr - &m300x_unit[6]);

if (cpu_model == ALPHA_PLATFORM_M300X) {
    scc[index >> 1][index & 1].tx_ip = TRUE;
    m300x_ioctl_irq ();
    }
return SCPE_OK;
}

static t_bool isdn_irq (void);

static uint32 m300x_io_status (void)
{
uint32 chip, status = scc_dma_status | isdn_dma_status | m300x_lance_sir ();
if (isdn_irq ())
    status |= 1u << 13;
for (chip = 0; chip < 2; chip++)
    if ((scc[chip][1].wr[9] & 8) && scc_pending (chip))
        status |= 1u << (6 + chip);
return status;
}

void m300x_ioctl_irq (void)
{
int_req[TC_IRQ_PIN] &= ~TC_IRQ_IOCTL;
if (cpu_model == ALPHA_PLATFORM_M300X && (m300x_io_status () & imr))
    int_req[TC_IRQ_PIN] |= TC_IRQ_IOCTL;
}

void m300x_sfb_irq (t_bool active)
{
if (alpha_cpu_is_m400 ()) {
    m400_hx_irq (active);
    return;
    }
/* CXTurbo drives bit 2 of the Model 300 TC interrupt register. */
if (active && cpu_model == ALPHA_PLATFORM_M300X) {
    ir |= 4;
    int_req[TC_IRQ_PIN] |= 0x20000000u;
    }
else {
    ir &= ~4u;
    int_req[TC_IRQ_PIN] &= ~0x20000000u;
    }
}

static uint32 scc_console_port (void)
{
return alpha_cpu_is_m400 () ? 1 : 0;
}

/* IOCTL assigns RX/TX enables at SSR<31:30> for the communication
   port and SSR<29:28> for the printer. SIR allocates four bits per port. */
static void scc_tx_schedule_port (uint32 port)
{
M300X_SCC_CHANNEL *channel = &scc[port][0];
UNIT *unit = &m300x_unit[port ? 10 : 1];
uint32 enables = SSR_SCC_RUN | (SSR_SCC_TX_DMA >> (2 * port));
double delay;

if (cpu_model != ALPHA_PLATFORM_M300X || (scc_dma_status & ((SIR_SCC_TX_ERROR | SIR_SCC_TX_END) >> (4 * port))) ||
    (ssr & enables) != enables ||
    !(channel->wr[5] & 8)) {
    sim_cancel (unit);
    return;
    }
/* The console usually sends 8N1 frames. Keep DMA interrupt timing tied to
   the serial rate rather than completing during the SSR write. */
delay = m300x_cycles_to_instructions (10.0 * alpha_cpu_get_profile ()->frequency_hz / scc_baud_rate (channel));
sim_activate (unit, delay < 1 ? 1 : (delay >= INT32_MAX ? INT32_MAX : (int32)delay));
}

static void scc_tx_schedule (void)
{
scc_tx_schedule_port (0);
if (alpha_cpu_is_m400 ())
    scc_tx_schedule_port (1);
}

static t_uint64 scc_dma_address (uint32 pointer)
{
/* IOCTL relocates the upper five physical address bits into pointer<4:0>. */
return ((t_uint64)(pointer & 31) << 29) | ((pointer & ~31u) >> 3);
}

static uint32 scc_dma_pointer (t_uint64 pa)
{
return ((uint32)(pa << 3) & ~31u) | ((uint32)(pa >> 29) & 31u);
}

static t_bool scc_rx_dma_enabled (uint32 port)
{
uint32 enables = SSR_SCC_RUN | (SSR_SCC_RX_DMA >> (2 * port));
return cpu_model == ALPHA_PLATFORM_M300X && (ssr & enables) == enables &&
    (scc[port][0].wr[3] & 1);
}

static void scc_rx_dma_byte (uint32 port, uint8 value)
{
t_uint64 pa = scc_dma_address (scc_rx_ptr[port]);
uint32 overrun = SIR_SCC_RX_OVERRUN >> (4 * port);
uint32 half = SIR_SCC_RX_HALF >> (4 * port);

if (scc_dma_status & overrun)
    return;
if (ADDR_IS_MEM (pa + 3)) {
    WritePL (pa, (uint32)value << 8);
    pa += 4;
    scc_rx_ptr[port] = scc_dma_pointer (pa);
    if (!(pa & 0x7ff))
        scc_dma_status |= half;
    }
if (!ADDR_IS_MEM (pa + 3) || !(pa & 0xfff))
    scc_dma_status |= overrun | half;
}

static t_stat m300x_scc_tx_svc (UNIT *uptr)
{
uint32 port = uptr == &m300x_unit[10];
t_uint64 pa = scc_dma_address (scc_tx_ptr[port]);

if (cpu_model != ALPHA_PLATFORM_M300X) {
    m300x_ioctl_irq ();
    return SCPE_OK;
    }
if (!ADDR_IS_MEM (pa + 3))
    scc_dma_status |= SIR_SCC_TX_ERROR >> (4 * port);
else {
    M300X_SCC_CHANNEL *channel = &scc[port][0];
    uint8 byte = ReadPB (pa + 1);

    if (channel->wr[14] & 0x10) {
        if (scc_rx_dma_enabled (port))
            scc_rx_dma_byte (port, byte);
        else if ((channel->wr[3] & 1) && !channel->rx_full) {
            channel->rx = byte;
            channel->rx_full = TRUE;
            }
        }
    else if (port == scc_console_port ())
        sim_putchar (byte);
    pa += 4;
    scc_tx_ptr[port] = scc_dma_pointer (pa);
    if (!(pa & 0xFFF))
        scc_dma_status |= SIR_SCC_TX_END >> (4 * port);
    }
m300x_ioctl_irq ();
scc_tx_schedule_port (port);
return SCPE_OK;
}

/* uranus-2.0cache: OpenVMS takes console input from receive interrupts with
   WR1 mode "interrupt on all characters, parity affects vector" (10b), the
   only mode in which scc_pending reports a receive interrupt. OSF/1 programs
   mode 11b, so for it nothing changes. */
static t_bool scc_rx_pio_enabled (void)
{
uint32 port = scc_console_port ();
return cpu_model == ALPHA_PLATFORM_M300X && (ssr & SSR_SCC_RUN) &&
    !(ssr & (SSR_SCC_RX_DMA >> (2 * port))) && (scc[port][0].wr[3] & 1) &&
    (scc[port][0].wr[1] & 0x18) == 0x10 && (scc[port][1].wr[9] & 8);
}

static void scc_rx_schedule (void)
{
if ((scc_rx_dma_enabled (scc_console_port ()) && !(scc_dma_status & (SIR_SCC_RX_OVERRUN >> (4 * scc_console_port ())))) || scc_rx_pio_enabled ())
    sim_activate (&m300x_unit[2], alpha_cpu_get_profile ()->frequency_hz / 1000);
else
    sim_cancel (&m300x_unit[2]);
}

static t_stat m300x_scc_rx_svc (UNIT *uptr)
{
uint32 port = scc_console_port ();
M300X_SCC_CHANNEL *channel = &scc[port][0];
t_stat key;

if (!scc_rx_dma_enabled (port)) {
    if (!scc_rx_pio_enabled ())
        return SCPE_OK;
    key = channel->rx_full ? SCPE_OK : sim_poll_kbd ();
    if (getenv ("ALPHA_SCCDBG") != NULL && (key >= SCPE_KFLAG)) fprintf (stderr, "SCCPIO t=%.0f key=%02X\n", sim_gtime (), (unsigned) (key & 0xFF));
    if (key >= SCPE_KFLAG) {
        channel->rx = key & 0xFF;
        channel->rx_full = TRUE;
        m300x_ioctl_irq ();
        }
    scc_rx_schedule ();
    return (key > SCPE_OK && key < SCPE_KFLAG) ? key : SCPE_OK;
    }
key = channel->rx_full ? (t_stat)(SCPE_KFLAG | channel->rx) : sim_poll_kbd ();
if (key >= SCPE_KFLAG) {
    scc_rx_dma_byte (port, (uint8)key);
    channel->rx_full = FALSE;
    m300x_ioctl_irq ();
    }
scc_rx_schedule ();
return (key > SCPE_OK && key < SCPE_KFLAG) ? key : SCPE_OK;
}

static t_bool sparse_address (t_uint64 pa)
{
return (pa & 0x110000000ULL) == 0x110000000ULL;
}

static t_uint64 dense_address (t_uint64 pa)
{
if (sparse_address (pa))
    return (pa & ~0x1FFFFFFFULL) | ((pa & 0xFFFFFFFULL) >> 1);
return pa;
}

static uint32 m300x_read_feprom (uint32 offset)
{
/* DEC's Model 300 updater selects PELI_SYS with SSR<9> set and
   PELI_IO with it clear. The EV4-P2 SYS image is an alternative to P3. */
uint32 descriptor = (ssr & SSR_ROM_SYS) ? M300X_SYS_ROM : M300X_IO_ROM;
uint32 byte;
uint32 value = 0;

/* The update contains no image for the other FEPROM device. */
if (ssr & SSR_ROM_ALT)
    descriptor = 0;
if (ssr & SSR_ROM_BYTE) {
    byte = (ssr >> SSR_ROM_BYTE_SHIFT) & 3;
    return m300x_rom_byte (descriptor, offset + byte);
    }
for (byte = 0; byte < 4; byte++)
    value |= (uint32)m300x_rom_byte (descriptor, offset + byte) << (byte * 8);
return value;
}

static void scc_input (uint32 chip, uint32 channel)
{
M300X_SCC_CHANNEL *ch = &scc[chip][channel];
UNIT *receiver = &m300x_unit[SCC_WORKSTATION_RX_UNIT + chip];

if (channel && !ch->rx_full && (ch->wr[3] & 1) && !(ch->wr[14] & 0x10) &&
    !sim_is_active (receiver)) {
    ch->rx_full = (chip ? lk_rd (&ch->rx) : vs_rd (&ch->rx)) == SCPE_OK;
    if (ch->rx_full)
        sim_activate (receiver, scc_char_time (ch));
    }
}

static t_stat m300x_scc_workstation_rx_svc (UNIT *uptr)
{
if (cpu_model == ALPHA_PLATFORM_M300X && (ssr & SSR_SCC_RUN)) {
    scc_input ((uint32)(uptr - &m300x_unit[SCC_WORKSTATION_RX_UNIT]), 1);
    m300x_ioctl_irq ();
    }
return SCPE_OK;
}

void m300x_workstation_input (void)
{
    scc_input (0, 1);
    scc_input (1, 1);
    m300x_ioctl_irq ();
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
/* Sandpiper uses the printer port (SCC1-B) as its alternate console. */
console = chip == scc_console_port () && channel == 0;
reg = (pa & 4) ? 8 : ch->select;
if (!(pa & 4))
    ch->select = 0;
if (write) {
    if (getenv ("ALPHA_SCCDBG") != NULL && chip == 0 && reg != 8) fprintf (stderr, "SCCW t=%.0f ch=%u reg=%u val=%02X rxf=%d\n", sim_gtime (), channel, reg, byte, ch->rx_full);
    if (reg == 0) {
        /* WR0 point-high command selects registers 8..15. */
        ch->select = byte & 7;
        if ((byte & 0x38) == 8)
            ch->select |= 8;
        else if ((byte & 0x38) == 0x28)             /* Reset Tx Int Pending */
            ch->tx_ip = FALSE;
        }
    else if (reg == 8) {
        if (ch->wr[5] & 8) {
            if (ch->wr[14] & 0x10) {       /* WR14 local loopback */
                if ((ch->wr[3] & 1) && !ch->rx_full) {
                    ch->rx = byte;
                    ch->rx_full = TRUE;
                    }
                }
            else if (channel) {
                if (chip) lk_wr (byte);
                else vs_wr (byte);
                /* The peripheral can reply only after receiving the command
                   and sending a character back across the serial line. */
                sim_activate_abs (&m300x_unit[SCC_WORKSTATION_RX_UNIT + chip],
                                  2 * scc_char_time (ch));
                }
            else if (console)
                sim_putchar (byte);
            /* uranus-2.0cache: TxIP is set again once the character has gone out */
            ch->tx_ip = FALSE;
            if (ch->wr[1] & 2)
                sim_activate_abs (&m300x_unit[6 + (chip << 1) + channel], scc_char_time (ch));
            }
        }
    else if (reg == 9) {
        if (byte & 0x40) {
            memset (&scc[chip][0], 0, sizeof (*ch));
            sim_cancel (&m300x_unit[6 + (chip << 1)]);
            }
        if (byte & 0x80) {
            memset (&scc[chip][1], 0, sizeof (*ch));
            sim_cancel (&m300x_unit[7 + (chip << 1)]);
            sim_cancel (&m300x_unit[SCC_WORKSTATION_RX_UNIT + chip]);
            }
        scc[chip][1].wr[9] = byte & 0x3F;
        }
    else {
        ch->wr[reg] = byte;
        if (reg == 2)                   /* WR2 is shared; RR2 reads it from channel B */
            scc[chip][0].wr[2] = byte;
        }
    if ((!chip || alpha_cpu_is_m400 ()) && (!channel || reg == 9) && (reg == 4 || reg == 5 || reg == 9 ||
        (reg >= 11 && reg <= 14)))
        scc_tx_schedule ();
    if (chip == scc_console_port () && ((console && reg == 3) || reg == 9 ||
        (console && reg == 1 && scc_rx_pio_enabled ())))
        scc_rx_schedule ();
    }
else {
    byte = 0;
    if (console && (reg == 0 || reg == 8) && !ch->rx_full && (ch->wr[3] & 1) &&
        !scc_rx_dma_enabled (scc_console_port ()) && !scc_rx_pio_enabled ()) {
        int32 key = sim_poll_kbd ();
        if (key >= SCPE_KFLAG) {
            ch->rx = key & 0xFF;
            ch->rx_full = TRUE;
            }
        }
    scc_input (chip, channel);
    switch (reg) {
        case 2: byte = channel ? scc[chip][0].wr[2] : scc_rr2 (chip); break;
        case 3: byte = channel ? scc_pending (chip) : 0; break;
        case 0: byte = 4 | ch->rx_full; break; /* TX buffer empty, RX available */
        case 1: byte = 1; break;               /* all sent */
        case 8: if (getenv ("ALPHA_SCCDBG") != NULL && console) fprintf (stderr, "SCCR8 t=%.0f full=%d rx=%02X\n", sim_gtime (), ch->rx_full, ch->rx); byte = ch->rx_full ? ch->rx : 0; ch->rx_full = FALSE; break;
        case 12: case 13: case 15: byte = ch->wr[reg]; break;
        }
    *data = (uint32)byte << 8;
    }
scc_input (chip, channel);
m300x_ioctl_irq ();
return TRUE;
}

/* Each IOCTL Dallas address selects one eight-bit register on D<7:0>
   (manual 9.5.2.7). A sparse quadword still performs one chip access.
   The Dallas chip receives D<7:0> on both models. OSF/1 uses a byte
   read-modify-write sequence that leaves the previous register value
   in the high longword. Applying a byte mask here loses updates when
   the old value is odd. */
static t_bool rtc_access (t_uint64 pa, uint32 length, t_uint64 *value, t_bool write)
{
t_uint64 dense = dense_address (pa);
uint32 reg;
if (dense < RTC_BASE || dense >= NVR_BASE + sizeof (nvr) * 4 || (dense & 3) ||
    !(length == L_LONG || (length == L_QUAD && sparse_address (pa))))
    return FALSE;
reg = (uint32)((dense - RTC_BASE) / 4);
if (write) {
    if (reg < sizeof (rtc))
        rtc_write (reg, (uint8)*value);
    else
        nvr[reg - sizeof (rtc)] = (uint8)*value;
    }
else {
    *value = reg < sizeof (rtc) ? rtc_read (reg) : nvr[reg - sizeof (rtc)];
    if (length == L_QUAD)
        *value |= *value << 32; /* Sparse LDQ replicates its low longword (table 76). */
    }
return TRUE;
}

static void m300x_option_timeout (t_uint64 pa)
{
/* Neither the two empty option connectors nor the unused slot 2/3
   apertures acknowledge a transaction. The latter select no active
   TURBOchannel port in TCSR (manual table 6 and section 3.2.2). */
if (pa >= TC_SLOT0 && pa < TC_SLOT4 && !(ir & TC_TIMEOUT)) {
    tcsr = pa < TC_SLOT1 ? 1 : pa < TC_SLOT2 ? 2 : 0;
    ir |= TC_TIMEOUT;
    int_req[TC_ERROR_PIN] |= TC_ERROR_SRC;
    /* A failed bus read completes with the hard error already pending.
       Probes may dismiss the expected machine check after the next MB. */
    intr_summ = ev4_m300x_intr_summary ();
    }
}

/* Sandpiper sparse STQ mask bits disable byte lanes (manual A.6).
   Pelican's existing lane selection is also used by its OSF drivers. */
static uint32 sparse_lanes (uint32 enable)
{
uint32 lanes = 0, i;
for (i = 0; i < 4; i++)
    if (enable & (1u << i))
        lanes |= 0xffu << (8 * i);
return lanes;
}

static uint32 m300x_write_lanes (t_uint64 value, uint32 length)
{
uint32 enable = (uint32)(value >> 32) & 15;
if (length != L_QUAD)
    return M32;
if (alpha_cpu_is_m400 ())
    return sparse_lanes (enable ^ 15);
return enable ? sparse_lanes (enable) : M32;
}

/* Am79C30A microprocessor interface on D<15:8> (manual 7.8.1).
   CR selects an indirect register; the same address reads interrupt status.
   The LIU starts deactivated, with no external S-interface attached. */
#define ISDN_BASE 0x1A0240000ULL
static struct {
    uint8 command, index, init, ir, mux[4], liu[3], map[46], mmr3, dlc[11][3];
    uint8 d_tx[16], d_rx[32];
    uint8 d_tx_count, d_rx_count, d_rx_pos, dsr1, dsr2, asr;
    uint16 d_rx_length;
    double d_tx_deadline;
    uint32 d_tx_samples;
    uint8 tx[2], rx[2];
    t_bool dma_next[2];
} isdn;

static t_bool isdn_irq (void)
{
return isdn.ir && !(isdn.init & 4);
}

static uint8 isdn_mux_peer (uint8 port)
{
int32 connection;

for (connection = 2; connection >= 0; connection--) {
    uint8 ports = isdn.mux[connection];
    if ((ports >> 4) == port)
        return ports & 15;
    if ((ports & 15) == port)
        return ports >> 4;
    }
return 0;
}

static t_bool isdn_use_mpi (void)
{
return (ssr & SSR_ISDN_RUN) && (isdn.init & 3) &&
    (isdn_mux_peer (4) || isdn_mux_peer (5));
}

static uint8 isdn_mpi_bits (uint32 channel, uint8 value)
{
if (!(isdn.mux[3] & (0x10 << channel)))
    return value;
value = ((value & 0x55) << 1) | ((value & 0xaa) >> 1);
value = ((value & 0x33) << 2) | ((value & 0xcc) >> 2);
return (value << 4) | (value >> 4);
}

static t_stat isdn_activate (UNIT *uptr, uint32 microseconds)
{
double rate = m300x_cycles_to_instructions (alpha_cpu_get_profile ()->frequency_hz);
double cycles = rate * microseconds / 1000000.0;

return sim_activate (uptr, cycles >= 2147483647.0 ? 0x7fffffff : (int32)cycles);
}

static t_bool isdn_use_dma (void)
{
return (ssr & SSR_ISDN_RUN) && (isdn.init & 3) &&
    (ssr & (SSR_ISDN_RX_DMA | SSR_ISDN_TX_DMA)) &&
    !(isdn_dma_status & SIR_ISDN_DMA_ERROR);
}

static void isdn_advance_dma (uint32 direction, t_uint64 pa)
{
uint32 index = 8 + 2 * direction;
pa += 4;

ioctl_aux[index] = scc_dma_pointer (pa);
if (pa & 0xfff)
    return;
if (isdn.dma_next[direction]) {
    ioctl_aux[index] = ioctl_aux[index + 1];
    isdn.dma_next[direction] = FALSE;
    isdn_dma_status |= direction ? SIR_ISDN_RX_RELOAD : SIR_ISDN_TX_RELOAD;
    }
else
    isdn_dma_status |= SIR_ISDN_DMA_ERROR;
}

static void isdn_dma_frame (void)
{
uint32 slot, receive = 0;
uint8 silence = (isdn.map[44] & 1) ? 0xd5 : 0xff;

/* IOCTL exchanges three eight-bit ports with the codec in each frame. */
if (ssr & SSR_ISDN_TX_DMA) {
    t_uint64 pa = scc_dma_address (ioctl_aux[8]);

    if (ADDR_IS_MEM (pa + 3)) {
        ioctl_aux[0x14] = ReadPL (pa) & 0xffffff;
        isdn_advance_dma (0, pa);
        }
    else
        isdn_dma_status |= SIR_ISDN_DMA_ERROR;
    }
for (slot = 0; slot < 3; slot++) {
    uint8 peer = isdn_mux_peer (6 + slot);
    uint8 sample = silence;

    if (peer >= 6 && peer <= 8)
        sample = (uint8)(ioctl_aux[0x14] >> (8 * (peer - 6)));
    else if (peer == 3 && ((isdn.map[44] & 0x80) || (isdn.mmr3 & 4)))
        sample = (uint8)(ioctl_aux[0x14] >> (8 * slot));
    receive |= (uint32)sample << (8 * slot);
    }
ioctl_aux[0x15] = receive;
if (ssr & SSR_ISDN_RX_DMA) {
    t_uint64 pa = scc_dma_address (ioctl_aux[10]);

    if (ADDR_IS_MEM (pa + 3)) {
        WritePL (pa, receive);
        isdn_advance_dma (1, pa);
        }
    else
        isdn_dma_status |= SIR_ISDN_DMA_ERROR;
    }
}

static t_stat m300x_isdn_frame (UNIT *uptr)
{
uint32 channel;
uint8 map_input = (isdn.map[44] & 1) ? 0xd5 : 0xff;

if (isdn_use_dma ())
    isdn_dma_frame ();
if (!isdn_use_mpi ()) {
    m300x_ioctl_irq ();
    if (isdn_use_dma ())
        return isdn_activate (uptr, 125);
    return SCPE_OK;
    }

/* Model the codec's internal loopbacks at the sample boundary. The
   analog loopback is ideal, with no external audio input or filtering. */
for (channel = 0; channel < 2; channel++)
    if (isdn_mux_peer (4 + channel) == 3)
        map_input = isdn_mpi_bits (channel, isdn.tx[channel]);
for (channel = 0; channel < 2; channel++) {
    uint8 peer = isdn_mux_peer (4 + channel);
    uint8 sample = (isdn.map[44] & 1) ? 0xd5 : 0xff;

    if (peer == 4 || peer == 5)
        sample = isdn_mpi_bits (peer - 4, isdn.tx[peer - 4]);
    else if (peer == 3 && ((isdn.map[44] & 0x80) || (isdn.mmr3 & 4)))
        sample = map_input;
    isdn.rx[channel] = isdn_mpi_bits (channel, sample);
    }
if (isdn.mux[3] & 8)
    isdn.ir |= 0x10;
m300x_ioctl_irq ();
return isdn_activate (uptr, 125);
}

static void isdn_schedule (void)
{
if (isdn_use_mpi () || isdn_use_dma ())
    isdn_activate (&m300x_unit[ISDN_FRAME_UNIT], 125);
else
    sim_cancel (&m300x_unit[ISDN_FRAME_UNIT]);
m300x_ioctl_irq ();
}

static void isdn_receive_status (void)
{
uint32 threshold = 1u << ((isdn.dlc[10][0] >> 2) & 3);

isdn.dsr2 &= ~3;
isdn.ir &= ~2;
if (isdn.d_rx_count) {
    isdn.dsr2 |= 2;
    if (isdn.d_rx_count == 1)
        isdn.dsr2 |= 1;
    if (isdn.d_rx_count >= threshold && (isdn.dlc[5][0] & 2))
        isdn.ir |= 2;
    if ((isdn.dlc[9][0] & 8) || (isdn.d_rx_count == 1 && (isdn.dlc[9][0] & 4)))
        isdn.ir |= 0x40;
    }
m300x_ioctl_irq ();
}

static t_stat m300x_isdn_packet (UNIT *uptr)
{
uint32 prefix = (isdn.dlc[5][0] & 4) ? 2 : 0;
uint32 count = isdn.dlc[4][0] | ((uint32)isdn.dlc[4][1] << 8);
uint32 channel;
static const uint8 address_registers[4][2] = {{0, 1}, {0, 1}, {0, 1}, {7, 8}};

if (!(ssr & SSR_ISDN_RUN) || (isdn.init & 3) != 2)
    return SCPE_OK;
/* Advance the line by one 125 us sample per calibrated event. A fast
   CPU can reach the guest's timeout before the same wall time elapses.
   If simulation falls behind instead, catch up at the host deadline. */
if (m300x_rt && --isdn.d_tx_samples && sim_timenow_double () < isdn.d_tx_deadline)
    return isdn_activate (uptr, 125);
isdn.dsr1 |= 0x40;
isdn.dsr2 |= 0x18;
if (isdn.dlc[9][0] & 0x30)
    isdn.ir |= 0x40;
if (isdn.dlc[9][0] & 2)
    isdn.ir |= 4;
isdn.asr = 0;
if ((isdn.liu[2] & 3) && count <= isdn.d_tx_count && !isdn.d_rx_count) {
    if (prefix)
        memcpy (isdn.d_rx, isdn.dlc[2], prefix);
    memcpy (isdn.d_rx + prefix, isdn.d_tx, count);
    for (channel = 0; channel < 4; channel++) {
        uint8 bit = 1u << channel;
        uint8 mode = isdn.dlc[10][0] & 0x60;
        uint8 mask = (isdn.dlc[10][0] & 0x80) ? 0xff : 0xfd;
        uint8 index = channel == 3 ? 0 : channel;
        t_bool first, second;

        if (!(isdn.dlc[5][0] & (bit << 4)) || count + prefix < 2)
            continue;
        first = ((isdn.d_rx[0] ^ isdn.dlc[address_registers[channel][0]][index]) & mask) == 0;
        second = isdn.d_rx[1] == isdn.dlc[address_registers[channel][1]][index];
        if ((first || mode == 0x40) && (second || mode == 0x20))
            isdn.asr |= bit;
        }
    if (isdn.asr || !(isdn.dlc[5][0] & 0xf0)) {
        isdn.d_rx_pos = 0;
        isdn.d_rx_count = count + prefix;
        isdn.d_rx_length = isdn.d_rx_count;
        isdn.dsr1 |= 3;
        if ((isdn.dlc[5][0] & 8) || (isdn.dlc[9][0] & 1))
            isdn.ir |= 4;
        }
    }
isdn.d_tx_count = 0;
isdn_receive_status ();
return SCPE_OK;
}

static void isdn_reset (void)
{
sim_cancel (&m300x_unit[ISDN_FRAME_UNIT]);
sim_cancel (&m300x_unit[ISDN_DLC_UNIT]);
isdn_dma_status = 0;
memset (&isdn, 0, sizeof (isdn));
}

static uint8 *isdn_indirect (uint8 *mask)
{
    uint8 reg = isdn.command;
    *mask = 0xff;
    if (reg == 0x45 && isdn.index < 4)
        reg = 0x41 + isdn.index++;
    if (reg == 0xa5 && isdn.index < 3)
        reg = 0xa2 + isdn.index++;
    if (reg == 0x21)
        return &isdn.init;
    if (reg >= 0x41 && reg <= 0x44) {
        if (reg == 0x44)
            *mask = 0x3f;
        return &isdn.mux[reg - 0x41];
        }
    if (reg >= 0x61 && reg <= 0x6b) {
        /* X and R each contain eight coefficient pairs, followed by six
           pairs for gain and tone and the two one-byte mode registers.
           Command 6B accesses the same registers in one transaction. */
        static const uint8 offset[] = {0, 16, 32, 34, 36, 38, 40, 42, 44, 45, 46};
        unsigned int start = reg == 0x6b ? 0 : offset[reg - 0x61];
        unsigned int end = reg == 0x6b ? sizeof isdn.map : offset[reg - 0x60];
        unsigned int pos = start + isdn.index;
        if (pos >= end)
            return NULL;
        if (end - start > 1)
            isdn.index++;
        if (pos == 45)
            *mask = 0x7f;
        return &isdn.map[pos];
        }
    if (reg == 0x6c) {
        *mask = 0x7f;
        return &isdn.mmr3;
        }
    /* The address, limit and count commands transfer low byte first. */
    if (reg >= 0x81 && reg <= 0x85) {
        uint8 bytes = reg <= 0x82 ? 3 : 2;
        return isdn.index < bytes ? &isdn.dlc[reg - 0x81][isdn.index++] : NULL;
        }
    if (reg >= 0x86 && reg <= 0x87)
        return &isdn.dlc[reg - 0x81][0];
    if (reg >= 0x8c && reg <= 0x8f)
        return &isdn.dlc[7 + reg - 0x8c][0];
    if (reg >= 0xa2 && reg <= 0xa4) {
        *mask = reg == 0xa2 ? 0x0f : 0x7f;
        return &isdn.liu[reg - 0xa2];
        }
    return NULL;
}

static t_bool isdn_access (t_uint64 dense, uint32 length, t_uint64 *value, t_bool write)
{
    uint8 byte, mask, *reg;
    if (dense < ISDN_BASE || dense >= ISDN_BASE + 0x20 || (dense & 3))
        return FALSE;
    if (write && !(m300x_write_lanes (*value, length) & 0xff00))
        return TRUE;
    byte = write ? (uint8)(*value >> 8) : 0;
    if (ssr & SSR_ISDN_RUN) {
        if (dense == ISDN_BASE) {
            if (write) {
                isdn.command = byte;
                isdn.index = 0;
                }
            else {
                byte = isdn.ir;
                isdn.ir = 0;
                m300x_ioctl_irq ();
                }
            }
        else if (dense == ISDN_BASE + 4) {
            reg = isdn_indirect (&mask);
            if (reg) {
                if (write) {
                    *reg = byte & mask;
                    if (isdn.command == 0x85 && isdn.index == 2 && (isdn.init & 3) == 2) {
                        uint32 count = isdn.dlc[4][0] | ((uint32)isdn.dlc[4][1] << 8);
                        uint32 frames = count + 4;

                        /* The LIU supplies a 16 kbit/s D channel. Include the
                           frame delimiters and checksum in the transfer time. */
                        sim_cancel (&m300x_unit[ISDN_DLC_UNIT]);
                        if (m300x_rt) {
                            isdn.d_tx_samples = frames * 4;  /* two bits per 8 kHz sample */
                            isdn.d_tx_deadline = sim_timenow_double () + frames * 0.0005;
                            }
                        isdn_activate (&m300x_unit[ISDN_DLC_UNIT], m300x_rt ? 125 : frames * 500);
                        }
                    if (isdn.command == 0x21 || (isdn.command >= 0x41 && isdn.command <= 0x45))
                        isdn_schedule ();
                    }
                else
                    byte = *reg;
                }
            else if (!write && isdn.command == 0x89 && isdn.index < 2)
                byte = (uint8)(isdn.d_rx_length >> (8 * isdn.index++));
            else if (!write && isdn.command == 0x91)
                byte = isdn.asr;
            }
        else if (dense == ISDN_BASE + 0x10) {
            if (write) {
                if (isdn.d_tx_count < sizeof isdn.d_tx)
                    isdn.d_tx[isdn.d_tx_count++] = byte;
                }
            else if (isdn.d_rx_count) {
                byte = isdn.d_rx[isdn.d_rx_pos++];
                isdn.d_rx_count--;
                isdn_receive_status ();
                }
            }
        else if (dense == ISDN_BASE + 8 || dense == ISDN_BASE + 0x1c) {
            if (!write)
                byte = dense == ISDN_BASE + 8 ? isdn.dsr1 : isdn.dsr2;
            }
        else if (dense == ISDN_BASE + 0x14 || dense == ISDN_BASE + 0x18) {
            uint32 channel = (dense - ISDN_BASE - 0x14) >> 2;

            if (write)
                isdn.tx[channel] = byte;
            else
                byte = isdn.rx[channel];
            isdn.ir &= ~0x10;
            m300x_ioctl_irq ();
            }
        }
    if (!write) {
        *value = (uint32)byte << 8;
        if (length == L_QUAD)
            *value |= *value << 32;
        }
    return TRUE;
}

/* CPU-visible IOCTL DMA and staging registers (manual 7.3). The
   printer DMA pointers are present in the ASIC even on the Model 300,
   which does not use this port. */
static t_bool ioctl_buffer_access (t_uint64 pa, uint32 length, t_uint64 *value, t_bool write)
{
t_uint64 dense = dense_address (pa);
uint32 *reg, mask = M32;
uint32 index;

if (!(length == L_LONG || (length == L_QUAD && sparse_address (pa))) ||
    dense < IO_REG_BASE || dense >= IO_REG_BASE + 0x1A0 || (dense & 15))
    return FALSE;
index = (uint32)((dense - IO_REG_BASE) >> 4);
switch (index) {
    case 3: reg = &scc_tx_ptr[0]; break;
    case 4: reg = &scc_rx_ptr[0]; break;
    case 5: reg = &scc_tx_ptr[1]; break;
    case 6: reg = &scc_rx_ptr[1]; break;
    case 8: case 9: case 10: case 11:   /* ISDN DMA */
    case 12: case 13: case 14: case 15: /* IOCTL data buffers */
        reg = &ioctl_aux[index];
        break;
    case 0x14: case 0x15:               /* ISDN shift data */
        reg = &ioctl_aux[index];
        mask = 0xFFFFFF;
        break;
    case 0x18: case 0x19:               /* SCC slot decoding */
        reg = &ioctl_aux[index];
        mask = 0x3FF;
        break;
    default: return FALSE;
    }
if (write) {
    mask &= m300x_write_lanes (*value, length);
    *reg = (*reg & ~mask) | ((uint32)*value & mask);
    if ((index == 9 || index == 11) && mask)
        isdn.dma_next[(index - 9) / 2] = TRUE;
    }
else {
    *value = *reg;
    if (length == L_QUAD)
        *value |= *value << 32;
    }
return TRUE;
}

static t_bool m300x_read_bus (t_uint64 pa, t_uint64 *value, uint32 length)
{
t_uint64 dense = dense_address (pa);
uint32 lance;

if (m300x_sfb_access (pa, length, value, FALSE))
    return TRUE;
if ((length == L_LONG || length == L_QUAD) && m300x_lance_read (dense, &lance)) {
    uint32 high = lance;
    /* A dense LDQ reads two adjacent longwords. Sparse LDQ presents one
       TURBOchannel longword in both halves (Programmer's Manual, A.5). */
    if (length == L_LONG) {
        *value = lance;
        return TRUE;
        }
    if (sparse_address (pa) || m300x_lance_read (dense + 4, &high)) {
        *value = lance | ((t_uint64)high << 32);
        return TRUE;
        }
    }

if ((length == L_LONG || (length == L_QUAD && sparse_address (pa))) &&
    isdn_access (dense, length, value, FALSE))
    return TRUE;
if (rtc_access (pa, length, value, FALSE))
    return TRUE;
if (length == L_QUAD && sparse_address (pa)) {
    uint32 data = 0;
    t_bool handled = TRUE;
    switch (dense) {
        case IO_SSR: data = ssr; break;
        case IO_SIR: data = SIR_SERIAL | m300x_io_status (); break;
        case IO_IMR: data = imr; break;
        default: handled = scc_access (dense, &data, FALSE) ||
            m300x_tcds_access_q (dense, &data, M32, FALSE); break;
        }
    if (handled) {
        *value = data | ((t_uint64)data << 32);
        return TRUE;
        }
    }
if (ioctl_buffer_access (pa, length, value, FALSE))
    return TRUE;
if (length == L_LONG) {
    uint32 data = 0;
    pa = dense;
    if (pa >= IO_FEPROM && pa < IO_FEPROM + M300X_FLASH_SIZE && !(pa & 3)) {
        *value = m300x_read_feprom ((uint32)(pa - IO_FEPROM));
        return TRUE;
        }
    if (scc_access (pa, &data, FALSE) || m300x_tcds_access (pa, &data, FALSE)) {
        *value = data;
        return TRUE;
        }
    switch (pa) {
        case IO_SSR:  *value = ssr; return TRUE;
        case IO_SIR:  *value = SIR_SERIAL | m300x_io_status (); return TRUE;
        case IO_IMR:  *value = imr; return TRUE;
        case TC_IR:
            *value = ir | (m300x_tcds_irq () ? 8 : 0) |
                ((m300x_io_status () & imr) ? TC_IR_IOCTL : 0);
            return TRUE;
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

static t_bool m300x_write_bus (t_uint64 pa, t_uint64 value, uint32 length)
{
t_uint64 dense = dense_address (pa);

/* On this board an external I/O write breaks the CPU's load-locked
   reservation, even when the addressed TURBOchannel register is unused. */
if (pa >= TC_SLOT0 && pa < 0x200000000ULL)
    lock_flag = 0;

if (m300x_sfb_access (pa, length, &value, TRUE))
    return TRUE;
if (length == L_LONG || (length == L_QUAD && sparse_address (pa))) {
    uint32 lanes = m300x_write_lanes (value, length);
    if (isdn_access (dense, length, &value, TRUE))
        return TRUE;
    if (m300x_lance_write (dense, (uint32)value, lanes))
        return TRUE;
    }

if (rtc_access (pa, length, &value, TRUE))
    return TRUE;
if (length == L_QUAD && sparse_address (pa)) {
    uint32 data = (uint32)value;
    uint32 lanes = m300x_write_lanes (value, length);
    if ((dense & ~15ULL) == SCC0 || (dense & ~15ULL) == SCC1)
        return !(lanes & 0xff00) || scc_access (dense, &data, TRUE);
    if (dense == IO_SSR || dense == IO_SIR || dense == IO_IMR) {
        uint32 saved = dense == IO_SSR ? ssr : dense == IO_IMR ? imr : M32;
        value = (data & lanes) | (saved & ~lanes);
        length = L_LONG;
        }
    else {
        /* TCDS sparse register stores use a set bit per selected byte.
           A zero mask is the full-longword form (EK-D3SYS-PM, appendix A). */
        uint32 enable = (uint32)(value >> 32) & 15;
        if (m300x_tcds_access_q (dense, &data, enable ? sparse_lanes (enable) : M32, TRUE))
            return TRUE;
        }
    }
if (ioctl_buffer_access (pa, length, &value, TRUE))
    return TRUE;
if (length == L_LONG) {
    uint32 data = (uint32)value;
    pa = dense;
    if (scc_access (pa, &data, TRUE) || m300x_tcds_access (pa, &data, TRUE))
        return TRUE;
    switch (pa) {
        case IO_SSR:
            if ((ssr & SSR_SCC_RUN) && !(data & SSR_SCC_RUN)) {
                uint32 k;
                memset (scc, 0, sizeof (scc));
                for (k = 6; k < 10; k++)
                    sim_cancel (&m300x_unit[k]);
                sim_cancel (&m300x_unit[SCC_WORKSTATION_RX_UNIT]);
                sim_cancel (&m300x_unit[SCC_WORKSTATION_RX_UNIT + 1]);
                }
            if ((ssr & SSR_ISDN_RUN) && !(data & SSR_ISDN_RUN))
                isdn_reset ();
            ssr = data & SSR_WRITABLE;
            m300x_lance_control (ssr);
            isdn_schedule ();
            scc_tx_schedule ();
            scc_rx_schedule ();
            return TRUE;
        case IO_SIR:
            m300x_lance_ack (data);
            scc_dma_status &= data;
            isdn_dma_status &= data;
            isdn_schedule ();
            scc_tx_schedule ();
            scc_rx_schedule ();
            return TRUE;
        case IO_IMR:
            imr = data;
            m300x_ioctl_irq ();
            return TRUE;
        case TC_IR:
            ir &= ~(value & TC_TIMEOUT);
            if (!(ir & TC_TIMEOUT)) {
                int_req[TC_ERROR_PIN] &= ~TC_ERROR_SRC;
                intr_summ = ev4_m300x_intr_summary ();
                }
            return TRUE;
        case TC_LED:
            led = (value >> 16) & 0xFF;
            return TRUE;
        }
    }
m300x_option_timeout (pa);
return FALSE;
}

static void m300x_reset_io (void);

static t_stat m400_tc_reset_done (UNIT *uptr)
{
return SCPE_OK;
}

static uint32 m400_requests (void)
{
return m400_hx_request () | (m300x_tcds_irq () ? 0x40 : 0) | ((m300x_io_status () & imr) ? 0x80 : 0) |
    (sim_is_active (&m300x_unit[M400_TC_RESET_UNIT]) ? M400_TC_RESET_ACTIVE : 0);
}

/* Dense quadwords address two consecutive longwords (manual table 75).
   On the 300X the Dallas registers also support these paired accesses.
   Sparse loads still sample a single register, including read-to-clear C. */
static t_bool m300x_split_quad (t_uint64 pa, uint32 length)
{
return length == L_QUAD && !sparse_address (pa) &&
    (alpha_cpu_is_m400 () || (pa >= RTC_BASE && pa < NVR_BASE + sizeof (nvr) * 4));
}

t_bool m300x_read_io (t_uint64 pa, t_uint64 *value, uint32 length)
{
if (m300x_split_quad (pa, length)) {
    t_uint64 low = 0, high = 0;
    t_bool lo_ok = m300x_read_io (pa, &low, L_LONG);
    t_bool hi_ok = m300x_read_io (pa + 4, &high, L_LONG);
    *value = (uint32)low | (high << 32);
    return lo_ok || hi_ok;
    }
if (alpha_cpu_is_m400 () && m400_tc_access (pa, length, value, FALSE, m400_requests ()))
    return TRUE;
if (alpha_cpu_is_m400 () && m400_hx_access (pa, length, value, FALSE))
    return TRUE;
if (alpha_cpu_is_m400 () && !m400_peripheral_address (&pa)) {
    m400_option_timeout (pa);
    return FALSE;
    }
return m300x_read_bus (pa, value, length);
}

t_bool m300x_write_io (t_uint64 pa, t_uint64 value, uint32 length)
{
if (alpha_cpu_is_m400 () && dense_address (pa) == 0x1c2a00000ULL) {
    UNIT *reset = &m300x_unit[M400_TC_RESET_UNIT];

    /* TCRESET resets the slots and retains the TURBOchannel ASIC's setup,
       interrupt state and scatter/gather mappings (manual 3.3.9). */
    m300x_reset_io ();
    m300x_tcds_reset_controller ();
    sim_cancel (reset);
    if (m300x_rt)
        sim_activate_after (reset, 250000);
    else
        sim_activate (reset, alpha_cpu_get_profile ()->frequency_hz / 4);
    return TRUE;
    }
if (m300x_split_quad (pa, length)) {
    t_bool lo_ok = m300x_write_io (pa, (uint32)value, L_LONG);
    t_bool hi_ok = m300x_write_io (pa + 4, value >> 32, L_LONG);
    return lo_ok || hi_ok;
    }
if (alpha_cpu_is_m400 () && m400_tc_access (pa, length, &value, TRUE, 0))
    return TRUE;
if (alpha_cpu_is_m400 () && m400_hx_access (pa, length, &value, TRUE)) {
    lock_flag = 0;
    return TRUE;
    }
if (alpha_cpu_is_m400 () && !m400_peripheral_address (&pa)) {
    m400_option_timeout (pa);
    return FALSE;
    }
return m300x_write_bus (pa, value, length);
}

void m300x_lance_dma_error (void)
{
ssr &= ~(1u << 16);
}

static void m300x_reset_io (void)
{
uint32 i;

imr = ssr = 0;
isdn_reset ();
m300x_lance_reset ();
memset (scc, 0, sizeof (scc));
for (i = 6; i < 10; i++)
    sim_cancel (&m300x_unit[i]);
sim_cancel (&m300x_unit[SCC_WORKSTATION_RX_UNIT]);
sim_cancel (&m300x_unit[SCC_WORKSTATION_RX_UNIT + 1]);
memset (scc_tx_ptr, 0, sizeof (scc_tx_ptr));
memset (scc_rx_ptr, 0, sizeof (scc_rx_ptr));
scc_dma_status = 0;
sim_cancel (&m300x_unit[10]);
lk_dev.reset (&lk_dev);
vs_dev.reset (&vs_dev);
m300x_sfb_reset (&m300x_unit[4], &m300x_unit[5]);
memset (ioctl_aux, 0, sizeof (ioctl_aux));
sim_cancel (&m300x_unit[1]);
sim_cancel (&m300x_unit[2]);
m300x_ioctl_irq ();
}

static t_stat m300x_reset (DEVICE *dptr)
{
sim_set_uname (&m300x_unit[3], "M300X-NVR");
ir = tcsr = led = 0;
m400_reset ();
int_req[TC_ERROR_PIN] &= ~TC_ERROR_SRC;
m300x_reset_io ();
sim_cancel (&m300x_unit[M400_TC_RESET_UNIT]);
sim_cancel (&m300x_unit[0]);
m300x_rt = (getenv ("ALPHA_M300X_FIXED") == NULL);   /* guest time follows host time, as on the Mikasa */
/* The calibrated RTC and recurring input polls can service their normal
   deadlines after the host CPU sleeps. Fixed instruction timing stays
   independent of the host. */
if (m300x_rt) {
    m300x_unit[0].flags |= UNIT_IDLE;
    m300x_unit[2].flags |= UNIT_IDLE;
    m300x_unit[4].flags |= UNIT_IDLE;
    m300x_unit[5].flags |= UNIT_IDLE;
    }
else {
    m300x_unit[0].flags &= ~UNIT_IDLE;
    m300x_unit[2].flags &= ~UNIT_IDLE;
    m300x_unit[4].flags &= ~UNIT_IDLE;
    m300x_unit[5].flags &= ~UNIT_IDLE;
    }

m300x_pcc_step = 0;
m300x_sfb_clock (1.0);
alpha_pcc_update_add ();
m300x_ioctl_irq ();
rtc[RTC_CSRB] &= ~(RTC_PF | RTC_AF | RTC_UF | RTC_SQWE);
rtc[RTC_CSRC] = 0;
rtc_update_irq ();
return SCPE_OK;
}

/* The console update carries alternate SYS images for P2 and P3. The
   300X SROM hands off after copying the P3 SYS and I/O ROM bodies into RAM.
   Keep both headers for firmware reads through the flash aperture. */
#define M300X_SYS_LOAD   0x4000
#define M300X_IO_LOAD    (M300X_SYS_LOAD + M300X_FLASH_SIZE)

static struct {
    uint32 descriptor;
    const char *module, *object;
    uint8 width;
    uint8 *bytes;
    uint32 size;
} flash[] = {
    { M300X_SYS_ROM, "PELI_SYS", "SYSTEM_ROM  ", 1, NULL, 0 },
    { M300X_IO_ROM, "PELI_IO ", "IO_ROM      ", 4, NULL, 0 }
};

static UNIT m300x_unit[] = {
    { UDATA (&m300x_rtc_svc, UNIT_ATTABLE | UNIT_RO, 0) },
    { UDATA (&m300x_scc_tx_svc, 0, 0) },
    { UDATA (&m300x_scc_rx_svc, 0, 0) },
    { UDATA (NULL, UNIT_ATTABLE | UNIT_ROABLE, 0) },
    { UDATA (&m300x_sfb_vblank, 0, 0) },
    { UDATA (&m300x_display_service, 0, 0) },
    { UDATA (&m300x_scc_txint_svc, 0, 0) },     /* uranus-2.0cache: TxIP timers, SCC0 B/A, SCC1 B/A */
    { UDATA (&m300x_scc_txint_svc, 0, 0) },
    { UDATA (&m300x_scc_txint_svc, 0, 0) },
    { UDATA (&m300x_scc_txint_svc, 0, 0) },
    { UDATA (&m300x_scc_tx_svc, 0, 0) }, /* SCC1-B printer DMA */
    { UDATA (&m300x_scc_workstation_rx_svc, 0, 0) }, /* Mouse RX */
    { UDATA (&m300x_scc_workstation_rx_svc, 0, 0) }, /* Keyboard RX */
    { UDATA (&m300x_isdn_frame, 0, 0) },
    { UDATA (&m400_tc_reset_done, 0, 0) },
    { UDATA (&m300x_isdn_packet, 0, 0) }
    };

static uint8 m300x_rom_byte (uint32 descriptor, uint32 offset)
{
size_t i;
for (i = 0; i < sizeof (flash) / sizeof (flash[0]); i++) {
    if (flash[i].descriptor == descriptor && offset < flash[i].size)
        return flash[i].bytes[offset];
    }
return 0xFF;
}

static uint32 m300x_le32 (const uint8 *p)
{
return p[0] | ((uint32)p[1] << 8) | ((uint32)p[2] << 16) | ((uint32)p[3] << 24);
}

/* 64 Dallas register bytes followed by a little-endian 64-bit host
   timestamp. Advance the saved guest calendar for time spent powered off. */
#define RTC_IMAGE_BYTES (sizeof (rtc) + sizeof (nvr) + 8)

static t_stat m300x_rtc_attach (UNIT *uptr)
{
uint8 image[RTC_IMAGE_BYTES];
t_offset size = sim_fsize_ex (uptr->fileref);
time_t now = time (NULL);
t_uint64 saved = 0;
size_t i;

if (size != 0 && size != sizeof (image))
    return SCPE_FMT;
if (size == 0) {
    memset (rtc, 0, sizeof (rtc));
    m300x_init_nvram ();
    rtc[RTC_CSRA] = 0x26;
    rtc[RTC_CSRB] = RTC_24H;
    rtc[RTC_CSRD] = 0x80;
    rtc_initialized = FALSE;
    }
else {
    if (fread (image, 1, sizeof (image), uptr->fileref) != sizeof (image))
        return SCPE_IOERR;
    memcpy (rtc, image, sizeof (rtc));
    memcpy (nvr, image + sizeof (rtc), sizeof (nvr));
    nvr_initialized = TRUE;
    for (i = 0; i < 8; ++i)
        saved |= (t_uint64)image[sizeof (rtc) + sizeof (nvr) + i] << (8 * i);
    rtc_initialized = TRUE;
    if (saved && now > 0 && (t_uint64)now > saved &&
        !(rtc[RTC_CSRB] & RTC_SET) && (rtc[RTC_CSRA] & 0x70) == 0x20)
        rtc_advance_calendar ((t_uint64)now - saved);
    }
rtc_start (TRUE);
rtc_update_irq ();
return SCPE_OK;
}

static t_stat m300x_rtc_save (UNIT *uptr)
{
uint8 image[RTC_IMAGE_BYTES];
time_t now = time (NULL);
t_uint64 stamp = now > 0 ? (t_uint64)now : 0;
size_t i;

memcpy (image, rtc, sizeof (rtc));
/* Power off deasserts the interrupt enables and clears the latch. */
image[RTC_CSRB] &= ~(RTC_PF | RTC_AF | RTC_UF | RTC_SQWE);
image[RTC_CSRC] = 0;
memcpy (image + sizeof (rtc), nvr, sizeof (nvr));
for (i = 0; i < 8; ++i)
    image[sizeof (rtc) + sizeof (nvr) + i] = (uint8)(stamp >> (8 * i));
if (sim_fseeko (uptr->fileref, 0, SEEK_SET) ||
    fwrite (image, 1, sizeof (image), uptr->fileref) != sizeof (image) ||
    fflush (uptr->fileref))
    return sim_messagef (SCPE_IOERR, "M300X: cannot save RTC/NVRAM to %s\n", uptr->filename);
return SCPE_OK;
}

static t_stat m300x_detach (UNIT *uptr)
{
size_t i;
t_stat status;
if (uptr == &m300x_unit[3]) {
    if ((uptr->flags & (UNIT_ATT | UNIT_RO)) == UNIT_ATT) {
        status = m300x_rtc_save (uptr);
        if (status != SCPE_OK)
            return status;
        }
    return detach_unit (uptr);
    }
status = detach_unit (uptr);
if (status == SCPE_OK) {
    for (i = 0; i < sizeof (flash) / sizeof (flash[0]); i++) {
        free (flash[i].bytes);
        flash[i].bytes = NULL;
        flash[i].size = 0;
        }
    }
return status;
}

static t_bool flash_is_m400;

static t_stat m300x_read_update (FILE *file)
{
uint8 header[64];
t_offset pos, end = sim_fsize_ex (file);
size_t i;

flash_is_m400 = alpha_cpu_is_m400 ();
flash[0].module = flash_is_m400 ? "SAND_SYS" : "PELI_SYS";
flash[1].module = flash_is_m400 ? "SAND_IO " : "PELI_IO ";

/* Each object in the BTP update starts on a 512-byte block. The length at
   offset 44 includes the metadata word at offset 60, but not the header. */
for (pos = 0; pos <= end - (t_offset)sizeof (header); pos += 512) {
    if (sim_fseeko (file, pos, SEEK_SET) || fread (header, 1, sizeof (header), file) != sizeof (header))
        return SCPE_IOERR;
    if (memcmp (header + 1, "\004\020\001\125\000\252\377", 7) ||
        memcmp (header + 8, "V7.0    DEC     ", 16) || memcmp (header + 32, "ALPH", 4))
        continue;
    for (i = 0; i < sizeof (flash) / sizeof (flash[0]); i++) {
        uint32 length;
        if (header[0] != flash[i].width || m300x_le32 (header + 40) != flash[i].descriptor ||
            memcmp (header + 24, flash[i].module, 8) || memcmp (header + 48, flash[i].object, 12))
            continue;
        length = m300x_le32 (header + 44);
        if (flash[i].bytes || length <= 4 || (length & 3) || length > M300X_FLASH_SIZE - 60 ||
            length > end - pos - 60)
            return SCPE_FMT;
        flash[i].bytes = (uint8 *)malloc (60 + length);
        if (flash[i].bytes == NULL)
            return SCPE_MEM;
        memcpy (flash[i].bytes, header, sizeof (header));
        if (fread (flash[i].bytes + sizeof (header), 1, length - 4, file) != length - 4)
            return SCPE_IOERR;
        flash[i].size = 60 + length;
        break;
        }
    }
return (flash[0].size && flash[1].size) ? SCPE_OK : SCPE_FMT;
}

static t_stat m300x_attach (UNIT *uptr, CONST char *path)
{
t_stat status = attach_unit (uptr, path);
if (status != SCPE_OK)
    return status;
if (uptr == &m300x_unit[3]) {
    status = m300x_rtc_attach (uptr);
    if (status != SCPE_OK) {
        detach_unit (uptr);
        return sim_messagef (status, "M300X: cannot load RTC/NVRAM from %s\n", path);
        }
    return SCPE_OK;
    }
status = m300x_read_update (uptr->fileref);
if (status != SCPE_OK) {
    m300x_detach (uptr);
    return sim_messagef (status, "M300X: cannot load DEC 3000 Model %s V7.0 firmware update %s\n", alpha_cpu_is_m400 () ? "400" : "300", path);
    }
return SCPE_OK;
}

t_stat m300x_boot_firmware (void)
{
extern t_uint64 PC, R[32];
extern t_uint64 ev5_paltemp[PALTEMP_SIZE];
extern uint32 pc_align;
uint32 i, offset;

if (!(m300x_unit[0].flags & UNIT_ATT) || flash_is_m400 != alpha_cpu_is_m400 ())
    return sim_messagef (SCPE_UNATT, "M300X: attach %s before BOOT CPU\n",
        alpha_cpu_is_m400 () ? "m400_v7_0.btp" : "m300_v7_0.btp");
for (i = 0; i < 2; i++) {
    uint32 base = i == 0 ? M300X_SYS_LOAD : M300X_IO_LOAD;
    for (offset = 64; offset < flash[i].size; offset += 4)
        WritePL (base + offset - 64, m300x_le32 (flash[i].bytes + offset));
    }
if (!nvr_initialized)
    m300x_init_nvram ();
if (alpha_cpu_is_m400 ())
    m400_configure_memory ();
R[20] = MEMSIZE >> 20;
/* Pelican's SROM leaves the CPU MHz in PALTEMP18<15:0> and the
   platform subtype in <31:24>. Sandpiper uses 1 and the 300X uses 2. */
ev5_paltemp[18] = ((alpha_cpu_is_m400 () ? 1u : 2u) << 24) | (alpha_cpu_get_profile ()->frequency_hz / 1000000u);
pc_align = 0;
PC = M300X_SYS_LOAD;
return SCPE_OK;
}

static REG m300x_reg[] = {
    { BRDATA (NVR, nvr, 16, 8, sizeof (nvr)) },
    { BRDATA (RTC, rtc, 16, 8, sizeof (rtc)), REG_RO },
    { HRDATA (SSR, ssr, 32), REG_RO },
    { HRDATA (IR, ir, 32), REG_RO },
    { HRDATA (TCSR, tcsr, 5), REG_RO },
    { HRDATA (LED, led, 8), REG_RO },
    { NULL }
    };

static MTAB m300x_mod[] = {
    { MTAB_XTD | MTAB_VDV | MTAB_VALR, 0, "RTC", "RTC",
      m300x_set_rtc, m300x_show_rtc, NULL, "Initialize a new clock with LOCAL (BCD), UTC (binary) or OSF (binary UTC since 1952)" },
    { MTAB_XTD | MTAB_VDV, 1, NULL, "DISPLAY", m300x_set_display, NULL, NULL, "open the workstation display window" },
    { MTAB_XTD | MTAB_VDV, 0, NULL, "NODISPLAY", m300x_set_display, NULL, NULL, "close the workstation display window" },
    { MTAB_XTD | MTAB_VDV | MTAB_VALR | MTAB_NC, 1, NULL, "HXROM", m400_set_hxrom, NULL, NULL,
      "load the packed PMAGB-BA option ROM for a Model 400" },
    { MTAB_XTD | MTAB_VDV, 0, NULL, "NOHXROM", m400_set_hxrom, NULL, NULL, "remove the Model 400 graphics option" },
    { 0 }
    };

DEVICE m300x_dev = {
    .name = "M300X", .units = m300x_unit, .numunits = sizeof (m300x_unit) / sizeof (m300x_unit[0]),
    .modifiers = m300x_mod,
    .registers = m300x_reg, .aradix = 16,
    .awidth = 34, .aincr = 1, .dradix = 16, .dwidth = 32,
    .reset = m300x_reset, .attach = m300x_attach, .detach = m300x_detach
    };
