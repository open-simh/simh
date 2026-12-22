/* alpha_es40.c - AlphaServer ES40 firmware bootstrap and platform I/O

   Copyright (c) 2026, MIAI-MUSIF
   See LICENSE.txt for license terms.
*/

#include "alpha_defs.h"
#include "alpha_wss.h"
#include "alpha_tga.h"
#if defined (HAVE_ZLIB)
#include <zlib.h>
#endif

#define ES40_ROM_MEMORY (2u * 1024 * 1024)
#define ES40_PA_MASK    0xFFFFFFFFFFFULL
#define ES40_CCHIP_MISC 0x801A0000080ULL
#define ES40_CCHIP_DIM0 0x801A0000200ULL
#define ES40_CCHIP_DIR0 0x801A0000280ULL
#define ES40_CCHIP_DRIR 0x801A0000300ULL
#define ES40_ISA_IRQ    (1ULL << 55)
#define ES40_CCHIP_CSC  0x801A0000000ULL
#define ES40_DCHIP_DSC  0x801B0000800ULL
#define ES40_DCHIP_STR  0x801B0000840ULL
#define ES40_DCHIP_DREV 0x801B0000880ULL
#define ES40_DCHIP_DSC2 0x801B00008C0ULL
#define ES40_DCHIP_LANES 0x0101010101010101ULL
#define ES40_DCHIP_BC   3u                             /* Eight Dchips, two memory buses */
#define ES40_CCHIP_AAR0 0x801A0000100ULL
#define ES40_TIG_HALT   0x801300005C0ULL
#define ES40_TIG_SMIR   0x80130000040ULL
#define ES40_TIG_CLR_PWR 0x80130000480ULL
#define ES40_DPR_BASE   0x80110000000ULL
#define ES40_DPR_SHIFT  6
#define ES40_DPR_SIZE   0x4000
#define ES40_DPR_I2C_STATUS 0xAF
#define ES40_DPR_TIG_DONE  0xDA
#define ES40_DPR_BCACHE_MB 0x3400
#define ES40_DPR_FLASH_SROM 0x3401
#define ES40_FLASH_BASE 0x80100000000ULL
#define ES40_FLASH_SIZE (2u * 1024 * 1024)
#define ES40_FLASH_SHIFT 6
#define ES40_SECTOR_SIZE 0x10000u
#define ES40_ENV_BASE   0xF0000u                       /* Clipper SRM environment sector */
#define ES40_NV_HEADER  "ES40-NV1"
#define ES40_RMC_LENGTH 0xF9
#define ES40_RMC_QUAL_LO 0xFA
#define ES40_RMC_QUAL_HI 0xFB
#define ES40_RMC_STATUS 0xFC
#define ES40_RMC_REPLY  0xFD
#define ES40_RMC_CMD    0xFE
#define ES40_RMC_ID     0xFF
#define ES40_RMC_BUFFER 0x3500
#define ES40_RMC_EEPROM 1
#define ES40_RMC_BAUD   2
#define ES40_RMC_BAUD_CODE 0xD9
#define ES40_RMC_DISPLAY 3
#define ES40_OCP_WIDTH  16
#define ES40_PCHIP0     0x80180000000ULL
#define ES40_PCHIP1     0x80380000000ULL
#define ES40_PCI0_CFG   0x801FE000000ULL
#define ES40_PCI1_CFG   0x803FE000000ULL
#define ES40_PCI0_IACK  0x801F8000000ULL
#define ES40_ISA_IO     0x801FC000000ULL
#define ES40_PCI1_IO    0x803FC000000ULL
#define ES40_PCI0_MEM   0x80000000000ULL
#define ES40_TGA_SLOT   3
#define ES40_TGA_IRQ    16
#define ES40_PCI1_MEM   0x80200000000ULL
#define ES40_PCI_CFG_SIZE 0x1000000
#define ES40_ALI_SLOT   7
#define ES40_SCSI_SLOT  3
#define ES40_SCSI_IRQ   (1ULL << 32)
#define ES40_TULIP_SLOT 4
#define ES40_TULIP_IRQ  36
#define ES40_PERROR_NDS (1ULL << 8)
#define ES40_PERROR_BITS 0xDFFULL
#define ES40_FDC        (ES40_ISA_IO + 0x3F0)
#define ES40_COM2       (ES40_ISA_IO + 0x2F8)
#define ES40_COM1       0x801FC0003F8ULL
#define ES40_CMOS_INDEX 0x801FC000070ULL
#define ES40_CMOS_DATA  0x801FC000071ULL
#define ES40_UART_DLAB      0x80
#define ES40_UART_LOOPBACK  0x10
#define ES40_UART_OUT2      0x08
#define ES40_UART_IRQ3      0x08
#define ES40_UART_IRQ4      0x10
#define ES40_UART_TX_EMPTY  0x60
#define ES40_MISC_REV   (8ULL << 32)
#define ES40_MISC_ABT   (1ULL << 20)
#define ES40_MISC_ABW   (1ULL << 16)
#define ES40_MISC_ACL   (1ULL << 24)
#define ES40_MISC_ITINTR (1ULL << 4)
#define ES40_MISC_IPINTR (1ULL << 8)
#define ES40_MISC_IPREQ  (1ULL << 12)
#define ES40_RTC_A      0x0A
#define ES40_RTC_B      0x0B
#define ES40_RTC_C      0x0C
#define ES40_RTC_D      0x0D
#define ES40_RTC_SET    0x80
#define ES40_RTC_BINARY 0x04
#define ES40_RTC_24HR   0x02
#define ES40_RTC_SQWE   0x08
#define ES40_RTC_PIE    0x40
#define ES40_RTC_PF     0x40
#define ES40_RTC_AF     0x20
#define ES40_RTC_UF     0x10

extern t_uint64 PC, R[32], *M;
extern uint32 pc_align;
extern UNIT cpu_unit;

static char es40_rom_path[CBUFSIZE];
static uint8 *es40_flash_image;
static FILE *es40_flash_file;
static FILE *es40_nv_file;
static char es40_nv_path[CBUFSIZE];
static uint8 es40_env[ES40_SECTOR_SIZE];
static t_bool es40_env_initialized;
static enum {
    FLASH_ARRAY, FLASH_UNLOCK_1, FLASH_UNLOCK_2, FLASH_AUTOSELECT,
    FLASH_PROGRAM, FLASH_ERASE_1, FLASH_ERASE_2, FLASH_ERASE_CONFIRM
    } es40_flash_mode;
static t_uint64 es40_misc_arbitration;
static t_bool es40_interval_pending;
static t_bool es40_ipi_pending;
static t_uint64 es40_dim0;
static t_uint64 es40_aar0;
static t_uint64 es40_str;
static uint8 es40_tig_halt;
static t_bool es40_halt_switch;
static uint8 es40_pci_reset;
static uint8 es40_dpr[ES40_DPR_SIZE];
/* Only EEPROM windows have backing data. All other DPR bytes reset to zero. */
static uint8 es40_fru[ES40_DPR_SIZE];
static char es40_ocp[ES40_OCP_WIDTH + 1];
static t_uint64 es40_pchip_windows[2][12];
static t_uint64 es40_pchip_error_mask[2];
static t_uint64 es40_pchip_error[2];
static t_uint64 es40_pchip_ctl[2];
static t_bool es40_scsi_pending;
static t_bool es40_tulip_pending;
static t_bool es40_de500;
static uint16 es40_ali_command;
static uint8 es40_cmos[128] = { [ES40_RTC_A] = 0x26, [ES40_RTC_B] = ES40_RTC_24HR };
static uint8 es40_cmos_selector;
static t_bool es40_rtc_osf;
static time_t es40_rtc_offset, es40_rtc_last_second;
static t_uint64 es40_rtc_last_period;
static double es40_rtc_deadline;
static const uint8 es40_rtc_calendar[] = { 0, 2, 4, 6, 7, 8, 9 };
typedef struct {
    uint8 rbr, dll, dlm, ier, lcr, mcr, scr;
    t_bool rx_ready, overrun, tx_pending, irq_level;
    } ES40_UART;
static ES40_UART es40_com1, es40_com2;
typedef struct {
    uint8 mask, request, in_service, vector, init_step;
    t_bool single, icw4, auto_eoi, read_isr;
    } ES40_PIC;
static ES40_PIC es40_pic[2];
static uint8 es40_wss_irq;
static uint16 es40_kbc_level;
static t_bool es40_fdc_level;
static t_bool es40_tga;
static t_bool es40_tga_dma_pa (uint32 addr, t_uint64 *pa);

void es40_kbc_irq (uint32 irq, t_bool asserted)
{
uint16 bit = 1u << irq;

if (asserted && !(es40_kbc_level & bit))
    es40_pic[irq >> 3].request |= 1u << (irq & 7);
if (asserted)
    es40_kbc_level |= bit;
else
    es40_kbc_level &= ~bit;
}

void es40_fdc_irq (t_bool asserted)
{
/* IRQ6 is edge triggered. INTA consumes the edge even if the driver
   sends EOI before issuing SENSE INTERRUPT STATUS to the floppy. */
if (asserted && !es40_fdc_level)
    es40_pic[0].request |= 1u << 6;
else if (!asserted)
    es40_pic[0].request &= ~(1u << 6);
es40_fdc_level = asserted;
}

static t_stat es40_pit_service (UNIT *uptr);
static double es40_pit_time;
static t_stat es40_rtc_service (UNIT *uptr);
static t_stat es40_console_service (UNIT *uptr);
static UNIT es40_units[] = {
    { UDATA (es40_rtc_service, UNIT_IDLE, 0) },
    { UDATA (es40_console_service, UNIT_IDLE, 0) },
    { UDATA (tga_service, 0, 0) },
    { UDATA (es40_pit_service, 0, 0) }
    };

/* Update the 8254 on port accesses so that software can time a one-shot
   on channel 2 even before enabling RTC interrupts. Only OUT0 needs an
   asynchronous event. Preserve fractional input clocks between reads. */
