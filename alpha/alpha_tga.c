/* alpha_tga.c - PCI DECchip 21030, 8-plane board with Bt485 RAMDAC

   Copyright (c) 2026, MIAI-MUSIF
   See LICENSE.txt for license terms.
*/
#include "alpha_tga.h"
#include "sim_video.h"

#define TGA_BAR_MASK 0xF8000000u
#define TGA_VRAM_SIZE 0x200000u
#define TGA_ISR  (0x7C / 4)

static UNIT *owner;
static uint32 platform;
static DEVICE *display_dev;
static TGA_DMA_PA dma_pa;
static TGA_IRQ irq_line;
static uint32 cfg[64], reg[128];
static uint8 vram[TGA_VRAM_SIZE];
static VID_DISPLAY *screen;

static uint8 dac[16], palette[256][3], colors[4][3], cursor[1024];
static uint32 wr, rd, component;
static t_bool dirty, failed;
static uint32 width, height;

#define REG(o) reg[(o) >> 2]
#define VRAM(a) vram[(a) & (TGA_VRAM_SIZE - 1)]
static uint8 copybuf[64], residue[8];
static t_bool destination;
static uint32 persistent, copy_offset, copy_low;

static uint8 raster (uint8 s, uint8 d)
{
switch (REG (0x34) & 15) {
    case 0: return 0;
    case 1: return s & d;
    case 2: return s & ~d;
    case 3: return s;
    case 4: return ~s & d;
    case 5: return d;
    case 6: return s ^ d;
    case 7: return s | d;
    case 8: return ~(s | d);
    case 9: return ~(s ^ d);
    case 10: return ~d;
    case 11: return s | ~d;
    case 12: return ~s;
    case 13: return ~s | d;
    case 14: return ~(s & d);
    default: return 255;
    }
}

static uint8 lane (uint32 word, uint32 addr)
{
return (uint8)(word >> (8 * (addr & 3)));
}

static void pixel (uint32 addr, uint8 value)
{
uint8 mask = lane (REG (0x28), addr);
uint8 old = VRAM (addr);
VRAM (addr) = (old & ~mask) | (raster (value, old) & mask);
dirty = TRUE;
}

/* Source reads shift by up to seven packed pixels. The residue from
   the preceding quadword carries across adjacent spans. */
static void copy_span (uint32 addr, uint32 count, uint32 mask, t_bool dst)
{
uint32 i, j, shift = REG (0x38) & 7;
t_bool reverse = (REG (0x38) & 8) != 0;
addr &= ~7u;
copy_offset = 0;
for (i = 0; i < count; i += 8, mask = count == 64 ? M32 : (mask >> 8)) {
    uint32 pos = reverse ? addr - i : addr + i;
    if (!(mask & 255))
        continue;
    if (dst) {
        for (j = 0; j < 8; j++)
            if (mask & (1u << j))
                pixel (pos + j, copybuf[i + j]);
        }
    else {
        for (j = 0; j < 8; j++) {
            uint32 src = (j - shift) & 7;
            copybuf[i + j] = ((j < shift) != reverse) ? residue[src] : VRAM (pos + src);
            }
        for (j = 0; j < 8; j++)
            residue[j] = VRAM (pos + j);
        }
    }
}

static void line_span (uint32 pattern)
{
uint32 addr = REG (0x3C), i, count = REG (0x48) & 15;
int32 error = (int32)REG (0x48) >> 15;
if (!count)
    count = 16;
for (i = 0; i < count; i++) {
    uint32 step = error < 0 ? REG (0x40) : REG (0x44);
    if ((pattern & (1u << i)) || !(REG (0x30) & 4))
        pixel (addr, lane ((pattern & (1u << i)) ? REG (0x20) : REG (0x24), addr));
    addr += (int16)(step >> 16);
    error += error < 0 ? (int32)(step & 65535) : -(int32)(step & 65535);
    }
REG (0x3C) = addr & 0xFFFFFF;
REG (0x48) = (uint32)error << 15;
}

