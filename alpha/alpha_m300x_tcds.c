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
#define ESP_RESPONSE_CYCLES 20000
#define DBG_REG         1
#define DBG_DMA         2

extern uint32 int_req[IPL_HLVL];
extern UNIT cpu_unit;

static struct {
    uint32 cir, imer, sda, dic, dud0, dud1, prefetched;
    /* Both DMA register banks reside in the TCDS even with only ESP A fitted. */
    uint32 sda_b, dic_b;
    uint32 buffer[2][TCDS_BUF_LEN / 4];
    uint32 count, reload;
    uint8 fifo[ESP_FIFO_SIZE], fifo_len;
    uint8 command, pending, status, interrupt, pending_interrupt, sequence, target;
    uint8 config[3];
    t_bool dma_pending, fifo_flushed;
} tcds;

static SCSI_BUS scsi_bus;
static SCSI_DEV rz26l = {
    SCSI_DISK, 0, 2, FALSE, TCDS_BLOCK_SIZE, TCDS_DISK_LBN,
    "DEC", "RZ26L    (C) DEC", "0008", "RZ26L", 0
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

static UNIT esp_interrupt_unit = { UDATA (&esp_interrupt_svc, 0, 0) };
static DEVICE esp_interrupt_dev = {
    .name = "TCDS-IRQ", .units = &esp_interrupt_unit, .numunits = 1
    };

static t_stat tcds_attach (UNIT *uptr, CONST char *path)
{
    /* A READ/WRITE(10) can span up to 65535 disk sectors across multiple DMAs. */
    t_stat result = scsi_init (&scsi_bus, 65536u * TCDS_BLOCK_SIZE);

    if (result != SCPE_OK)
        return result;
    return scsi_attach (uptr, path);
}

DEVICE tcds_dev = {
    .name = "TCDS", .units = tcds_units, .numunits = TCDS_HOST_ID,
    .aradix = 16, .awidth = 32, .aincr = 1, .dradix = 16, .dwidth = 8,
    .reset = tcds_reset, .attach = tcds_attach, .detach = scsi_detach,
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

static void esp_clear_interrupt (void)
{
    tcds.interrupt = 0;
    tcds.status &= ESP_TC;
}

static void esp_publish_interrupt (void)
{
    if ((tcds.imer & (CIR_PREFETCH >> 16)) && !(tcds.cir & CIR_PREFETCH)) {
        /* The ASIC reads the ESP interrupt last, after capturing status and flags. */
        tcds.prefetched = ((uint32)(tcds.status | scsi_bus.phase) << 8) |
            ((uint32)((tcds.sequence << 5) | tcds.fifo_len) << 16) |
            ((uint32)tcds.interrupt << 24);
        esp_clear_interrupt ();
    }
    tcds_signal (CIR_SCSI_INT | CIR_PREFETCH);
}

static t_stat esp_interrupt_svc (UNIT *uptr)
{
    tcds.interrupt |= tcds.pending_interrupt;
    tcds.pending_interrupt = 0;
    tcds.status |= ESP_INTERRUPT;
    esp_publish_interrupt ();
    return SCPE_OK;
}

static void esp_interrupt (uint8 reason)
{
    /* A bus sequence completes after the initiating command write. */
    tcds.pending_interrupt |= reason;
    sim_activate (&esp_interrupt_unit, ESP_RESPONSE_CYCLES);
}

static void esp_cancel_interrupt (void)
{
    sim_cancel (&esp_interrupt_unit);
    tcds.pending_interrupt = 0;
}

static void esp_reset (void)
{
    esp_cancel_interrupt ();
    tcds.reload = tcds.count = 0;
    tcds.fifo_len = tcds.command = tcds.status = tcds.interrupt = 0;
    tcds.sequence = 0;
    tcds.config[0] &= 7;
    tcds.config[1] = tcds.config[2] = 0;
    tcds.dma_pending = tcds.fifo_flushed = FALSE;
    scsi_reset (&scsi_bus);
}

static t_stat tcds_reset (DEVICE *dptr)
{
    uint32 id;

    sim_register_internal_device (&esp_interrupt_dev);
    scsi_bus.dptr = dptr;
    scsi_bus.enforce_disk_write_protect = TRUE;
    for (id = 0; id < dptr->numunits; ++id) {
        UNIT *unit = &dptr->units[id];
        scsi_add_unit (&scsi_bus, id, unit);
        scsi_set_unit (&scsi_bus, unit, &rz26l);
        scsi_reset_unit (unit);
    }
    memset (&tcds, 0, sizeof (tcds));
    esp_reset ();
    tcds_update_irq ();
    return SCPE_OK;
}

static void esp_consume (uint32 count)
{
    tcds.fifo_len -= count;
    memmove (tcds.fifo, tcds.fifo + count, tcds.fifo_len);
}

static void esp_push (uint8 byte)
{
    if (tcds.fifo_len < sizeof (tcds.fifo))
        tcds.fifo[tcds.fifo_len++] = byte;
    else
        tcds.status |= ESP_GE;
}

static void esp_count (uint32 count)
{
    tcds.count -= count;
    if (tcds.count == 0)
        tcds.status |= ESP_TC;
}

static t_bool tcds_dma_address (t_bool to_memory, t_uint64 *pa, uint32 *limit)
{
    *pa = ((t_uint64)tcds.sda << 2) | (tcds.dic & DIC_ADDRESS);
    if (((tcds.dic & DIC_WRITE) != 0) != to_memory)
        goto error;
    *limit = tcds.count;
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
    tcds_signal (CIR_DMA_ERROR);
    return FALSE;
}

static void tcds_dma_store (t_uint64 pa, uint32 count)
{
    uint32 i = 0;
    uint32 lane;

    tcds.dud0 = tcds.dud1 = 0;
    /* Software merges the first and last partial longwords from DUD0/1. */
    while (i < count && (lane = (pa & 3)) != 0) {
        tcds.dud0 |= (1u << lane) | ((uint32)dma_buffer[i++] << (lane * 8));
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
    tcds.sda = (uint32)(pa >> 2);
    for (lane = 0; i < count; ++lane)
        tcds.dud1 |= (1u << (24 + lane)) | ((uint32)dma_buffer[i++] << (lane * 8));
    tcds.dic &= ~DIC_ADDRESS;
}

static uint32 esp_dma_transfer (t_bool select, t_bool complete)
{
    t_uint64 pa;
    uint32 i, limit, count;
    t_bool to_memory = (scsi_bus.phase & 1) != 0;

    if (!tcds_dma_address (to_memory, &pa, &limit))
        return 0;
    if (to_memory) {
        if (complete) {
            limit = limit < 2 ? limit : 2;
            count = scsi_read (&scsi_bus, dma_buffer, limit != 0);
            if (count < limit && scsi_bus.phase == SCSI_MSGI)
                count += scsi_read (&scsi_bus, dma_buffer + count, 1);
        }
        else
            count = scsi_read (&scsi_bus, dma_buffer, limit);
        tcds_dma_store (pa, count);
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
        if (!select && scsi_bus.phase == SCSI_MSGO)
            scsi_release_atn (&scsi_bus);
        count = scsi_write (&scsi_bus, dma_buffer, limit);
        tcds.sda = (uint32)((pa + count) >> 2);
        tcds.dic = (tcds.dic & ~DIC_ADDRESS) | ((pa + count) & DIC_ADDRESS);
    }
    esp_count (count);
    sim_debug (DBG_DMA, &tcds_dev, "%s memory at %09llX, count %u/%u, residual %u\n",
               to_memory ? "Write" : "Read", (unsigned long long)pa, count, limit, tcds.count);
    return count;
}

static void esp_select (uint8 command)
{
    uint32 count;
    uint8 operation = command & ~ESP_DMA;

    tcds.sequence = 0;
    if (tcds.target == (tcds.config[0] & 7) || tcds.target == TCDS_HOST_ID ||
        !(tcds_units[tcds.target].flags & UNIT_ATT) ||
        !scsi_arbitrate (&scsi_bus, tcds.config[0] & 7)) {
        esp_interrupt (ESP_DISCONNECT);
        return;
    }
    if (operation != 0x41)
        scsi_set_atn (&scsi_bus);
    if (!scsi_select (&scsi_bus, tcds.target)) {
        scsi_release (&scsi_bus);
        esp_interrupt (ESP_DISCONNECT);
        return;
    }
    if (command & ESP_DMA)
        count = esp_dma_transfer (TRUE, FALSE);
    else {
        count = operation == 0x43 && tcds.fifo_len ? 1 : tcds.fifo_len;
        count = scsi_write (&scsi_bus, tcds.fifo, count);
        esp_consume (count);
    }
    if (scsi_bus.target < 0) {
        tcds.sequence = 3;
        scsi_release_atn (&scsi_bus);
        esp_interrupt (ESP_DISCONNECT);
        return;
    }
    if (operation == 0x43) {
        tcds.sequence = 1;
        scsi_bus.phase = SCSI_MSGO;
        scsi_set_atn (&scsi_bus);
    }
    else {
        tcds.sequence = scsi_bus.phase == SCSI_CMD ? 3 : 4;
        scsi_release_atn (&scsi_bus);
    }
    esp_interrupt (ESP_SERVICE | ESP_COMPLETE);
}

static void esp_transfer (uint8 command)
{
    uint8 byte;
    uint32 count;

    tcds.sequence = 0;
    if (command & ESP_DMA)
        esp_dma_transfer (FALSE, FALSE);
    else if (scsi_bus.phase & 1) {
        if (scsi_read (&scsi_bus, &byte, 1))
            esp_push (byte);
    }
    else {
        if (scsi_bus.phase == SCSI_MSGO)
            scsi_release_atn (&scsi_bus);
        count = scsi_write (&scsi_bus, tcds.fifo, tcds.fifo_len);
        esp_consume (count);
    }
    if (scsi_bus.target < 0)
        esp_interrupt (ESP_DISCONNECT);
    else
        esp_interrupt (ESP_SERVICE | (scsi_bus.phase == SCSI_MSGI ? ESP_COMPLETE : 0));
}

static void esp_pad (t_bool dma)
{
    uint32 count = dma ? tcds.count : 1;
    uint32 phase = scsi_bus.phase;
    uint8 reason = ESP_SERVICE;

    if (scsi_bus.target < 0) {
        esp_interrupt (ESP_ILLEGAL);
        return;
    }
    while (count && scsi_bus.phase == phase) {
        uint32 length = count < sizeof (dma_buffer) ? count : sizeof (dma_buffer);
        uint32 transferred;

        if (phase & 1)
            transferred = scsi_read (&scsi_bus, dma_buffer, length);
        else if (dma) {
            memset (dma_buffer, 0, length);
            transferred = scsi_write (&scsi_bus, dma_buffer, length);
        }
        else
            break;
        if (transferred == 0)
            break;
        count -= transferred;
        if (dma)
            esp_count (transferred);
    }
    if (scsi_bus.target < 0)
        reason = ESP_DISCONNECT;
    else if (scsi_bus.phase == SCSI_MSGI)
        reason |= ESP_COMPLETE;
    esp_interrupt (reason);
}

static void esp_execute (uint8 command)
{
    uint8 bytes[2];
    uint32 count;

    tcds.command = command;
    if (command & ESP_DMA) {
        tcds.status &= ~ESP_TC;
        tcds.count = tcds.reload ? tcds.reload : ESP_DMA_SIZE;
    }
    switch (command & ~ESP_DMA) {
        case 0x00:                                    /* NOP */
        case 0x44:                                    /* enable reselection */
            break;
        case 0x45:                                    /* disable reselection */
            esp_interrupt (ESP_COMPLETE);
            break;
        case 0x01:                                    /* flush FIFO */
            tcds.fifo_len = 0;
            tcds.fifo_flushed = TRUE;
            break;
        case 0x02:                                    /* reset chip */
            esp_reset ();
            break;
        case 0x03:                                    /* reset SCSI bus */
            esp_cancel_interrupt ();
            scsi_reset (&scsi_bus);
            if (!(tcds.config[0] & ESP_NO_RESET_IRQ))
                esp_interrupt (ESP_BUS_RESET);
            break;
        case 0x10:                                    /* transfer information */
            if (scsi_bus.target < 0)
                esp_interrupt (ESP_ILLEGAL);
            else
                esp_transfer (command);
            break;
        case 0x11:                                    /* initiator command complete */
            if (scsi_bus.target < 0 || scsi_bus.phase != SCSI_STS) {
                esp_interrupt (ESP_ILLEGAL);
                break;
            }
            if (command & ESP_DMA)
                esp_dma_transfer (FALSE, TRUE);
            else {
                count = scsi_read (&scsi_bus, bytes, 1);
                count += scsi_read (&scsi_bus, bytes + count, 1);
                for (uint32 i = 0; i < count; ++i)
                    esp_push (bytes[i]);
            }
            tcds.sequence = 0;
            esp_interrupt (ESP_COMPLETE);
            break;
        case 0x12:                                    /* message accepted */
            if (scsi_bus.phase == SCSI_MSGI && scsi_bus.buf_t == scsi_bus.buf_b)
                scsi_release (&scsi_bus);
            esp_interrupt (scsi_bus.target < 0 ? ESP_DISCONNECT : ESP_SERVICE);
            break;
        case 0x18:                                    /* transfer pad */
            esp_pad ((command & ESP_DMA) != 0);
            break;
        case 0x1A: scsi_set_atn (&scsi_bus); break;
        case 0x1B: scsi_release_atn (&scsi_bus); break;
        case 0x41: case 0x42: case 0x43: case 0x46:  /* select */
            esp_select (command);
            break;
        default:
            esp_interrupt (ESP_ILLEGAL);
            break;
    }
}

static void esp_command (uint8 command)
{
    uint8 operation = command & ~ESP_DMA;

    tcds.fifo_flushed = FALSE;
    if (command & ESP_DMA &&
        (operation == 0x10 || operation == 0x11 ||
         (operation >= 0x41 && operation <= 0x43) || operation == 0x46) &&
        !(tcds.cir & CIR_DMA_ENABLE)) {
        tcds.command = command;
        tcds.pending = command;
        tcds.dma_pending = TRUE;
        tcds_signal (CIR_DREQ);
        return;
    }
    esp_execute (command);
}

static uint8 esp_read (uint32 reg)
{
    uint8 value;

    if (!(tcds.cir & CIR_RESET_N))
        return 0;
    switch (reg) {
        case 0: return (uint8)tcds.count;
        case 1: return (uint8)(tcds.count >> 8);
        case 2:
            if (!tcds.fifo_len)
                return 0;
            value = tcds.fifo[0];
            esp_consume (1);
            return value;
        case 3: return tcds.command;
        case 4: return tcds.status | scsi_bus.phase;
        case 5:
            /* A polled FIFO flush completion belongs only to that command. */
            value = tcds.interrupt;
            if (!(tcds.status & ESP_INTERRUPT) && tcds.fifo_flushed)
                value = ESP_COMPLETE;
            tcds.fifo_flushed = FALSE;
            esp_clear_interrupt ();
            return value;
        case 6: return tcds.sequence;
        case 7: return (tcds.sequence << 5) | tcds.fifo_len;
        case 8: return tcds.config[0];
        case 11: return tcds.config[1];
        case 12: return tcds.config[2];
    }
    return 0;
}

static void esp_write (uint32 reg, uint8 value)
{
    if (!(tcds.cir & CIR_RESET_N))
        return;
    switch (reg) {
        case 0: tcds.reload = (tcds.reload & 0xFF00) | value; break;
        case 1: tcds.reload = (tcds.reload & 0x00FF) | ((uint32)value << 8); break;
        case 2: esp_push (value); break;
        case 3: esp_command (value); break;
        case 4: tcds.target = value & 7; break;
        case 8: tcds.config[0] = value; break;
        case 11: tcds.config[1] = value; break;
        case 12: tcds.config[2] = value; break;
    }
}

t_bool m300x_tcds_access (t_uint64 pa, uint32 *value, t_bool write)
{
    uint32 offset;

    if (pa < TCDS_BASE || pa >= TCDS_BASE + TCDS_BUF + TCDS_CHAN_B + TCDS_BUF_LEN || (pa & 3))
        return FALSE;
    offset = (uint32)(pa - TCDS_BASE);
    if (offset >= TCDS_BUF && ((offset - TCDS_BUF) & 0xFF) < TCDS_BUF_LEN) {
        uint32 bank = (offset - TCDS_BUF) / TCDS_CHAN_B;
        uint32 word = ((offset - TCDS_BUF) & 0xFF) / 4;
        if (write)
            tcds.buffer[bank][word] = *value;
        else
            *value = tcds.buffer[bank][word];
    }
    else if (offset >= TCDS_ESP && offset < TCDS_ESP + 64) {
        uint32 reg = (offset - TCDS_ESP) / 4;
        if (write)
            esp_write (reg, (uint8)*value);
        else
            *value = esp_read (reg);
    }
    else if (write) {
        switch (offset) {
            case TCDS_CIR:
                if ((tcds.cir & CIR_RESET_N) && !(*value & CIR_RESET_N))
                    memset (tcds.buffer[0], 0, sizeof (tcds.buffer[0]));
                if ((tcds.cir & (CIR_RESET_N << 1)) && !(*value & (CIR_RESET_N << 1)))
                    memset (tcds.buffer[1], 0, sizeof (tcds.buffer[1]));
                tcds.cir = (tcds.cir & *value & 0xFFFF0000u) | (*value & CIR_CONTROL);
                if (!(tcds.cir & CIR_RESET_N)) {
                    esp_reset ();
                    tcds.dud0 = tcds.dud1 = tcds.prefetched = 0;
                }
                else if ((tcds.cir & CIR_DMA_ENABLE) && tcds.dma_pending) {
                    tcds.dma_pending = FALSE;
                    esp_execute (tcds.pending);
                }
                if ((tcds.status & ESP_INTERRUPT) && !(tcds.cir & CIR_PREFETCH) &&
                    (tcds.imer & (CIR_PREFETCH >> 16)))
                    esp_publish_interrupt ();
                tcds_update_irq ();
                break;
            case TCDS_IMER:
                tcds.imer = *value;
                if (tcds.status & ESP_INTERRUPT)
                    esp_publish_interrupt ();
                tcds_update_irq ();
                break;
            case TCDS_SDA: tcds.sda = *value; tcds.dud0 = tcds.dud1 = 0; break;
            case TCDS_DIC: tcds.dic = *value & 0xFF; break;
            case TCDS_SDA + TCDS_CHAN_B: tcds.sda_b = *value; break;
            case TCDS_DIC + TCDS_CHAN_B: tcds.dic_b = *value & 0xFF; break;
            case TCDS_DUD0: case TCDS_DUD1:
            case TCDS_DUD0 + TCDS_CHAN_B: case TCDS_DUD1 + TCDS_CHAN_B: break;
            default: return FALSE;
        }
    }
    else {
        switch (offset) {
            case TCDS_CIR: *value = tcds.cir | CIR_GPI; break;
            case TCDS_IMER: *value = tcds.imer; break;
            case TCDS_SDA: *value = tcds.sda; break;
            case TCDS_DIC: *value = tcds.dic | tcds.prefetched; break;
            case TCDS_DUD0: *value = tcds.dud0; break;
            case TCDS_DUD1: *value = tcds.dud1; break;
            case TCDS_SDA + TCDS_CHAN_B: *value = tcds.sda_b; break;
            case TCDS_DIC + TCDS_CHAN_B: *value = tcds.dic_b; break;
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
    if (offset >= TCDS_ESP && offset < TCDS_ESP + 64)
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
