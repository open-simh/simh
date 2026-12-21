/* DEC 3000/300X CXTurbo control registers. System Programmer's Manual, ch. 6. */
#include "alpha_defs.h"
#include "alpha_m400.h"
#include "../VAX/vax_lk.h"
#include "../VAX/vax_vs.h"

#define SFB_SLOT 0x1C0000000ULL
#define SFB_REGS 0x100000u
#define SFB_VRAM_SIZE 0x200000u
#define SFB_TC_HZ 25000000u
#define SFB_PIXEL_HZ 130808000u
#define BT459_PIPELINE_CLOCKS 6
#define HX_ROM_CAPACITY 0x20000u
#define HX_ROM_HEADER 0xf8u

static uint32 sfb_regs[32];
static uint32 vram[SFB_VRAM_SIZE / 4];
static t_uint64 copy_residue;
static uint32 copy_low;
static t_bool copy_source;
static uint8 *hx_rom;
static uint32 hx_output[2];

static double count_start;

static UNIT *scan_unit;
static double scan_step = 1.0;
static double scan_last, scan_cycles, scan_limit;
extern void m300x_sfb_irq (t_bool active);

#define SFB_WIDTH 1280
#define SFB_HEIGHT 1024
extern DEVICE m300x_dev;
extern void m300x_workstation_input (void);
static VID_DISPLAY *screen;
static UNIT *display_unit;
static t_bool dirty;
static uint8 cmap[256][3], pixel_mask;
static uint8 dac_command0, dac_command2, dac_test;
static uint32 dac_signature;
static t_bool dac_seeded, dac_dirty;
static uint16 dac_address;
static unsigned dac_component;

static uint8 cursor_regs[13], cursor_ram[1024], cursor_colors[3][3];
static void sfb_schedule (void);

static uint8 dac_byte (uint8 *reg, uint8 value, t_bool write)
{
    if (write && *reg != value) {
        *reg = value;
        dirty = dac_dirty = TRUE;
        }
    return *reg;
}

static int cursor_pair (unsigned reg)
{
    return cursor_regs[reg] | ((cursor_regs[reg + 1] & 15) << 8);
}

static void sfb_cursor_position (int *x, int *y)
{
    uint32 h = sfb_regs[0x64 / 4], v = sfb_regs[0x68 / 4];

    *x = cursor_pair (1);
    *y = cursor_pair (3);
    if (*x & 2048) *x -= 4096;
    if (*y & 2048) *y -= 4096;
    *x -= 4 * (int)(((h >> 14) & 127) + ((h >> 21) & 127)) - 24;
    /* The vertical reference is the second sync pulse, and the cursor
       intersection is at pixel (31,31) within the 64 by 64 bitmap. */
    *y -= (int)(((v >> 11) & 31) + ((v >> 16) & 63) + ((v >> 22) & 63)) - 2;
}

/* The cursor's left edge strobes the analog comparator. At that point
   the DAC still presents an earlier pixel (Bt459 AC characteristics).
   Use nominal voltages for a terminated monitor. */
static uint8 sfb_dac_test_read (void)
{
    uint32 width = (sfb_regs[0x64 / 4] & 511) * 4;
    uint32 height = sfb_regs[0x68 / 4] & 2047;
    int x, y, red = 0, green = 0, blue = 0;
    t_bool setup = (dac_command2 & 0x40) != 0;
    t_bool greater;

    sfb_cursor_position (&x, &y);
    x -= BT459_PIPELINE_CLOCKS;
    if (sfb_regs[0x70 / 4] && (unsigned)x < width && (unsigned)y < height) {
        uint32 pos = (sfb_regs[0x6c / 4] * 4096 + y * width + x) & (SFB_VRAM_SIZE - 1);
        uint8 index = (vram[pos / 4] >> (8 * (pos & 3))) & pixel_mask;
        int span = setup ? 660 : 698;
        int pedestal = setup ? 54 : 0;

        red = pedestal + cmap[index][0] * span / 255;
        green = pedestal + cmap[index][1] * span / 255;
        blue = pedestal + cmap[index][2] * span / 255;
        }
    if (dac_command2 & 0x80)
        green += setup ? 286 : 302;
    switch (dac_test & 0xf0) {
        case 0xa0: greater = red > blue; break;
        case 0x90: greater = red > 145; break;
        case 0x60: greater = green > blue; break;
        case 0x50: greater = green > 145; break;
        default: greater = FALSE; break;
        }
    return dac_test | (greater ? 8 : 0);
}

