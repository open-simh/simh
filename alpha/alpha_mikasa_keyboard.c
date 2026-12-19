/* IBM enhanced PS/2 keyboard on the Mikasa 8042.
   Scan codes and default set-3 key types follow IBM 68X2537, chapter 4. */

#include "alpha_mikasa_keyboard.h"

#define KEY_BREAK   1
#define KEY_REPEAT  2
#define EXTENDED    0x100

static const struct {
    uint16 set2;                 /* EXTENDED marks an E0 prefix */
    uint8 set3;
    uint8 set3_type;
    } keys[] = {
    [SIM_KEY_F1]            = { 0x05,           0x07, 0 },
    [SIM_KEY_F2]            = { 0x06,           0x0F, 0 },
    [SIM_KEY_F3]            = { 0x04,           0x17, 0 },
    [SIM_KEY_F4]            = { 0x0C,           0x1F, 0 },
    [SIM_KEY_F5]            = { 0x03,           0x27, 0 },
    [SIM_KEY_F6]            = { 0x0B,           0x2F, 0 },
    [SIM_KEY_F7]            = { 0x83,           0x37, 0 },
    [SIM_KEY_F8]            = { 0x0A,           0x3F, 0 },
    [SIM_KEY_F9]            = { 0x01,           0x47, 0 },
    [SIM_KEY_F10]           = { 0x09,           0x4F, 0 },
    [SIM_KEY_F11]           = { 0x78,           0x56, 0 },
    [SIM_KEY_F12]           = { 0x07,           0x5E, 0 },
    [SIM_KEY_0]             = { 0x45,           0x45, KEY_REPEAT },
    [SIM_KEY_1]             = { 0x16,           0x16, KEY_REPEAT },
    [SIM_KEY_2]             = { 0x1E,           0x1E, KEY_REPEAT },
    [SIM_KEY_3]             = { 0x26,           0x26, KEY_REPEAT },
    [SIM_KEY_4]             = { 0x25,           0x25, KEY_REPEAT },
    [SIM_KEY_5]             = { 0x2E,           0x2E, KEY_REPEAT },
    [SIM_KEY_6]             = { 0x36,           0x36, KEY_REPEAT },
    [SIM_KEY_7]             = { 0x3D,           0x3D, KEY_REPEAT },
    [SIM_KEY_8]             = { 0x3E,           0x3E, KEY_REPEAT },
    [SIM_KEY_9]             = { 0x46,           0x46, KEY_REPEAT },
    [SIM_KEY_A]             = { 0x1C,           0x1C, KEY_REPEAT },
    [SIM_KEY_B]             = { 0x32,           0x32, KEY_REPEAT },
    [SIM_KEY_C]             = { 0x21,           0x21, KEY_REPEAT },
    [SIM_KEY_D]             = { 0x23,           0x23, KEY_REPEAT },
    [SIM_KEY_E]             = { 0x24,           0x24, KEY_REPEAT },
    [SIM_KEY_F]             = { 0x2B,           0x2B, KEY_REPEAT },
    [SIM_KEY_G]             = { 0x34,           0x34, KEY_REPEAT },
    [SIM_KEY_H]             = { 0x33,           0x33, KEY_REPEAT },
    [SIM_KEY_I]             = { 0x43,           0x43, KEY_REPEAT },
    [SIM_KEY_J]             = { 0x3B,           0x3B, KEY_REPEAT },
    [SIM_KEY_K]             = { 0x42,           0x42, KEY_REPEAT },
    [SIM_KEY_L]             = { 0x4B,           0x4B, KEY_REPEAT },
    [SIM_KEY_M]             = { 0x3A,           0x3A, KEY_REPEAT },
    [SIM_KEY_N]             = { 0x31,           0x31, KEY_REPEAT },
    [SIM_KEY_O]             = { 0x44,           0x44, KEY_REPEAT },
    [SIM_KEY_P]             = { 0x4D,           0x4D, KEY_REPEAT },
    [SIM_KEY_Q]             = { 0x15,           0x15, KEY_REPEAT },
    [SIM_KEY_R]             = { 0x2D,           0x2D, KEY_REPEAT },
    [SIM_KEY_S]             = { 0x1B,           0x1B, KEY_REPEAT },
    [SIM_KEY_T]             = { 0x2C,           0x2C, KEY_REPEAT },
    [SIM_KEY_U]             = { 0x3C,           0x3C, KEY_REPEAT },
    [SIM_KEY_V]             = { 0x2A,           0x2A, KEY_REPEAT },
    [SIM_KEY_W]             = { 0x1D,           0x1D, KEY_REPEAT },
    [SIM_KEY_X]             = { 0x22,           0x22, KEY_REPEAT },
    [SIM_KEY_Y]             = { 0x35,           0x35, KEY_REPEAT },
    [SIM_KEY_Z]             = { 0x1A,           0x1A, KEY_REPEAT },
    [SIM_KEY_BACKQUOTE]     = { 0x0E,           0x0E, KEY_REPEAT },
    [SIM_KEY_MINUS]         = { 0x4E,           0x4E, KEY_REPEAT },
    [SIM_KEY_EQUALS]        = { 0x55,           0x55, KEY_REPEAT },
    [SIM_KEY_LEFT_BRACKET]  = { 0x54,           0x54, KEY_REPEAT },
    [SIM_KEY_RIGHT_BRACKET] = { 0x5B,           0x5B, KEY_REPEAT },
    [SIM_KEY_SEMICOLON]     = { 0x4C,           0x4C, KEY_REPEAT },
    [SIM_KEY_SINGLE_QUOTE]  = { 0x52,           0x52, KEY_REPEAT },
    [SIM_KEY_BACKSLASH]     = { 0x5D,           0x5C, KEY_REPEAT },
    [SIM_KEY_LEFT_BACKSLASH] = { 0x61,           0x13, KEY_REPEAT },
    [SIM_KEY_COMMA]         = { 0x41,           0x41, KEY_REPEAT },
    [SIM_KEY_PERIOD]        = { 0x49,           0x49, KEY_REPEAT },
    [SIM_KEY_SLASH]         = { 0x4A,           0x4A, KEY_REPEAT },
    [SIM_KEY_PRINT]         = { 0x00,           0x57, 0 },
    [SIM_KEY_SCRL_LOCK]     = { 0x7E,           0x5F, 0 },
    [SIM_KEY_PAUSE]         = { 0x00,           0x62, 0 },
    [SIM_KEY_ESC]           = { 0x76,           0x08, 0 },
    [SIM_KEY_BACKSPACE]     = { 0x66,           0x66, KEY_REPEAT },
    [SIM_KEY_TAB]           = { 0x0D,           0x0D, KEY_REPEAT },
    [SIM_KEY_ENTER]         = { 0x5A,           0x5A, KEY_REPEAT },
    [SIM_KEY_SPACE]         = { 0x29,           0x29, KEY_REPEAT },
    [SIM_KEY_INSERT]        = { EXTENDED | 0x70, 0x67, 0 },
    [SIM_KEY_DELETE]        = { EXTENDED | 0x71, 0x64, KEY_REPEAT },
    [SIM_KEY_HOME]          = { EXTENDED | 0x6C, 0x6E, 0 },
    [SIM_KEY_END]           = { EXTENDED | 0x69, 0x65, 0 },
    [SIM_KEY_PAGE_UP]       = { EXTENDED | 0x7D, 0x6F, 0 },
    [SIM_KEY_PAGE_DOWN]     = { EXTENDED | 0x7A, 0x6D, 0 },
    [SIM_KEY_UP]            = { EXTENDED | 0x75, 0x63, KEY_REPEAT },
    [SIM_KEY_DOWN]          = { EXTENDED | 0x72, 0x60, KEY_REPEAT },
    [SIM_KEY_LEFT]          = { EXTENDED | 0x6B, 0x61, KEY_REPEAT },
    [SIM_KEY_RIGHT]         = { EXTENDED | 0x74, 0x6A, KEY_REPEAT },
    [SIM_KEY_CAPS_LOCK]     = { 0x58,           0x14, KEY_BREAK },
    [SIM_KEY_NUM_LOCK]      = { 0x77,           0x76, 0 },
    [SIM_KEY_ALT_L]         = { 0x11,           0x19, KEY_BREAK },
    [SIM_KEY_ALT_R]         = { EXTENDED | 0x11, 0x39, 0 },
    [SIM_KEY_CTRL_L]        = { 0x14,           0x11, KEY_BREAK },
    [SIM_KEY_CTRL_R]        = { EXTENDED | 0x14, 0x58, 0 },
    [SIM_KEY_SHIFT_L]       = { 0x12,           0x12, KEY_BREAK },
    [SIM_KEY_SHIFT_R]       = { 0x59,           0x59, KEY_BREAK },
    [SIM_KEY_WIN_L]         = { EXTENDED | 0x1F, 0x8B, KEY_BREAK },
    [SIM_KEY_WIN_R]         = { EXTENDED | 0x27, 0x8C, KEY_BREAK },
    [SIM_KEY_MENU]          = { EXTENDED | 0x2F, 0x8D, KEY_BREAK },
    [SIM_KEY_KP_ADD]        = { 0x79,           0x7C, KEY_REPEAT },
    [SIM_KEY_KP_SUBTRACT]   = { 0x7B,           0x84, 0 },
    [SIM_KEY_KP_END]        = { 0x69,           0x69, 0 },
    [SIM_KEY_KP_DOWN]       = { 0x72,           0x72, 0 },
    [SIM_KEY_KP_PAGE_DOWN]  = { 0x7A,           0x7A, 0 },
    [SIM_KEY_KP_LEFT]       = { 0x6B,           0x6B, 0 },
    [SIM_KEY_KP_RIGHT]      = { 0x74,           0x74, 0 },
    [SIM_KEY_KP_HOME]       = { 0x6C,           0x6C, 0 },
    [SIM_KEY_KP_UP]         = { 0x75,           0x75, 0 },
    [SIM_KEY_KP_PAGE_UP]    = { 0x7D,           0x7D, 0 },
    [SIM_KEY_KP_INSERT]     = { 0x70,           0x70, 0 },
    [SIM_KEY_KP_DELETE]     = { 0x71,           0x71, 0 },
    [SIM_KEY_KP_5]          = { 0x73,           0x73, 0 },
    [SIM_KEY_KP_ENTER]      = { EXTENDED | 0x5A, 0x79, 0 },
    [SIM_KEY_KP_MULTIPLY]   = { 0x7C,           0x7E, 0 },
    [SIM_KEY_KP_DIVIDE]     = { EXTENDED | 0x4A, 0x77, 0 },
    };