static void slope (uint32 idx, uint32 data)
{
int32 dx = data & 65535, dy = data >> 16;
int32 x = (idx & 2) ? 1 : -1;
int32 y = (idx & 1) ? (int32)(REG (0x9C) & 65535) : -(int32)(REG (0x9C) & 65535);
int32 major = (idx & 4) ? dx : dy;
int32 minor = (idx & 4) ? dy : dx;
int32 step = (idx & 4) ? x : y;
int32 error = minor - ((major + 1) >> 1);

REG (0x40) = ((uint32)step << 16) | minor;
REG (0x44) = ((uint32)(x + y) << 16) | ((major - minor) & 65535);
REG (0x48) = ((uint32)error << 15) | ((major + ((REG (0x30) >> 15) & 1)) & 15);
if (idx & 8)
    line_span (REG (0x80));
}

/* Packed 8-bit DMA spans. PCI reads have a final residue flush, while
   PCI writes consume a priming quadword before transferring any bytes. */
static void dma_span (uint32 addr, uint32 data, t_bool to_pci)
{
uint32 bus = REG (0x98), count = ((data >> 16) & 0x7FF) + 1;
uint32 i, j, shift = REG (0x38) & (to_pci ? 7 : 3);
t_uint64 pa;

if (!(cfg[1] & 4))
    return;
if (to_pci) {
    for (i = 1; i < count; ++i) {
        uint8 mask = i == 1 ? data : i == count - 1 ? data >> 8 : 255;
        for (j = 0; j < 8; ++j) {
            if (j < 4 && !(mask & 15))
                continue;
            if (mask & (1u << j)) {
                if (!dma_pa (bus, &pa))
                    return;
                WritePB (pa, VRAM (addr + 8 * i + j - shift) & lane (REG (0x80), j));
                }
            ++bus;
            }
        }
    }
else {
    for (i = 0; i <= count; ++i) {
        uint32 mask = i == count ? data >> 12 : i == count - 1 ? data >> 8 :
                      i == 0 ? data : i == 1 ? data >> 4 : 15;
        for (j = 0; j < 4; ++j) {
            uint32 src = i * 4 + j - shift;
            if ((mask & (1u << j)) && src < count * 4) {
                if (!dma_pa (bus + src, &pa))
                    return;
                pixel (addr + i * 4 + j, (uint8)ReadPB (pa));
                }
            }
        }
    }
}

static void draw (uint32 addr, uint32 data, uint32 bytes)
{
uint32 mode = REG (0x30) & 127, i, count = 32, bits = data;
switch (mode) {
    case 0:
        for (i = 0; i < bytes; ++i)
            if (REG (0x2C) & (1u << ((addr + i) & 3)))
                pixel (addr + i, lane (data, i));
        break;
    case 0x17: case 0x1F:
        dma_span (addr, data, mode == 0x1F);
        break;
    case 7:
        copy_span (addr, 32, data, destination);
        destination = !destination;
        break;
    case 2: case 6:
        REG (0x3C) = addr + ((data >> 16) & 3);
        line_span (data);
        break;
    case 1: case 5: case 13: case 33: case 37: case 45:
        if (mode & 32) {
            addr += (data >> 16) & 3;
            count = (data & 2047) + 1;
            bits = REG (0x80);
            }
        for (i = 0; i < count; i++) {
            uint32 pos = addr + i;
            uint32 bit = 1u << ((mode & 32 ? pos : i) & 31);
            if (mode & 8) {
                if (bits & bit)
                    VRAM (pos) = lane (REG (0x140 + (pos & 4)), pos);
                }
            else if ((bits & bit) || (!(mode & 4) && (REG (0x2C) & bit)))
                pixel (pos, lane ((bits & bit) ? REG (0x20) : REG (0x24), pos));
            }
        dirty = TRUE;
        break;
    }
REG (0x2C) = persistent;
}

/* The 64 x 64 cursor uses a ten-bit address counter. Its upper two
   bits are loaded and read back through command register 3. */