/* The crosshair has its own clipping window and two independent
   enables. Both the display and the signature registers see the mix. */
static SIM_INLINE unsigned cursor_pixel (int x, int y)
{
    uint8 cmd = cursor_regs[0];
    unsigned code = 0;

    if ((unsigned)x < 64 && (unsigned)y < 64)
        code = (cursor_ram[y * 16 + x / 4] >> (6 - 2 * (x & 3))) & (cmd >> 6);
    if (cmd & 0x30) {
        int radius = (cmd >> 1) & 3;
        if (abs (x - 31) <= radius || abs (y - 31) <= radius) {
            unsigned cross = (cmd >> 4) & 3;
            int wx = cursor_pair (5) - cursor_pair (1);
            int wy = cursor_pair (7) - cursor_pair (3) - 1;
            /* The SFB loads four pixels at a time. The window includes
               two additional load groups and two additional lines. */
            if (x >= wx && x < wx + cursor_pair (9) + 8 &&
                y >= wy && y < wy + cursor_pair (11) + 2)
                code = (cmd & 8) ? code | cross : code ^ cross;
            }
        }
    return code;
}

/* Brooktree 1991, Bt459 figure 16. Red is the low byte of the
   concatenated register. The feedback bit enters red bit 0. */
#define BT459_TAPS 0xd55554u
static SIM_INLINE uint32 dac_shift (uint32 state)
{
    uint32 taps = state & BT459_TAPS;
    taps ^= taps >> 16;
    taps ^= taps >> 8;
    taps ^= taps >> 4;
    return ((state << 1) & 0xffffff) | ((0x6996u >> (taps & 15)) & 1);
}

static uint32 dac_rgb (const uint8 *color)
{
    return color[0] | (color[1] << 8) | (color[2] << 16);
}

/* A frame contributes its zero-seed signature XOR the incoming seed
   shifted by the number of active samples. Cache both contributions
   so a static display need not be scanned again on every retrace. */
static void dac_capture (void)
{
    static const unsigned group_size[] = { 0, 4, 1, 5 };
    static uint32 frame, bit0;
    unsigned stride = group_size[dac_command0 >> 6];
    unsigned phase = dac_test & 7;
    unsigned width = (sfb_regs[0x64 / 4] & 511) * 4;
    unsigned height = sfb_regs[0x68 / 4] & 2047;
    unsigned base = sfb_regs[0x6c / 4] * 4096;
    unsigned planes = cursor_regs[0] & 0xf0;
    uint32 bit, state, shifted;
    int x0, y0;
    unsigned x, y, first_row = 0;

    if (phase >= stride || phase >= width || !height)
        return;
    if (dac_dirty) {
        frame = 0;
        bit0 = 1;
        sfb_cursor_position (&x0, &y0);
        /* Data strobe mode holds just the last selected DAC input. */
        if (dac_command2 & 1) {
            phase += ((width - 1 - phase) / stride) * stride;
            first_row = height - 1;
            base += first_row * width;
            }
        for (y = first_row; y < height; y++) {
            for (x = phase; x < width; x += stride) {
                unsigned pos = (base + x) & (SFB_VRAM_SIZE - 1);
                unsigned index = (vram[pos / 4] >> (8 * (pos & 3))) & pixel_mask;
                const uint8 *color = cmap[index];

                if (planes) {
                    unsigned code = cursor_pixel ((int)x - x0, (int)y - y0);
                    if (code)
                        color = cursor_colors[code - 1];
                    }
                /* The signature XOR inputs have active-low polarity. */
                frame = dac_shift (frame) ^ (dac_rgb (color) ^ 0xffffff);
                bit0 = dac_shift (bit0);
                }
            base += width;
            }
        dac_dirty = FALSE;
        }
    if (dac_command2 & 1) {
        dac_signature = frame ^ 0xffffff;
        return;
        }
    /* Derive the remaining shifted seed bits from shifted bit zero.
       Cancel the feedback for each tap to advance to the next bit. */
    state = frame;
    shifted = bit0;
    for (bit = 1; bit <= 0x800000; bit <<= 1) {
        if (dac_signature & bit)
            state ^= shifted;
        shifted = dac_shift (shifted) ^ ((BT459_TAPS & bit) ? bit0 : 0);
        }
    dac_signature = state;
}

