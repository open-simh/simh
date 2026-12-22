/* On-board Cirrus Logic CL-GD5422 on the AlphaServer 1000 EISA bus.
   Packed 256-colour mode, as used by OpenVMS and Digital UNIX. */

#include "alpha_cirrus.h"
#include "sim_video.h"
#include "sim_fio.h"

#define VRAM_BYTES (512u * 1024)
#define VRAM_MASK (VRAM_BYTES - 1)
#define MAX_WIDTH 800
#define MAX_HEIGHT 600
#define ROM_BASE 0xC0000u
#define ROM_CAPACITY 65536u

static uint8 option_rom[ROM_CAPACITY];
static size_t rom_size;
static uint8 vram[VRAM_BYTES];
static uint8 seq[256], gfx[256], crtc[256], attr[32];
static uint8 si, gi, ci, ai, misc, dac_mask, dac_mode;
static uint8 dac[256][3], cursor_dac[16][3], dac_read, dac_write, dac_component;
static uint32 cursor_pos[2];            /* SR10 (X) and SR11 (Y) */
static t_bool attr_data, attr_video, dirty, video_failed;
static VID_DISPLAY *screen;
static uint32 screen_width, screen_height;

t_bool cirrus_display_open (void)
{
return screen != NULL;
}

t_stat cirrus_set_rom (UNIT *uptr, int32 val, CONST char *path, void *desc)
{
uint8 image[ROM_CAPACITY], sum = 0;
FILE *file;
size_t size, i;
int extra, failed;

if (path == NULL || *path == 0)
    return SCPE_ARG;
file = sim_fopen (path, "rb");
if (!file)
    return SCPE_OPENERR;
size = sim_fread (image, 1, sizeof (image), file);
extra = fgetc (file);
failed = ferror (file);
if (fclose (file) != 0 || failed)
    return SCPE_IOERR;
if (size < 512 || extra != EOF || image[0] != 0x55 || image[1] != 0xAA ||
    (size_t) image[2] * 512 != size)
    return sim_messagef (SCPE_FMT, "MIKASA: invalid VGA option ROM header or size\n");
for (i = 0; i < size; ++i)
    sum += image[i];
if (sum)
    return sim_messagef (SCPE_FMT, "MIKASA: invalid VGA option ROM checksum\n");
memcpy (option_rom, image, size);
rom_size = size;
return SCPE_OK;
}

t_bool cirrus_rom_mapped (uint32 addr)
{
return addr >= ROM_BASE && addr - ROM_BASE < rom_size;
}

t_uint64 cirrus_rom_read (uint32 addr, uint32 bytes)
{
t_uint64 value = 0;
uint32 i;
for (i = 0; i < bytes; ++i)
    value |= (t_uint64)(cirrus_rom_mapped (addr + i) ?
        option_rom[addr + i - ROM_BASE] : 0xFF) << (8 * i);
return value;
}

void cirrus_reset (void)
{
if (screen) {
    vid_close_window (screen);
    screen = NULL;
    }
memset (vram, 0, sizeof (vram));
memset (seq, 0, sizeof (seq));
memset (gfx, 0, sizeof (gfx));
memset (crtc, 0, sizeof (crtc));
memset (attr, 0, sizeof (attr));
memset (dac, 0, sizeof (dac));
memset (cursor_dac, 0, sizeof (cursor_dac));
memset (cursor_pos, 0, sizeof (cursor_pos));
si = gi = ci = ai = misc = 0;
seq[0] = 3;                            /* sequencer running */
seq[6] = 0x0F;                         /* extensions locked */
seq[0x0A] = 0x08;                      /* BIOS scratch: 512 KiB */
crtc[0x27] = 0x23 << 2;                /* CL-GD5422 */
dac_mask = 0xFF;
dac_mode = dac_read = dac_write = dac_component = 0;
attr_data = attr_video = video_failed = FALSE;
dirty = TRUE;
}

static uint8 *dac_entry (uint8 index)
{
return (seq[0x12] & 2) ? cursor_dac[index & 15] : dac[index];
}