static uint8 scan_set, pending, last_byte;
static t_bool scanning;
static uint8 key_type[256];

/* The AT controller translates bytes on the keyboard port. For set 2,
   this produces the XT set 1 codes. Most bytes from 80 through FF pass
   through, including the E0 and E1 prefixes and keyboard responses. */
static uint8 translate_code (uint8 value)
{
static const uint8 low[128] = {
    0xFF,0x43,0x41,0x3F,0x3D,0x3B,0x3C,0x58,0x64,0x44,0x42,0x40,0x3E,0x0F,0x29,0x59,
    0x65,0x38,0x2A,0x70,0x1D,0x10,0x02,0x5A,0x66,0x71,0x2C,0x1F,0x1E,0x11,0x03,0x5B,
    0x67,0x2E,0x2D,0x20,0x12,0x05,0x04,0x5C,0x68,0x39,0x2F,0x21,0x14,0x13,0x06,0x5D,
    0x69,0x31,0x30,0x23,0x22,0x15,0x07,0x5E,0x6A,0x72,0x32,0x24,0x16,0x08,0x09,0x5F,
    0x6B,0x33,0x25,0x17,0x18,0x0B,0x0A,0x60,0x6C,0x34,0x35,0x26,0x27,0x19,0x0C,0x61,
    0x6D,0x73,0x28,0x74,0x1A,0x0D,0x62,0x6E,0x3A,0x36,0x1C,0x1B,0x75,0x2B,0x63,0x76,
    0x55,0x56,0x77,0x78,0x79,0x7A,0x0E,0x7B,0x7C,0x4F,0x7D,0x4B,0x47,0x7E,0x7F,0x6F,
    0x52,0x53,0x50,0x4C,0x4D,0x48,0x01,0x45,0x57,0x4E,0x51,0x4A,0x37,0x49,0x46,0x54
    };
if (value < 128)
    return low[value];
if (value == 0x83)
    return 0x41;
if (value == 0x84)
    return 0x54;
return value;
}

