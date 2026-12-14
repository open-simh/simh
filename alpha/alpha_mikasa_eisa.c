/* AlphaServer 1000 ARC configuration RAM, as consumed by Mikasa SRM V5.4. */

#include "alpha_mikasa_eisa.h"

#define ARC_IDENTIFIERS    0x280       /* follows forty 16-byte component packets */
#define ARC_CONFIG_SUM     0xBF8
#define ARC_EISA_DATA      0x1000
#define ARC_EISA_SUM       0x17FC

/* Compressed ARC configuration packets. Parent indexes start at one.
   The final controller's configuration is relative to ARC_EISA_DATA. */
static const char identifiers[] = "DEC-1000\0EISA\0DEC5000";
static const uint8 packets[][16] = {
    { [8] = 1 },                                      /* ArcSystem */
    { 1, 3, 8, [8] = 1, [12] = sizeof ("DEC-1000") }, /* EisaAdapter */
    { 2, 4, 24, 0x80, [8] = 1,                       /* OtherController, slot 0 */
      [10] = (31 + 8 * 320) & 0xFF, [11] = (31 + 8 * 320) >> 8,
      [12] = sizeof ("DEC-1000") + sizeof ("EISA") }
    };

static void store_checksum (uint8 *data, size_t count)
{
uint32 sum = 0;
size_t i;

for (i = 0; i < count; ++i)
    sum += data[i];
for (i = 0; i < 4; ++i)
    data[count + i] = (uint8)(sum >> (8 * i));
}

/* Factory choices in Digital's !DEC5000.CFG (OpenVMS/Digital UNIX ECU).
   Each port entry is {first port, number of consecutive ports}. */
typedef struct {
    const char *type;
    unsigned irq, dma;
    struct { uint16 base; uint8 count; } ports[4];
    } EISA_FUNCTION;

static const EISA_FUNCTION functions[] = {
    { "SYSMEM",     0, 0, { {0x70, 2}, {0x530, 2} } },
    { "ACECOM,1",   4, 0, { {0x3F8, 8} } },
    { "ACECOM,2",   3, 0, { {0x2F8, 8} } },
    { "PAR",        7, 0, { {0x3BC, 3} } },
    { "MSD,FPYCTL", 6, 2, { {0x3F0, 8} } },
    { "101-KEY",    1, 0, { {0x60, 4} } },
    { "PS2 MOUSE", 12, 0, { {0x64, 4} } },
    { "VID",        0, 0, { {0x3B0, 12}, {0x3C0, 16}, {0x3D0, 16}, {0x46E8, 1} } }
    };

/* ARC run-length encoding copies nonzero bytes verbatim. Each zero byte
   introduces a run count; encode individual records on full boundaries. */
static uint8 *pack_record (uint8 *out, const uint8 *record, size_t size)
{
size_t i = 0, run;
while (i < size) {
    if (record[i] != 0) {
        *out++ = record[i++];
        continue;
        }
    for (run = 1; run < 255 && i + run < size && !record[i + run]; ++run)
        ;
    *out++ = 0;
    *out++ = (uint8)run;
    i += run;
    }
return out;
}

