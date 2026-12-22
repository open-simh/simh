#ifndef ALPHA_MIKASA_EISA_H
#define ALPHA_MIKASA_EISA_H

#include "sim_defs.h"

#define MIKASA_EISA_NVRAM_BYTES 8192

void mikasa_eisa_factory (uint8 *image, t_bool cirrus, t_bool sound);

#endif
