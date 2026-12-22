/* Playback side of an ISA Microsoft Windows Sound System board (AD1848).
   The codec requests bytes from the primary 8237. Its interrupt count is
   in sample frames, independent of the DMA controller's byte count. */

#include "alpha_wss.h"
#include <math.h>

#if defined(USE_SIM_VIDEO) && defined(HAVE_LIBSDL)
#include <SDL_version.h>
#if SDL_VERSION_ATLEAST(2, 0, 4)
#include <SDL_audio.h>
#include <SDL.h>
#define WSS_SDL 1
#endif
#endif

#define WSS_BASE 0x604                  /* 0x530 is the Mikasa OCP/ICU */
#define TICK_US 10000
#define MAX_FRAMES 480

typedef struct {
    uint16 base, address, length, count;
    uint8 page, mode;
} DMA_CHANNEL;

static DMA_CHANNEL dma[4];
static uint8 dma_mask, dma_status, dma_command;
static t_bool high_byte;
static uint8 config, index_reg, codec[16], status;
static uint32 frames_left, rate_remainder, calibration_reads;
static uint32 irq_asserted;
static t_uint64 played;
static uint8 pio_frame[4];
static uint32 pio_bytes, pio_samples;
static double pio_deadline;
static int16 pio_output[256 * 2];
static double gain[2];
static const uint32 rates[16] = { 8000, 5512, 16000, 11025, 27429, 18900,
    32000, 22050, 0, 37800, 0, 44100, 48000, 33075, 9600, 6615 };
static const uint8 dma_channels[] = { 0xFF, 0, 1, 3 };
static const uint8 irq_lines[] = { 0, 7, 9, 10, 11, 0, 0, 0 };
static const uint8 page_ports[] = { 0x87, 0x83, 0x81, 0x82 };
static t_bool output_failed;
#ifdef WSS_SDL
static SDL_AudioDeviceID output;
static t_bool audio_initialized;

static t_bool output_backlogged (uint32 rate)
{
return output && !output_failed &&
    SDL_GetQueuedAudioSize (output) >= rate * sizeof (int16) * 2 / 4;
}
#endif

static t_stat wss_service (UNIT *uptr);
static t_stat wss_reset (DEVICE *dptr);
static UNIT wss_unit = { UDATA (&wss_service, 0, 0) };
static REG wss_reg[] = {
    { DRDATA (FRAMES, played, 64), REG_RO },
    { HRDATA (CONFIG, config, 8), REG_RO },
    { HRDATA (STATUS, status, 8), REG_RO },
    { NULL }
};
static DEBTAB wss_debug[] = { { "IO", 1 }, { "DMA", 2 }, { NULL } };
DEVICE wss_dev = {
    "WSS", &wss_unit, wss_reg, NULL, 1, 16, 16, 1, 16, 8,
    NULL, NULL, &wss_reset, NULL, NULL, NULL, NULL,
    DEV_DISABLE | DEV_DIS | DEV_DEBUG, 0, wss_debug
};

static void close_output (void)
{
#ifdef WSS_SDL
if (output)
    SDL_CloseAudioDevice (output);
output = 0;
if (audio_initialized)
    SDL_QuitSubSystem (SDL_INIT_AUDIO);
audio_initialized = FALSE;
#endif
output_failed = FALSE;
}

static void play_frames (int16 *samples, uint32 frames, uint32 rate)
{
#ifdef WSS_SDL
SDL_AudioSpec desired;
if (output_failed)
    return;
if (!output) {
    SDL_zero (desired);
    desired.freq = rate;
    desired.format = AUDIO_S16SYS;
    desired.channels = 2;
    desired.samples = 512;
    if (SDL_InitSubSystem (SDL_INIT_AUDIO) == 0) {
        audio_initialized = TRUE;
        output = SDL_OpenAudioDevice (NULL, 0, &desired, NULL, 0);
        }
    if (!output) {
        sim_messagef (SCPE_NOFNC, "WSS: audio output: %s\n", SDL_GetError ());
        output_failed = TRUE;
        return;
        }
    }
if (SDL_QueueAudio (output, samples, frames * 4) < 0) {
    sim_messagef (SCPE_IOERR, "WSS: audio output: %s\n", SDL_GetError ());
    output_failed = TRUE;
    }
else if (SDL_GetAudioDeviceStatus (output) == SDL_AUDIO_PAUSED &&
         SDL_GetQueuedAudioSize (output) >= rate * 4 / 8)
    SDL_PauseAudioDevice (output, 0);
#else
if (!output_failed) {
    sim_messagef (SCPE_NOFNC, "WSS: host playback requires SDL2 audio\n");
    output_failed = TRUE;
    }
#endif
}