/* Bt459 address and color ports (manual 6.5). Color data advances
   from red to green to blue, then to the following palette entry. */
static uint8 sfb_dac (uint32 port, uint8 value, t_bool write)
{
    uint8 *component;
    switch (port & 12) {
        case 0:
        case 4:
            if (write) {
                dac_address = (port & 4) ? (dac_address & 0xff) | (value << 8)
                                         : (dac_address & 0xff00) | value;
                dac_component = 0;
                }
            return (port & 4) ? dac_address >> 8 : dac_address & 0xff;
        case 8:
            if (write && (dac_address == 0x201 || dac_address == 0x203 || dac_address == 0x20b))
                dac_dirty = TRUE;
            if (dac_address >= 0x181 && dac_address <= 0x183) {
                value = dac_byte (&cursor_colors[dac_address - 0x181][dac_component], value, write);
                if (++dac_component < 3)
                    return value;
                dac_component = 0;
                }
            else if (dac_address >= 0x300 && dac_address <= 0x30c)
                value = dac_byte (&cursor_regs[dac_address - 0x300], value, write);
            else if (dac_address >= 0x400 && dac_address <= 0x7ff)
                value = dac_byte (&cursor_ram[dac_address - 0x400], value, write);
            else if (dac_address == 0x201) {
                if (write)
                    dac_command0 = value;
                value = dac_command0;
                }
            else if (dac_address == 0x203) {
                if (write) {
                    dac_command2 = value;
                    sfb_schedule ();
                    }
                value = dac_command2;
                }
            else if (dac_address == 0x204)
                value = dac_byte (&pixel_mask, value, write);
            else if (dac_address == 0x20b) {
                if (write)
                    dac_test = value & ~8u;
                value = sfb_dac_test_read ();
                }
            else if (dac_address >= 0x20c && dac_address <= 0x20e) {
                unsigned shift = 8 * (dac_address - 0x20c);
                if (write && !(dac_command2 & 1)) {
                    dac_signature = (dac_signature & ~(0xffu << shift)) | ((uint32)value << shift);
                    dac_seeded = TRUE;
                    sfb_schedule ();
                    }
                value = (uint8)(dac_signature >> shift);
                }
            else
                value = dac_address == 0x200 ? 0x4a : 0;
            dac_address++;
            return value;
        default:
            component = &cmap[dac_address & 255][dac_component];
            if (write) {
                *component = value;
                dirty = dac_dirty = TRUE;
                }
            value = *component;
            if (++dac_component == 3) {
                dac_component = 0;
                dac_address++;
                }
            return value;
        }
}

/* The Bt459 cursor is mixed with scanout after palette lookup. Its
   coordinates include the blanking intervals and the HX pipeline delay. */
static void draw_cursor (uint32 *pixels)
{
    uint32 rgb[3];
    unsigned planes = cursor_regs[0] & 0xf0;
    int x, y, x0, y0;
    if (!planes)
        return;
    sfb_cursor_position (&x0, &y0);
    for (x = 0; x < 3; x++)
        rgb[x] = vid_map_rgb_window (screen, cursor_colors[x][0],
                                     cursor_colors[x][1], cursor_colors[x][2]);
    for (y = 0; y < SFB_HEIGHT; y++) {
        int dy = y - y0;
        int left = (planes & 0x30) || x0 < 0 ? 0 : x0;
        int right = (planes & 0x30) || x0 + 64 > SFB_WIDTH ? SFB_WIDTH : x0 + 64;
        if (!(planes & 0x30) && (unsigned)dy >= 64)
            continue;
        for (x = left; x < right; x++) {
            unsigned index = cursor_pixel (x - x0, dy);
            if (index)
                pixels[y * SFB_WIDTH + x] = rgb[index - 1];
            }
        }
}

