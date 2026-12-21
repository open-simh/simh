/* DEC 3000 Model 300 TCDS and NCR 53C94 initiator.
   DEC 3000 AXP System Programmer's Manual, sections 8.2, 8.3 and 9.6.
   The SCSI bus and target commands use SIMH's sim_scsi implementation. */

#include "alpha_defs.h"
#include "alpha_m300x_tcds.h"
#include "alpha_m400.h"
#include "sim_scsi.h"

#define TCDS_BASE       0x180000000ULL
#define TCDS_CIR        0x040000
#define TCDS_IMER       0x040004
#define TCDS_SDA        0x041000
#define TCDS_DIC        0x041004
#define TCDS_DUD0       0x041008
#define TCDS_DUD1       0x04100C
#define TCDS_CHAN_B     0x100
#define TCDS_ESP        0x080000
#define TCDS_BUF        0x0C0000
#define TCDS_BUF_LEN    128

#define CIR_CONTROL     0x00000F0Fu
#define CIR_GPI         0x000000F0u
#define CIR_DMA_ENABLE  0x00000100u
#define CIR_RESET_N     0x00000400u
#define CIR_DREQ        0x00010000u
#define CIR_SCSI_INT    0x00040000u
#define CIR_PREFETCH    0x00100000u
#define CIR_DMA_ERROR   0x00400000u
#define DIC_ADDRESS     0x03u
#define DIC_WRITE       0x80u
#define TC_IRQ_PIN      3
#define TC_IRQ_TCDS     0x80000000u

#define ESP_FIFO_SIZE   16
#define ESP_DMA_SIZE    65536u
#define ESP_DMA         0x80
#define ESP_TC          0x10
#define ESP_GE          0x40
#define ESP_INTERRUPT   0x80
#define ESP_BUS_RESET   0x80
#define ESP_ILLEGAL     0x40
#define ESP_DISCONNECT  0x20
#define ESP_SERVICE     0x10
#define ESP_COMPLETE    0x08
#define ESP_NO_RESET_IRQ 0x40

#define TCDS_BLOCK_SIZE 512
#define TCDS_DISK_LBN   2050860
#define TCDS_HOST_ID    7
#define TCDS_CDROM      (1u << SCSI_V_UF)
#define ESP_RESPONSE_CYCLES 20000
#define DBG_REG         1
#define DBG_DMA         2

extern uint32 int_req[IPL_HLVL];
extern UNIT cpu_unit;

static struct {
    uint32 cir, imer;
    uint32 buffer[2][TCDS_BUF_LEN / 4];
} tcds;

static struct {
    uint32 sda, dic, dud0, dud1, prefetched;
    uint32 count, reload;
    uint8 fifo[ESP_FIFO_SIZE], fifo_len;
    uint8 command, pending, status, interrupt, pending_interrupt, sequence, target;
    uint8 config[3];
    t_bool dma_pending, fifo_flushed;
} esp[2];

static SCSI_BUS buses[2];
static SCSI_DEV rz26l = {
    SCSI_DISK, 0, 2, FALSE, TCDS_BLOCK_SIZE, TCDS_DISK_LBN,
    "DEC", "RZ26L    (C) DEC", "0008", "RZ26L", 0
    };
/* The RRD42 uses 512-byte logical blocks on the workstation SCSI bus. */
static SCSI_DEV rrd42 = {
    SCSI_CDROM, 0, 2, TRUE, TCDS_BLOCK_SIZE, 0,
    "DEC", "RRD42   (C) DEC", "4.5d", "RRD42", 0
    };
static uint8 dma_buffer[ESP_DMA_SIZE];

#define TCDS_DISK_UNIT \
    { UDATA (NULL, UNIT_FIX | UNIT_ATTABLE | UNIT_ROABLE, TCDS_DISK_LBN) }

static UNIT tcds_units[] = {
    TCDS_DISK_UNIT, TCDS_DISK_UNIT, TCDS_DISK_UNIT, TCDS_DISK_UNIT,
    TCDS_DISK_UNIT, TCDS_DISK_UNIT, TCDS_DISK_UNIT
    };

