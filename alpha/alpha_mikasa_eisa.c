/* AlphaServer 1000 ARC configuration RAM, as consumed by Mikasa SRM V5.4. */

#include "alpha_mikasa_eisa.h"

#define ARC_IDENTIFIERS    0x280       /* follows forty 16-byte component packets */
#define ARC_CONFIG_SUM     0xBF8
#define ARC_EISA_DATA      0x1000
#define ARC_EISA_SUM       0x17FC

/* Compressed ARC configuration packets. Parent indexes start at one.
   The final controller's configuration is relative to ARC_EISA_DATA. */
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

static void mikasa_eisa_init_slot (uint8 *out, t_bool cirrus)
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
}

void mikasa_eisa_factory (uint8 *image, t_bool cirrus)
{
static const char identifiers[] = "DEC-1000\0EISA\0DEC5000";

memset (image, 0, MIKASA_EISA_NVRAM_BYTES);
memcpy (image, packets, sizeof (packets));
memcpy (image + ARC_IDENTIFIERS, identifiers, sizeof (identifiers));
mikasa_eisa_init_slot (image + ARC_EISA_DATA, cirrus);
store_checksum (image, ARC_CONFIG_SUM);
store_checksum (image + ARC_EISA_DATA, ARC_EISA_SUM - ARC_EISA_DATA);
}