t_stat m300x_display_service (UNIT *uptr)
{
    static uint32 pixels[SFB_WIDTH * SFB_HEIGHT];
    uint32 x, y, colors[256], pos, word;
    uint32 width = (sfb_regs[0x64 / 4] & 511) * 4;
    uint32 height = sfb_regs[0x68 / 4] & 2047;
    SIM_KEY_EVENT key;
    SIM_MOUSE_EVENT mouse;

    if (!screen)
        return SCPE_OK;
    while (vid_poll_kb (&key) == SCPE_OK)
        if (key.dev == &m300x_dev)
            lk_event (&key);
    while (vid_poll_mouse (&mouse) == SCPE_OK)
        if (mouse.dev == &m300x_dev)
            vs_event (&mouse);
    m300x_workstation_input ();
    if (dirty) {
        for (x = 0; x < 256; x++)
            colors[x] = vid_map_rgb_window (screen, cmap[x][0], cmap[x][1], cmap[x][2]);
        if (!sfb_regs[0x70 / 4] || width != SFB_WIDTH || height != SFB_HEIGHT)
            memset (pixels, 0, sizeof (pixels));
        else {
            pos = sfb_regs[0x6c / 4] * 4096;
            for (y = 0; y < height; y++)
                for (x = 0; x < width; x += 4, pos += 4) {
                    unsigned lane;
                    word = vram[(pos & (SFB_VRAM_SIZE - 1)) / 4];
                    for (lane = 0; lane < 4; lane++, word >>= 8)
                        pixels[y * width + x + lane] = colors[word & pixel_mask];
                    }
            draw_cursor (pixels);
            }
        vid_draw_window (screen, 0, 0, SFB_WIDTH, SFB_HEIGHT, pixels);
        vid_refresh_window (screen);
        dirty = FALSE;
        }
    sim_activate_after (uptr, 33333);
    return SCPE_OK;
}

t_stat m300x_set_display (UNIT *uptr, int32 enable, CONST char *cptr, void *desc)
{
    t_stat status;
    if (cptr && *cptr)
        return SCPE_ARG;
    if (enable && !screen) {
        if (cpu_model != ALPHA_PLATFORM_M300X && !(alpha_cpu_is_m400 () && hx_rom))
            return sim_messagef (SCPE_ARG, "Select DEC3000-M300X or load a Model 400 HX ROM first\n");
        status = vid_open_window (&screen, &m300x_dev,
                                  alpha_cpu_is_m400 () ? "PMAGB-BA HX" : "CXTurbo", SFB_WIDTH,
                                  SFB_HEIGHT, SIM_VID_INPUTCAPTURED);
        if (status != SCPE_OK)
            return status;
        dirty = dac_dirty = TRUE;
        sim_activate (display_unit, 1);
        }
    if (!enable && screen) {
        sim_cancel (display_unit);
        vid_close_window (screen);
        screen = NULL;
        }
    return SCPE_OK;
}

t_stat m400_set_hxrom (UNIT *uptr, int32 enable, CONST char *cptr, void *desc)
{
    static const uint8 signature[] = { 1, 4, 16, 1, 0x55, 0, 0xaa, 0xff };
    FILE *file;
    uint8 *image;
    size_t size;
    int extra;

    if (!enable) {
        if (alpha_cpu_is_m400 ())
            m300x_set_display (uptr, 0, NULL, NULL);
        free (hx_rom);
        hx_rom = NULL;
        if (alpha_cpu_is_m400 ()) {
            if (scan_unit)
                sim_cancel (scan_unit);
            m400_hx_irq (FALSE);
            }
        return SCPE_OK;
        }
    if (!alpha_cpu_is_m400 () || !cptr || !*cptr)
        return SCPE_ARG;
    file = sim_fopen (cptr, "rb");
    if (!file)
        return SCPE_OPENERR;
    image = (uint8 *)malloc (HX_ROM_CAPACITY);
    if (!image) {
        fclose (file);
        return SCPE_MEM;
        }
    memset (image, 0xff, HX_ROM_CAPACITY);
    size = fread (image, 1, HX_ROM_CAPACITY, file);
    extra = fgetc (file);
    if (ferror (file) || extra != EOF || size < HX_ROM_HEADER + 36 ||
        memcmp (image + HX_ROM_HEADER, signature, sizeof (signature)) ||
        memcmp (image + HX_ROM_HEADER + 24, "PMAGB-BA", 8)) {
        fclose (file);
        free (image);
        return sim_messagef (SCPE_FMT, "Expected a packed PMAGB-BA option ROM\n");
        }
    fclose (file);
    free (hx_rom);
    hx_rom = image;
    return SCPE_OK;
}

static int32 sfb_scan_delay (void)
{
    double delay = scan_cycles / scan_step;
    /* A transient calibration correction cannot give an EV4 more than
       two instruction slots per cycle over a complete frame. */
    if (delay > scan_limit - scan_last)
        delay = scan_limit - scan_last;
    return delay < 1 ? 1 : (int32)delay;
}

/* The video oscillator runs independently of instruction throughput.
   Preserve the unfinished portion of this frame when the RTC changes
   the number of CPU cycles per instruction. */
