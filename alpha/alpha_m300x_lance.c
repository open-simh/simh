/* DEC 3000/300 IOASIC Ethernet. DEC 3000 AXP System Programmer's
   Manual, sections 7.3, 7.4 and 9.5.2.3; Am7990 LANCE data sheet. */
#include "alpha_defs.h"
#include "alpha_m300x_lance.h"
#include "sim_ether.h"

#define LDP      0x1A0040020ULL
#define SLOT     0x1A0040160ULL
#define ESAR     0x1A0080000ULL
#define RDP      0x1A00C0000ULL
#define RAP      0x1A00C0004ULL
#define SIR_DMA_ERROR (1u << 16)
#define SSR_RUN       (1u << 8)
#define SSR_DMA       (1u << 16)

enum {
    INIT=1, STRT=2, STOP=4, TDMD=8, TXON=16, RXON=32, INEA=64, INTR=128,
    IDON=0x100, TINT=0x200, RINT=0x400, MERR=0x800, MISS=0x1000,
    CERR=0x2000, BABL=0x4000, ERR=0x8000
    };
enum {
    OWN=0x8000, DESC_ERR=0x4000, STP=0x200, ENP=0x100,
    OFLO=0x1000, BUFF=0x400, LCAR=0x800, UFLO=0x4000
    };
enum { DRX=1, DTX=2, LOOP=4, DTCR=8, INTL=64, PROM=0x8000 };

static uint16 csr[4], rap, mode;
static uint32 ldp, slot, ssr, dma_error;
static uint8 esar[32];
static ETH_MAC rom_mac, station;
static ETH_MULTIHASH multicast;
static ETH_DEV backend;
static struct ring { uint16 base, count, index; } rx, tx;
extern UNIT cpu_unit;
static t_stat lance_service (UNIT *uptr);
static t_stat lance_attach (UNIT *uptr, CONST char *name);
static t_stat lance_detach (UNIT *uptr);
static t_stat lance_dev_reset (DEVICE *dptr);
static t_stat set_mac (UNIT *uptr, int32 val, CONST char *text, void *desc);
static t_stat show_mac (FILE *st, UNIT *uptr, int32 val, CONST void *desc);

static UNIT lance_unit = { UDATA (lance_service, UNIT_ATTABLE | UNIT_IDLE, 0) };
static MTAB modifiers[] = {
    { MTAB_XTD | MTAB_VDV, 0, "MAC", "MAC", set_mac, show_mac },
    { 0 }
    };
static REG registers[] = {
    { BRDATA (CSR, csr, 16, 16, 4), REG_RO },
    { HRDATA (RAP, rap, 16), REG_RO },
    { HRDATA (MODE, mode, 16), REG_RO },
    { HRDATA (LDP, ldp, 32), REG_RO },
    { HRDATA (SLOT, slot, 32), REG_RO },
    { HRDATA (SSR, ssr, 32), REG_RO },
    { HRDATA (DMAERROR, dma_error, 32), REG_RO },
    { BRDATA (STATION, station, 16, 8, 6), REG_RO },
    { BRDATA (FILTER, multicast, 16, 8, 8), REG_RO },
    { BRDATA (PROMMAC, rom_mac, 16, 8, 6), REG_RO },
    { BRDATA (ESAR, esar, 16, 8, 32), REG_RO },
    { HRDATA (RXBASE, rx.base, 16), REG_RO },
    { DRDATA (RXCOUNT, rx.count, 16), REG_RO },
    { DRDATA (RXNEXT, rx.index, 16), REG_RO },
    { HRDATA (TXBASE, tx.base, 16), REG_RO },
    { DRDATA (TXCOUNT, tx.count, 16), REG_RO },
    { DRDATA (TXNEXT, tx.index, 16), REG_RO },
    { NULL }
    };
static DEBTAB debug[] = {
    { "REG", 1, "Controller register writes and initialization" },
    { "PACKET", 2, "Network traffic" }, { NULL }
    };
DEVICE m300x_lance_dev = {
    .name = "LANCE", .units = &lance_unit, .registers = registers,
    .modifiers = modifiers, .numunits = 1,
    .aradix = 16, .awidth = 32, .aincr = 1, .dradix = 16, .dwidth = 16,
    .reset = lance_dev_reset, .attach = lance_attach, .detach = lance_detach,
    .flags = DEV_DEBUG, .debflags = debug, .attach_help = eth_attach_help
    };