static DEBTAB tcds_debug[] = {
    { "REG", DBG_REG, "TCDS and ESP register access" },
    { "DMA", DBG_DMA, "TCDS DMA transfers" },
    { "SCMD", SCSI_DBG_CMD, "SCSI commands" },
    { "SMSG", SCSI_DBG_MSG, "SCSI messages" },
    { "SBUS", SCSI_DBG_BUS, "SCSI bus activity" },
    { "SDSK", SCSI_DBG_DSK, "SCSI disk activity" },
    { NULL }
    };

static t_stat tcds_reset (DEVICE *dptr);
static t_stat esp_interrupt_svc (UNIT *uptr);

static UNIT esp_interrupt_unit[2] = {
    { UDATA (&esp_interrupt_svc, 0, 0) },
    { UDATA (&esp_interrupt_svc, 0, 0) }
};
static DEVICE esp_interrupt_dev = {
    .name = "TCDS-IRQ", .units = esp_interrupt_unit, .numunits = 2
    };

static SCSI_DEV *tcds_type (UNIT *uptr)
{
    return (uptr->flags & TCDS_CDROM) ? &rrd42 : &rz26l;
}

static t_stat tcds_set_type (UNIT *uptr, int32 val, CONST char *cptr, void *desc)
{
    if (cptr != NULL)
        return SCPE_ARG;
    if (uptr->flags & UNIT_ATT)
        return SCPE_ALATT;
    if ((uptr->flags & TCDS_CDROM) && !val)
        set_writelock (uptr, 0, NULL, NULL);
    uptr->flags = (uptr->flags & ~TCDS_CDROM) | val;
    uptr->capac = TCDS_DISK_LBN;
    scsi_set_unit (&buses[0], uptr, tcds_type (uptr));
    return SCPE_OK;
}

static t_stat tcds_show_type (FILE *st, UNIT *uptr, int32 val, CONST void *desc)
{
    fprintf (st, "type=%s", tcds_type (uptr)->name);
    return SCPE_OK;
}

static MTAB tcds_mod[] = {
    { MTAB_XTD | MTAB_VUN, 0, NULL, "RZ26L",
      &tcds_set_type, NULL, NULL, "Select RZ26L fixed disk" },
    { MTAB_XTD | MTAB_VUN, TCDS_CDROM, NULL, "RRD42",
      &tcds_set_type, NULL, NULL, "Select RRD42 CD-ROM" },
    { MTAB_XTD | MTAB_VUN, 0, "TYPE", NULL,
      NULL, &tcds_show_type, NULL, "Show SCSI device type" },
    { 0 }
};

static t_stat tcds_attach (UNIT *uptr, CONST char *path)
{
    /* A READ/WRITE(10) can span up to 65535 disk sectors across multiple DMAs. */
    t_stat result = scsi_init (&buses[0], 65536u * TCDS_BLOCK_SIZE);

    if (result != SCPE_OK)
        return result;
    return scsi_attach (uptr, path);
}

DEVICE tcds_dev = {
    .name = "TCDS", .units = tcds_units, .numunits = TCDS_HOST_ID,
    .aradix = 16, .awidth = 32, .aincr = 1, .dradix = 16, .dwidth = 8,
    .modifiers = tcds_mod, .reset = tcds_reset, .attach = tcds_attach, .detach = scsi_detach,
    .flags = DEV_DEBUG | DEV_DISK | DEV_SECTORS, .debflags = tcds_debug
    };

t_bool m300x_tcds_irq (void)
{
    return (tcds.cir & tcds.imer & 0xFFFF0000u) != 0;
}

static void tcds_update_irq (void)
{
    if (cpu_model == ALPHA_PLATFORM_M300X && m300x_tcds_irq ())
        int_req[TC_IRQ_PIN] |= TC_IRQ_TCDS;
    else
        int_req[TC_IRQ_PIN] &= ~TC_IRQ_TCDS;
}

