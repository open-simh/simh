/* alpha_dka.c: raw SCSI disk bootstrap path for Alpha SRM-style DKA devices

   Copyright (c) 2026, MIAI-MUSIF

   Permission is hereby granted, free of charge, to any person obtaining a
   copy of this software and associated documentation files (the "Software"),
   to deal in the Software without restriction, including without limitation
   the rights to use, copy, modify, merge, publish, distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so, subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
   THE AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
   IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
   CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
*/

#include "alpha_defs.h"
#include "scp.h"
#include "sim_fio.h"
#include "sim_scsi.h"

#define DKA_BLOCK_SIZE          512
#define DKA_CDROM               (1u << SCSI_V_UF)
#define DKA_APB_LOAD_PA         0x00200000
#define DKA_APB_ENTRY_VA        0x20000000
#define DKA_BOOT_COUNT_OFF      0x1E0
#define DKA_BOOT_LBN_OFF        0x1E8
#define DKA_MAX_BOOT_BLOCKS     4096

extern t_uint64 PC;
extern t_uint64 R[32];
extern UNIT cpu_unit;
extern uint32 pc_align;

t_stat dka_reset (DEVICE *dptr);
t_stat dka_attach (UNIT *uptr, CONST char *cptr);
t_stat dka_detach (UNIT *uptr);
t_stat dka_boot (int32 unitno, DEVICE *dptr);
t_stat dka_set_osflags (UNIT *uptr, int32 val, CONST char *cptr, void *desc);
t_stat dka_show_osflags (FILE *st, UNIT *uptr, int32 val, CONST void *desc);
t_stat mikasa_boot_prepare (uint32 target, uint32 osflags,
    t_uint64 image_bytes);
void mikasa_set_boot_osflags (uint32 osflags);
t_stat mikasa_ncr_media_svc (UNIT *uptr);
void mikasa_ncr_media_removed (UNIT *uptr);

static uint32 dka_get_unit_index (UNIT *uptr);
static uint32 dka_get_le32 (const uint8 *buf, uint32 off);
static t_uint64 dka_get_le64 (const uint8 *buf, uint32 off);
static t_stat dka_read_blocks (UNIT *uptr, t_uint64 lbn, uint32 blocks,
    t_uint64 load_pa);

uint32 dka_osflags = 0;

static SCSI_DEV dka_rz58 = {
    SCSI_DISK, 0, 2, FALSE, DKA_BLOCK_SIZE, 0,
    "DEC", "RZ58     (C) DEC", "2000", "RZ58", 0
    };

/* RRD42 in VMS mode (mode select jumper installed, 512-byte blocks). */
static SCSI_DEV dka_rrd42 = {
    SCSI_CDROM, 0, 2, TRUE, DKA_BLOCK_SIZE, 0,
    "DEC", "RRD42   (C) DEC", "4.5d", "RRD42", 0
    };

SCSI_DEV *dka_scsi_type (UNIT *uptr)
{
return (uptr->flags & DKA_CDROM) ? &dka_rrd42 : &dka_rz58;
}

static t_stat dka_set_type (UNIT *uptr, int32 val, CONST char *cptr, void *desc)
{
if (cptr != NULL)
    return SCPE_ARG;
if (uptr->flags & UNIT_ATT)
    return SCPE_ALATT;
uptr->flags = (uptr->flags & ~DKA_CDROM) | val;
uptr->up7 = dka_scsi_type (uptr);
return SCPE_OK;
}

static t_stat dka_show_type (FILE *st, UNIT *uptr, int32 val, CONST void *desc)
{
fprintf (st, "type=%s", dka_scsi_type (uptr)->name);
return SCPE_OK;
}

UNIT dka_unit[MIKASA_DKA_UNITS] = {
    { UDATA (&mikasa_ncr_media_svc, UNIT_FIX|UNIT_ATTABLE|UNIT_ROABLE, 0) },
    { UDATA (&mikasa_ncr_media_svc, UNIT_FIX|UNIT_ATTABLE|UNIT_ROABLE, 0) },
    { UDATA (&mikasa_ncr_media_svc, UNIT_FIX|UNIT_ATTABLE|UNIT_ROABLE, 0) },
    { UDATA (&mikasa_ncr_media_svc, UNIT_FIX|UNIT_ATTABLE|UNIT_ROABLE, 0) },
    { UDATA (&mikasa_ncr_media_svc, UNIT_FIX|UNIT_ATTABLE|UNIT_ROABLE, 0) },
    { UDATA (&mikasa_ncr_media_svc, UNIT_FIX|UNIT_ATTABLE|UNIT_ROABLE, 0) },
    { UDATA (&mikasa_ncr_media_svc, UNIT_FIX|UNIT_ATTABLE|UNIT_ROABLE, 0) }
    };