void m300x_sfb_clock (double cycles_per_instruction)
{
    double previous = scan_step;

    if (cycles_per_instruction <= 0 || cycles_per_instruction == previous)
        return;
    scan_step = cycles_per_instruction;
    if (scan_unit && sim_is_active (scan_unit)) {
        double now = sim_gtime ();
        int32 remaining = sim_activate_time (scan_unit) - 1;
        scan_cycles -= (now - scan_last) * previous;
        scan_last = now;
        if (remaining > 0) {
            int32 delay = sfb_scan_delay ();
            if (delay != remaining)
                sim_activate_abs (scan_unit, delay);
            }
        }
}

/* Count horizontal fields in groups of four pixels and vertical fields in
   scan lines. The mode selected by the 300X console is 1280x1024 at 72 Hz. */
static void sfb_schedule (void)
{
    uint32 h = sfb_regs[0x64 / 4], v = sfb_regs[0x68 / 4];
    uint32 row = 4 * ((h & 511) + ((h >> 9) & 31) +
                      ((h >> 14) & 127) + ((h >> 21) & 127));
    uint32 lines = (v & 2047) + ((v >> 11) & 31) +
                   ((v >> 16) & 63) + ((v >> 22) & 63);
    if (!scan_unit)
        return;
    if (sfb_regs[0x70 / 4] && (sfb_regs[0x74 / 4] || dac_seeded || (dac_command2 & 1)) && row && lines) {
        if (!sim_is_active (scan_unit)) {
            scan_last = sim_gtime ();
            scan_cycles = (double)row * lines * alpha_cpu_get_profile ()->frequency_hz /
                          SFB_PIXEL_HZ;
            scan_limit = scan_last + 2.0 * scan_cycles;
            sim_activate (scan_unit, sfb_scan_delay ());
            }
        }
    else
        sim_cancel (scan_unit);
}

t_stat m300x_sfb_vblank (UNIT *uptr)
{
    if (dac_seeded || (dac_command2 & 1))
        dac_capture ();
    if (sfb_regs[0x74 / 4])
        m300x_sfb_irq (TRUE);
    sfb_schedule ();
    return SCPE_OK;
}

void m300x_sfb_reset (UNIT *uptr, UNIT *display)
{
    display_unit = display;
    if (screen && cpu_model != ALPHA_PLATFORM_M300X && !(alpha_cpu_is_m400 () && hx_rom))
        m300x_set_display (display, 0, NULL, NULL);
    memset (cursor_regs, 0, sizeof (cursor_regs));
    memset (cursor_ram, 0, sizeof (cursor_ram));
    memset (cursor_colors, 0, sizeof (cursor_colors));
    memset (cmap, 0, sizeof (cmap));
    pixel_mask = 0xff;
    dac_command0 = dac_command2 = dac_test = 0;
    dac_seeded = FALSE;
    dac_signature = 0;
    dac_address = dac_component = 0;
    dirty = dac_dirty = TRUE;
    if (screen)
        sim_activate (display, 1);
    scan_unit = uptr;
    sim_cancel (uptr);
    m300x_sfb_irq (FALSE);
    copy_source = TRUE;
    copy_residue = copy_low = 0;
    memset (sfb_regs, 0, sizeof (sfb_regs));
    sfb_regs[0x2c / 4] = M32;           /* PixelMask */
    count_start = sim_gtime ();
    memset (hx_output, 0, sizeof (hx_output));
}

static void sfb_line (uint32 address, uint32 pattern);

/* Each 64-bit transfer feeds the alignment shifter. Forward copies
   carry trailing bytes into the next transfer; backward copies reverse
   the order of the two inputs and visit VRAM quadwords in reverse. */
static t_uint64 copy_shift (t_uint64 data)
{
    uint32 shift = sfb_regs[0x38 / 4];
    unsigned bits = (shift & 7) * 8;
    t_uint64 lo = shift & 8 ? copy_residue : data;
    t_uint64 hi = shift & 8 ? data : copy_residue;
    copy_residue = data;
    return bits ? (lo << bits) | (hi >> (64 - bits)) : lo;
}