static void tcds_signal (uint32 condition)
{
    tcds.cir |= condition & (tcds.imer << 16);
    tcds_update_irq ();
}

static void esp_clear_interrupt (uint32 port)
{
    esp[port].interrupt = 0;
    esp[port].status &= ESP_TC;
}

static void esp_publish_interrupt (uint32 port)
{
    if ((tcds.imer & ((CIR_PREFETCH << port) >> 16)) && !(tcds.cir & (CIR_PREFETCH << port))) {
        /* The ASIC reads the ESP interrupt last, after capturing status and flags. */
        esp[port].prefetched = ((uint32)(esp[port].status | buses[port].phase) << 8) |
            ((uint32)((esp[port].sequence << 5) | esp[port].fifo_len) << 16) |
            ((uint32)esp[port].interrupt << 24);
        esp_clear_interrupt (port);
    }
    tcds_signal ((CIR_SCSI_INT | CIR_PREFETCH) << port);
}

static void esp_raise_interrupt (uint32 port, uint8 reason)
{
    esp[port].interrupt |= reason;
    esp[port].status |= ESP_INTERRUPT;
    esp_publish_interrupt (port);
}

static t_stat esp_interrupt_svc (UNIT *uptr)
{
    uint32 port = (uint32)(uptr - esp_interrupt_unit);
    esp_raise_interrupt (port, esp[port].pending_interrupt);
    esp[port].pending_interrupt = 0;
    return SCPE_OK;
}

static void esp_interrupt (uint32 port, uint8 reason)
{
    /* The ESP rejects an illegal command during decode. No bus sequence
       is started, and any outstanding bus completion retains its deadline. */
    if (reason == ESP_ILLEGAL) {
        esp_raise_interrupt (port, reason);
        return;
    }
    /* A bus sequence completes after the initiating command write. */
    esp[port].pending_interrupt |= reason;
    sim_activate (&esp_interrupt_unit[port], ESP_RESPONSE_CYCLES);
}

static void esp_cancel_interrupt (uint32 port)
{
    sim_cancel (&esp_interrupt_unit[port]);
    esp[port].pending_interrupt = 0;
}

static void esp_reset (uint32 port)
{
    esp_cancel_interrupt (port);
    esp[port].reload = esp[port].count = 0;
    esp[port].fifo_len = esp[port].command = esp[port].status = esp[port].interrupt = 0;
    esp[port].sequence = 0;
    esp[port].config[0] &= 7;
    esp[port].config[1] = esp[port].config[2] = 0;
    esp[port].dma_pending = esp[port].fifo_flushed = FALSE;
    scsi_reset (&buses[port]);
}

void m300x_tcds_reset_controller (void)
{
    uint8 initiator_a = esp[0].config[0] & 7;
    uint8 initiator_b = esp[1].config[0] & 7;

    memset (esp, 0, sizeof (esp));
    esp[0].config[0] = initiator_a;
    esp[1].config[0] = initiator_b;
    memset (&tcds, 0, sizeof (tcds));
    esp_reset (0);
    esp_reset (1);
    tcds_update_irq ();
}

static t_stat tcds_reset (DEVICE *dptr)
{
    uint32 id, port = 0;

    sim_register_internal_device (&esp_interrupt_dev);
    buses[port].dptr = dptr;
    buses[port].enforce_disk_write_protect = TRUE;
    for (id = 0; id < dptr->numunits; ++id) {
        UNIT *unit = &dptr->units[id];
        scsi_add_unit (&buses[port], id, unit);
        scsi_set_unit (&buses[port], unit, tcds_type (unit));
        scsi_reset_unit (unit);
    }
    buses[1].dptr = dptr;
    esp[0].config[0] = esp[1].config[0] = alpha_cpu_is_m400 () ? TCDS_HOST_ID : 0;
    m300x_tcds_reset_controller ();
    return SCPE_OK;
}

static void esp_consume (uint32 port, uint32 count)
{
    esp[port].fifo_len -= count;
    memmove (esp[port].fifo, esp[port].fifo + count, esp[port].fifo_len);
}

