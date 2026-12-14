/* OpenVMS Alpha diagnostic: play 8 kHz raw stereo S16LE or Sun mu-law AU
   through the AD1848 programmed I/O port. Requires PFNMAP privilege. */
#include <builtins.h>
#include <secdef.h>
#include <starlet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BASE 0x604
#define INDEX 4
#define DATA 5
#define STATUS 6
#define PLAY 7

#ifdef WSSPLAY_ES40
/* Typhoon hose 0 dense PCI I/O at 0x801FC000000. Build this version
   with /ARCHITECTURE=EV56 or later so port accesses use LDBU and STB. */
#define WSS_PFN 0x400FE000u
static volatile unsigned char *port_page;

static unsigned read_port (unsigned offset)
{
    unsigned value = port_page[BASE + offset];
    __MB();
    return value;
}

static void write_port (unsigned offset, unsigned value)
{
    port_page[BASE + offset] = (unsigned char)value;
    __MB();
}
#else
/* APECS sparse I/O at 0x1C0000000, port stride 32, 8 KiB pages. */
#define WSS_PFN 0xE0006u
static volatile unsigned *port_page;

static unsigned read_port (unsigned offset)
{
    unsigned port = BASE + offset;
    unsigned value = port_page[(port & 255) * 8];
    __MB();
    return (value >> ((port & 3) * 8)) & 255;
}

static void write_port (unsigned offset, unsigned value)
{
    unsigned port = BASE + offset;
    port_page[(port & 255) * 8] = value << ((port & 3) * 8);
    __MB();
}
#endif

static void set_register (unsigned index, unsigned value)
{
    write_port(INDEX, index);
    write_port(DATA, value);
}

static int ready (void)
{
    unsigned i;
    for (i = 0; i < 1000000; ++i)
        if (read_port(STATUS) & 2) return 1;
    return 0;
}

static unsigned be32 (const unsigned char *p)
{
    return ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) |
           ((unsigned)p[2] << 8) | p[3];
}

int main (int argc, char **argv)
{
    unsigned range[2] = {0, 0}, mapped[2];
    unsigned status, i, count, frames = 0, width = 4, format = 0x50;
    unsigned remaining = ~0u;
    unsigned char buf[1024], header[24];
    const char *path = argc > 1 ? argv[1] : "SYS$EXAMPLES:SOUND_SAMPLE.SND";
    FILE *f;
    if (argc > 2) {
        fprintf(stderr, "Usage: WSSPLAY [raw-PCM-or-AU-file]\n");
        return EXIT_FAILURE;
    }
    f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return EXIT_FAILURE;
    }
    if (fread(header, 1, 4, f) == 4 && !memcmp(header, ".snd", 4)) {
        unsigned offset, channels;
        if (fread(header + 4, 1, 20, f) != 20) return EXIT_FAILURE;
        offset = be32(header + 4);
        remaining = be32(header + 8);
        channels = be32(header + 20);
        if (offset < sizeof header || be32(header + 12) != 1 ||
            be32(header + 16) != 8000 || (channels != 1 && channels != 2)) {
            fprintf(stderr, "Expected 8 kHz mu-law AU, mono or stereo\n");
            return EXIT_FAILURE;
        }
        /* Stream past the annotation, also on record-oriented VMS files. */
        while (offset > sizeof header) {
            unsigned n = offset - sizeof header;
            if (n > sizeof buf) n = sizeof buf;
            if (fread(buf, 1, n, f) != n) return EXIT_FAILURE;
            offset -= n;
        }
        format = channels == 1 ? 0x20 : 0x30;
        width = channels;
    } else {
        rewind(f);
    }
    status = sys$crmpsc(range, mapped, 0, SEC$M_PFNMAP | SEC$M_WRT | SEC$M_EXPREG,
                        0, 0, 0, 0, 1, WSS_PFN, 0, 0);
    if (!(status & 1)) {
        printf("WSS map status %08X\n", status);
        return status;
    }
    port_page = (volatile void *)mapped[0];
    if ((read_port(3) & 63) != 4) {
        fprintf(stderr, "WSS board missing at ISA port 604\n");
        return EXIT_FAILURE;
    }
    write_port(INDEX, 12);
    printf("WSS codec ID %02X\n", read_port(DATA));
    set_register(0x48, format);
    set_register(0x49, 0x40);  /* playback PIO */
    set_register(6, 12);       /* DAC attenuation 18 dB */
    set_register(7, 12);
    set_register(9, 0x41);
    while (remaining) {
        unsigned n = remaining < sizeof buf ? remaining : sizeof buf;
        count = fread(buf, 1, n, f);
        if (count != n && (ferror(f) || remaining != ~0u)) {
            fprintf(stderr, "Incomplete input file\n");
            goto failed;
        }
        if (count % width) {
            fprintf(stderr, "Incomplete audio frame\n");
            goto failed;
        }
        for (i = 0; i < count; ++i) {
            if (!ready()) goto timeout;
            write_port(PLAY, buf[i]);
        }
        frames += count / width;
        if (count < n) break;
        if (remaining != ~0u) remaining -= count;
    }
    if (!ready()) goto timeout;
    set_register(9, 0x40);
    fclose(f);
    printf("WSS playback completed: %u frames\n", frames);
    return EXIT_SUCCESS;
timeout:
    fprintf(stderr, "WSS playback timeout after %u frames\n", frames);
failed:
    set_register(9, 0x40);
    fclose(f);
    return EXIT_FAILURE;
}