static uint32 bt485_cursor_address (uint32 *low)
{
uint32 address = *low & 255;

if (dac[10] & 4) {
    address |= (dac[10] & 3) << 8;
    dac[10] = (dac[10] & ~3u) | (((address + 1) >> 8) & 3);
    }
*low = (address + 1) & 255;
return address;
}

static void bt485_write (uint32 idx, uint8 value)
{
idx &= 15;
dac[idx] = value;
switch (idx) {
    case 0: case 4:
        wr = value;
        component = 0;
        break;
    case 1: case 5:
        if (idx == 1)
            palette[wr & 255][component] = value;
        else
            colors[wr & 3][component] = value;
        if (++component == 3) {
            component = 0;
            wr = (wr + 1) & 255;
            }
        break;
    case 3: case 7:
        rd = value;
        component = 0;
        break;
    case 11:
        cursor[bt485_cursor_address (&wr)] = value;
        break;
    }
dirty = TRUE;
}

static uint32 bt485_read (void)
{
uint32 idx = (REG (0xC0) >> 1) & 15;
uint8 v = dac[idx];

switch (idx) {
    case 0: case 4: v = (uint8)wr; break;
    case 3: case 7: v = (uint8)rd; break;
    case 1: case 5:
        v = idx == 1 ? palette[rd & 255][component] : colors[rd & 3][component];
        if (++component == 3) {
            component = 0;
            rd = (rd + 1) & 255;
            }
        break;
    case 10:
        if (!(dac[6] & 0x80) || wr != 1)
            v = 0x40;
        break;
    case 11: v = cursor[bt485_cursor_address (&rd)]; break;
    }
return (uint32)v << 16;
}

static uint32 rgb (const uint8 *p)
{
return vid_map_rgb_window (screen, p[0], p[1], p[2]);
}

static void draw_cursor (uint32 *pixels)
{
int size = (dac[10] & 4) ? 64 : 32;
int x0 = (dac[12] | ((dac[13] & 15) << 8)) - size;
int y0 = (dac[14] | ((dac[15] & 15) << 8)) - size;
uint32 mode = dac[9] & 3, x, y;
uint32 plane = size * size / 8;

if (!mode)
    return;
for (y = 0; y < (uint32)size; y++) {
    if ((uint32)(y0 + y) >= height)
        continue;
    for (x = 0; x < (uint32)size; x++) {
        uint32 off = (y * size + x) / 8;
        uint8 bit = 0x80 >> (x & 7);
        uint32 code = ((cursor[off] & bit) != 0) | (((cursor[off + plane] & bit) != 0) << 1);
        uint32 *p;
        if ((uint32)(x0 + x) >= width)
            continue;
        p = &pixels[(y0 + y) * width + x0 + x];
        if (mode == 3) {
            if (code & 2)
                *p = rgb (colors[1 + (code & 1)]);
            }
        else if (mode == 2) {
            if (!(code & 2))
                *p = rgb (colors[1 + code]);
            else if (code == 3)
                *p ^= 0xFFFFFF;
            }
        else if (code)
            *p = rgb (colors[code]);
        }
    }
}