static void esp_push (uint32 port, uint8 byte)
{
    if (esp[port].fifo_len < sizeof (esp[port].fifo))
        esp[port].fifo[esp[port].fifo_len++] = byte;
    else
        esp[port].status |= ESP_GE;
}

static void esp_count (uint32 port, uint32 count)
{
    esp[port].count -= count;
    if (esp[port].count == 0)
        esp[port].status |= ESP_TC;
}

static t_bool tcds_dma_address (uint32 port, t_bool to_memory, t_uint64 *pa, uint32 *limit)
{
    *pa = ((t_uint64)esp[port].sda << 2) | (esp[port].dic & DIC_ADDRESS);
    if (((esp[port].dic & DIC_WRITE) != 0) != to_memory)
        goto error;
    *limit = esp[port].count;
    if (alpha_cpu_is_m400 ()) {
        uint32 done = 0;
        while (done < *limit) {
            uint32 span;
            t_uint64 phys;
            if (!m400_scsi_page (*pa + done, &phys, &span))
                goto error;
            done += span;
        }
    }
    else {
        if (*pa >= MEMSIZE)
            goto error;
        if (*limit > MEMSIZE - *pa)
            *limit = (uint32)(MEMSIZE - *pa);
    }
    return TRUE;
error:
    tcds_signal (CIR_DMA_ERROR << port);
    return FALSE;
}

static void tcds_dma_store (uint32 port, t_uint64 pa, uint32 count)
{
    uint32 i = 0;
    uint32 lane;

    esp[port].dud0 = esp[port].dud1 = 0;
    /* Software merges the first and last partial longwords from DUD0/1. */
    while (i < count && (lane = (pa & 3)) != 0) {
        esp[port].dud0 |= (1u << lane) | ((uint32)dma_buffer[i++] << (lane * 8));
        ++pa;
    }
    t_uint64 phys = pa;
    uint32 left = alpha_cpu_is_m400 () ? 0 : count - i;
    while (count - i >= 4) {
        if (left == 0) {
            if (!m400_scsi_page (pa, &phys, &left))
                return;
        }
        uint32 word = (uint32)dma_buffer[i] |
            ((uint32)dma_buffer[i + 1] << 8) |
            ((uint32)dma_buffer[i + 2] << 16) |
            ((uint32)dma_buffer[i + 3] << 24);
        WritePL (phys, word);
        phys += 4;
        left -= 4;
        i += 4;
        pa += 4;
    }
    esp[port].sda = (uint32)(pa >> 2);
    for (lane = 0; i < count; ++lane)
        esp[port].dud1 |= (1u << (24 + lane)) | ((uint32)dma_buffer[i++] << (lane * 8));
    esp[port].dic &= ~DIC_ADDRESS;
}

static uint32 esp_dma_transfer (uint32 port, t_bool select, t_bool complete)
{
    t_uint64 pa;
    uint32 i, limit, count;
    t_bool to_memory = (buses[port].phase & 1) != 0;

    if (!tcds_dma_address (port, to_memory, &pa, &limit))
        return 0;
    if (to_memory) {
        if (complete) {
            limit = limit < 2 ? limit : 2;
            count = scsi_read (&buses[port], dma_buffer, limit != 0);
            if (count < limit && buses[port].phase == SCSI_MSGI)
                count += scsi_read (&buses[port], dma_buffer + count, 1);
        }
        else
            count = scsi_read (&buses[port], dma_buffer, limit);
        tcds_dma_store (port, pa, count);
    }
    else {
        for (i = 0; i < limit;) {
            t_uint64 phys = pa + i;
            uint32 span = limit - i;
            if (alpha_cpu_is_m400 () && !m400_scsi_page (pa + i, &phys, &span))
                return 0;
            if (span > limit - i)
                span = limit - i;
            while (span--)
                dma_buffer[i++] = (uint8)ReadPB (phys++);
        }
        if (!select && buses[port].phase == SCSI_MSGO)
            scsi_release_atn (&buses[port]);
        count = scsi_write (&buses[port], dma_buffer, limit);
        esp[port].sda = (uint32)((pa + count) >> 2);
        esp[port].dic = (esp[port].dic & ~DIC_ADDRESS) | ((pa + count) & DIC_ADDRESS);
    }
    esp_count (port, count);
    sim_debug (DBG_DMA, &tcds_dev, "%s memory at %09llX, count %u/%u, residual %u\n",
               to_memory ? "Write" : "Read", (unsigned long long)pa, count, limit, esp[port].count);
    return count;
}