static void make_rom (void)
{
    static const uint8 pattern[] = { 0xff, 0, 0x55, 0xaa };
    unsigned i;
    uint32 sum = 0;
    for (i = 0; i < 6; i += 2) {
        sum *= 2;
        sum = (sum & 0xffff) + (sum >> 16);
        sum += ((uint32)rom_mac[i] << 8) | rom_mac[i+1];
        sum = (sum & 0xffff) + (sum >> 16);
        }
    memcpy (esar, rom_mac, 6);
    esar[6] = (uint8)(sum >> 8);
    esar[7] = (uint8)sum;
    for (i = 0; i < 8; ++i) {
        esar[8+i] = esar[7-i];
        esar[16+i] = esar[i];
        esar[24+i] = pattern[i & 3];
        }
}

static t_stat set_mac (UNIT *uptr, int32 val, CONST char *text, void *desc)
{
    t_stat status;
    if (!text || !*text)
        return SCPE_ARG;
    status = eth_mac_scan_ex (rom_mac, text, uptr);
    if (status == SCPE_OK)
        make_rom ();
    return status;
}

static t_stat show_mac (FILE *st, UNIT *uptr, int32 val, CONST void *desc)
{
    char text[20];
    eth_mac_fmt (rom_mac, text);
    fprintf (st, "MAC=%s", text);
    return SCPE_OK;
}

static void chip_stop (void)
{
    csr[0] = STOP;
    sim_cancel (&lance_unit);
}

static void chip_reset (void)
{
    rap = mode = 0;
    memset (&rx, 0, sizeof (rx));
    memset (&tx, 0, sizeof (tx));
    memset (csr, 0, sizeof (csr));
    chip_stop ();
}

void m300x_lance_reset (void)
{
    slot = ldp = ssr = dma_error = 0;
    chip_reset ();
}

static t_stat lance_dev_reset (DEVICE *dptr)
{
    static t_bool initialized;
    if (!initialized) {
        t_stat status = set_mac (&lance_unit, 0, "08:00:2B:00:00:00/24", NULL);
        if (status != SCPE_OK)
            return status;
        initialized = TRUE;
        }
    m300x_lance_reset ();
    m300x_ioctl_irq ();
    return SCPE_OK;
}

uint32 m300x_lance_sir (void)
{
    return dma_error | ((csr[0] & (INEA | INTR)) == (INEA | INTR) ? 1u << 8 : 0);
}

void m300x_lance_ack (uint32 value)
{
    dma_error &= value;
}

void m300x_lance_control (uint32 value)
{
    if ((ssr & SSR_RUN) && !(value & SSR_RUN))
        chip_reset ();
    ssr = value;
    m300x_ioctl_irq ();
}

static void update_irq (void)
{
    csr[0] &= ~(INTR | ERR);
    if (csr[0] & (IDON | TINT | RINT | MERR | MISS | BABL))
        csr[0] |= INTR;
    if (csr[0] & (MERR | MISS | CERR | BABL))
        csr[0] |= ERR;
    m300x_ioctl_irq ();
}

/* Descriptors use halfwords in the low lane of each longword.  Packets
   burst eight halfwords into each successive 32-byte physical region. */