#define ES40_PIT_HZ 1193182.0
static void es40_pit_update (void)
{
double now = sim_timer_running_time ();
double elapsed = now - es40_pit_time;
uint32 ticks;

if (elapsed < 0 || elapsed > 3600.0) {
    es40_pit_time = now;
    return;
    }
ticks = (uint32)(elapsed * ES40_PIT_HZ);
if (ticks) {
    es40_pit_time += ticks / ES40_PIT_HZ;
    if (alpha_pit_advance (ticks))
        es40_pic[0].request |= 1;
    }
}

static t_stat es40_pit_schedule (void)
{
uint32 ticks = alpha_pit_irq_ticks ();

return ticks ? sim_activate_after_d (&es40_units[3], ticks * 1000000.0 / ES40_PIT_HZ) : SCPE_OK;
}

static t_stat es40_pit_service (UNIT *uptr)
{
if (cpu_model != ALPHA_PLATFORM_ES40)
    return SCPE_OK;
es40_pit_update ();
return es40_pit_schedule ();
}

static uint8 es40_pic_pending (const ES40_PIC *pic);

static uint8 es40_pic_requests (const ES40_PIC *pic)
{
uint8 requests = pic->request;

if (pic == &es40_pic[0] && (es40_pci_reset & 0x20))
    requests &= ~(1u << 6);
if (es40_wss_irq && ((es40_wss_irq >> 3) == (pic == &es40_pic[1])))
    requests |= 1u << (es40_wss_irq & 7);
if (pic == &es40_pic[0] && es40_pic_pending (&es40_pic[1]))
    requests |= 1u << 2;
return requests;
}

static uint8 es40_pic_pending (const ES40_PIC *pic)
{
uint8 pending = es40_pic_requests (pic) & ~pic->mask;

if (pic->in_service) {
    uint8 priority = pic->in_service & -pic->in_service;

    pending &= priority - 1;
    }
return pending;
}

void es40_wss_set_irq (uint32 irq, t_bool asserted)
{
es40_wss_irq = asserted && irq < 16 ? (uint8)irq : 0;
}

static t_uint64 es40_device_requests (void)
{
return (es40_pic_pending (&es40_pic[0]) ? ES40_ISA_IRQ : 0) |
    (es40_tga && tga_irq () ? 1ULL << ES40_TGA_IRQ : 0) |
    (es40_scsi_pending ? ES40_SCSI_IRQ : 0) |
    (es40_tulip_pending ? 1ULL << ES40_TULIP_IRQ : 0);
}

static uint32 es40_rtc_rate (void)
{
uint32 rate = es40_cmos[ES40_RTC_A] & 15;

if (!rate || (es40_cmos[ES40_RTC_A] & 0x70) != 0x20)
    return 0;
return 32768u >> ((rate < 3 ? rate + 7 : rate) - 1);
}

static t_stat es40_rtc_service (UNIT *uptr)
{
uint32 rate = es40_rtc_rate ();

if (cpu_model == ALPHA_PLATFORM_ES40 && rate &&
    (es40_cmos[ES40_RTC_B] & (ES40_RTC_SQWE | ES40_RTC_PIE))) {
    double period = 1.0 / rate;
    double now = sim_timer_running_time ();
    double delay;

    /* SIMH estimates the instruction count until the next edge. Keep the
       oscillator phase when CPU throughput changes, and retry early events
       without asserting IRQ2. Rebase after a host clock step or suspend. */
    if (sim_step || !es40_rtc_deadline || now < es40_rtc_deadline - period - 0.001 ||
        now - es40_rtc_deadline > 2.0)
        es40_rtc_deadline = now;
    if (now >= es40_rtc_deadline) {
        /* The Cchip holds CPU0 IRQ2 until PALcode clears MISC[ITINTR0]. */
        es40_cmos[ES40_RTC_C] |= ES40_RTC_PF;
        if (es40_cmos[ES40_RTC_B] & ES40_RTC_SQWE)
            es40_interval_pending = TRUE;
        es40_rtc_deadline += period;
        }
    /* Leave instructions for PALcode between overdue edges. */
    delay = es40_rtc_deadline - now;
    return sim_activate_after_d (uptr, 1000000.0 * (delay < period / 16 ? period / 16 : delay));
    }
return SCPE_OK;
}

static void es40_rtc_schedule (void)
{
uint32 rate = es40_rtc_rate ();

sim_cancel (&es40_units[0]);
es40_rtc_deadline = 0;
if (cpu_model == ALPHA_PLATFORM_ES40 && rate &&
    (es40_cmos[ES40_RTC_B] & (ES40_RTC_SQWE | ES40_RTC_PIE))) {
    if (sim_is_running)
        es40_rtc_deadline = sim_timer_running_time () + 1.0 / rate;
    sim_activate_after_d (&es40_units[0], 1000000.0 / rate);
    }
}

t_uint64 es40_interrupt_flags (void)
{
t_uint64 flags = es40_interval_pending ? 1ULL << 35 : 0; /* ISUM[EI2] */

if (es40_device_requests () & es40_dim0)
    flags |= 1ULL << 34;                                 /* ISUM[EI1] */
if (es40_ipi_pending)
    flags |= 1ULL << 36;                                 /* ISUM[EI3] */
return flags;
}

static uint8 es40_rtc_calendar_read (uint8 index, const struct tm *tm, uint8 control);

/* Both ROM formats enter SRM after board initialization. Publish the
   corresponding power-on snapshot in dual-port RAM (ES40 Service Guide,
   Table C-1). The timestamp is always BCD, independent of RTC mode. */
static void es40_srom_handoff (void)
{
static const uint8 calendar[] = { 4, 2, 0, 7, 8, 9 };
struct tm *tm = localtime (&es40_rtc_last_second);
uint32 i;
t_uint64 str, csc, value;

if (tm)
    for (i = 0; i < sizeof (calendar); ++i)
        es40_dpr[0x10 + i] = es40_rtc_calendar_read (calendar[i], tm, ES40_RTC_24HR);
/* Check the board state through the physical register paths used by SRM. */
es40_dpr[0] = 1;                                        /* EV6 BIST complete */
es40_dpr[2] = es40_read_io (ES40_DCHIP_STR, &str, L_QUAD) &&
    str == (str & 0x3F) * ES40_DCHIP_LANES;
es40_dpr[3] = es40_dpr[2] && es40_read_io (ES40_CCHIP_CSC, &csc, L_QUAD) &&
    ((csc >> 8) & 0x3F) == (str & 0x3F);
es40_dpr[4] = es40_read_io (ES40_PCHIP0 + 0x300, &value, L_QUAD) && !(value & (1ULL << 46));
es40_dpr[5] = es40_read_io (ES40_PCHIP1 + 0x300, &value, L_QUAD) && (value & (1ULL << 46));
es40_dpr[6] = es40_read_io (ES40_CCHIP_DIM0, &value, L_QUAD) && value == 0;
es40_dpr[7] = es40_read_io (ES40_TIG_SMIR, &value, L_QUAD);
es40_dpr[8] = 0xDD;                                     /* DPR test started */
es40_dpr[9] = es40_read_io (ES40_DPR_BASE + (8 << ES40_DPR_SHIFT), &value, L_QUAD) &&
    value == 0xDD;
if (es40_dpr[2] && es40_dpr[3] && es40_dpr[4] && es40_dpr[5] &&
    es40_dpr[6] && es40_dpr[7] && es40_dpr[9])
    es40_dpr[0x1E] = 0x80;                              /* Primary CPU synchronized */
es40_dpr[0x1F] = es40_dpr[ES40_DPR_BCACHE_MB] = 4;      /* 6/500 CPU module */
/* With direct SRM boot the simulator supplies the SROM and TIG functions.
   Never certify the contents of a separately supplied raw flash image. */
if (!es40_flash_image && es40_dpr[0x1E] == 0x80) {
    es40_dpr[ES40_DPR_FLASH_SROM] = 8;
    es40_dpr[ES40_DPR_TIG_DONE] = 0xAA;
    }
}

static t_stat es40_reset (DEVICE *dptr)
{
uint32 mhz = alpha_cpu_get_profile ()->frequency_hz / 1000000;
uint32 size = MEMSIZE >> 24, asiz = 0;

es40_misc_arbitration = 0;
es40_interval_pending = FALSE;
es40_ipi_pending = FALSE;
es40_dim0 = 0;
es40_str = 0x29 * ES40_DCHIP_LANES;                    /* IDDW=5, IDDR=9, 32-byte arrays */
es40_tig_halt = 0;
es40_pci_reset = 0;
es40_scsi_pending = FALSE;
es40_tulip_pending = FALSE;
es40_flash_mode = FLASH_ARRAY;
es40_cmos_selector = 0;
es40_cmos[ES40_RTC_C] = 0;
es40_rtc_last_second = sim_get_time (NULL) + es40_rtc_offset;
es40_rtc_last_period = 0;
memset (&es40_com1, 0, sizeof (es40_com1));
memset (&es40_com2, 0, sizeof (es40_com2));
es40_com1.tx_pending = es40_com2.tx_pending = TRUE;
sim_cancel (&es40_units[1]);
memset (es40_pic, 0, sizeof (es40_pic));
es40_wss_irq = 0;
es40_kbc_level = 0;
es40_fdc_level = FALSE;
tga_reset (&es40_units[2], es40_tga && cpu_model == ALPHA_PLATFORM_ES40 ?
    es40_tga_dma_pa : NULL, NULL);
if (cpu_model == ALPHA_PLATFORM_ES40 && es40_tga)
    alpha_kbc_reset ();
sim_cancel (&es40_units[3]);
if (cpu_model == ALPHA_PLATFORM_ES40) {
    alpha_pit_reset ();
    es40_pit_time = sim_timer_running_time ();
    alpha_fdc_clear ();
    }
es40_pic[0].mask = es40_pic[1].mask = 0xFF;
if (!es40_env_initialized) {
    memset (es40_env, 0xFF, sizeof (es40_env));
    es40_env_initialized = TRUE;
    }
memcpy (es40_dpr, es40_fru, sizeof (es40_dpr));
/* ES40 Service Guide, table C-1. The low nibble records failed RMC
   I2C reads of CPU modules. Only slot 0 has a responding module. */
es40_dpr[ES40_DPR_I2C_STATUS] = 0x0E;
memset (es40_ocp, ' ', ES40_OCP_WIDTH);
memset (es40_pchip_windows, 0, sizeof (es40_pchip_windows));
memset (es40_pchip_error_mask, 0, sizeof (es40_pchip_error_mask));
memset (es40_pchip_error, 0, sizeof (es40_pchip_error));
memset (es40_pchip_ctl, 0, sizeof (es40_pchip_ctl));
es40_ali_command = 0x000F;
es40_pchip_windows[0][3] = es40_pchip_windows[1][3] = 2;  /* WSBA3: SG is read-only */
/* The decompressed SRM image starts after SROM. Publish the primary CPU
   identity and frequency in the SROM handoff area (ES40 Service Guide C.1). */
es40_dpr[0x01] = 0x80;
es40_dpr[0x0A] = 0xFF;
es40_dpr[0x0B] = (uint8) mhz;
es40_dpr[0x0C] = (uint8) (mhz >> 8);
/* SROM programs one contiguous, non-split array starting at address zero.
   The Typhoon ASIZ field uses powers of two starting at 16 MiB. */
for (; size; size >>= 1)
    ++asiz;
es40_aar0 = asiz ? ((t_uint64) asiz << 12) | 5 : 0;      /* 12 row bits, two SDRAM banks */
if (MEMSIZE >= (64u << 20)) {
    es40_dpr[0x80] = 0x40;                             /* Array zero, lower set, non-split */
    es40_dpr[0x81] = (uint8) (MEMSIZE >> 26);           /* Size in 64 MiB units */
    }
es40_rtc_schedule ();
if (cpu_model == ALPHA_PLATFORM_ES40) {
    alpha_tulip_reset (ES40_TULIP_IRQ);
    return alpha_ncr_reset (32);
    }
return SCPE_OK;
}