static void esp_select (uint32 port, uint8 command)
{
    uint32 count;
    uint8 operation = command & ~ESP_DMA;

    esp[port].sequence = 0;
    if (esp[port].target == (esp[port].config[0] & 7) || esp[port].target == TCDS_HOST_ID ||
        !buses[port].dev[esp[port].target] ||
        !(buses[port].dev[esp[port].target]->flags & UNIT_ATT) ||
        !scsi_arbitrate (&buses[port], esp[port].config[0] & 7)) {
        esp_interrupt (port, ESP_DISCONNECT);
        return;
    }
    if (operation != 0x41)
        scsi_set_atn (&buses[port]);
    if (!scsi_select (&buses[port], esp[port].target)) {
        scsi_release (&buses[port]);
        esp_interrupt (port, ESP_DISCONNECT);
        return;
    }
    if (command & ESP_DMA)
        count = esp_dma_transfer (port, TRUE, FALSE);
    else {
        count = operation == 0x43 && esp[port].fifo_len ? 1 : esp[port].fifo_len;
        count = scsi_write (&buses[port], esp[port].fifo, count);
        esp_consume (port, count);
    }
    if (buses[port].target < 0) {
        esp[port].sequence = 3;
        scsi_release_atn (&buses[port]);
        esp_interrupt (port, ESP_DISCONNECT);
        return;
    }
    if (operation == 0x43) {
        esp[port].sequence = 1;
        buses[port].phase = SCSI_MSGO;
        scsi_set_atn (&buses[port]);
    }
    else {
        esp[port].sequence = buses[port].phase == SCSI_CMD ? 3 : 4;
        scsi_release_atn (&buses[port]);
    }
    esp_interrupt (port, ESP_SERVICE | ESP_COMPLETE);
}

static void esp_transfer (uint32 port, uint8 command)
{
    uint8 byte;
    uint32 count;

    esp[port].sequence = 0;
    if (command & ESP_DMA)
        esp_dma_transfer (port, FALSE, FALSE);
    else if (buses[port].phase & 1) {
        if (scsi_read (&buses[port], &byte, 1))
            esp_push (port, byte);
    }
    else {
        if (buses[port].phase == SCSI_MSGO)
            scsi_release_atn (&buses[port]);
        count = scsi_write (&buses[port], esp[port].fifo, esp[port].fifo_len);
        esp_consume (port, count);
    }
    if (buses[port].target < 0)
        esp_interrupt (port, ESP_DISCONNECT);
    else
        esp_interrupt (port, ESP_SERVICE | (buses[port].phase == SCSI_MSGI ? ESP_COMPLETE : 0));
}

static void esp_pad (uint32 port, t_bool dma)
{
    uint32 count = dma ? esp[port].count : 1;
    uint32 phase = buses[port].phase;
    uint8 reason = ESP_SERVICE;

    if (buses[port].target < 0) {
        esp_interrupt (port, ESP_ILLEGAL);
        return;
    }
    while (count && buses[port].phase == phase) {
        uint32 length = count < sizeof (dma_buffer) ? count : sizeof (dma_buffer);
        uint32 transferred;

        if (phase & 1)
            transferred = scsi_read (&buses[port], dma_buffer, length);
        else if (dma) {
            memset (dma_buffer, 0, length);
            transferred = scsi_write (&buses[port], dma_buffer, length);
        }
        else
            break;
        if (transferred == 0)
            break;
        count -= transferred;
        if (dma)
            esp_count (port, transferred);
    }
    if (buses[port].target < 0)
        reason = ESP_DISCONNECT;
    else if (buses[port].phase == SCSI_MSGI)
        reason |= ESP_COMPLETE;
    esp_interrupt (port, reason);
}