static void wss_set_irq (uint32 irq, t_bool asserted)
{
if (cpu_model == ALPHA_PLATFORM_ES40)
    es40_wss_set_irq (irq, asserted);
else
    mikasa_pic_set_irq (irq, asserted);
}

static void update_irq (void)
{
uint32 line = 0;
if ((codec[10] & 2) && (status & 1))
    line = irq_lines[(config >> 3) & 7];
if (irq_asserted != line) {
    if (irq_asserted)
        wss_set_irq (irq_asserted, FALSE);
    if (line)
        wss_set_irq (line, TRUE);
    irq_asserted = line;
    }
}

static uint32 block_frames (void)
{
return 1 + ((uint32)codec[14] << 8) + codec[15];
}

static void dma_clear (void)
{
dma_mask = 15;
dma_status = dma_command = 0;
high_byte = FALSE;
}

static t_stat wss_reset (DEVICE *dptr)
{
sim_cancel (&wss_unit);
close_output ();
memset (dma, 0, sizeof (dma));
dma_clear ();
memset (codec, 0, sizeof (codec));
codec[6] = codec[7] = 0x80;
codec[12] = 0x0A;                      /* AD1848 revision ID */
config = index_reg = status = 0;
frames_left = 1;
rate_remainder = calibration_reads = 0;
pio_bytes = pio_samples = 0;
pio_deadline = 0;
gain[0] = gain[1] = 0;
played = 0;
update_irq ();
return SCPE_OK;
}

static t_bool dma_advance (uint32 channel)
{
DMA_CHANNEL *d = &dma[channel];

d->address += (d->mode & 0x20) ? -1 : 1;
if (d->count-- == 0) {
    dma_status |= 1u << channel;
    if (d->mode & 0x10) {
        d->address = d->base;
        d->count = d->length;
        }
    else
        dma_mask |= 1u << channel;
    return TRUE;
    }
return FALSE;
}

/* Device-to-memory transfer on the primary 8237. The peripheral sees
   terminal count even when auto-initialization reloads the channel. */
t_bool alpha_dma_receive (uint32 channel, uint8 value, t_bool *terminal)
{
DMA_CHANNEL *d = &dma[channel];
uint32 address = ((uint32)d->page << 16) | d->address;

if ((dma_command & 4) || (dma_mask & (1u << channel)) || (d->mode & 0x0C) != 4)
    return FALSE;
if (!(cpu_model == ALPHA_PLATFORM_ES40 ? es40_isa_dma_write_byte (address, value) :
      mikasa_pci_dma_write_byte (address, value)))
    return FALSE;
*terminal = dma_advance (channel);
return TRUE;
}

static t_bool dma_next (uint32 channel, uint8 *val)
{
DMA_CHANNEL *d = &dma[channel];
uint32 address = ((uint32)d->page << 16) | d->address;
t_bool read_ok;

if ((dma_command & 4) || (dma_mask & (1u << channel)) || (d->mode & 0x0C) != 8)
    return FALSE;
read_ok = cpu_model == ALPHA_PLATFORM_ES40 ? es40_wss_dma_read_byte (address, val) :
    mikasa_pci_dma_read_byte (address, val);
if (!read_ok)
    return FALSE;
dma_advance (channel);
return TRUE;
}

static int16 decode_sample (uint32 format, const uint8 *data)
{
uint32 value = data[0];
int32 mag;
switch (format) {
    case 0: return (int16)(((int32)value - 128) * 256);         /* unsigned PCM */
    case 1:                                                   /* mu-law */
        value ^= 0xFF;
        mag = ((value & 15) * 8 + 132) << ((value >> 4) & 7);
        return (value & 0x80) ? 132 - mag : mag - 132;
    case 2: return (int16)(value | ((uint32)data[1] << 8));    /* LE signed PCM */
    default:                                                  /* A-law */
        value ^= 0x55;
        mag = ((value & 15) << 4) + 8;
        if (value & 0x70)
            mag = (mag + 256) << (((value >> 4) & 7) - 1);
        return (value & 0x80) ? mag : -mag;
    }
}

static uint32 sample_width (void)
{
return ((codec[8] >> 5) & 3) == 2 ? 2 : 1;
}

static uint32 frame_bytes (void)
{
return sample_width () * (1 + ((codec[8] >> 4) & 1));
}

static void convert_frame (const uint8 *data, int16 *samples)
{
uint32 format = (codec[8] >> 5) & 3;
uint32 right = (codec[8] & 0x10) ? sample_width () : 0;
samples[0] = (int16)(decode_sample (format, data) * gain[0]);
samples[1] = (int16)(decode_sample (format, data + right) * gain[1]);
if (--frames_left == 0) {
    status |= 1;
    update_irq ();
    frames_left = block_frames ();
    }
++played;
}