static t_stat es40_set_rom (UNIT *uptr, int32 val, CONST char *path, void *desc)
{
if (!path || !*path || strlen (path) >= sizeof (es40_rom_path))
    return SCPE_ARG;
strcpy (es40_rom_path, path);
return SCPE_OK;
}

/* The on-disk layout is an eight-byte signature, the SRM environment
   sector and a sparse map of FRU EEPROMs indexed by DPR offset. Transient
   CPU and RMC mailbox state must never be restored from an EEPROM file. */
static t_bool es40_fru_page (uint32 page)
{
return (page >= 0x01 && page <= 0x2A) ||
       (page >= 0x31 && page <= 0x33) ||
       (page >= 0x3B && page <= 0x3F);
}

static t_stat es40_set_nvram (UNIT *uptr, int32 val, CONST char *path, void *desc)
{
uint8 signature[sizeof (ES40_NV_HEADER) - 1];
uint8 *data;
size_t size = sizeof (es40_env) + sizeof (es40_fru);
uint32 page;
FILE *file;
t_stat status = SCPE_OK;

if (!val) {
    if (es40_nv_file)
        fclose (es40_nv_file);
    es40_nv_file = NULL;
    return SCPE_OK;
    }
if (!path || !*path || strlen (path) >= sizeof (es40_nv_path))
    return SCPE_ARG;
if (es40_flash_image)
    return sim_messagef (SCPE_ARG, "ES40: select NOFLASH before configuring NVRAM\n");
data = (uint8 *) malloc (size);
if (!data)
    return SCPE_MEM;
file = sim_fopen (path, "rb+");
if (file) {
    if (fread (signature, 1, sizeof (signature), file) != sizeof (signature) ||
        memcmp (signature, ES40_NV_HEADER, sizeof (signature)) ||
        fread (data, 1, size, file) != size || fgetc (file) != EOF)
        status = SCPE_FMT;
    if (ferror (file))
        status = SCPE_IOERR;
    }
else if (errno == ENOENT && (file = sim_fopen (path, "wb+x")) != NULL) {
    memset (data, 0xFF, sizeof (es40_env));
    memset (data + sizeof (es40_env), 0, sizeof (es40_fru));
    if (fwrite (ES40_NV_HEADER, 1, sizeof (signature), file) != sizeof (signature) ||
        fwrite (data, 1, size, file) != size || fflush (file))
        status = SCPE_IOERR;
    }
else
    status = SCPE_OPENERR;
if (status != SCPE_OK) {
    if (file)
        fclose (file);
    free (data);
    return sim_messagef (status, "ES40: cannot load or create NVRAM image %s\n", path);
    }
if (es40_nv_file)
    fclose (es40_nv_file);
es40_nv_file = file;
strcpy (es40_nv_path, path);
memcpy (es40_env, data, sizeof (es40_env));
es40_env_initialized = TRUE;
for (page = 0; page < ES40_DPR_SIZE / 256; ++page)
    if (es40_fru_page (page)) {
        memcpy (es40_fru + page * 256, data + sizeof (es40_env) + page * 256, 256);
        memcpy (es40_dpr + page * 256, es40_fru + page * 256, 256);
        }
es40_flash_mode = FLASH_ARRAY;
free (data);
return SCPE_OK;
}

static t_stat es40_show_nvram (FILE *stream, UNIT *uptr, int32 val, CONST void *desc)
{
fprintf (stream, "NVRAM=%s", es40_nv_file ? es40_nv_path : "in memory");
return SCPE_OK;
}

static t_bool es40_nv_write (uint32 offset, const uint8 *data, size_t length)
{
if (!es40_nv_file)
    return TRUE;
if (sim_fseek (es40_nv_file, sizeof (ES40_NV_HEADER) - 1 + offset, SEEK_SET) ||
    fwrite (data, 1, length, es40_nv_file) != length || fflush (es40_nv_file)) {
    sim_messagef (SCPE_IOERR, "ES40: failed to write NVRAM image %s\n", es40_nv_path);
    return FALSE;
    }
return TRUE;
}

static t_stat es40_set_flash (UNIT *uptr, int32 val, CONST char *path, void *desc)
{
FILE *file = NULL;
uint8 *image = NULL;
t_stat status = SCPE_OK;
t_bool writable = val == 2;

if (val) {
    if (es40_nv_file)
        return sim_messagef (SCPE_ARG, "ES40: select NONVRAM before loading raw flash\n");
    if (!path || !*path)
        return SCPE_ARG;
    image = (uint8 *) malloc (ES40_FLASH_SIZE);
    if (!image)
        return SCPE_MEM;
    file = sim_fopen (path, writable ? "rb+" : "rb");
    if (file) {
        if (fread (image, 1, ES40_FLASH_SIZE, file) != ES40_FLASH_SIZE || fgetc (file) != EOF)
            status = SCPE_FMT;
        if (ferror (file))
            status = SCPE_IOERR;
        }
    else if (writable && errno == ENOENT && (file = sim_fopen (path, "wb+x")) != NULL) {
        memset (image, 0xFF, ES40_FLASH_SIZE);
        if (fwrite (image, 1, ES40_FLASH_SIZE, file) != ES40_FLASH_SIZE || fflush (file))
            status = SCPE_IOERR;
        }
    else
        status = SCPE_OPENERR;
    if (file && (!writable || status != SCPE_OK)) {
        fclose (file);
        file = NULL;
        }
    if (status != SCPE_OK) {
        free (image);
        return status;
        }
    }
if (es40_flash_file)
    fclose (es40_flash_file);
es40_flash_file = file;
free (es40_flash_image);
es40_flash_image = image;
es40_flash_mode = FLASH_ARRAY;
return SCPE_OK;
}

static t_stat es40_set_halt (UNIT *uptr, int32 val, CONST char *value, void *desc)
{
if (!value)
    return SCPE_ARG;
if (sim_strcasecmp (value, "IN") == 0)
    es40_halt_switch = TRUE;
else if (sim_strcasecmp (value, "OUT") == 0)
    es40_halt_switch = FALSE;
else
    return SCPE_ARG;
return SCPE_OK;
}

/* Clipper LFU updates contain a bootstrap followed by a WimC record.
   Recreate the same post-SROM RAM and PAL entry as a saved SRM image.
   The record length counts raw DEFLATE bytes, excluding LFU padding. */
#define ES40_LFU_HEADER  0x240
#define ES40_WIMC_OFFSET 0x2400
#define ES40_WIMC_HEADER 20

static uint32 es40_rom_long (const uint8 *p)
{
return p[0] | ((uint32) p[1] << 8) | ((uint32) p[2] << 16) | ((uint32) p[3] << 24);
}

static t_stat es40_read_lfu (FILE *file, t_offset size, t_uint64 *payload,
                             t_uint64 *pc, t_uint64 *pal_base)
{
uint8 header[ES40_LFU_HEADER];
uint32 length;
#if defined (HAVE_ZLIB)
uint8 *image, *record;
uint32 compressed, start;
z_stream stream;
int result;
t_stat status = SCPE_FMT;
#endif

if (fread (header, 1, sizeof (header), file) != sizeof (header) ||
    memcmp (header + 4, "LFU APU", 8) ||
    memcmp (header + 0x218, "CLIPPER", 8) ||
    memcmp (header + 0x220, "ALPH", 4) ||
    memcmp (header + 0x230, "SRM", 4) ||
    es40_rom_long (header + 0x23C) != 0x11223344)
    return SCPE_FMT;
length = es40_rom_long (header + 0x22C);
if (length <= ES40_WIMC_OFFSET + ES40_WIMC_HEADER || length > ES40_FLASH_SIZE ||
    size != ((ES40_LFU_HEADER + length + 4 + 511) & ~511u))
    return SCPE_FMT;
#if defined (HAVE_ZLIB)
image = (uint8 *) malloc (length);
if (!image)
    return SCPE_MEM;
record = image + ES40_WIMC_OFFSET;
if (fread (image, 1, length, file) == length && !memcmp (record, "WimC", 4)) {
    compressed = es40_rom_long (record + 4);
    start = es40_rom_long (record + 16);
    if (compressed && compressed <= length - ES40_WIMC_OFFSET - ES40_WIMC_HEADER &&
        start < ES40_ROM_MEMORY && !(start & 3)) {
        memset (&stream, 0, sizeof (stream));
        stream.next_in = record + ES40_WIMC_HEADER;
        stream.avail_in = compressed;
        stream.next_out = (uint8 *) payload + start;
        stream.avail_out = ES40_ROM_MEMORY - start;
        result = inflateInit2 (&stream, -MAX_WBITS);
        if (result == Z_OK) {
            result = inflate (&stream, Z_FINISH);
            if (result == Z_STREAM_END && !stream.avail_in && stream.total_out >= 4) {
                *pc = start | 1;
                *pal_base = es40_rom_long (image + 0x10);
                sim_buf_swap_data (payload, sizeof (*payload), ES40_ROM_MEMORY / sizeof (*payload));
                status = SCPE_OK;
                }
            inflateEnd (&stream);
            }
        if (result == Z_MEM_ERROR)
            status = SCPE_MEM;
        }
    }
free (image);
return status;
#else
return SCPE_NOFNC;
#endif
}