static t_bool dma (uint16 address, uint8 *bytes, unsigned count, t_bool packet,
                   t_bool write)
{
    t_uint64 base = ((t_uint64)(ldp & 31) << 29) | ((ldp & 0xfff00000u) >> 3);
    unsigned lane_mask = packet ? 15 : 1;
    unsigned i;
    if (!count)
        return TRUE;
    if (!(ssr & SSR_DMA) || base >= MEMSIZE || MEMSIZE - base < 0x20000) {
        csr[0] |= MERR;
        csr[0] &= ~(TXON | RXON);
        if (ssr & SSR_DMA) {
            ldp = (ldp & 0xfff0001fu) | ((uint32)(address & 0xfffe) << 4);
            dma_error |= SIR_DMA_ERROR;
            ssr &= ~SSR_DMA;
            m300x_lance_dma_error ();
            }
        update_irq ();
        return FALSE;
        }
    for (i = 0; i < count; ++i) {
        /* Each burst starts at the word address actually driven by the
           LANCE. Firmware can place a short packet halfway into an
           octaword; it still starts a fresh IOASIC burst there. */
        unsigned offset = (address & 1) + i;
        uint16 burst = (uint16)((address & ~1u) + (offset & ~lane_mask));
        unsigned lane = (offset ^ ((csr[3] & 4) ? 1 : 0)) & lane_mask;
        t_uint64 pa = base + ((burst * 2 + lane) & 0x1ffff);
        if (!i || !(offset & lane_mask))
            ldp = (ldp & 0xfff0001fu) | ((uint32)burst << 4);
        if (write)
            WritePB (pa, bytes[i]);
        else
            bytes[i] = (uint8)ReadPB (pa);
        }
    return TRUE;
}

static uint16 word (const uint8 *bytes)
{
    return bytes[0] | ((uint16)bytes[1] << 8);
}

static t_stat filter (void)
{
    return eth_filter_hash (&backend, 1, &station, FALSE,
                            (mode & PROM) != 0, &multicast);
}

static void init_ring (struct ring *ring, const uint8 *buf)
{
    ring->base = word (buf) & 0xfff8;
    ring->count = 1u << (buf[3] >> 5);
    ring->index = 0;
}

static void initialize (void)
{
    uint8 buf[24];
    if (!dma (csr[1] & ~1u, buf, sizeof (buf), FALSE, FALSE))
        return;
    mode = word (buf);
    memcpy (station, buf + 2, sizeof (station));
    memcpy (multicast, buf + 8, sizeof (multicast));
    init_ring (&rx, buf + 16);
    init_ring (&tx, buf + 20);
    if (lance_unit.flags & UNIT_ATT)
        filter ();
    csr[0] |= INIT | IDON;
    csr[0] &= ~STOP;
    sim_debug (1, &m300x_lance_dev, "init mode=%04x rx=%04x/%u tx=%04x/%u LDP=%08x\n",
               mode, rx.base, rx.count, tx.base, tx.count, ldp);
}

static unsigned descriptor (struct ring *ring)
{
    return ring->base + 8 * ring->index;
}

static unsigned capacity (const uint8 *desc)
{
    return 0x1000u - (word (desc + 4) & 0xfffu);
}

static t_bool release (struct ring *ring, uint16 flags, uint16 status)
{
    uint8 buf[2];
    buf[0] = (uint8)status;
    buf[1] = (uint8)(status >> 8);
    if (!dma (descriptor (ring) + 6, buf, 2, FALSE, TRUE))
        return FALSE;
    buf[1] = (uint8)(flags >> 8);
    if (!dma (descriptor (ring) + 3, buf + 1, 1, FALSE, TRUE))
        return FALSE;
    ring->index = (ring->index + 1) & (ring->count - 1);
    return TRUE;
}

static t_bool accept_frame (const uint8 *data)
{
    static const ETH_MAC broadcast = { 255, 255, 255, 255, 255, 255 };
    unsigned key;
    if ((mode & PROM) || !memcmp (station, data, 6) || !memcmp (broadcast, data, 6))
        return TRUE;
    if (!(data[0] & 1))
        return FALSE;
    key = (~eth_crc32 (0, data, 6)) >> 26;
    return (multicast[key >> 3] & (1u << (key & 7))) != 0;
}

static void receive (uint8 *data, unsigned length, uint16 errors)
{
    uint8 desc[8], next;
    unsigned done = 0;
    if (!(csr[0] & RXON) || !rx.count || length < 6 || !accept_frame (data))
        return;
    while (done < length) {
        uint16 flags = done ? 0 : STP;
        unsigned n;
        if (!dma (descriptor (&rx), desc, 8, FALSE, FALSE))
            return;
        if (!(desc[3] & (OWN >> 8))) {
            csr[0] |= MISS;
            break;
            }
        n = capacity (desc);
        if (n >= length - done) {
            n = length - done;
            flags |= ENP | errors;
            }
        else {
            unsigned next_addr = rx.base + 8 * ((rx.index + 1) & (rx.count - 1));
            if (!dma (next_addr + 3, &next, 1, FALSE, FALSE))
                return;
            if (!(next & (OWN >> 8)) || rx.count == 1)
                flags |= DESC_ERR | OFLO | BUFF;
            }
        sim_debug (2, &m300x_lance_dev, "RX desc=%04x buffer=%04x count=%u flags=%04x\n",
                   descriptor (&rx), word (desc), n, flags);
        if (!dma (word (desc), data + done, n, TRUE, TRUE) ||
            !release (&rx, flags, (flags & ENP) ? length : 0))
            return;
        done += n;
        if (flags & (DESC_ERR | ENP)) {
            csr[0] |= RINT;
            break;
            }
        }
    update_irq ();
}