static void refresh (void)
{
static uint32 pixels[TGA_VRAM_SIZE];
uint32 h = REG (0x64), w = ((h & 511) | ((h >> 19) & 1536)) * 4;
uint32 lines = REG (0x68) & 2047, i, start, map[256], pitch = w;
t_bool active = (REG (0x70) & 3) == 1;

if ((h & 0x80000001u) == 0x80000001u)
    w -= 4;
if (!dirty || failed)
    return;
dirty = FALSE;
if (w < 320 || lines < 200 || w > 2048 || w * lines > TGA_VRAM_SIZE)
    return;
if (screen && (width != w || height != lines)) {
    vid_close_window (screen);
    screen = NULL;
    }
if (!screen) {
    if (!active)
        return;
    if (vid_open_window (&screen, display_dev, "DEC ZLXp-E1", w, lines,
        SIM_VID_INPUTCAPTURED) != SCPE_OK) {
        failed = TRUE;
        sim_messagef (SCPE_NOFNC, "%s: cannot open TGA display\n", display_dev->name);
        return;
        }
    width = w;
    height = lines;
    }
if (!active)
    memset (pixels, 0, w * lines * sizeof (pixels[0]));
else {
    for (i = 0; i < 256; i++)
        map[i] = rgb (palette[i & dac[2]]);
    start = REG (0x6C) << ((REG (0x50) & 512) ? 11 : 12);
    for (i = 0; i < lines; i++) {
        uint32 j;
        for (j = 0; j < w; j++)
            pixels[i * w + j] = map[VRAM (start + i * pitch + j)];
        }
    draw_cursor (pixels);
    }
vid_draw_window (screen, 0, 0, width, height, pixels);
vid_refresh_window (screen);
}

void tga_reset (UNIT *uptr, TGA_DMA_PA translate, TGA_IRQ irq)
{
/* Both platforms can be reset in the same pass. Only the active board
   owns the display and the vertical retrace event. */
if (!translate && owner != uptr)
    return;
if (owner)
    sim_cancel (owner);
if (irq_line)
    irq_line (FALSE);
if (translate && owner != uptr)
    memset (vram, 0, sizeof (vram));
owner = translate ? uptr : NULL;
platform = cpu_model;
display_dev = owner ? find_dev_from_unit (owner) : NULL;
dma_pa = translate;
irq_line = irq;
if (screen) {
    vid_close_window (screen);
    screen = NULL;
    }
memset (cfg, 0, sizeof (cfg));
cfg[0] = 0x00041011;
cfg[1] = 0x02000000;
cfg[2] = 0x03800002;
cfg[4] = 8;
cfg[15] = 0x000001FF;
memset (reg, 0, sizeof (reg));
REG (0x28) = REG (0x2C) = REG (0x5C) = M32;
REG (0x34) = 3;
persistent = M32;
destination = FALSE;
copy_offset = copy_low = 0;
memset (residue, 0, sizeof (residue));
memset (copybuf, 0, sizeof (copybuf));
REG (0x70) = 1;
/* Initial monitor timing for serial SRM. The last four bytes of
   each 1028-byte scanline are padding, giving 1024 x 768 at 60 Hz. */
REG (0x64) = 0x80000000u | (39u << 21) | (34u << 14) | (6u << 9) | 257;
REG (0x68) = (29u << 22) | (6u << 16) | (3u << 11) | 768;
REG (0x6C) = 1;
memset (dac, 0, sizeof (dac));
memset (colors, 0, sizeof (colors));
memset (cursor, 0, sizeof (cursor));
memset (palette, 0, sizeof (palette));
dac[2] = 255;
dac[10] = 4;                          /* 64 x 64 cursor */
wr = rd = component = 0;
failed = FALSE;
dirty = TRUE;
if (owner)
    sim_activate_after (uptr, 16667);
}

t_bool tga_irq (void)
{
return (reg[TGA_ISR] & (reg[TGA_ISR] >> 16) & 0x13) != 0;
}

t_stat tga_service (UNIT *uptr)
{
if (uptr != owner || cpu_model != platform)
    return SCPE_OK;
reg[TGA_ISR] |= 1;
if (irq_line)
    irq_line (tga_irq ());
refresh ();
if (screen)
    alpha_kbc_poll (display_dev);
return sim_activate_after (uptr, 16667);
}

t_uint64 tga_config_read (uint32 offset, uint32 length)
{
static const t_uint64 mask[] = { M8, M16, M32, M64 };
t_uint64 value;
if (length > L_QUAD || offset > sizeof (cfg) - (1u << length))
    return M64;
value = cfg[offset >> 2];
if (length == L_QUAD)
    value |= (t_uint64)cfg[(offset >> 2) + 1] << 32;
return (value >> (8 * (offset & 3))) & mask[length];
}