static t_bool sfb_register (uint32 offset, uint32 *data, t_bool write)
{
    uint32 mask = M32;
    if (offset < 0x20 && write) {
        if (offset & 4) {
            t_uint64 aligned = copy_shift (((t_uint64)*data << 32) | copy_low);
            sfb_regs[offset / 4 - 1] = (uint32)aligned;
            sfb_regs[offset / 4] = (uint32)(aligned >> 32);
            }
        else
            copy_low = *data;
        copy_source = FALSE;
        return TRUE;
        }
    if ((offset < 0x20 && !write) || (offset == 0x38 && write))
        copy_source = TRUE;
    switch (offset) {
        case 0x30: mask = 7; break;               /* graphics mode */
        case 0x34: case 0x38: case 0x50: mask = 15; break;
        case 0x58:
            if (write)
                m300x_sfb_irq (FALSE);
            else
                *data = 0;
            return TRUE;
        case 0x4c: case 0x54:
            if (write && (sfb_regs[0x30 / 4] & 3) == 2)
                sfb_line (sfb_regs[0x3c / 4], *data);
            if (!write)
                *data = 0;
            return TRUE;
        case 0x5c:
            if (!write)
                *data = 0;
            return TRUE;
        case 0x60: mask = 0x3ff; break;           /* VRAM refresh interval */
        case 0x64: case 0x68: mask = 0xfffffff; break;
        case 0x6c: mask = 0x1ff; break;           /* scanout base row */
        case 0x70: case 0x74: mask = 1; break;
        case 0x78: case 0x7c: {
            /* The two counters stop after 256 TC clocks. The video shift
               clock is one fourth the pixel oscillator on this 8-plane SFB. */
            double ticks = (sim_gtime () - count_start) * SFB_TC_HZ /
                           alpha_cpu_get_profile ()->frequency_hz;
            if (write) {
                if (offset == 0x78)
                    count_start = sim_gtime ();
                }
            else if (offset == 0x78)
                /* SRM and the HX driver poll for zero on completion. */
                *data = ticks < 256 ? 0xff : 0;
            else
                *data = (uint32)((ticks < 256 ? ticks : 256) *
                                 SFB_PIXEL_HZ / (4.0 * SFB_TC_HZ));
            return TRUE;
            }
        }
    if (write) {
        if (offset >= 0x64 && offset <= 0x70 && sfb_regs[offset / 4] != (*data & mask))
            dirty = dac_dirty = TRUE;
        sfb_regs[offset / 4] = *data & mask;
        if (offset == 0x74 && !(*data & 1))
            m300x_sfb_irq (FALSE);
        if (offset == 0x64 || offset == 0x68 || offset == 0x70 || offset == 0x74)
            sfb_schedule ();
        }
    else
        *data = sfb_regs[offset / 4];
    return TRUE;
}

/* CPU reads return the complement of several drawing registers. Keep
   the programmed value for drawing. The original CXT register test checks
   this readback, including the four-bit ROP and Deep fields. */
static uint32 sfb_readback_xor (uint32 offset)
{
    switch (offset) {
        case 0x20: case 0x24:           /* foreground and background */
        case 0x2c:                      /* pixel mask */
        case 0x40: case 0x44:           /* Bresenham 1 and 2 */
            return M32;
        case 0x34: case 0x50:           /* raster op and deep */
            return 15;
        default: return 0;
        }
}

/* Chapter 6.4.3 gives the SFB's sixteen Boolean raster operations. */
static uint32 sfb_raster (uint32 src, uint32 dst)
{
    switch (sfb_regs[0x34 / 4]) {
        case 0x0: return 0;
        case 0x1: return src & dst;
        case 0x2: return src & ~dst;
        case 0x3: return src;
        case 0x4: return ~src & dst;
        case 0x5: return dst;
        case 0x6: return src ^ dst;
        case 0x7: return src | dst;
        case 0x8: return ~(src | dst);
        case 0x9: return ~(src ^ dst);
        case 0xa: return ~dst;
        case 0xb: return src | ~dst;
        case 0xc: return ~src;
        case 0xd: return ~src | dst;
        case 0xe: return ~(src & dst);
        default:  return M32;
        }
}

static void sfb_write_pixels (uint32 *word, uint32 src, uint32 mask)
{
    dirty = dac_dirty = TRUE;
    mask &= sfb_regs[0x28 / 4];
    *word = (*word & ~mask) | (sfb_raster (src, *word) & mask);
}

/* In 8-plane mode each bus longword selects 32 consecutive pixels
   starting at the addressed longword (manual 6.4.1 and 6.4.4). */