static unsigned translate_sequence (uint8 *bytes, unsigned count)
{
unsigned src, dst = 0;
uint8 released = 0;

for (src = 0; src < count; ++src) {
    if (bytes[src] == 0xF0)
        released = 0x80;
    else {
        bytes[dst++] = translate_code (bytes[src]) | released;
        released = 0;
        }
    }
return dst;
}

static void default_key_types (void)
{
unsigned i;
memset (key_type, 0, sizeof (key_type));
for (i = 0; i < sizeof (keys) / sizeof (keys[0]); ++i)
    key_type[keys[i].set3] = keys[i].set3_type;
}

void mikasa_keyboard_reset (void)
{
scan_set = 2;
pending = 0;
last_byte = 0xAA;
scanning = TRUE;
default_key_types ();
}

unsigned mikasa_keyboard_command (uint8 value, t_bool translate, uint8 reply[4])
{
static const uint8 types[] = { KEY_REPEAT, KEY_BREAK, 0, KEY_BREAK | KEY_REPEAT };
unsigned count = 1;

reply[0] = 0xFA;                         /* ACK */
if (pending && value < 0xED) {
    switch (pending) {
        case 0xF0:                        /* select or query current set */
            if (value == 0)
                reply[count++] = scan_set;
            else if (value <= 3)
                scan_set = value;
            else
                reply[0] = 0xFE;
            break;
        case 0xFB: case 0xFC: case 0xFD:  /* accepts a list of set-3 keys */
            key_type[value] = types[pending - 0xFB];
            break;
        }
    if (pending < 0xFB && reply[0] != 0xFE)
        pending = 0;
    }
else {
    pending = 0;
    switch (value) {
        case 0xED: case 0xF0: case 0xF3:  /* LEDs, scan set, typematic rate */
        case 0xFB: case 0xFC: case 0xFD:
            pending = value;
            break;
        case 0xEE:                        /* echo */
            reply[0] = value;
            break;
        case 0xF2:                        /* MF2 keyboard ID */
            reply[count++] = 0xAB;
            reply[count++] = 0x83;
            break;
        case 0xF4:
            scanning = TRUE;
            break;
        case 0xF5: case 0xF6:             /* disable/default, enable/default */
            default_key_types ();         /* F5/F6 retain the selected scan set */
            scanning = value == 0xF6;
            break;
        case 0xF7: case 0xF8: case 0xF9: case 0xFA:
            memset (key_type, types[value - 0xF7], sizeof (key_type));
            break;
        case 0xFE:                        /* resend previous keyboard byte */
            reply[0] = last_byte;
            break;
        case 0xFF:
            mikasa_keyboard_reset ();
            reply[count++] = 0xAA;        /* self-test successful */
            break;
        default:
            reply[0] = 0xFE;              /* request retransmission */
            break;
        }
    }
if (reply[count - 1] != 0xFE)
    last_byte = reply[count - 1];
return translate ? translate_sequence (reply, count) : count;
}

