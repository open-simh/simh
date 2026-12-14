/* Host Ethernet attachment for the Alpha Tulip devices. */

#include "alpha_defs.h"
#include "alpha_mikasa_eth.h"

#define MIKASA_ETH_POLL_US 1000
#define MIKASA_ETH_POLL_LIMIT 32
#define MIKASA_ETH_DBG_BACKEND 1u

static t_stat mikasa_eth_service (UNIT *uptr);
static t_stat mikasa_eth_attach (UNIT *uptr, CONST char *cptr);
static t_stat mikasa_eth_detach (UNIT *uptr);

static ETH_DEV mikasa_eth_backend;
static t_bool mikasa_eth_receive_enabled = FALSE;

static UNIT mikasa_eth_unit = {
    UDATA (&mikasa_eth_service, UNIT_ATTABLE | UNIT_IDLE, 0)
    };

static DEBTAB mikasa_eth_debug[] = {
    { "BACKEND", MIKASA_ETH_DBG_BACKEND, "Host network traffic" },
    { NULL }
    };

DEVICE mikasa_eth_dev = {
    "TULIP", &mikasa_eth_unit, NULL, NULL, 1, 10, 31, 1, 16, 8,
    NULL, NULL, NULL, NULL, &mikasa_eth_attach, &mikasa_eth_detach,
    NULL, DEV_DEBUG, 0, mikasa_eth_debug,
    NULL, NULL, NULL, &eth_attach_help
    };

void mikasa_eth_update_poll (t_bool receive_enabled)
{
    mikasa_eth_receive_enabled = receive_enabled;
    if ((mikasa_eth_unit.flags & UNIT_ATT) &&
        !sim_is_active (&mikasa_eth_unit))
        sim_activate_after (&mikasa_eth_unit, MIKASA_ETH_POLL_US);
}

t_bool mikasa_eth_attached (void)
{
    return (mikasa_eth_unit.flags & UNIT_ATT) != 0;
}

void mikasa_eth_add_fcs (ETH_PACK *packet)
{
    uint32 crc = eth_crc32 (0, packet->msg, packet->len);
    unsigned int i;

    for (i = 0; i < ETH_CRC_SIZE; i++)
        packet->msg[packet->len + i] = (uint8) (crc >> (i * 8));
    packet->crc_len = packet->len + ETH_CRC_SIZE;
}

t_stat mikasa_eth_send (ETH_PACK *packet)
{
    if (!(mikasa_eth_unit.flags & UNIT_ATT))
        return SCPE_UNATT;
    return eth_write (&mikasa_eth_backend, packet, NULL);
}

static t_stat mikasa_eth_service (UNIT *uptr)
{
    unsigned int i;
    ETH_PACK packet;

    if (!(uptr->flags & UNIT_ATT))
        return SCPE_OK;
    alpha_tulip_backend_tick ();
    memset (&packet, 0, sizeof (packet));
    for (i = 0; i < MIKASA_ETH_POLL_LIMIT; i++) {
        if (eth_read (&mikasa_eth_backend, &packet, NULL) <= 0)
            break;
        if (mikasa_eth_receive_enabled && packet.len <= ETH_MAX_PACKET) {
            mikasa_eth_add_fcs (&packet);
            mikasa_tulip_receive (&packet);
        }
    }
    mikasa_eth_update_poll (mikasa_eth_receive_enabled);
    return SCPE_OK;
}

static t_stat mikasa_eth_attach (UNIT *uptr, CONST char *cptr)
{
    char *filename;
    t_stat status;

    if ((cptr == NULL) || (*cptr == '\0'))
        return SCPE_ARG;
    if (uptr->flags & UNIT_ATT) {
        status = mikasa_eth_detach (uptr);
        if (status != SCPE_OK)
            return status;
    }
    filename = (char *) malloc (strlen (cptr) + 1);
    if (filename == NULL)
        return SCPE_MEM;
    strcpy (filename, cptr);
    status = eth_open (&mikasa_eth_backend, cptr, &mikasa_eth_dev,
        MIKASA_ETH_DBG_BACKEND);
    if (status != SCPE_OK) {
        free (filename);
        return status;
    }
    /* CSR6 and the guest setup packet define the actual frame filter. */
    status = eth_filter (&mikasa_eth_backend, 0, NULL, FALSE, TRUE);
    if (status != SCPE_OK) {
        eth_close (&mikasa_eth_backend);
        free (filename);
        return status;
    }
    uptr->filename = filename;
    uptr->flags |= UNIT_ATT;
    alpha_tulip_backend_changed ();
    mikasa_eth_update_poll (mikasa_eth_receive_enabled);
    return SCPE_OK;
}

static t_stat mikasa_eth_detach (UNIT *uptr)
{
    t_stat status;

    if (!(uptr->flags & UNIT_ATT))
        return SCPE_OK;
    sim_cancel (uptr);
    status = eth_close (&mikasa_eth_backend);
    free (uptr->filename);
    uptr->filename = NULL;
    uptr->flags &= ~UNIT_ATT;
    alpha_tulip_backend_changed ();
    return status;
}