static void flush_pio (void)
{
if (pio_samples) {
    play_frames (pio_output, pio_samples, rates[codec[8] & 15]);
    pio_samples = 0;
    }
}

static void consume_pio (uint32 rate, uint32 width)
{
if (pio_bytes != width)
    return;
if (sim_step)
    pio_deadline = 0;
else {
    double period = 1.0 / rate;
    double now = sim_timer_running_time ();

    if (!pio_deadline || now < pio_deadline - 2 * period)
        pio_deadline = now + period;
    if (now < pio_deadline)
        return;
    pio_deadline += period;
    if (pio_deadline <= now)
        pio_deadline = now + period;
    }
#ifdef WSS_SDL
if (!pio_samples && output_backlogged (rate))
    return;
#endif
convert_frame (pio_frame, &pio_output[pio_samples * 2]);
pio_bytes = 0;
if (++pio_samples == sizeof (pio_output) / (2 * sizeof (*pio_output)))
    flush_pio ();
}

static t_stat wss_service (UNIT *uptr)
{
int16 samples[MAX_FRAMES * 2];
uint32 channel = dma_channels[config & 3], width = frame_bytes ();
uint32 rate = rates[codec[8] & 15];
uint32 frame, i, count;
if (!(codec[9] & 1) || (wss_dev.flags & DEV_DIS)) {
#ifdef WSS_SDL
    if (output && !output_failed) {
        if (SDL_GetQueuedAudioSize (output))
            sim_activate_after (uptr, 50000);
        else
            SDL_PauseAudioDevice (output, 1);
        }
#endif
    return SCPE_OK;
    }
#ifdef WSS_SDL
/* Keep the DMA address until the host queue has room. */
if (rate && !(codec[9] & 0x40) && output_backlogged (rate)) {
    sim_activate_after (uptr, 1000);
    return SCPE_OK;
    }
#endif
if (codec[9] & 0x40) {
    if (!rate)
        return SCPE_OK;
    /* The codec has a free-running sample clock. Host register writes take
       place inside the sample period. */
    rate_remainder += 1000000;
    sim_activate_after (uptr, rate_remainder / rate);
    rate_remainder %= rate;
    if (!(index_reg & 0x40))
        consume_pio (rate, width);
    return SCPE_OK;
    }
sim_activate_after (uptr, TICK_US);
if (!rate || channel >= 4 || (index_reg & 0x40))
    return SCPE_OK;
rate_remainder += rate;
count = rate_remainder / (1000000 / TICK_US);
rate_remainder %= 1000000 / TICK_US;
for (frame = 0; frame < count; ++frame) {
    uint8 data[4];
    if ((index_reg & 0x20) && (status & 1))
        break;
    for (i = 0; i < width; ++i)
        if (!dma_next (channel, &data[i]))
            break;
    if (i < width)
        break;
    convert_frame (data, &samples[frame * 2]);
    }
if (frame)
    play_frames (samples, frame, rate);
return SCPE_OK;
}

static t_bool pio_ready (void)
{
uint32 rate = rates[codec[8] & 15];
uint32 width = frame_bytes ();

if ((codec[9] & 0x41) != 0x41 || (index_reg & 0x40) || !rate)
    return FALSE;
/* SIMH schedules short events using an estimated instruction rate.
   A guest polling the codec sees the actual sample edge even when a
   tight MMIO loop runs more slowly than the calibration workload. */
if (sim_is_running && !sim_step)
    consume_pio (rate, width);
return !((index_reg & 0x20) && (status & 1)) && pio_bytes < width;
}

static uint8 codec_read (uint32 port)
{
switch (port - WSS_BASE) {
    case 0: return config;
    case 3: return 0x04 | (config & 0x40);                    /* WSS ID / IRQ test */
    case 4: return index_reg;
    case 5:
        if ((index_reg & 15) == 11 && calibration_reads) {
            --calibration_reads;
            return 0x20;
            }
        return codec[index_reg & 15];
    case 6:
        if (pio_ready ()) {
            uint8 phase = (sample_width () == 1 || (pio_bytes & 1)) ? 8 : 0;
            if (pio_bytes < sample_width ())
                phase |= 4;
            return status | 2 | phase;
            }
        return status;
    default: return 0xFF;
    }
}