static void add_fcs (uint8 *data, unsigned length)
{
    uint32 crc = eth_crc32 (0, data, length);
    unsigned i;
    for (i = 0; i < 4; ++i)
        data[length+i] = (uint8)(crc >> (8*i));
}

static void transmit (void)
{
    ETH_PACK packet;
    uint8 desc[8];
    unsigned i, length = 0;
    t_bool overflow = FALSE;
    if (!(csr[0] & TXON))
        return;
    memset (&packet, 0, sizeof (packet));
    for (i = 0; i < tx.count; ++i) {
        uint16 flags, status = 0;
        unsigned n;
        if (!dma (descriptor (&tx), desc, 8, FALSE, FALSE))
            break;
        flags = word (desc + 2);
        if (!(flags & OWN))
            break;
        flags &= STP | ENP;
        if (flags & STP) {
            length = 0;
            overflow = FALSE;
            }
        n = capacity (desc);
        if (n > sizeof (packet.msg) - length)
            overflow = TRUE;
        if (!overflow) {
            if (!dma (word (desc), packet.msg + length, n, TRUE, FALSE))
                break;
            length += n;
            }
        sim_debug (2, &m300x_lance_dev, "TX desc=%04x buffer=%04x count=%u flags=%04x\n",
                   descriptor (&tx), word (desc), n, flags);
        if (flags & ENP) {
            if (overflow || length > ETH_MAX_PACKET + ((mode & DTCR) ? 4 : 0)) {
                csr[0] |= BABL;
                }
            else if ((mode & (LOOP | INTL)) == (LOOP | INTL)) {
                uint16 errors = 0;
                if (!(mode & DTCR)) {
                    add_fcs (packet.msg, length);
                    length += 4;
                    }
                else if (eth_crc32 (0, packet.msg, length) != 0x2144df1c)
                    errors = DESC_ERR | 0x0800; /* RMD1 CRC */
                sim_data_trace (&m300x_lance_dev, &lance_unit, packet.msg,
                                "", length, "internal loopback", 2);
                receive (packet.msg, length, errors);
                }
            else {
                packet.len = (mode & DTCR) && length >= 4 ? length - 4 : length;
                if (!(lance_unit.flags & UNIT_ATT) ||
                    eth_write (&backend, &packet, NULL) != SCPE_OK)
                    status = LCAR;
                }
            csr[0] |= TINT;
            }
        else {
            uint8 next;
            unsigned next_addr = tx.base + 8 * ((tx.index + 1) & (tx.count - 1));
            if (!dma (next_addr + 3, &next, 1, FALSE, FALSE))
                break;
            if (!(next & (OWN >> 8)) || tx.count == 1) {
                status = UFLO;
                csr[0] &= ~TXON;
                csr[0] |= TINT;
                }
            }
        if (!release (&tx, flags | (status ? DESC_ERR : 0), status) || !(csr[0] & TXON))
            break;
        }
    update_irq ();
}

static void schedule (void)
{
    if ((csr[0] & (RXON | TXON)) && !sim_is_active (&lance_unit))
        sim_activate_after (&lance_unit, 1600);
}

static t_stat lance_service (UNIT *uptr)
{
    ETH_PACK packet;
    unsigned i;
    if (cpu_model != ALPHA_PLATFORM_M300X)
        return SCPE_OK;
    transmit ();
    if ((uptr->flags & UNIT_ATT) && (csr[0] & RXON) && (mode & (LOOP | INTL)) != (LOOP | INTL)) {
        memset (&packet, 0, sizeof (packet));
        for (i = 0; i < 32 && eth_read (&backend, &packet, NULL) > 0; ++i)
            if (packet.len <= ETH_MAX_PACKET) {
                add_fcs (packet.msg, packet.len);
                receive (packet.msg, packet.len + 4, 0);
                }
        }
    schedule ();
    return SCPE_OK;
}