t_stat es40_boot_firmware (void)
{
FILE *file;
t_uint64 pc = 0, pal_base = 0;
t_offset size;
t_uint64 *payload;
t_stat status = SCPE_FMT;

if (!es40_rom_path[0])
    return sim_messagef (SCPE_UNATT, "ES40: set ES40 ROM to an LFU or decompressed SRM image\n");
if (MEMSIZE < ES40_ROM_MEMORY)
    return SCPE_MEM;
file = sim_fopen (es40_rom_path, "rb");
if (!file)
    return sim_messagef (SCPE_OPENERR, "ES40: cannot open SRM image %s\n", es40_rom_path);
size = sim_fsize_ex (file);
payload = (t_uint64 *) calloc (1, ES40_ROM_MEMORY);
if (!payload) {
    fclose (file);
    return SCPE_MEM;
    }

/* The decompressed image starts with little-endian PC and PAL_BASE
   quadwords followed by the contents of the first 2 MiB of guest RAM. */
if (size == ES40_ROM_MEMORY + 16) {
    if (sim_fread (&pc, sizeof (pc), 1, file) == 1 &&
        sim_fread (&pal_base, sizeof (pal_base), 1, file) == 1 &&
        sim_fread (payload, sizeof (*payload), ES40_ROM_MEMORY / sizeof (*payload),
            file) == ES40_ROM_MEMORY / sizeof (*payload))
        status = SCPE_OK;
    }
else
    status = es40_read_lfu (file, size, payload, &pc, &pal_base);
if (ferror (file))
    status = SCPE_IOERR;
fclose (file);
if (status == SCPE_OK && ((pc & 3) != 1 || (pc & ~3ULL) >= ES40_ROM_MEMORY ||
    (pal_base & ~ES40_PA_MASK) || (pal_base & 0x7FFF)))
    status = SCPE_FMT;
if (status == SCPE_OK) {
    memcpy (M, payload, ES40_ROM_MEMORY);
    memset (R, 0, sizeof (R[0]) * 32);
    status = es40_reset (NULL);
    if (status == SCPE_OK) {
        es40_srom_handoff ();
        ev6_reset (pal_base);
        PC = pc & ~3ULL;
        pc_align = 0;
        }
    }
free (payload);
if (status == SCPE_NOFNC)
    return sim_messagef (status, "ES40: LFU images require zlib or a decompressed SRM image\n");
if (status == SCPE_FMT)
    return sim_messagef (status, "ES40: invalid SRM image %s\n", es40_rom_path);
return status;
}

/* Typhoon reference manual, section 10.1.3.6. A TIGbus byte occupies one
   cache block in the physical address space and is accessed with LDQ/STQ. */
static t_bool es40_dpr_address (t_uint64 pa, uint32 *index)
{
t_uint64 offset = pa - ES40_DPR_BASE;

if (offset >= (ES40_DPR_SIZE << ES40_DPR_SHIFT) || (offset & 63))
    return FALSE;
*index = (uint32) (offset >> ES40_DPR_SHIFT);
return TRUE;
}

static t_bool es40_flash_address (t_uint64 pa, uint32 *index)
{
t_uint64 offset = pa - ES40_FLASH_BASE;

if (offset >= ((t_uint64) ES40_FLASH_SIZE << ES40_FLASH_SHIFT) || (offset & 63))
    return FALSE;
*index = (uint32) (offset >> ES40_FLASH_SHIFT);
return TRUE;
}

static uint8 es40_flash_read (uint32 index)
{
if (es40_flash_mode == FLASH_AUTOSELECT) {
    switch (index & 0xFFFF) {
        case 0: return 0x01;                            /* AMD manufacturer ID */
        case 1: return 0xAD;                            /* Am29F016 device ID */
        case 2: return es40_flash_image ? !es40_flash_file : index - ES40_ENV_BASE >= ES40_SECTOR_SIZE;
        default: return 0;
        }
    }
if (es40_flash_image)
    return es40_flash_image[index];
return index - ES40_ENV_BASE < ES40_SECTOR_SIZE ? es40_env[index - ES40_ENV_BASE] : 0xFF;
}

static t_bool es40_flash_store (uint32 index, const uint8 *data, size_t length)
{
if (!es40_flash_file)
    return es40_nv_write (index - ES40_ENV_BASE, data, length);
if (sim_fseek (es40_flash_file, index, SEEK_SET) ||
    fwrite (data, 1, length, es40_flash_file) != length || fflush (es40_flash_file)) {
    sim_messagef (SCPE_IOERR, "ES40: failed to write system flash at %X\n", index);
    return FALSE;
    }
return TRUE;
}

static t_bool es40_flash_write (uint32 index, uint8 value)
{
uint32 address = index & 0x7FFF;
uint32 offset = es40_flash_image ? index : index - ES40_ENV_BASE;
uint8 *array = es40_flash_image ? es40_flash_image : es40_env;
t_bool writable = es40_flash_image ? es40_flash_file != NULL : offset < ES40_SECTOR_SIZE;

/* Am29F016 byte programming can only clear bits. The data cycle accepts
   every byte, including F0, which otherwise resets command decoding. */
if (es40_flash_mode == FLASH_PROGRAM) {
    es40_flash_mode = FLASH_ARRAY;
    if (writable) {
        value &= array[offset];
        if (value != array[offset]) {
            if (!es40_flash_store (index, &value, 1))
                return FALSE;
            array[offset] = value;
            }
        }
    return TRUE;
    }
if (value == 0xF0) {                                   /* Reset to array read mode */
    es40_flash_mode = FLASH_ARRAY;
    return TRUE;
    }
switch (es40_flash_mode) {
    case FLASH_ARRAY:
        if (address == 0x5555 && value == 0xAA)
            es40_flash_mode = FLASH_UNLOCK_1;
        break;
    case FLASH_UNLOCK_1:
        es40_flash_mode = (address == 0x2AAA && value == 0x55) ? FLASH_UNLOCK_2 : FLASH_ARRAY;
        break;
    case FLASH_UNLOCK_2:
        es40_flash_mode = FLASH_ARRAY;
        if (address == 0x5555) {
            if (value == 0x90)
                es40_flash_mode = FLASH_AUTOSELECT;
            else if (value == 0x80)
                es40_flash_mode = FLASH_ERASE_1;
            else if (value == 0xA0)
                es40_flash_mode = FLASH_PROGRAM;
            }
        break;
    case FLASH_ERASE_1:
        es40_flash_mode = (address == 0x5555 && value == 0xAA) ? FLASH_ERASE_2 : FLASH_ARRAY;
        break;
    case FLASH_ERASE_2:
        es40_flash_mode = (address == 0x2AAA && value == 0x55) ? FLASH_ERASE_CONFIRM : FLASH_ARRAY;
        break;
    case FLASH_ERASE_CONFIRM:
        es40_flash_mode = FLASH_ARRAY;
        if (writable && value == 0x30) {
            offset &= ~(ES40_SECTOR_SIZE - 1);
            memset (array + offset, 0xFF, ES40_SECTOR_SIZE);
            return es40_flash_store (index & ~(ES40_SECTOR_SIZE - 1), array + offset, ES40_SECTOR_SIZE);
            }
        if (es40_flash_file && address == 0x5555 && value == 0x10) {
            memset (array, 0xFF, ES40_FLASH_SIZE);
            return es40_flash_store (0, array, ES40_FLASH_SIZE);
            }
        break;
    case FLASH_PROGRAM:
    case FLASH_AUTOSELECT:
        break;
    }
return TRUE;
}

static void es40_rmc_command (void)
{
uint32 offset = es40_dpr[ES40_RMC_QUAL_LO] | (es40_dpr[ES40_RMC_QUAL_HI] << 8);
uint32 length = es40_dpr[ES40_RMC_LENGTH] + 1u;
uint8 status = 0;

/* RMC mailbox layout and statuses are defined in the ES40 Service Guide C.1. */
if (es40_dpr[ES40_RMC_CMD] == ES40_RMC_EEPROM) {
    uint32 page = offset >> 8;
    /* SRM stages EEPROM data at the same byte offset within the DPR
       buffer as in the target FRU. OCP and baud requests start at zero. */
    const uint8 *data = es40_dpr + ES40_RMC_BUFFER + (offset & 0xFF);

    /* Each FRU window spans 256 bytes. Power supply EEPROM halves
       occupy separate windows on either side of the SRM buffer. */
    if ((offset & 0xFF) + length > 256 || !es40_fru_page (page))
        status = 0x82;
    else if (!es40_nv_write (ES40_SECTOR_SIZE + offset, data, length))
        status = 0x80;
    else {
        memcpy (es40_fru + offset, data, length);
        memcpy (es40_dpr + offset, data, length);
        }
    }
else if (es40_dpr[ES40_RMC_CMD] == ES40_RMC_BAUD) {
    if (offset || length != 1)
        status = 0x82;
    else
        es40_dpr[ES40_RMC_BAUD_CODE] = es40_dpr[ES40_RMC_BUFFER];
    }
else if (es40_dpr[ES40_RMC_CMD] == ES40_RMC_DISPLAY) {
    uint32 i;

    /* The address qualifier is used by EEPROM commands. OCP text always
       starts at the first column and is clipped to the display width. */
    memset (es40_ocp, ' ', ES40_OCP_WIDTH);
    for (i = 0; i < length && i < ES40_OCP_WIDTH; i++) {
        uint8 ch = es40_dpr[ES40_RMC_BUFFER + i];

        es40_ocp[i] = ch >= ' ' && ch <= '~' ? (char) ch : ' ';
        }
    }
else
    status = 0x81;                                      /* Unsupported command */
es40_dpr[ES40_RMC_STATUS] = status;
es40_dpr[ES40_RMC_REPLY] = es40_dpr[ES40_RMC_ID];
}