static uint8 *mikasa_eisa_init_slot (uint8 *out, t_bool cirrus)
{
static const uint8 board_id[] = { 0x10, 0xA3, 0x50, 0 }; /* EISA DEC5000 */
static const uint8 slot[31] = {
    [20] = 0x10, 1, 0, 0xF0, 0x4E, 8, 0x1F, 0x10, 0xA3, 0x50, 0
    };
/* VGA memory descriptors: 1 MiB at 4 MiB, 32 KiB ROM at C0000. */
static const uint8 video_memory[] = {
    0x98, 0x0A, 0x00, 0x40, 0x00, 0x00, 0x04,
    0x18, 0x0A, 0x00, 0x0C, 0x00, 0x20, 0x00
    };
size_t i, n;
out = pack_record (out, slot, sizeof (slot));
for (i = 0; i < sizeof (functions) / sizeof (functions[0]); ++i) {
    const EISA_FUNCTION *f = &functions[i];
    uint8 record[320] = { 0 };

    memcpy (record, board_id, sizeof (board_id));
    record[4] = slot[20];            /* embedded board with readable ID */
    record[34] = 0x11;               /* type string + I/O ports */
    memcpy (&record[35], f->type, strlen (f->type));
    if (f->irq) {
        record[34] |= 0x04;
        record[178] = (uint8)f->irq;
        }
    if (f->dma) {
        record[34] |= 0x08;
        record[192] = (uint8)f->dma;
        }
    if (strcmp (f->type, "VID") == 0) {
        /* !DEC5000.CFG keeps the system board present when its onboard
           graphics controller is disabled. Publish no VGA resources. */
        if (!cirrus) {
            record[8] = 1;          /* second choice: Disabled */
            record[34] = 0x81;      /* disabled function with type string */
            out = pack_record (out, record, sizeof (record));
            continue;
            }
        record[34] |= 0x02;
        memcpy (&record[115], video_memory, sizeof (video_memory));
        }
    for (n = 0; n < 4 && f->ports[n].count; ++n) {
        uint8 *port = &record[200 + 3 * n];
        port[0] = f->ports[n].count - 1;
        if (n + 1 < 4 && f->ports[n + 1].count)
            port[0] |= 0x80;         /* another range follows */
        port[1] = (uint8)f->ports[n].base;
        port[2] = (uint8)(f->ports[n].base >> 8);
        }
    out = pack_record (out, record, sizeof (record));
    }
out[0] = out[1] = 0;                /* end of the compressed data */
return out + 2;
}

/* A jumper-configured ISA option has no readable EISA product ID.
   Publish its resources without adding a responder to slot ID reads. */
static void mikasa_eisa_sound_slot (uint8 *image, uint8 *out)
{
static const char sound_id[] = "SIM0001";
static const uint8 product_id[] = { 0x4D, 0x2D, 0x00, 0x01 };
static const uint8 slot_info[] = { 0x40, 1, 0, 0, 0, 1, 0x1D };
uint32 offset = (uint32)(out - (image + ARC_EISA_DATA));
uint8 *packet = image + sizeof (packets);
uint8 slot[31] = { 0 }, function[320] = { 0 };

packet[0] = 2;                     /* child of the EISA adapter */
packet[1] = 4;
packet[2] = 24;                    /* OtherController */
packet[3] = 0x80;                  /* compressed EISA configuration */
packet[4] = 1;                     /* slot 1 */
packet[8] = 1;
packet[10] = (uint8)(sizeof (slot) + sizeof (function));
packet[11] = (sizeof (slot) + sizeof (function)) >> 8;
packet[12] = sizeof (identifiers);
packet[14] = (uint8)offset;
packet[15] = (uint8)(offset >> 8);
memcpy (image + ARC_IDENTIFIERS + sizeof (identifiers), sound_id, sizeof (sound_id));

memcpy (slot + 20, slot_info, sizeof (slot_info));
memcpy (slot + 27, product_id, sizeof (product_id));
memcpy (function, product_id, sizeof (product_id));
function[4] = slot_info[0];
function[34] = slot_info[6];        /* type, IRQ, DMA and I/O ranges */
memcpy (function + 35, "AUDIO", sizeof ("AUDIO"));
function[178] = 0x29;              /* level-triggered IRQ 9 */
function[192] = 0x80;              /* DMA channel 0, another descriptor follows */
function[194] = 1;                 /* DMA channel 1 */
function[200] = 0x87;              /* eight ports, another range follows */
function[201] = 0x04;
function[202] = 0x06;              /* WSS at 0x604 */
function[203] = 3;                 /* four ports */
function[204] = 0x88;
function[205] = 0x03;              /* reserved FM range at 0x388 */
out = pack_record (out, slot, sizeof (slot));
out = pack_record (out, function, sizeof (function));
out[0] = out[1] = 0;
}

void mikasa_eisa_factory (uint8 *image, t_bool cirrus, t_bool sound)
{
uint8 *out;

memset (image, 0, MIKASA_EISA_NVRAM_BYTES);
memcpy (image, packets, sizeof (packets));
memcpy (image + ARC_IDENTIFIERS, identifiers, sizeof (identifiers));
out = mikasa_eisa_init_slot (image + ARC_EISA_DATA, cirrus);
if (sound)
    mikasa_eisa_sound_slot (image, out);
store_checksum (image, ARC_CONFIG_SUM);
store_checksum (image + ARC_EISA_DATA, ARC_EISA_SUM - ARC_EISA_DATA);
}