void tga_config_write (uint32 offset, t_uint64 value, uint32 length)
{
static const uint32 writable[64] = {
    0, 0x0146, 0, 0xFF00, TGA_BAR_MASK, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF
    };
uint32 i;
if (length > L_QUAD || offset > sizeof (cfg) - (1u << length))
    return;
for (i = 0; i < (1u << length); ++i) {
    uint32 idx = (offset + i) >> 2;
    uint32 shift = ((offset + i) & 3) * 8;
    uint32 mask = writable[idx] & (0xFFu << shift);
    cfg[idx] = (cfg[idx] & ~mask) | (((uint32)(value >> (8 * i)) << shift) & mask);
    }
}

static uint32 tga_register (uint32 offset, uint32 data, t_bool write)
{
uint32 idx = (offset & 0x1FF) / 4;
/* Copy buffer reads are indexed. Pairs of writes append quadwords. */
if (!write && (idx < 8 || (idx >= 0x100 / 4 && idx < 0x120 / 4))) {
    uint32 pos = (idx < 8 ? 0 : 32) + 4 * (idx & 7);
    return copybuf[pos] | ((uint32)copybuf[pos + 1] << 8) |
        ((uint32)copybuf[pos + 2] << 16) | ((uint32)copybuf[pos + 3] << 24);
    }
if (write && idx < 8) {
    if (!(idx & 1))
        copy_low = data;
    else if (copy_offset < sizeof (copybuf)) {
        uint32 j;
        for (j = 0; j < 4; ++j) {
            copybuf[copy_offset + j] = lane (copy_low, j);
            copybuf[copy_offset + 4 + j] = lane (data, j);
            }
        copy_offset += 8;
        }
    return 0;
    }
if (idx == 0x1F0 / 4) {
    if (write)
        bt485_write (data >> 9, (uint8)data);
    else
        return bt485_read ();
    return 0;
    }
if (idx == 0x1F8 / 4)
    return 0;
if (write) {
    if (idx >= 0x100 / 4 && idx < 0x140 / 4)
        slope (idx, data);
    if (idx >= 0x160 / 4 && idx < 0x180 / 4)
        copy_span (data, 64, M32, idx & 1);
    if (idx == 0x38 / 4)
        destination = FALSE;
    if (idx == 0x5C / 4)
        REG (0x2C) = persistent = data;
    if (idx == 0x2C / 4)
        persistent = M32;
    if (idx == 0x4C / 4)
        line_span (data);
    if (idx >= 0x64 / 4 && idx <= 0x74 / 4) dirty = TRUE;
    if (idx == TGA_ISR) {
        reg[idx] = (data & 0x130000) | (reg[idx] & ~data & 0x13);
        if (irq_line)
            irq_line (tga_irq ());
        }
    else
        reg[idx] = data;
    }
return reg[idx];
}

t_bool tga_access (uint32 addr, uint32 bytes, t_uint64 *value, t_bool write)
{
uint32 offset = addr & 0x3FFFFF;
uint32 i;
t_uint64 data = 0;

if (!owner || cpu_model != platform || !(cfg[1] & 2) ||
    (addr & TGA_BAR_MASK) != (cfg[4] & TGA_BAR_MASK))
    return FALSE;
if (offset < 0x100000)
    data = 0;                         /* No option ROM */
else if (offset < 0x200000) {
    for (i = 0; i < bytes; i += 4) {
        uint32 word = tga_register (offset + i, write ? (uint32)(*value >> (8 * i)) : 0, write);
        data |= (t_uint64)word << (8 * i);
        }
    }
else {
    if (write) {
        for (i = 0; i < bytes; i += 4)
            draw (offset + i, (uint32)(*value >> (8 * i)), bytes > 4 ? 4 : bytes);
        }
    else {
        for (i = 0; i < bytes; ++i)
            data |= (t_uint64)VRAM (offset + i) << (8 * i);
        }
    }
if (!write)
    *value = data;
return TRUE;
}