static t_stat es40_show_ocp (FILE *stream, UNIT *uptr, int32 val, CONST void *desc)
{
fprintf (stream, "OCP=[%s]", es40_ocp);
return SCPE_OK;
}

/* Typhoon reference manual, section 10.2.5. Pchip CSR slots are 64 bytes
   apart. The first 12 hold the four WSBA, WSM and TBA window registers. */
static t_bool es40_pchip_address (t_uint64 pa, uint32 *hose, uint32 *reg)
{
t_uint64 offset = pa - (pa >= ES40_PCHIP1 ? ES40_PCHIP1 : ES40_PCHIP0);

if (offset > 0x800 || (offset & 63))
    return FALSE;
*hose = pa >= ES40_PCHIP1;
*reg = (uint32) (offset >> 6);
return TRUE;
}

static t_bool es40_pci_config_address (t_uint64 pa, uint32 *hose, uint32 *offset)
{
t_uint64 address = pa - (pa >= ES40_PCI1_CFG ? ES40_PCI1_CFG : ES40_PCI0_CFG);

if (address >= ES40_PCI_CFG_SIZE)
    return FALSE;
*hose = pa >= ES40_PCI1_CFG;
*offset = (uint32) address;
return TRUE;
}

static t_bool es40_tga_selected (uint32 hose, uint32 offset)
{
return es40_tga && hose == 0 && (offset >> 8) == (ES40_TGA_SLOT << 3) &&
    !(es40_pci_reset & 0x20);
}

static t_bool es40_ali_config_selected (uint32 hose, uint32 offset)
{
return hose == 0 && (offset >> 8) == (ES40_ALI_SLOT << 3) && !(es40_pci_reset & 0x20);
}

static t_bool es40_scsi_config_selected (uint32 hose, uint32 offset)
{
return hose == 1 && (offset >> 8) == (ES40_SCSI_SLOT << 3) && !(es40_pci_reset & 0x40);
}

void es40_scsi_irq (t_bool asserted)
{
/* Clipper hose 1, IDSEL 3, INTA. */
es40_scsi_pending = asserted;
}

static t_bool es40_pci_dma_pa (uint32 hose, uint32 addr, t_uint64 *pa)
{
const t_uint64 *windows = es40_pchip_windows[hose];
uint32 i;

if ((es40_pchip_ctl[hose] & (1u << 5)) && addr >= 0x80000 && addr < 0x100000)
    return FALSE;                                      /* PCI legacy window hole */
for (i = 0; i < 4; i++) {
    t_uint64 base = windows[i], mask = windows[4 + i] | 0xFFFFF;
    t_uint64 translated = windows[8 + i];
    t_uint64 offset = addr & mask;

    if (!(base & 1) || (base & (1ULL << 39)) || (addr & ~mask) != (base & 0xFFF00000 & ~mask))
        continue;
    if (base & 2) {
        t_uint64 table = (translated & ~(mask >> 10)) | ((offset >> 13) << 3);
        t_uint64 pte;

        if (!ADDR_IS_MEM (table + 7))
            return FALSE;
        pte = ReadPQ (table);
        if (!(pte & 1) || (pte & ((1u << 31) | (1u << 28))))
            return FALSE;                              /* Invalid or peer-to-peer PTE */
        *pa = ((pte & 0x7FFFFE) << 12) | (offset & 0x1FFF);
        }
    else
        *pa = (translated & ~mask) | offset;
    return ADDR_IS_MEM (*pa);
    }
return FALSE;
}

static t_bool es40_tga_dma_pa (uint32 addr, t_uint64 *pa)
{
return es40_tga && !(es40_pci_reset & 0x20) && es40_pci_dma_pa (0, addr, pa);
}

t_bool es40_scsi_dma_pa (uint32 addr, t_uint64 *pa)
{
return !(es40_pci_reset & 0x40) && (alpha_ncr_config_read (4, L_LONG) & 4) &&
    es40_pci_dma_pa (1, addr, pa);
}

t_bool es40_wss_dma_read_byte (uint32 addr, uint8 *value)
{
t_uint64 pa;

if ((es40_pci_reset & 0x20) || !es40_pci_dma_pa (0, addr, &pa))
    return FALSE;
*value = (uint8)ReadPB (pa);
return TRUE;
}

t_bool es40_isa_dma_write_byte (uint32 addr, uint8 value)
{
t_uint64 pa;

if ((es40_pci_reset & 0x20) || !es40_pci_dma_pa (0, addr, &pa))
    return FALSE;
WritePB (pa, value);
return TRUE;
}

static t_bool es40_tulip_visible (void)
{
return es40_de500 && !(es40_pci_reset & 0x40);
}

void es40_tulip_irq (t_bool asserted)
{
es40_tulip_pending = es40_tulip_visible () && asserted;
}

t_bool es40_tulip_dma_pa (uint32 addr, t_uint64 *pa)
{
return es40_tulip_visible () && (alpha_tulip_config_read (4) & 4) &&
    es40_pci_dma_pa (1, addr, pa);
}

static t_bool es40_tulip_config_selected (uint32 hose, uint32 offset)
{
return hose == 1 && (offset >> 8) == (ES40_TULIP_SLOT << 3) && es40_tulip_visible ();
}

static uint32 es40_ali_config_dword (uint32 reg)
{
switch (reg) {
    case 0x00: return 0x153310B9;                        /* ALi PCI-to-ISA bridge */
    case 0x04: return 0x02000000 | es40_ali_command;
    case 0x08: return 0x060100C3;                        /* ISA bridge, revision C3 */
    default: return 0;                                 /* No PCI BARs */
    }
}

static void es40_pchip_error_set (uint32 hose, t_uint64 flags, t_uint64 info)
{
flags &= es40_pchip_error_mask[hose];
if (flags)
    es40_pchip_error[hose] = (es40_pchip_error[hose] & ES40_PERROR_BITS) ?
        es40_pchip_error[hose] | 1 : flags | info;
}

static void es40_pci_config_read (uint32 hose, uint32 offset, uint32 length, t_uint64 *value)
{
static const t_uint64 masks[] = { M8, M16, M32, M64 };
uint32 reg = offset & 0xFC;

/* A configuration read with no DEVSEL returns all ones and raises no
   Pchip error (Typhoon Hardware Reference Manual, sections 8.8 and 10.1). */
*value = masks[length];
if (es40_tga_selected (hose, offset)) {
    *value = tga_config_read (offset & 255, length);
    return;
    }
if (es40_scsi_config_selected (hose, offset)) {
    *value = alpha_ncr_config_read (offset & 0xFF, length);
    return;
    }
if (es40_tulip_config_selected (hose, offset)) {
    *value = alpha_tulip_config_read (reg);
    if (length == L_QUAD)
        *value |= (t_uint64)alpha_tulip_config_read (reg + 4) << 32;
    else
        *value = (*value >> ((offset & 3) * 8)) & masks[length];
    return;
    }
if (es40_ali_config_selected (hose, offset)) {
    *value = es40_ali_config_dword (reg);
    if (length == L_QUAD)
        *value |= (t_uint64) es40_ali_config_dword (reg + 4) << 32;
    else
        *value = (*value >> ((offset & 3) * 8)) & masks[length];
    }
}

static void es40_pci_config_write (uint32 hose, uint32 offset, uint32 length, t_uint64 value)
{
if (es40_tga_selected (hose, offset))
    tga_config_write (offset & 255, value, length);
else if (es40_scsi_config_selected (hose, offset))
    alpha_ncr_config_write (offset & 0xFF, value, length);
else if (es40_tulip_config_selected (hose, offset)) {
    uint32 reg = offset & 0xFC;

    if (length == L_QUAD) {
        alpha_tulip_config_write (reg, (uint32)value);
        alpha_tulip_config_write (reg + 4, (uint32)(value >> 32));
        }
    else {
        uint32 shift = (offset & 3) * 8;
        uint32 mask = (length == L_BYTE ? M8 : length == L_WORD ? M16 : M32) << shift;

        alpha_tulip_config_write (reg,
            (alpha_tulip_config_read (reg) & ~mask) | (((uint32)value << shift) & mask));
        }
    }
else if (!es40_ali_config_selected (hose, offset))
    es40_pchip_error_set (hose, ES40_PERROR_NDS, (0xBULL << 52) | ((t_uint64) (offset & ~3u) << 16));
else if ((offset & 0xFF) == 4 || (length == L_QUAD && (offset & 0xFF) == 0)) {
    if (length == L_QUAD)
        value >>= 32;
    es40_ali_command = (uint16) (value & 0xF);
    }
}

static t_stat es40_set_rtc (UNIT *uptr, int32 val, CONST char *cptr, void *desc)
{
if (cptr && !strcmp (cptr, "OSF"))
    es40_rtc_osf = TRUE;
else if (cptr && !strcmp (cptr, "LOCAL"))
    es40_rtc_osf = FALSE;
else
    return SCPE_ARG;
return SCPE_OK;
}

static t_stat es40_show_rtc (FILE *stream, UNIT *uptr, int32 val, CONST void *desc)
{
fprintf (stream, "RTC=%s", es40_rtc_osf ? "OSF" : "LOCAL");
return SCPE_OK;
}

/* OSF stores UTC and counts years from 1952. Decode the two-digit
   calendar without applying the host time zone or daylight saving. */