uint8 cirrus_io_read (uint32 port)
{
uint8 value;
uint32 sr = si & 0x1F;
switch (port) {
    case 0x3C0: return ai | (attr_video ? 0x20 : 0);
    case 0x3C1: return attr[ai];
    case 0x3CC: return misc;
    case 0x3C4:
        if (seq[6] == 0x12 && (sr == 0x10 || sr == 0x11))
            return sr | ((cursor_pos[sr - 0x10] & 7) << 5);
        return si;
    case 0x3C5:
        if (si > 6 && seq[6] != 0x12)
            return 0xFF;
        if (sr == 0x10 || sr == 0x11)
            return cursor_pos[sr - 0x10] >> 3;
        return seq[si];
    case 0x3CE: return gi;
    case 0x3CF: return gi > 8 && seq[6] != 0x12 ? 0xFF : gfx[gi];
    case 0x3B4: case 0x3D4: return ci;
    case 0x3B5: case 0x3D5:
        if (ci == 0x24)
            return attr_data ? 0x80 : 0;
        if (ci == 0x26)
            return ai | (attr_video ? 0x20 : 0);
        return ci > 0x18 && seq[6] != 0x12 ? 0xFF : crtc[ci];
    case 0x3C6: return dac_mask;
    case 0x3C7: return dac_mode;
    case 0x3C8: return dac_write;
    case 0x3C9:
        value = dac_entry (dac_read)[dac_component++];
        if (dac_component == 3) {
            dac_component = 0;
            ++dac_read;
            }
        return value;
    case 0x3BA: case 0x3DA:
        attr_data = FALSE;
        /* Approximate vertical blank for polling drivers. */
        return (sim_os_msec () % 16 == 0) ? 0x09 : 0;
    default: return 0xFF;
    }
}

void cirrus_io_write (uint32 port, uint8 value)
{
uint32 sr = si & 0x1F;
switch (port) {
    case 0x3C0:
        if (attr_data)
            attr[ai] = value;
        else {
            ai = value & 31;
            attr_video = (value & 0x20) != 0;
            }
        attr_data = !attr_data;
        break;
    case 0x3C2: misc = value; break;
    case 0x3C4: si = value; return;
    case 0x3C5:
        if (si == 0) {
            if (!(value & 1))
                seq[3] = 0;
            /* The OSF/1 mode set blanks video through ARX while SR0[0]
               is low. Model release of asynchronous reset as starting
               a new index/data pair. Keep paired writes working in reset. */
            else if (!(seq[0] & 1))
                attr_data = FALSE;
            seq[0] = value & 3;
            }
        else if (si == 6)
            seq[6] = (value & 0x17) == 0x12 ? 0x12 : 0x0F;
        else if (seq[6] == 0x12 && (sr == 0x10 || sr == 0x11))
            cursor_pos[sr - 0x10] = (value << 3) | (si >> 5);
        else if (si < 6 || seq[6] == 0x12)
            seq[si] = value;
        break;
    case 0x3CE: gi = value; return;
    case 0x3CF:
        if (gi <= 8 || seq[6] == 0x12)
            gfx[gi] = value;
        break;
    case 0x3B4: case 0x3D4: ci = value; return;
    case 0x3B5: case 0x3D5:
        if (ci != 0x24 && ci != 0x26 && ci != 0x27 && (ci <= 0x18 || seq[6] == 0x12))
            crtc[ci] = value;
        break;
    case 0x3C6: dac_mask = value; break;
    case 0x3C7: dac_read = value; dac_component = 0; dac_mode = 3; return;
    case 0x3C8: dac_write = value; dac_component = 0; dac_mode = 0; return;
    case 0x3C9:
        dac_entry (dac_write)[dac_component++] = value & 63;
        if (dac_component == 3) {
            dac_component = 0;
            ++dac_write;
            }
        break;
    default: return;
    }
dirty = TRUE;
}

t_bool cirrus_vram_offset (uint32 addr, uint32 *offset)
{
uint32 segment = seq[7] >> 4;
uint32 window, bank = 0;
if (!(seq[7] & 1))
    return FALSE;                      /* packed pixels only */
if (segment) {
    if ((addr >> 20) != segment)
        return FALSE;
    *offset = addr & VRAM_MASK;
    return TRUE;
    }
switch ((gfx[6] >> 2) & 3) {
    case 0:
        window = addr - 0xA0000;
        if (window >= 0x20000) return FALSE;
        break;
    case 1:
        window = addr - 0xA0000;
        if (window >= 0x10000) return FALSE;
        break;
    case 2:
        window = addr - 0xB0000;
        if (window >= 0x8000) return FALSE;
        break;
    default:
        window = addr - 0xB8000;
        if (window >= 0x8000) return FALSE;
        break;
    }
if (gfx[0x0B] & 1) {
    bank = (window >> 15) & 1;
    window &= 0x7FFF;
    }
*offset = ((gfx[9 + bank] << 12) + window) & VRAM_MASK;
return TRUE;
}

