#ifndef ALPHA_MIKASA_ETH_H
#define ALPHA_MIKASA_ETH_H 1

#include "sim_ether.h"

void mikasa_eth_update_poll (t_bool receive_enabled);
t_bool mikasa_eth_attached (void);
void alpha_tulip_backend_changed (void);
void alpha_tulip_backend_tick (void);
void mikasa_eth_add_fcs (ETH_PACK *packet);
t_stat mikasa_eth_send (ETH_PACK *packet);
void mikasa_tulip_receive (const ETH_PACK *packet);

#endif