static void sfb_stipple (uint32 offset, uint32 pattern, t_bool opaque)
{
    uint32 enable = opaque ? sfb_regs[0x2c / 4] : pattern;
    unsigned i;
    for (i = 0; enable; i++, enable >>= 1, pattern >>= 1) {
        if (enable & 1) {
            uint32 pos = (offset + i) & (SFB_VRAM_SIZE - 1);
            uint32 color = (pattern & 1) ? sfb_regs[0x20 / 4] : sfb_regs[0x24 / 4];
            sfb_write_pixels (&vram[pos / 4], color, 0xffu << (8 * (pos & 3)));
            }
        }
}

/* BRES3 holds a signed 17-bit error and the length of the first
   segment. BCONT resumes from the saved pixel for another 16 cycles. */
static void sfb_line (uint32 address, uint32 pattern)
{
    uint32 bres = sfb_regs[0x48 / 4];
    int32 error = (int32)bres >> 15;
    unsigned count = bres & 15;
    unsigned i;
    for (i = 0; i < (count ? count : 16); i++, pattern >>= 1) {
        uint32 pos = address & (SFB_VRAM_SIZE - 1);
        uint32 step = sfb_regs[(error < 0 ? 0x40 : 0x44) / 4];
        if ((pattern & 1) || sfb_regs[0x30 / 4] == 2) {
            uint32 color = sfb_regs[(pattern & 1 ? 0x20 : 0x24) / 4];
            sfb_write_pixels (&vram[pos / 4], color, 0xffu << (8 * (pos & 3)));
            }
        error += error < 0 ? (int32)(step & 0xffff) : -(int32)(step & 0xffff);
        address += (int16)(step >> 16);
        }
    sfb_regs[0x48 / 4] = (uint32)error << 15;
    sfb_regs[0x3c / 4] = address & 0xffffff;
}

static void sfb_copy (uint32 address, uint32 mask)
{
    unsigned group, filled = 0;
    for (group = 0; group < 4; group++, mask >>= 8) {
        uint32 pos = (address + ((sfb_regs[0x38 / 4] & 8) ? -8u : 8u) * group)
                   & (SFB_VRAM_SIZE - 8);
        uint32 *pair = &vram[pos / 4];
        if (!(mask & 255))
            continue;
        if (copy_source) {
            t_uint64 data = copy_shift (pair[0] | ((t_uint64)pair[1] << 32));
            for (unsigned j = filled; j < 4; j++) {
                sfb_regs[2*j] = (uint32)data;
                sfb_regs[2*j+1] = (uint32)(data >> 32);
                }
            filled++;
            }
        else {
            for (unsigned lane = 0; lane < 8; lane++)
                if (mask & (1u << lane))
                    sfb_write_pixels (&pair[lane / 4], sfb_regs[2*group + lane/4],
                                      0xffu << (8 * (lane & 3)));
            }
        }
    copy_source = !copy_source;
}

static t_bool sfb_vram_access (uint32 offset, uint32 length, t_uint64 *value, t_bool write)
{
    uint32 *word = &vram[(offset & (SFB_VRAM_SIZE - 1)) / 4];
    uint32 num_words = length == L_QUAD ? 2 : 1;
    uint32 i;

    if (!write) {
        *value = word[0];
        if (length == L_QUAD)
            *value |= (t_uint64)word[1] << 32;
        return TRUE;
        }
    for (i = 0; i < num_words; i++) {
        uint32 src = (uint32)(*value >> (32 * i));
        switch (sfb_regs[0x30 / 4]) {
            case 0:
                sfb_write_pixels (&word[i], src, M32);
                break;
            case 7:
                sfb_copy (offset + 4 * i, src);
                break;
            case 2:
            case 6:
                sfb_line (offset + 4 * i + ((src >> 16) & 3), src);
                break;
            case 1:
            case 5:
                sfb_stipple (offset + 4 * i, src, sfb_regs[0x30 / 4] == 1);
                break;
            default:
                return FALSE;
            }
        sfb_regs[0x2c / 4] = M32;
        }
    return TRUE;
}

/* The console programs the ASIC in the upper 32 MB of the dense slot
   and OSF/1 maps it in the lower 32 MB. Both windows select the same ASIC. */
