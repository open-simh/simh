/* Standard three-button PS/2 pointing device on the Mikasa 8042 AUX port. */

#include "alpha_mikasa_mouse.h"

static t_bool reporting, remote, wrap, scale_2_1;
static uint8 resolution, sample_rate, parameter;
static uint8 buttons, reported_buttons, overflow;
static int32 x_quarters, y_quarters;     /* fractional counts at low resolution */
static uint32 last_report_ms;
static uint8 last_packet[3];
static unsigned last_size;

static void clear_motion (void)
{
x_quarters = y_quarters = 0;
overflow = 0;
}

static void set_defaults (void)
{
reporting = remote = wrap = scale_2_1 = FALSE;
resolution = 2;                         /* four counts per millimetre */
sample_rate = 100;
parameter = 0;
reported_buttons = buttons;
clear_motion ();
}

void mikasa_mouse_reset (void)
{
buttons = 0;
last_size = 0;
last_report_ms = 0;
set_defaults ();
}

static void add_motion (int32 *quarters, t_int64 delta, uint8 overflow_bit)
{
t_int64 total;

if (overflow & overflow_bit)
    return;
total = *quarters + delta * (1 << resolution);
if (total >= 256 * 4 || total <= -256 * 4) {
    overflow |= overflow_bit;
    total = total < 0 ? -255 * 4 : 255 * 4;
    }
*quarters = (int32) total;
}

static int32 axis_report (int32 *quarters, uint8 overflow_bit, t_bool scale)
{
static const uint8 small_motion[] = { 0, 1, 1, 3, 6, 9 };
int32 count = *quarters / 4;
int32 magnitude = abs (count);

*quarters -= count * 4;
if (scale)
    magnitude = magnitude < 6 ? small_motion[magnitude] : magnitude * 2;
if (magnitude > 255) {
    overflow |= overflow_bit;
    magnitude = 255;
    }
return count < 0 ? -magnitude : magnitude;
}

static void data_packet (uint8 bytes[3], t_bool scale)
{
int32 x = axis_report (&x_quarters, 0x40, scale);
int32 y = axis_report (&y_quarters, 0x80, scale);

bytes[0] = 0x08 | buttons | overflow | (x < 0 ? 0x10 : 0) | (y < 0 ? 0x20 : 0);
bytes[1] = (uint8) x;
bytes[2] = (uint8) y;
reported_buttons = buttons;
overflow = 0;
}

unsigned mikasa_mouse_event (const SIM_MOUSE_EVENT *event, uint8 bytes[3])
{
uint32 now;
if (event) {
    buttons = (event->b1_state ? 1 : 0) | (event->b2_state ? 4 : 0) |
        (event->b3_state ? 2 : 0);
    if (!wrap && (remote || reporting)) {
        add_motion (&x_quarters, event->x_rel, 0x40);
        add_motion (&y_quarters, -(t_int64) event->y_rel, 0x80);
        }
    }
if (!reporting || remote || wrap)
    return 0;
now = sim_os_msec ();
if (buttons == reported_buttons &&
    ((!overflow && abs (x_quarters) < 4 && abs (y_quarters) < 4) ||
     (uint32)(now - last_report_ms) < 1000u / sample_rate))
    return 0;
last_report_ms = now;
data_packet (bytes, scale_2_1);
memcpy (last_packet, bytes, 3);
last_size = 3;
return 3;
}

unsigned mikasa_mouse_command (uint8 command, uint8 reply[5])
{
unsigned n = 1;

reply[0] = 0xFA;                        /* ACK */
if (wrap && command != 0xEC && command != 0xFF)
    reply[0] = command;
else if (parameter == 0xE8 && command <= 3) {
    resolution = command;
    parameter = 0;
    clear_motion ();
    }
else if (parameter == 0xF3 &&
    (command == 10 || command == 20 || command == 40 || command == 60 ||
     command == 80 || command == 100 || command == 200)) {
    sample_rate = command;
    parameter = 0;
    }
else if (parameter && command != 0xFF) {
    reply[0] = 0xFE;                    /* request the argument again */
    return 1;
    }
else {
    switch (command) {
        case 0xE6: scale_2_1 = FALSE; break;
        case 0xE7: scale_2_1 = TRUE; break;
        case 0xE8: case 0xF3: parameter = command; break;
        case 0xE9:                      /* status uses R, M, L button order */
            reply[n++] = (remote ? 0x40 : 0) | (reporting ? 0x20 : 0) |
                (scale_2_1 ? 0x10 : 0) | ((buttons & 1) << 2) |
                ((buttons & 4) >> 1) | ((buttons & 2) >> 1);
            reply[n++] = resolution;
            reply[n++] = sample_rate;
            break;
        case 0xEA: remote = FALSE; clear_motion (); break;
        case 0xEB:                      /* Read Data is always unscaled */
            data_packet (&reply[n], FALSE);
            n += 3;
            break;
        case 0xEC: wrap = FALSE; clear_motion (); break;
        case 0xEE: wrap = TRUE; clear_motion (); break;
        case 0xF0: remote = TRUE; clear_motion (); break;
        case 0xF2: reply[n++] = 0; break; /* standard mouse ID */
        case 0xF4: reporting = TRUE; clear_motion (); break;
        case 0xF5: reporting = FALSE; clear_motion (); break;
        case 0xF6: set_defaults (); break;
        case 0xFE:                      /* resend the previous transmission */
            if (last_size) {
                memcpy (reply, last_packet, last_size);
                return last_size;
                }
            reply[0] = 0xFE;
            return 1;
        case 0xFF:
            mikasa_mouse_reset ();
            reply[n++] = 0xAA;          /* successful basic assurance test */
            reply[n++] = 0;             /* device ID */
            break;
        default: reply[0] = 0xFE; return 1;
        }
    }
/* Data following an ACK forms a separate transmission for Resend. */
last_size = n > 1 ? n - 1 : 1;
memcpy (last_packet, &reply[n - last_size], last_size);
return n;
}
