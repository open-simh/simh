#ifndef ALPHA_MIKASA_KEYBOARD_H
#define ALPHA_MIKASA_KEYBOARD_H

#include "sim_video.h"

void mikasa_keyboard_reset (void);
unsigned mikasa_keyboard_command (uint8 value, t_bool translate, uint8 reply[4]);
unsigned mikasa_keyboard_event (const SIM_KEY_EVENT *event, t_bool translate,
    uint8 bytes[8]);

#endif