t_bool m300x_sfb_access (t_uint64 pa, uint32 length, t_uint64 *value, t_bool write)
{
    uint32 offset, lo, hi;
    t_bool handled;
    /* Sparse TURBOchannel cycles target one 32-bit bus word. Only
       byte lane zero connects to the Bt459. */
    if (pa >= SFB_SLOT + 0x10000000 && pa < SFB_SLOT + 0x18000000 && !(pa & 7) &&
        (length == L_LONG || length == L_QUAD)) {
        offset = (uint32)((pa - SFB_SLOT - 0x10000000) >> 1) & ~0x2000000u;
        if (offset >= 0x1c0000 && offset < 0x200000) {
            uint32 lanes = write ? (uint32)(*value >> 32) & 15 : 0;
            if (!write || length == L_LONG || !lanes || (lanes & 1)) {
                lo = sfb_dac (offset, write ? (uint8)*value : 0, write);
                if (!write)
                    *value = length == L_QUAD ? lo | ((t_uint64)lo << 32) : lo;
                }
            return TRUE;
            }
        }
    if (pa < SFB_SLOT || pa >= SFB_SLOT + 0x4000000 || (pa & 3) ||
        (length != L_LONG && length != L_QUAD) || (length == L_QUAD && (pa & 7)))
        return FALSE;
    offset = (uint32)(pa - SFB_SLOT) & ~0x2000000u;
    /* The OSF/1 HX driver maps eight 4 MB apertures and accesses
       installed VRAM in the upper 2 MB of each. Keep the two additional
       low-window framebuffer mirrors used by the console. */
    if ((offset & SFB_VRAM_SIZE) || offset / SFB_VRAM_SIZE == 2 ||
        offset / SFB_VRAM_SIZE == 4)
        return sfb_vram_access (offset, length, value, write);
    if (offset >= 0x1c0000 && offset < 0x200000) {
        lo = sfb_dac (offset, write ? (uint8)*value : 0, write);
        hi = length == L_QUAD ? sfb_dac (offset + 4, write ? (uint8)(*value >> 32) : 0, write) : 0;
        if (!write)
            *value = lo | ((t_uint64)hi << 32);
        return TRUE;
        }
    if (offset < SFB_REGS || offset >= SFB_REGS + 0x20000)
        return FALSE;
    offset = (offset - SFB_REGS) & 0x7f;
    lo = write ? (uint32)*value : 0;
    hi = write ? (uint32)(*value >> 32) : 0;
    handled = sfb_register (offset, &lo, write);
    if (length == L_QUAD) {
        if (sfb_register (offset + 4, &hi, write))
            handled = TRUE;
        }
    if (!write && handled) {
        lo ^= sfb_readback_xor (offset);
        if (length == L_QUAD)
            hi ^= sfb_readback_xor (offset + 4);
        *value = lo | ((t_uint64)hi << 32);
        }
    return handled;
}

/* Model 400 physical connector 0 uses TC slot 3. Sparse cycles expose one
   longword and encode disabled byte lanes in the high longword. */
t_bool m400_hx_access (t_uint64 pa, uint32 length, t_uint64 *value, t_bool write)
{
    t_uint64 offset, word = write ? (uint32)*value : 0;
    t_bool sparse, handled;

    if (!hx_rom || pa < M400_HX_SLOT || pa >= M400_HX_SLOT + 0x14000000u)
        return FALSE;
    offset = pa - M400_HX_SLOT;
    sparse = (offset & 0x10000000u) != 0;
    if (length != L_LONG && !(sparse && length == L_QUAD))
        return FALSE;
    if (sparse) {
        if (offset & 7)
            return FALSE;
        offset = (offset - 0x10000000u) >> 1;
        }
    if (offset >= 0x2000000u || (offset & 3))
        return FALSE;
    if (offset < 4 * HX_ROM_CAPACITY) {
        word = hx_rom[offset >> 2];
        handled = TRUE;
        }
    else if (offset >= 0x140000 && offset < 0x1c0000) {
        /* HX has two output ports between the ASIC and the RAMDAC. */
        uint32 *output = &hx_output[(offset - 0x140000) >> 18];
        if (write)
            *output = (uint32)word;
        else
            word = *output;
        handled = TRUE;
        }
    else {
        if (write && length == L_QUAD) {
            uint32 disabled = (uint32)(*value >> 32) & 15;
            if (disabled == 15 || (offset >= 0x1c0000 && offset < 0x200000 && (disabled & 1)))
                return TRUE;
            }
        handled = m300x_sfb_access (SFB_SLOT + offset, L_LONG, &word, write);
        }
    if (handled && !write)
        *value = length == L_QUAD ? word | (word << 32) : word;
    return handled;
}