static time_t es40_rtc_osf_time (const struct tm *tm)
{
static const int days[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
int year = tm->tm_year + 1952;
int n;

if (tm->tm_year < 0 || tm->tm_year > 99 || tm->tm_mon < 0 || tm->tm_mon > 11)
    return (time_t) -1;
/* In 1952-2051 every year divisible by four is a leap year. */
n = (year - 1970) * 365 + (year - 1) / 4 - 1969 / 4;
n += days[tm->tm_mon] + tm->tm_mday - 1;
if (tm->tm_mon > 1 && year % 4 == 0)
    n++;
return (time_t) ((t_int64) n * 86400 + tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec);
}

static uint8 es40_rtc_encode (uint32 value, uint8 control)
{
return (uint8) ((control & ES40_RTC_BINARY) ? value : ((value / 10) << 4) | (value % 10));
}

static uint32 es40_rtc_decode (uint8 value, uint8 control)
{
return (control & ES40_RTC_BINARY) ? value : ((value >> 4) * 10) + (value & 15);
}

static uint8 es40_rtc_calendar_read (uint8 index, const struct tm *tm, uint8 control)
{
uint32 hour = (uint32) tm->tm_hour, pm = 0;

switch (index) {
    case 0: return es40_rtc_encode (tm->tm_sec, control);
    case 2: return es40_rtc_encode (tm->tm_min, control);
    case 4:
        if (!(control & ES40_RTC_24HR)) {
            pm = hour >= 12 ? 0x80 : 0;
            hour = ((hour + 11) % 12) + 1;
            }
        return (uint8) (es40_rtc_encode (hour, control) | pm);
    case 6: return es40_rtc_encode (tm->tm_wday + 1, control);
    case 7: return es40_rtc_encode (tm->tm_mday, control);
    case 8: return es40_rtc_encode (tm->tm_mon + 1, control);
    default: return es40_rtc_encode ((tm->tm_year + 100 - (es40_rtc_osf ? 52 : 0)) % 100, control);
    }
}

static uint8 es40_rtc_read (uint8 index)
{
struct timespec now;
struct tm *tm;
time_t guest;
uint8 control = es40_cmos[ES40_RTC_B];
uint32 i;

if (index == ES40_RTC_D)
    return 0x80;                                        /* Battery-backed RAM is valid */
if (index > ES40_RTC_D)
    return es40_cmos[index];
sim_rtcn_get_time (&now, 0);
guest = now.tv_sec + es40_rtc_offset;
if (index == ES40_RTC_A)
    return es40_cmos[index] | (((control & ES40_RTC_SET) == 0 &&
        (es40_cmos[index] & 0x70) == 0x20 && now.tv_nsec >= 999756000) ? 0x80 : 0);
if (index == ES40_RTC_C) {
    uint32 rate = es40_rtc_rate ();
    uint8 flags = es40_cmos[index];

    if (rate && !(control & (ES40_RTC_SQWE | ES40_RTC_PIE))) {
        t_uint64 period = (t_uint64) now.tv_sec * rate + ((t_uint64) now.tv_nsec * rate) / 1000000000;

        if (es40_rtc_last_period && period > es40_rtc_last_period)
            flags |= ES40_RTC_PF;
        es40_rtc_last_period = period;
        }
    if (!(control & ES40_RTC_SET) && (es40_cmos[ES40_RTC_A] & 0x70) == 0x20 &&
        guest != es40_rtc_last_second) {
        flags |= ES40_RTC_UF;
        es40_rtc_last_second = guest;
        tm = es40_rtc_osf ? gmtime (&guest) : localtime (&guest);
        if (tm) {
            for (i = 1; i < 6; i += 2)
                if ((es40_cmos[i] & 0xC0) != 0xC0 &&
                    es40_cmos[i] != es40_rtc_calendar_read ((uint8) (i - 1), tm, control))
                    break;
            if (i == 7)
                flags |= ES40_RTC_AF;
            }
        }
    es40_cmos[index] = 0;
    return flags | ((flags & control & 0x70) ? 0x80 : 0);
    }
if (!(control & ES40_RTC_SET) && (es40_cmos[ES40_RTC_A] & 0x70) == 0x20) {
    for (i = 0; i < sizeof (es40_rtc_calendar); i++)
        if (index == es40_rtc_calendar[i]) {
            tm = es40_rtc_osf ? gmtime (&guest) : localtime (&guest);
            if (tm)
                return es40_rtc_calendar_read (index, tm, control);
            break;
            }
    }
return es40_cmos[index];
}

static void es40_rtc_write (uint8 index, uint8 value)
{
uint8 control = es40_cmos[ES40_RTC_B];

if (index == ES40_RTC_C || index == ES40_RTC_D)
    return;
if (index == ES40_RTC_A) {
    value &= 0x7F;
    es40_rtc_last_period = 0;
    }
if (index == ES40_RTC_B && ((control ^ value) & ES40_RTC_SET)) {
    time_t host = sim_get_time (NULL), guest = host + es40_rtc_offset;
    struct tm *tm = es40_rtc_osf ? gmtime (&guest) : localtime (&guest);

    if (tm && (value & ES40_RTC_SET)) {
        uint32 i;

        for (i = 0; i < sizeof (es40_rtc_calendar); i++) {
            uint8 reg = es40_rtc_calendar[i];

            es40_cmos[reg] = es40_rtc_calendar_read (reg, tm, value);
            }
        }
    else if (tm) {
        struct tm requested = *tm;
        uint8 hour = es40_cmos[4];

        requested.tm_sec = es40_rtc_decode (es40_cmos[0] & 0x7F, control);
        requested.tm_min = es40_rtc_decode (es40_cmos[2], control);
        requested.tm_hour = es40_rtc_decode (hour & 0x7F, control);
        if (!(control & ES40_RTC_24HR))
            requested.tm_hour = requested.tm_hour % 12 + ((hour & 0x80) ? 12 : 0);
        requested.tm_mday = es40_rtc_decode (es40_cmos[7], control);
        requested.tm_mon = (int) es40_rtc_decode (es40_cmos[8], control) - 1;
        requested.tm_year = es40_rtc_decode (es40_cmos[9], control);
        if (es40_rtc_osf)
            guest = es40_rtc_osf_time (&requested);
        else {
            requested.tm_year += (tm->tm_year / 100) * 100;
            requested.tm_isdst = -1;
            guest = mktime (&requested);
            }
        if (guest != (time_t) -1)
            es40_rtc_offset = guest - host;
        }
    }
es40_cmos[index] = value;
if (index == ES40_RTC_A || index == ES40_RTC_B)
    es40_rtc_schedule ();
}

/* Only COM1 is connected to the host console. COM2 still has its
   own interrupt identification, loopback and transmitter state. */
static ES40_UART *es40_uart_address (t_uint64 pa)
{
if (pa - ES40_COM1 < 8)
    return &es40_com1;
if (pa - ES40_COM2 < 8)
    return &es40_com2;
return NULL;
}

static void es40_uart_poll (ES40_UART *uart)
{
t_stat c;

if (uart != &es40_com1 || uart->rx_ready || (uart->mcr & ES40_UART_LOOPBACK))
    return;
c = sim_poll_kbd ();
if (c & SCPE_KFLAG) {
    uart->rbr = (uint8) c;
    uart->rx_ready = TRUE;
    }
}

static void es40_uart_update_irq (ES40_UART *uart)
{
uint8 bit = uart == &es40_com1 ? ES40_UART_IRQ4 : ES40_UART_IRQ3;
t_bool asserted = (uart->mcr & ES40_UART_OUT2) &&
    ((uart->rx_ready && (uart->ier & 1)) ||
     (uart->tx_pending && (uart->ier & 2)) ||
     (uart->overrun && (uart->ier & 4)));

/* The driver can drain a new request by polling IIR during the previous
   interrupt. The 8259A input must still be asserted at INTA. */
if (asserted && !uart->irq_level)
    es40_pic[0].request |= bit;
else if (!asserted && uart->irq_level)
    es40_pic[0].request &= ~bit;
uart->irq_level = asserted;
}

static t_stat es40_console_service (UNIT *uptr)
{
ES40_UART *uart = &es40_com1;

if (cpu_model == ALPHA_PLATFORM_ES40 && (uart->ier & 1)) {
    es40_uart_poll (uart);
    es40_uart_update_irq (uart);
    return sim_activate_after (uptr, 1000);
    }
return SCPE_OK;
}

static uint8 es40_uart_read (ES40_UART *uart, uint32 reg)
{
uint8 value;

switch (reg) {
    case 0:
        if (uart->lcr & ES40_UART_DLAB)
            return uart->dll;
        es40_uart_poll (uart);
        uart->rx_ready = FALSE;
        return uart->rbr;
    case 1:
        return (uart->lcr & ES40_UART_DLAB) ? uart->dlm : uart->ier;
    case 2:
        es40_uart_poll (uart);
        if (uart->overrun && (uart->ier & 4))
            return 6;
        if (uart->rx_ready && (uart->ier & 1))
            return 4;
        if (uart->tx_pending && (uart->ier & 2)) {
            uart->tx_pending = FALSE;
            return 2;
            }
        return 1;
    case 3: return uart->lcr;
    case 4: return uart->mcr;
    case 5:
        es40_uart_poll (uart);
        value = ES40_UART_TX_EMPTY | uart->rx_ready | (uart->overrun << 1);
        uart->overrun = FALSE;
        return value;
    case 6:
        if (uart->mcr & ES40_UART_LOOPBACK)
            return ((uart->mcr & 1) << 5) | ((uart->mcr & 2) << 3) |
                ((uart->mcr & 0xC) << 4);
        return uart == &es40_com1 ? 0xB0 : 0;          /* Only COM1 has carrier */
    default: return uart->scr;
    }
}

static void es40_uart_write (ES40_UART *uart, uint32 reg, uint8 value)
{
switch (reg) {
    case 0:
        if (uart->lcr & ES40_UART_DLAB)
            uart->dll = value;
        else {
            if (uart->mcr & ES40_UART_LOOPBACK) {
                if (uart->rx_ready)
                    uart->overrun = TRUE;
                else {
                    uart->rbr = value;
                    uart->rx_ready = TRUE;
                    }
                }
            else if (uart == &es40_com1)
                sim_putchar (value);
            uart->tx_pending = TRUE;
            }
        break;
    case 1:
        if (uart->lcr & ES40_UART_DLAB)
            uart->dlm = value;
        else {
            if ((value & ~uart->ier) & 2)
                uart->tx_pending = TRUE;
            uart->ier = value & 0xF;
            if (uart == &es40_com1) {
                if (uart->ier & 1)
                    sim_activate_after (&es40_units[1], 1000);
                else
                    sim_cancel (&es40_units[1]);
                }
            }
        break;
    case 2:
        if (value & 2)
            uart->rx_ready = FALSE;
        break;
    case 3: uart->lcr = value; break;
    case 4: uart->mcr = value & 0x1F; break;
    case 7: uart->scr = value; break;
    }
}

static ES40_PIC *es40_pic_address (t_uint64 pa)
{
if (pa == ES40_ISA_IO + 0x20 || pa == ES40_ISA_IO + 0x21)
    return &es40_pic[0];
if (pa == ES40_ISA_IO + 0xA0 || pa == ES40_ISA_IO + 0xA1)
    return &es40_pic[1];
return NULL;
}

static void es40_pic_write (ES40_PIC *pic, t_bool data, uint8 value)
{
if (data) {
    switch (pic->init_step) {
        case 1:
            pic->vector = value & 0xF8;
            pic->init_step = pic->single ? (pic->icw4 ? 3 : 0) : 2;
            break;
        case 2:
            pic->init_step = pic->icw4 ? 3 : 0;
            break;
        case 3:
            pic->auto_eoi = (value & 2) != 0;
            pic->init_step = 0;
            break;
        default:
            pic->mask = value;
            break;
        }
    }
else if (value & 0x10) {
    memset (pic, 0, sizeof (*pic));
    pic->init_step = 1;
    pic->single = (value & 2) != 0;
    pic->icw4 = (value & 1) != 0;
    }
else if (value & 8) {
    if (value & 2)
        pic->read_isr = (value & 1) != 0;
    }
else if (value & 0x20) {
    uint8 bit = (value & 0x40) ? (1u << (value & 7)) : (pic->in_service & -pic->in_service);

    pic->in_service &= ~bit;
    }
}

static uint32 es40_pic_acknowledge (ES40_PIC *pic)
{
uint8 pending = es40_pic_pending (pic);
uint32 irq;

for (irq = 0; irq < 8; irq++) {
    uint8 bit = 1u << irq;

    if (pending & bit) {
        pic->request &= ~bit;
        if (!pic->auto_eoi)
            pic->in_service |= bit;
        break;
        }
    }
return irq;
}

static uint8 es40_pic_ack (void)
{
ES40_PIC *pic = &es40_pic[0];
uint32 irq = es40_pic_acknowledge (pic);

if (irq == 2) {
    pic = &es40_pic[1];
    irq = es40_pic_acknowledge (pic);
    }
return pic->vector | (uint8)(irq < 8 ? irq : 7);       /* Spurious acknowledge */
}

/* Typhoon HRM 10.1.1. CPU PIO uses PA<43> and ignores PA<42:35>,
   including the sign extension produced by EV6 43-bit superpages. */
static t_uint64 es40_pio_address (t_uint64 pa)
{
return (pa & (1ULL << 43)) ? pa & ~(0xFFULL << 35) : pa;
}

t_bool es40_read_io (t_uint64 pa, t_uint64 *value, uint32 length)
{
uint32 index, hose;
ES40_PIC *pic;
ES40_UART *uart;
uint8 byte;

pa = es40_pio_address (pa);
if (es40_tga && !(es40_pci_reset & 0x20)) {
    if (pa - ES40_PCI0_MEM < 0x100000000ULL &&
        tga_access ((uint32)pa, 1u << length, value, FALSE))
        return TRUE;
    if (length == L_BYTE && (pa == ES40_ISA_IO + 0x60 || pa == ES40_ISA_IO + 0x64)) {
        *value = alpha_kbc_read ((uint32)(pa - ES40_ISA_IO));
        return TRUE;
        }
    }
if (length == L_BYTE && !(es40_pci_reset & 0x20) &&
    (pa - ES40_ISA_IO - 0x40 < 4 || pa == ES40_ISA_IO + 0x61)) {
    uint32 port = (uint32)(pa - ES40_ISA_IO);
    es40_pit_update ();
    *value = alpha_pit_read (port);
    return TRUE;
    }
if (length == L_BYTE && pa - ES40_ISA_IO < 0x10000 &&
    !(es40_pci_reset & 0x20) && wss_io_read ((uint32)(pa - ES40_ISA_IO), &byte)) {
    *value = byte;
    return TRUE;
    }

if (!(es40_pci_reset & 0x40) &&
    ((pa - ES40_PCI1_MEM < 0x100000000ULL &&
      alpha_ncr_pci_read ((uint32) (pa - ES40_PCI1_MEM), TRUE, value, length)) ||
     (pa - ES40_PCI1_IO < 0x2000000 &&
      alpha_ncr_pci_read ((uint32) (pa - ES40_PCI1_IO), FALSE, value, length))))
    return TRUE;
if (es40_tulip_visible () &&
    ((pa - ES40_PCI1_MEM < 0x100000000ULL &&
      alpha_tulip_pci_read ((uint32)(pa - ES40_PCI1_MEM), TRUE, value, length)) ||
     (pa - ES40_PCI1_IO < 0x2000000 &&
      alpha_tulip_pci_read ((uint32)(pa - ES40_PCI1_IO), FALSE, value, length))))
    return TRUE;
if (es40_pci_config_address (pa, &hose, &index)) {
    es40_pci_config_read (hose, index, length, value);
    return TRUE;
    }
if (length == L_BYTE && pa == ES40_CMOS_DATA) {
    *value = es40_rtc_read (es40_cmos_selector & 0x7F);
    return TRUE;
    }
if (length == L_BYTE && pa - ES40_FDC < 8 && !(es40_pci_reset & 0x20)) {
    *value = alpha_fdc_read ((uint32) (pa - ES40_FDC));
    return TRUE;
    }
if (length == L_BYTE && (uart = es40_uart_address (pa)) != NULL) {
    *value = es40_uart_read (uart, (uint32) (pa & 7));
    es40_uart_update_irq (uart);
    return TRUE;
    }
if (length == L_BYTE && (pic = es40_pic_address (pa)) != NULL) {
    *value = (pa & 1) ? pic->mask : (pic->read_isr ? pic->in_service : es40_pic_requests (pic));
    return TRUE;
    }
if (pa == ES40_PCI0_IACK) {
    *value = es40_pic_ack ();
    return TRUE;
    }
if (length != L_QUAD)
    return FALSE;
if (es40_flash_address (pa, &index)) {
    *value = es40_flash_read (index);
    return TRUE;
    }
if (pa == ES40_TIG_SMIR) {
    /* TIG SMIR reports the inverted, active-low reset inputs. Bits 5
       and 6 are set while the respective PCI buses are in reset.
       Bit 3 reads as one in ES40 console logout frames. */
    *value = 0x08 | es40_pci_reset | (es40_halt_switch ? 2 : 0);
    return TRUE;
    }
if (pa == ES40_TIG_CLR_PWR) {
    *value = 0;                                        /* No power fault asserted */
    return TRUE;
    }
if (es40_pchip_address (pa, &hose, &index)) {
    if (index < 12)
        *value = es40_pchip_windows[hose][index];
    else if (index == 0x0C)                            /* PCTL */
        *value = es40_pchip_ctl[hose] | ((t_uint64) hose << 46) | (1ULL << 45) | (2ULL << 40);
    else if (index == 0x10)                            /* PERRMASK */
        *value = es40_pchip_error_mask[hose];
    else if (index == 0x0F)                            /* PERROR */
        *value = es40_pchip_error[hose];
    else if (index == 0x20)                            /* SPRST */
        *value = 0;
    else
        return FALSE;
    return TRUE;
    }
if (es40_dpr_address (pa, &index)) {
    *value = es40_dpr[index];
    return TRUE;
    }
if (pa == ES40_TIG_HALT) {
    *value = es40_tig_halt;
    return TRUE;
    }
if (pa == ES40_CCHIP_DIM0) {
    *value = es40_dim0;
    return TRUE;
    }
if (pa == ES40_CCHIP_DIR0 || pa == ES40_CCHIP_DRIR) {
    *value = es40_device_requests ();
    if (pa == ES40_CCHIP_DIR0)
        *value &= es40_dim0;
    return TRUE;
    }
/* Typhoon section 10.2.4. Each Dchip drives one byte of a quadword. */
if (pa == ES40_DCHIP_DSC || pa == ES40_DCHIP_STR ||
    pa == ES40_DCHIP_DREV || pa == ES40_DCHIP_DSC2) {
    if (pa == ES40_DCHIP_STR)
        *value = es40_str;
    else if (pa == ES40_DCHIP_DSC)
        *value = (0x40 | ES40_DCHIP_BC) * ES40_DCHIP_LANES;
    else
        *value = pa == ES40_DCHIP_DREV ? ES40_DCHIP_LANES : 0;
    return TRUE;
    }
if (pa == ES40_CCHIP_CSC) {
    /* Two wide PAD buses, both Pchips populated. */
    *value = (3ULL << 60) | (1u << 14) | ((es40_str & 0x3F) << 8) | ES40_DCHIP_BC;
    return TRUE;
    }
if (pa >= ES40_CCHIP_AAR0 && pa < ES40_CCHIP_AAR0 + 0x100 && !(pa & 63)) {
    *value = pa == ES40_CCHIP_AAR0 ? es40_aar0 : 0;
    return TRUE;
    }
if (pa != ES40_CCHIP_MISC)
    return FALSE;
/* Typhoon reference manual, section 10.2.2.3. Only CPU 0 is present. */
*value = ES40_MISC_REV | es40_misc_arbitration | (es40_interval_pending ? ES40_MISC_ITINTR : 0) |
    (es40_ipi_pending ? ES40_MISC_IPINTR : 0);
return TRUE;
}

t_bool es40_write_io (t_uint64 pa, t_uint64 value, uint32 length)
{
uint32 index, hose;
ES40_PIC *pic;
ES40_UART *uart;

pa = es40_pio_address (pa);
if (es40_tga && !(es40_pci_reset & 0x20)) {
    if (pa - ES40_PCI0_MEM < 0x100000000ULL &&
        tga_access ((uint32)pa, 1u << length, &value, TRUE))
        return TRUE;
    if (length == L_BYTE && (pa == ES40_ISA_IO + 0x60 || pa == ES40_ISA_IO + 0x64)) {
        alpha_kbc_write ((uint32)(pa - ES40_ISA_IO), (uint8)value);
        return TRUE;
        }
    }
if (length == L_BYTE && !(es40_pci_reset & 0x20) &&
    (pa - ES40_ISA_IO - 0x40 < 4 || pa == ES40_ISA_IO + 0x61)) {
    uint32 port = (uint32)(pa - ES40_ISA_IO);
    es40_pit_update ();
    alpha_pit_write (port, (uint8)value);
    if (port == 0x40 || port == 0x43) {
        sim_cancel (&es40_units[3]);
        es40_pit_schedule ();
        }
    return TRUE;
    }
if (length == L_BYTE && pa - ES40_ISA_IO < 0x10000 &&
    !(es40_pci_reset & 0x20) && wss_io_write ((uint32)(pa - ES40_ISA_IO), (uint8)value))
    return TRUE;

if (!(es40_pci_reset & 0x40) &&
    ((pa - ES40_PCI1_MEM < 0x100000000ULL &&
      alpha_ncr_pci_write ((uint32) (pa - ES40_PCI1_MEM), TRUE, value, length)) ||
     (pa - ES40_PCI1_IO < 0x2000000 &&
      alpha_ncr_pci_write ((uint32) (pa - ES40_PCI1_IO), FALSE, value, length))))
    return TRUE;
if (es40_tulip_visible () &&
    ((pa - ES40_PCI1_MEM < 0x100000000ULL &&
      alpha_tulip_pci_write ((uint32)(pa - ES40_PCI1_MEM), TRUE, value, length)) ||
     (pa - ES40_PCI1_IO < 0x2000000 &&
      alpha_tulip_pci_write ((uint32)(pa - ES40_PCI1_IO), FALSE, value, length))))
    return TRUE;
if (es40_pci_config_address (pa, &hose, &index)) {
    es40_pci_config_write (hose, index, length, value);
    return TRUE;
    }
if (length == L_BYTE && pa == ES40_CMOS_INDEX) {
    es40_cmos_selector = (uint8) value;
    return TRUE;
    }
if (length == L_BYTE && pa == ES40_CMOS_DATA) {
    es40_rtc_write (es40_cmos_selector & 0x7F, (uint8) value);
    return TRUE;
    }
if (length == L_BYTE && pa - ES40_FDC < 8 && !(es40_pci_reset & 0x20)) {
    alpha_fdc_write ((uint32) (pa - ES40_FDC), (uint8) value);
    return TRUE;
    }
if (length == L_BYTE && (uart = es40_uart_address (pa)) != NULL) {
    es40_uart_write (uart, (uint32) (pa & 7), (uint8) value);
    es40_uart_update_irq (uart);
    return TRUE;
    }
if (length == L_BYTE && (pic = es40_pic_address (pa)) != NULL) {
    es40_pic_write (pic, (pa & 1) != 0, (uint8) value);
    return TRUE;
    }
if (length != L_QUAD)
    return FALSE;
if (pa == ES40_DCHIP_STR) {
    es40_str = value & (0x3F * ES40_DCHIP_LANES);
    return TRUE;
    }
if (es40_pchip_address (pa, &hose, &index)) {
    if (index < 3)
        es40_pchip_windows[hose][index] = value & 0xFFF00003ULL;
    else if (index == 3)
        es40_pchip_windows[hose][index] = (value & 0x80FFF00001ULL) | 2;
    else if (index < 8)
        es40_pchip_windows[hose][index] = value & 0xFFF00000ULL;
    else if (index < 12)
        es40_pchip_windows[hose][index] = value & 0x7FFFFFC00ULL;
    else if (index == 0x0C)
        es40_pchip_ctl[hose] = value & 0x1CFF00FC7FFFULL;
    else if (index == 0x10)
        es40_pchip_error_mask[hose] = value & ES40_PERROR_BITS;
    else if (index == 0x0F)
        es40_pchip_error[hose] &= ~(value & ES40_PERROR_BITS);
    else if (index == 0x11)
        es40_pchip_error_set (hose, value & ES40_PERROR_BITS, value & ~(t_uint64) M16);
    else if (index == 0x12 || index == 0x13)            /* No cached DMA translations */
        return TRUE;
    else if (index == 0x20) {
        /* Each SPRST write toggles the PCI bus reset signal (section 8.7). */
        es40_pci_reset ^= 0x20u << hose;
        if (hose == 0 && es40_tga)
            tga_reset (&es40_units[2], (es40_pci_reset & 0x20) ? NULL : es40_tga_dma_pa, NULL);
        if (hose == 1 && (es40_pci_reset & 0x40)) {
            alpha_tulip_reset (ES40_TULIP_IRQ);
            return alpha_ncr_reset (32) == SCPE_OK;
            }
        }
    else
        return FALSE;
    return TRUE;
    }
if (es40_dpr_address (pa, &index)) {
    es40_dpr[index] = (uint8) value;
    if (index == ES40_RMC_ID)
        es40_rmc_command ();
    return TRUE;
    }
if (es40_flash_address (pa, &index))
    return es40_flash_write (index, (uint8) value);
if (pa == ES40_TIG_CLR_PWR)                             /* No power fault asserted */
    return TRUE;
if (pa == ES40_TIG_HALT) {
    /* TIGbus transfers one byte over a quadword PIO transaction. */
    es40_tig_halt = (uint8) value;
    return TRUE;
    }
if (pa == ES40_CCHIP_DIM0) {
    es40_dim0 = value;
    return TRUE;
    }
if (pa != ES40_CCHIP_MISC)
    return FALSE;
if (value & ES40_MISC_ITINTR)
    es40_interval_pending = FALSE;
/* ITINTR and IPINTR are W1C. A write to IPREQ0 then asserts IRQ3.
   The remaining request and pending bits belong to unpopulated sockets. */
if (value & ES40_MISC_IPINTR)
    es40_ipi_pending = FALSE;
if (value & ES40_MISC_IPREQ)
    es40_ipi_pending = TRUE;
es40_misc_arbitration |= value & (ES40_MISC_ABT | ES40_MISC_ABW);
if (value & ES40_MISC_ACL)
    es40_misc_arbitration = 0;
return TRUE;
}

static t_stat es40_set_de500 (UNIT *uptr, int32 val, CONST char *cptr, void *desc)
{
if (cptr && *cptr)
    return SCPE_ARG;
es40_de500 = val != 0;
if (cpu_model == ALPHA_PLATFORM_ES40)
    alpha_tulip_reset (ES40_TULIP_IRQ);
return SCPE_OK;
}

static t_stat es40_show_de500 (FILE *stream, UNIT *uptr, int32 val, CONST void *desc)
{
fprintf (stream, "DE500=%s", es40_de500 ? "enabled" : "disabled");
return SCPE_OK;
}

static t_stat es40_set_tga (UNIT *uptr, int32 enable, CONST char *cptr, void *desc)
{
if (cptr && *cptr)
    return SCPE_ARG;
es40_tga = enable != 0;
tga_reset (&es40_units[2], es40_tga && cpu_model == ALPHA_PLATFORM_ES40 ?
    es40_tga_dma_pa : NULL, NULL);
if (cpu_model == ALPHA_PLATFORM_ES40)
    alpha_kbc_reset ();
return SCPE_OK;
}

static t_stat es40_show_tga (FILE *st, UNIT *uptr, int32 val, CONST void *desc)
{
fprintf (st, "%s", es40_tga ? "TGA" : "NOTGA");
return SCPE_OK;
}

static MTAB es40_mod[] = {
    { MTAB_XTD | MTAB_VDV, 1, "TGA", "TGA",
      es40_set_tga, es40_show_tga, NULL, "Install a DECchip 21030 and PS/2 input on hose 0" },
    { MTAB_XTD | MTAB_VDV, 0, NULL, "NOTGA",
      es40_set_tga, NULL, NULL, "Remove the graphics adapter and PS/2 input" },
    { MTAB_XTD | MTAB_VDV | MTAB_VALR, 0, "RTC", "RTC",
      es40_set_rtc, es40_show_rtc, NULL, "Use LOCAL time or OSF UTC with a 1952 year base" },
    { MTAB_XTD | MTAB_VDV, 1, "DE500", "DE500",
      es40_set_de500, es40_show_de500, NULL, "Install the DE500-BA on PCI hose 1" },
    { MTAB_XTD | MTAB_VDV, 0, NULL, "NODE500",
      es40_set_de500, NULL, NULL, "Remove the DE500-BA from PCI hose 1" },
    { MTAB_XTD | MTAB_VDV | MTAB_VALR | MTAB_NC, 0, NULL, "ROM",
      es40_set_rom, NULL, NULL, "Set the ES40 LFU or decompressed SRM image" },
    { MTAB_XTD | MTAB_VDV | MTAB_VALR | MTAB_NC, 1, "NVRAM", "NVRAM",
      es40_set_nvram, es40_show_nvram, NULL, "Load or create SRM environment and FRU EEPROM storage" },
    { MTAB_XTD | MTAB_VDV, 0, NULL, "NONVRAM",
      es40_set_nvram, NULL, NULL, "Keep current SRM settings in memory only" },
    { MTAB_XTD | MTAB_VDV | MTAB_VALR | MTAB_NC, 1, NULL, "FLASH",
      es40_set_flash, NULL, NULL, "Load a read-only 2 MiB raw system flash image" },
    { MTAB_XTD | MTAB_VDV | MTAB_VALR | MTAB_NC, 2, NULL, "FLASHRW",
      es40_set_flash, NULL, NULL, "Load or create a writable 2 MiB raw system flash image" },
    { MTAB_XTD | MTAB_VDV, 0, NULL, "NOFLASH",
      es40_set_flash, NULL, NULL, "Return to the simulated flash and SRM environment" },
    { MTAB_XTD | MTAB_VDV | MTAB_VALR, 0, NULL, "HALT",
      es40_set_halt, NULL, NULL, "Set the front-panel Halt input (IN or OUT)" },
    { MTAB_XTD | MTAB_VDV, 0, "OCP", NULL,
      NULL, es40_show_ocp, NULL, "Show the operator control panel display" },
    { 0 }
    };

DEVICE es40_dev = {
    .name = "ES40", .units = es40_units, .numunits = 4,
    .modifiers = es40_mod, .aradix = 16, .awidth = 44, .aincr = 1,
    .dradix = 16, .dwidth = 64, .reset = es40_reset
    };