REG dka_reg[] = {
    { DRDATA (OSFLAGS, dka_osflags, 32) },
    { NULL }
    };

MTAB dka_mod[] = {
    { MTAB_XTD|MTAB_VDV, 0, NULL, "RZ58",
      &dka_set_type, NULL, NULL, "Select RZ58 fixed disk" },
    { MTAB_XTD|MTAB_VDV, DKA_CDROM, NULL, "RRD42",
      &dka_set_type, NULL, NULL, "Select RRD42 CD-ROM" },
    { MTAB_XTD|MTAB_VDV, DKA_CDROM, NULL, "CDROM",
      &dka_set_type, NULL, NULL, "Select RRD42 CD-ROM" },
    { MTAB_XTD|MTAB_VDV, 0, "TYPE", NULL,
      NULL, &dka_show_type, NULL, "Show SCSI drive model" },
    { MTAB_XTD|MTAB_VDV|MTAB_VALR, 0, "OSFLAGS", "OSFLAGS",
      &dka_set_osflags, &dka_show_osflags, NULL,
      "Set OpenVMS Alpha APB boot flags passed in R5" },
    { 0 }
    };

#define DKA_DEVICE(symbol, name, target) DEVICE symbol = { \
    name, &dka_unit[target], dka_reg, dka_mod, \
    1, 16, 64, 1, 16, 8, \
    NULL, NULL, &dka_reset, \
    &dka_boot, &dka_attach, &dka_detach, NULL, \
    DEV_SECTORS, 0, NULL \
    }

DKA_DEVICE (dka0_dev, "DKA0", 0);
DKA_DEVICE (dka100_dev, "DKA100", 1);
DKA_DEVICE (dka200_dev, "DKA200", 2);
DKA_DEVICE (dka300_dev, "DKA300", 3);
DKA_DEVICE (dka400_dev, "DKA400", 4);
DKA_DEVICE (dka500_dev, "DKA500", 5);
DKA_DEVICE (dka600_dev, "DKA600", 6);

static uint32 dka_get_unit_index (UNIT *uptr)
{
return (uint32) (uptr - dka_unit);
}

static uint32 dka_get_le32 (const uint8 *buf, uint32 off)
{
return ((uint32) buf[off]) |
    (((uint32) buf[off + 1]) << 8) |
    (((uint32) buf[off + 2]) << 16) |
    (((uint32) buf[off + 3]) << 24);
}

static t_uint64 dka_get_le64 (const uint8 *buf, uint32 off)
{
return ((t_uint64) dka_get_le32 (buf, off)) |
    (((t_uint64) dka_get_le32 (buf, off + 4)) << 32);
}

static t_stat dka_read_blocks (UNIT *uptr, t_uint64 lbn, uint32 blocks,
    t_uint64 load_pa)
{
uint8 buf[DKA_BLOCK_SIZE];
uint32 block;
uint32 byte;

if (!ADDR_IS_MEM (load_pa + (((t_uint64) blocks) * DKA_BLOCK_SIZE) - 1))
    return SCPE_NXM;

if (lbn > M32 || blocks - 1 > M32 - lbn)
    return SCPE_IOERR;

for (block = 0; block < blocks; block++) {
    t_seccnt read;
    if (sim_disk_rdsect (uptr, (t_lba) lbn + block, buf, &read, 1) != SCPE_OK || read != 1)
        return SCPE_IOERR;
    for (byte = 0; byte < sizeof (buf); byte++)
        WritePB (load_pa + (((t_uint64) block) * DKA_BLOCK_SIZE) + byte,
            buf[byte]);
    }

return SCPE_OK;
}

t_stat dka_set_osflags (UNIT *uptr, int32 val, CONST char *cptr, void *desc)
{
t_stat r;
t_value flags;

if (cptr == NULL)
    return SCPE_ARG;
flags = get_uint (cptr, 16, 0xFFFFFFFFu, &r);
if (r != SCPE_OK)
    return r;
dka_osflags = (uint32) flags;
mikasa_set_boot_osflags (dka_osflags);
return SCPE_OK;
}