static void esp_execute (uint32 port, uint8 command)
{
    uint8 bytes[2];
    uint32 count;

    esp[port].command = command;
    if (command & ESP_DMA) {
        esp[port].status &= ~ESP_TC;
        esp[port].count = esp[port].reload ? esp[port].reload : ESP_DMA_SIZE;
    }
    switch (command & ~ESP_DMA) {
        case 0x00:                                    /* NOP */
        case 0x44:                                    /* enable reselection */
            break;
        case 0x45:                                    /* disable reselection */
            esp_interrupt (port, ESP_COMPLETE);
            break;
        case 0x01:                                    /* flush FIFO */
            esp[port].fifo_len = 0;
            esp[port].fifo_flushed = TRUE;
            break;
        case 0x02:                                    /* reset chip */
            esp_reset (port);
            break;
        case 0x03:                                    /* reset SCSI bus */
            esp_cancel_interrupt (port);
            scsi_reset (&buses[port]);
            if (!(esp[port].config[0] & ESP_NO_RESET_IRQ))
                esp_interrupt (port, ESP_BUS_RESET);
            break;
        case 0x10:                                    /* transfer information */
            if (buses[port].target < 0)
                esp_interrupt (port, ESP_ILLEGAL);
            else
                esp_transfer (port, command);
            break;
        case 0x11:                                    /* initiator command complete */
            if (buses[port].target < 0 || buses[port].phase != SCSI_STS) {
                esp_interrupt (port, ESP_ILLEGAL);
                break;
            }
            if (command & ESP_DMA)
                esp_dma_transfer (port, FALSE, TRUE);
            else {
                count = scsi_read (&buses[port], bytes, 1);
                count += scsi_read (&buses[port], bytes + count, 1);
                for (uint32 i = 0; i < count; ++i)
                    esp_push (port, bytes[i]);
            }
            esp[port].sequence = 0;
            esp_interrupt (port, ESP_COMPLETE);
            break;
        case 0x12:                                    /* message accepted */
            if (buses[port].phase == SCSI_MSGI && buses[port].buf_t == buses[port].buf_b)
                scsi_release (&buses[port]);
            esp_interrupt (port, buses[port].target < 0 ? ESP_DISCONNECT : ESP_SERVICE);
            break;
        case 0x18:                                    /* transfer pad */
            esp_pad (port, (command & ESP_DMA) != 0);
            break;
        case 0x1A: scsi_set_atn (&buses[port]); break;
        case 0x1B: scsi_release_atn (&buses[port]); break;
        case 0x41: case 0x42: case 0x43: case 0x46:  /* select */
            esp_select (port, command);
            break;
        default:
            esp_interrupt (port, ESP_ILLEGAL);
            break;
    }
}

static void esp_command (uint32 port, uint8 command)
{
    uint8 operation = command & ~ESP_DMA;

    esp[port].fifo_flushed = FALSE;
    if (command & ESP_DMA &&
        (operation == 0x10 || operation == 0x11 ||
         (operation >= 0x41 && operation <= 0x43) || operation == 0x46) &&
        !(tcds.cir & (CIR_DMA_ENABLE << port))) {
        esp[port].command = command;
        esp[port].pending = command;
        esp[port].dma_pending = TRUE;
        tcds_signal (CIR_DREQ << port);
        return;
    }
    esp_execute (port, command);
}

