#ifndef ALPHA_MIKASA_ETH_H
#define ALPHA_MIKASA_ETH_H 1

#include "sim_ether.h"

void mikasa_eth_update_poll (t_bool receive_enabled);
void mikasa_eth_add_fcs (ETH_PACK *packet);
t_stat mikasa_eth_send (ETH_PACK *packet);
void mikasa_tulip_receive (const ETH_PACK *packet);

#endif