static void codec_write (uint32 port, uint8 val)
{
uint32 reg = index_reg & 15;
uint8 old = codec[reg];
switch (port - WSS_BASE) {
    case 0:
        config = val;
        update_irq ();
        break;
    case 4:
        if ((index_reg & 0x40) && !(val & 0x40) && (codec[9] & 8))
            calibration_reads = 2;
        index_reg = val & 0x6F;
        break;
    case 5:
        if (reg == 12 || reg == 11 || (reg == 8 && !(index_reg & 0x40)))
            break;
        if (reg == 9 && !(index_reg & 0x40))
            val = (old & ~3) | (val & 3);
        if (reg == 8 && old != val)
            flush_pio ();
        codec[reg] = val;
        if (reg == 6 || reg == 7)
            gain[reg-6] = (val & 0x80) ? 0.0 : pow (10.0, -1.5 * (val & 63) / 20);
        if (reg == 14)
            frames_left = block_frames ();
        if (reg == 8 && old != val) {
            pio_bytes = 0;
            pio_deadline = 0;
            rate_remainder = 0;
            /* The host stream is always stereo S16. A format-only change
               can preserve audio still queued at the same sample rate. */
            if (rates[val & 15] != rates[old & 15])
                close_output ();
            if (codec[9] & 1) {
                sim_cancel (&wss_unit);
                sim_activate_after (&wss_unit, (codec[9] & 0x40) ? 1 : TICK_US);
                }
            }
        if (reg == 9 && ((old ^ val) & 0x41)) {
            sim_cancel (&wss_unit);
            pio_bytes = 0;
            pio_deadline = 0;
            rate_remainder = 0;
            if (val & 1) {
                frames_left = block_frames ();
                sim_activate_after (&wss_unit, (val & 0x40) ? 1 : TICK_US);
                }
            else {
                flush_pio ();
#ifdef WSS_SDL
                if (output) {
                    if (SDL_GetQueuedAudioSize (output))
                        SDL_PauseAudioDevice (output, 0);
                    sim_activate_after (&wss_unit, 50000);
                    }
#endif
                }
            }
        if (reg == 10)
            update_irq ();
        break;
    case 7:
        if (pio_ready ())
            pio_frame[pio_bytes++] = val;
        break;
    case 6:
        status = 0;
        update_irq ();
        break;
    }
}

static void dma_write (uint32 port, uint8 val)
{
uint32 ch = (port >> 1) & 3;
if (port < 8) {
    uint16 *base = (port & 1) ? &dma[ch].length : &dma[ch].base;
    *base = high_byte ? ((*base & 0xFF) | ((uint16)val << 8)) : ((*base & 0xFF00) | val);
    if (port & 1)
        dma[ch].count = *base;
    else
        dma[ch].address = *base;
    high_byte = !high_byte;
    return;
    }
switch (port) {
    case 8: dma_command = val; break;
    case 10:
        if (val & 4)
            dma_mask |= 1u << (val & 3);
        else
            dma_mask &= ~(1u << (val & 3));
        break;
    case 11: dma[val & 3].mode = val; break;
    case 12: high_byte = FALSE; break;
    case 13: dma_clear (); break;
    case 14: dma_mask = 0; break;
    case 15: dma_mask = val & 15; break;
    }
}

t_bool wss_io_read (uint32 port, uint8 *val)
{
uint32 i;
if (port >= WSS_BASE && port < WSS_BASE + 8) {
    if (wss_dev.flags & DEV_DIS)
        return FALSE;
    *val = codec_read (port);
    sim_debug (1, &wss_dev, "read %03X -> %02X\n", port, *val);
    return TRUE;
    }
if ((wss_dev.flags & DEV_DIS) && !(dva_dev.units->flags & UNIT_ATT))
    return FALSE;
if (port < 8) {
    uint16 word = (port & 1) ? dma[port>>1].count : dma[port>>1].address;
    *val = (uint8)(word >> (high_byte ? 8 : 0));
    high_byte = !high_byte;
    return TRUE;
    }
if (port == 8) {
    *val = dma_status;
    dma_status = 0;
    return TRUE;
    }
for (i = 0; i < 4; ++i)
    if (port == page_ports[i]) {
        *val = dma[i].page;
        return TRUE;
        }
return FALSE;
}

t_bool wss_io_write (uint32 port, uint8 val)
{
uint32 i;
if (port >= WSS_BASE && port < WSS_BASE + 8) {
    if (wss_dev.flags & DEV_DIS)
        return FALSE;
    sim_debug (1, &wss_dev, "write %03X <- %02X\n", port, val);
    codec_write (port, val);
    return TRUE;
    }
if ((wss_dev.flags & DEV_DIS) && !(dva_dev.units->flags & UNIT_ATT))
    return FALSE;
if (port < 16) {
    dma_write (port, val);
    sim_debug (2, &wss_dev, "DMA write %03X <- %02X\n", port, val);
    return TRUE;
    }
for (i = 0; i < 4; ++i)
    if (port == page_ports[i]) {
        dma[i].page = val;
        return TRUE;
        }
return FALSE;
}