static void command (uint16 value)
{
    csr[0] &= ~(value & 0x7f00);
    csr[0] = (csr[0] & ~INEA) | (value & INEA);
    if (value & STOP)
        chip_stop ();
    else {
        if ((value & INIT) && !(csr[0] & INIT))
            initialize ();
        if ((value & STRT) && !(csr[0] & MERR)) {
            csr[0] = (csr[0] & ~STOP) | STRT;
            if (!(mode & DRX))
                csr[0] |= RXON;
            if (!(mode & DTX))
                csr[0] |= TXON;
            }
        if (value & TDMD)
            transmit ();
        schedule ();
        }
    update_irq ();
}

t_bool m300x_lance_read (t_uint64 dense, uint32 *value)
{
    if (dense == LDP)
        *value = ldp;
    else if (dense == SLOT)
        *value = slot;
    else if (dense >= ESAR && dense < ESAR + 128 && !(dense & 3))
        *value = esar[(dense - ESAR) / 4];
    else if (dense == RAP || dense == RDP)
        *value = ((slot & 0x3f0) || !(ssr & SSR_RUN)) ? 0 :
                 (dense == RAP ? rap : csr[rap]);
    else
        return FALSE;
    return TRUE;
}

t_bool m300x_lance_write (t_uint64 dense, uint32 value, uint32 lanes)
{
    /* Sandpiper drives the IOCTL DMA pointer as a longword and the
       Am7990 ports as 16-bit cycles. The TC sparse byte mask does not
       split these registers into individually writable bytes. */
    if (alpha_cpu_is_m400 () && (dense == LDP || dense == RAP || dense == RDP))
        lanes = M32;
    if (dense == LDP)
        ldp = (ldp & ~lanes) | (value & lanes);
    else if (dense == SLOT)
        slot = ((slot & ~lanes) | (value & lanes)) & 0x3ff;
    else if (dense == RAP || dense == RDP) {
        if ((slot & 15) != 3 || !(ssr & SSR_RUN) || !(lanes & 0xffff))
            return TRUE;
        if (dense == RAP)
            rap = ((rap & ~lanes) | (value & lanes)) & 3;
        else {
            value &= lanes & 0xffff;
            sim_debug (1, &m300x_lance_dev, "CSR%u <- %04x (old %04x)\n", rap, value, csr[rap]);
            if (rap == 0) {
                if (!(lanes & 0xff))
                    value |= csr[0] & INEA;
                command (value);
                }
            else if (csr[0] & STOP) {
                csr[rap] = (csr[rap] & ~lanes) | value;
                if (rap == 2)
                    csr[2] &= 0xff;
                if (rap == 3)
                    csr[3] &= 7;
                }
            }
        }
    else
        return FALSE;
    return TRUE;
}

static t_stat lance_attach (UNIT *uptr, CONST char *name)
{
    t_stat status;
    char *filename;
    if (!name || !*name)
        return SCPE_ARG;
    if (uptr->flags & UNIT_ATT)
        return SCPE_ALATT;
    filename = (char *)malloc (strlen (name) + 1);
    if (!filename)
        return SCPE_MEM;
    strcpy (filename, name);
    status = eth_open (&backend, name, &m300x_lance_dev, 2);
    if (status == SCPE_OK) {
        status = filter ();
        if (status != SCPE_OK)
            eth_close (&backend);
        }
    if (status != SCPE_OK) {
        free (filename);
        return status;
        }
    uptr->filename = filename;
    uptr->flags |= UNIT_ATT;
    return SCPE_OK;
}

static t_stat lance_detach (UNIT *uptr)
{
    t_stat status;
    if (!(uptr->flags & UNIT_ATT))
        return SCPE_OK;
    status = eth_close (&backend);
    free (uptr->filename);
    uptr->filename = NULL;
    uptr->flags &= ~UNIT_ATT;
    return status;
}