unsigned mikasa_keyboard_event (const SIM_KEY_EVENT *event, t_bool translate,
    uint8 bytes[8])
{
static const uint8 pause[] = { 0xE1,0x14,0x77,0xE1,0xF0,0x14,0xF0,0x77 };
static const uint8 print_make[] = { 0xE0,0x12,0xE0,0x7C };
static const uint8 print_break[] = { 0xE0,0xF0,0x7C,0xE0,0xF0,0x12 };
uint32 key = event->key;
uint16 code;
unsigned count = 0;
t_bool up = event->state == SIM_KEYPRESS_UP;

if (!scanning || (pending && pending < 0xFB) || key >= sizeof (keys) / sizeof (keys[0]))
    return 0;
if (scan_set == 3) {
    code = keys[key].set3;
    if ((up && !(key_type[code] & KEY_BREAK)) ||
        (event->state == SIM_KEYPRESS_REPEAT && !(key_type[code] & KEY_REPEAT)))
        return 0;
    }
else if (key == SIM_KEY_PAUSE) {
    if (event->state != SIM_KEYPRESS_DOWN)
        return 0;
    memcpy (bytes, pause, sizeof (pause));
    count = sizeof (pause);
    code = 0;
    }
else if (key == SIM_KEY_PRINT) {
    if (event->state == SIM_KEYPRESS_REPEAT)
        return 0;
    count = up ? sizeof (print_break) : sizeof (print_make);
    memcpy (bytes, up ? print_break : print_make, count);
    code = 0;
    }
else
    code = keys[key].set2;
if (code) {
    if (code & EXTENDED)
        bytes[count++] = 0xE0;
    if (up)
        bytes[count++] = 0xF0;
    bytes[count++] = (uint8)code;
    }
if (scan_set == 1)
    count = translate_sequence (bytes, count);
if (count)
    last_byte = bytes[count - 1];
return translate ? translate_sequence (bytes, count) : count;
}
