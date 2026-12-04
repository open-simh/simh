#ifndef ALPHA_MIKASA_MOUSE_H
#define ALPHA_MIKASA_MOUSE_H

#include "alpha_defs.h"
#include "sim_video.h"

void mikasa_mouse_reset (void);
unsigned mikasa_mouse_command (uint8 command, uint8 reply[5]);
/* Pass NULL between SDL events to service the stream sample timer. */
unsigned mikasa_mouse_event (const SIM_MOUSE_EVENT *event, uint8 bytes[3]);

#endif