t_uint64 cirrus_vram_read (uint32 offset, uint32 bytes)
{
t_uint64 value = 0;
uint32 i;
for (i = 0; i < bytes; ++i)
    value |= (t_uint64)vram[(offset + i) & VRAM_MASK] << (8 * i);
return value;
}

void cirrus_vram_write (uint32 offset, uint32 bytes, t_uint64 value)
{
uint32 i;
for (i = 0; i < bytes; ++i)
    vram[(offset + i) & VRAM_MASK] = (uint8)(value >> (8 * i));
dirty = TRUE;
}

static uint8 dac_to_rgb (uint8 value)
{
return (value << 2) | (value >> 4);
}

static uint32 map_color (const uint8 rgb[3])
{
return vid_map_rgb_window (screen, dac_to_rgb (rgb[0]), dac_to_rgb (rgb[1]), dac_to_rgb (rgb[2]));
}

static void draw_cursor (uint32 *pixels, const uint32 *palette, uint32 start, uint32 pitch)
{
uint32 size = (seq[0x12] & 4) ? 64 : 32;
uint32 stride = size == 64 ? 16 : 4;
uint32 mask_offset = size == 64 ? 8 : 128;
uint32 slot = seq[0x13] & (size == 64 ? 0x3C : 0x3F);
const uint8 *pattern = vram + VRAM_BYTES - 16384 + slot * 256;
uint32 background = map_color (cursor_dac[0]);
uint32 foreground = map_color (cursor_dac[15]);
uint32 x, y;

/* D3: the 32-pixel cursor has two contiguous planes. The 64-pixel
   format interleaves the two planes on every scanline. */
for (y = 0; y < size && cursor_pos[1] + y < screen_height; ++y) {
    uint32 row = cursor_pos[1] + y;
    for (x = 0; x < size && cursor_pos[0] + x < screen_width; ++x) {
        uint32 col = cursor_pos[0] + x;
        uint32 byte = y * stride + x / 8;
        uint8 bit = 0x80 >> (x & 7);
        t_bool ink = (pattern[byte] & bit) != 0;
        if (pattern[byte + mask_offset] & bit)
            pixels[row * screen_width + col] = ink ? foreground : background;
        else if (ink) {
            uint8 index = vram[(start + row * pitch + col) & VRAM_MASK];
            pixels[row * screen_width + col] = palette[(index ^ 0xFF) & dac_mask];
            }
        }
    }
}

void cirrus_refresh (DEVICE *dptr)
{
static uint32 pixels[MAX_WIDTH * MAX_HEIGHT];
uint32 palette[256], x, y, i, start, pitch;
uint32 lines = crtc[0x12] | ((crtc[7] & 2) << 7) | ((crtc[7] & 0x40) << 3);
uint32 width = (crtc[1] + 1) * 8, height = lines + 1;
t_bool visible;

if (!dirty || video_failed)
    return;
visible = (seq[7] & 0x0F) == 1 && !(seq[1] & 0x20) && attr_video &&
    ((width == 800 && height == 600) || (width == 640 && height == 480));
/* Keep the current window while the display is blanked or the CRTC
   is being programmed. Reopen only on a complete mode change. */
if (screen && visible && (width != screen_width || height != screen_height)) {
    vid_close_window (screen);
    screen = NULL;
    }
if (!screen) {
    if (!visible) {
        dirty = FALSE;
        return;
        }
    screen_width = width;
    screen_height = height;
    if (vid_open_window (&screen, dptr, "Cirrus GD5422", width, height,
        SIM_VID_INPUTCAPTURED) != SCPE_OK) {
        video_failed = TRUE;
        sim_messagef (SCPE_NOFNC, "MIKASA: cannot open Cirrus GD5422 display\n");
        return;
        }
    }
if (visible) {
    for (i = 0; i < 256; ++i)
        palette[i] = map_color (dac[i]);
    pitch = (crtc[0x13] | ((crtc[0x1B] & 0x10) << 4)) * 8;
    start = ((crtc[0x1B] & 1) << 16) | ((crtc[0x1B] & 4) << 15) |
        (crtc[0x0C] << 8) | crtc[0x0D];
    for (y = 0; y < screen_height; ++y)
        for (x = 0; x < screen_width; ++x)
            pixels[y * screen_width + x] = palette[vram[(start * 4 + y * pitch + x) & VRAM_MASK] & dac_mask];
    if (seq[0x12] & 1)
        draw_cursor (pixels, palette, start * 4, pitch);
    }
else
    memset (pixels, 0, sizeof (pixels));
vid_draw_window (screen, 0, 0, screen_width, screen_height, pixels);
vid_refresh_window (screen);
dirty = FALSE;
}