static uint8 esp_read (uint32 port, uint32 reg)
{
    uint8 value;

    if (!(tcds.cir & (CIR_RESET_N << port)))
        return 0;
    switch (reg) {
        case 0: return (uint8)esp[port].count;
        case 1: return (uint8)(esp[port].count >> 8);
        case 2:
            if (!esp[port].fifo_len)
                return 0;
            value = esp[port].fifo[0];
            esp_consume (port, 1);
            return value;
        case 3: return esp[port].command;
        case 4: return esp[port].status | buses[port].phase;
        case 5:
            /* A polled FIFO flush completion belongs only to that command. */
            value = esp[port].interrupt;
            if (!(esp[port].status & ESP_INTERRUPT) && esp[port].fifo_flushed)
                value = ESP_COMPLETE;
            esp[port].fifo_flushed = FALSE;
            esp_clear_interrupt (port);
            return value;
        case 6: return esp[port].sequence;
        case 7: return (esp[port].sequence << 5) | esp[port].fifo_len;
        case 8: return esp[port].config[0];
        case 11: return esp[port].config[1];
        case 12: return esp[port].config[2];
    }
    return 0;
}

static void esp_write (uint32 port, uint32 reg, uint8 value)
{
    if (!(tcds.cir & (CIR_RESET_N << port)))
        return;
    switch (reg) {
        case 0: esp[port].reload = (esp[port].reload & 0xFF00) | value; break;
        case 1: esp[port].reload = (esp[port].reload & 0x00FF) | ((uint32)value << 8); break;
        case 2: esp_push (port, value); break;
        case 3: esp_command (port, value); break;
        case 4: esp[port].target = value & 7; break;
        case 8: esp[port].config[0] = value; break;
        case 11: esp[port].config[1] = value; break;
        case 12: esp[port].config[2] = value; break;
    }
}

t_bool m300x_tcds_access (t_uint64 pa, uint32 *value, t_bool write)
{
    uint32 offset, port;

    if (pa < TCDS_BASE || pa >= TCDS_BASE + TCDS_BUF + TCDS_CHAN_B + TCDS_BUF_LEN || (pa & 3))
        return FALSE;
    offset = (uint32)(pa - TCDS_BASE);
    port = (offset & TCDS_CHAN_B) != 0;
    if (offset >= TCDS_BUF && ((offset - TCDS_BUF) & 0xFF) < TCDS_BUF_LEN) {
        uint32 bank = (offset - TCDS_BUF) / TCDS_CHAN_B;
        uint32 word = ((offset - TCDS_BUF) & 0xFF) / 4;
        if (write)
            tcds.buffer[bank][word] = *value;
        else
            *value = tcds.buffer[bank][word];
    }
    else if ((offset >= TCDS_ESP && offset < TCDS_ESP + 64) ||
             (alpha_cpu_is_m400 () && offset >= TCDS_ESP + TCDS_CHAN_B &&
              offset < TCDS_ESP + TCDS_CHAN_B + 64)) {
        uint32 reg = ((offset - TCDS_ESP) & 0xFF) / 4;
        if (write)
            esp_write (port, reg, (uint8)*value);
        else
            *value = esp_read (port, reg);
    }
    else if (write) {
        switch (offset) {
            case TCDS_CIR:
                if ((tcds.cir & (CIR_RESET_N << port)) && !(*value & (CIR_RESET_N << port)))
                    memset (tcds.buffer[0], 0, sizeof (tcds.buffer[0]));
                if ((tcds.cir & (CIR_RESET_N << 1)) && !(*value & (CIR_RESET_N << 1)))
                    memset (tcds.buffer[1], 0, sizeof (tcds.buffer[1]));
                tcds.cir = (tcds.cir & *value & 0xFFFF0000u) | (*value & CIR_CONTROL);
                for (port = 0; port < (alpha_cpu_is_m400 () ? 2u : 1u); ++port) {
                    if (!(tcds.cir & (CIR_RESET_N << port))) {
                        esp_reset (port);
                        esp[port].dud0 = esp[port].dud1 = esp[port].prefetched = 0;
                    }
                    else if ((tcds.cir & (CIR_DMA_ENABLE << port)) && esp[port].dma_pending) {
                        esp[port].dma_pending = FALSE;
                        esp_execute (port, esp[port].pending);
                    }
                    /* Clearing CIR does not acknowledge the 53C94. Its
                       interrupt line stays asserted until ESP_INTR is read,
                       either directly or by the ASIC prefetch. */
                    if ((esp[port].status & ESP_INTERRUPT) && !(tcds.cir & (CIR_PREFETCH << port)))
                        esp_publish_interrupt (port);
                }
                tcds_update_irq ();
                break;
            case TCDS_IMER:
                tcds.imer = *value;
                for (port = 0; port < (alpha_cpu_is_m400 () ? 2u : 1u); ++port)
                    if (esp[port].status & ESP_INTERRUPT)
                        esp_publish_interrupt (port);
                tcds_update_irq ();
                break;
            case TCDS_SDA: esp[port].sda = *value; esp[port].dud0 = esp[port].dud1 = 0; break;
            case TCDS_DIC: esp[port].dic = *value & 0xFF; break;
            case TCDS_SDA + TCDS_CHAN_B: esp[1].sda = *value; break;
            case TCDS_DIC + TCDS_CHAN_B: esp[1].dic = *value & 0xFF; break;
            case TCDS_DUD0: case TCDS_DUD1:
            case TCDS_DUD0 + TCDS_CHAN_B: case TCDS_DUD1 + TCDS_CHAN_B: break;
            default: return FALSE;
        }
    }
    else {
        switch (offset) {
            case TCDS_CIR: *value = tcds.cir | CIR_GPI; break;
            case TCDS_IMER: *value = tcds.imer; break;
            case TCDS_SDA: *value = esp[port].sda; break;
            case TCDS_DIC: *value = esp[port].dic | esp[port].prefetched; break;
            case TCDS_DUD0: *value = esp[port].dud0; break;
            case TCDS_DUD1: *value = esp[port].dud1; break;
            case TCDS_SDA + TCDS_CHAN_B: *value = esp[1].sda; break;
            case TCDS_DIC + TCDS_CHAN_B: *value = esp[1].dic | esp[1].prefetched; break;
            case TCDS_DUD0 + TCDS_CHAN_B: case TCDS_DUD1 + TCDS_CHAN_B:
                *value = 0; break;
            default: return FALSE;
        }
    }
    sim_debug (DBG_REG, &tcds_dev, "%c %06X %08X\n", write ? 'W' : 'R', offset, *value);
    return TRUE;
}