t_stat dka_show_osflags (FILE *st, UNIT *uptr, int32 val, CONST void *desc)
{
fprintf (st, "%X", dka_osflags);
return SCPE_OK;
}

t_stat dka_attach (UNIT *uptr, CONST char *cptr)
{
char path[CBUFSIZE];
t_offset fsize;
t_stat r;

uptr->up7 = dka_scsi_type (uptr);
if (uptr->flags & DKA_CDROM)
    sim_switches |= SWMASK ('R');
get_glyph_quoted (cptr, path, 0);
fsize = sim_fsize_name_ex (path);
if (fsize > 0)
    uptr->capac = fsize / DKA_BLOCK_SIZE;
r = sim_disk_attach_ex (uptr, cptr, DKA_BLOCK_SIZE, sizeof (uint16),
    FALSE, SCSI_DBG_DSK, NULL, 0, 0, NULL);
if (r != SCPE_OK)
    return r;
uptr->capac = sim_disk_size (uptr) / DKA_BLOCK_SIZE;
return SCPE_OK;
}

t_stat dka_detach (UNIT *uptr)
{
t_stat r = scsi_detach (uptr);

if (r == SCPE_OK)
    mikasa_ncr_media_removed (uptr);
return r;
}

t_stat dka_boot (int32 unitno, DEVICE *dptr)
{
UNIT *uptr;
uint8 block0[DKA_BLOCK_SIZE];
t_uint64 boot_blocks;
t_uint64 boot_lbn;
t_uint64 image_bytes;
t_stat r;
const char *boot_name;
t_seccnt read;

if (cpu_model == ALPHA_PLATFORM_M300X)
    return sim_messagef (SCPE_NOFNC, "M300X: native TCDS boot is not implemented\n");
if (cpu_model == ALPHA_PLATFORM_ES40)
    return sim_messagef (SCPE_NOFNC, "ES40: boot attached SCSI media from the SRM console\n");
if (unitno != 0)
    return SCPE_ARG;
uptr = dptr->units;
unitno = dka_get_unit_index (uptr);
if ((uptr->flags & UNIT_ATT) == 0)
    return SCPE_UNATT;

if (sim_disk_rdsect (uptr, 0, block0, &read, 1) != SCPE_OK || read != 1)
    return SCPE_IOERR;

boot_blocks = dka_get_le64 (block0, DKA_BOOT_COUNT_OFF);
boot_lbn = dka_get_le64 (block0, DKA_BOOT_LBN_OFF);
if ((boot_blocks == 0) || (boot_blocks > DKA_MAX_BOOT_BLOCKS) ||
    (boot_lbn == 0))
    return sim_messagef (SCPE_FMT,
        "DKA%d: OpenVMS Alpha boot block fields are not valid\n", unitno);

if ((uptr->capac != 0) && ((boot_lbn + boot_blocks) > uptr->capac))
    return sim_messagef (SCPE_FMT,
        "DKA%d: bootstrap LBN range is outside the attached image\n", unitno);

boot_name = sim_uname (uptr);
r = dka_read_blocks (uptr, boot_lbn, (uint32) boot_blocks, DKA_APB_LOAD_PA);
if (r != SCPE_OK)
    return r;
image_bytes = boot_blocks * DKA_BLOCK_SIZE;
r = mikasa_boot_prepare ((uint32) unitno, dka_osflags, image_bytes);
if (r != SCPE_OK)
    return r;

PC = DKA_APB_ENTRY_VA;
pc_align = 0;
R[27] = DKA_APB_ENTRY_VA;

sim_printf ("Loaded OpenVMS Alpha APB from %s: LBN %llu, %llu blocks, "
    "%llu bytes at %08llX\n",
    boot_name,
    (unsigned long long) boot_lbn,
    (unsigned long long) boot_blocks,
    (unsigned long long) image_bytes,
    (unsigned long long) DKA_APB_LOAD_PA);

return SCPE_OK;
}

t_stat dka_reset (DEVICE *dptr)
{
uint32 i;

for (i = 0; i < dptr->numunits; i++) {
    mikasa_ncr_media_removed (&dptr->units[i]);
    dptr->units[i].up7 = dka_scsi_type (&dptr->units[i]);
    scsi_reset_unit (&dptr->units[i]);
    }
return SCPE_OK;
}