/* uranus-2.0cache: STQ to sparse space.  The data is in the low longword and
   the byte lane enables of the store are in the high one.  OpenVMS V6.1 and
   V6.2 drive the NCR 53C94 and the TCDS registers this way (the SRM console,
   the OpenVMS boot driver and OSF/1 use longword accesses).  A longword
   register changes only in the enabled lanes; an 8 bit ESP register sits on
   byte lane 0 and is written only when that lane is enabled (reading it has
   side effects, so there is no read-modify-write).  Reads are the same as
   with a longword access. */
t_bool m300x_tcds_access_q (t_uint64 pa, uint32 *value, uint32 lanes, t_bool write)
{
    uint32 offset, cur;

    if (!write)
        return m300x_tcds_access (pa, value, FALSE);
    if (pa < TCDS_BASE || pa >= TCDS_BASE + TCDS_BUF + TCDS_CHAN_B + TCDS_BUF_LEN || (pa & 3))
        return FALSE;
    offset = (uint32)(pa - TCDS_BASE);
    if ((offset >= TCDS_ESP && offset < TCDS_ESP + 64) ||
             (alpha_cpu_is_m400 () && offset >= TCDS_ESP + TCDS_CHAN_B &&
              offset < TCDS_ESP + TCDS_CHAN_B + 64))
        /* The Model 400 TCDS ignores byte enables on ESP register writes
           (EK-D3SYS-PM section 8.3). The register consumes data bits 7:0. */
        return (alpha_cpu_is_m400 () || (lanes & 0xFF)) ?
            m300x_tcds_access (pa, value, TRUE) : TRUE;
    if (lanes == 0xFFFFFFFFu)
        return m300x_tcds_access (pa, value, TRUE);
    if (!m300x_tcds_access (pa, &cur, FALSE))
        return FALSE;
    cur = (cur & ~lanes) | (*value & lanes);
    return m300x_tcds_access (pa, &cur, TRUE);
}
