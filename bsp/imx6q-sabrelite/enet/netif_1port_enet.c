/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * netif binding of the hardware configuration sabrelite-1port (configs/sabrelite-1port.mk):
 * NETIF_A is the ENET driver (enet.h), NETIF_B is not configured. Direct calls only: no function
 * pointers, no run-time selection. The ES set of link speeds is 10 and 100 Mb/s (the SABRE Lite
 * BSP does not support 1000 Mb/s, although the ENET MAC and the KSZ9021RN PHY could run it);
 * netif_start() checks its speed against it before the driver call, which gets the speed
 * unchanged. netif_tx_submit() checks the frame length against the netif.h limits before the
 * driver call.
 * Module in part files (netif_1port_enet_priv.h): this file the network functions outside the
 * start path (init, start, stop, fatal stop, link, the queue path, the constants),
 * netif_1port_enet_tx_start.c the start path (TX layout, piece pointers, start and left).
 * netif_stop() sets the stop mark of the start path (one aligned 32-bit store) before enet_stop(),
 * cleared by netif_init(). netif_link() only reads the driver state and the PHY and writes nothing
 * the start path reads. The stop mark is the only network state kept here: whether the network is
 * initialised or ready, and which transmit path it uses, is the driver's state (enet.h).
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "netif.h"
#include "enet.h"
#include "netif_1port_enet_priv.h"

/* The binding's length check (netif.h limits) and the driver's (enet.h) accept the same lengths. */
#if (NETIF_FRAME_MIN_BYTES != ENET_FRAME_MIN_BYTES) \
    || (NETIF_FRAME_MAX_BYTES != ENET_FRAME_MAX_BYTES)
#error "netif_1port_enet.c: NETIF_FRAME_*_BYTES and ENET_FRAME_*_BYTES differ"
#endif

/* The netif speeds of the ES set and the driver's speed values are the same numbers (Mb/s). */
#if (ENET_SPEED_10 != 10u) || (ENET_SPEED_100 != 100u)
#error "netif_1port_enet.c: ENET_SPEED_* are not 10 and 100 Mb/s"
#endif

/* ES set of link speeds of sabrelite-1port: every speed of network A (the only configured one). */
/* Implements: LLR-NETIF-024, LLR-NETIF-105, LLR-NETIF-111 */
#define ES_SPEEDS   (NETIF_SPEED_10 | NETIF_SPEED_100)

/* ENET status code to netif status code (submit, poll, link, start, stop); codes outside the
 * table give other_rc. */
/* Implements: LLR-NETIF-103 */
static int32_t map_rc(int32_t enet_rc, int32_t other_rc)
{
    static const netif_1port_enet_rc_map_t rc_map[] = {
        { ENET_RC_OK,                NETIF_RC_OK           },
        { ENET_RC_RING_FULL,         NETIF_RC_QUEUE_FULL   },
        { ENET_RC_DATA_SYNC_TIMEOUT, NETIF_RC_QUEUE_FULL   },
        { ENET_RC_BAD_LEN,           NETIF_RC_BAD_LEN      },
        { ENET_RC_BAD_ARG,           NETIF_RC_BAD_ARG      },
        { ENET_RC_NOT_READY,         NETIF_RC_NOT_READY    },
        { ENET_RC_SYNC_TIMEOUT,      NETIF_RC_DELAYED      },
        { ENET_RC_BUS_ERROR,         NETIF_RC_HW_ERROR     },
        { ENET_RC_STOP_ABORTED,      NETIF_RC_STOP_ABORTED },
    };
    const uint32_t count = (uint32_t)(sizeof(rc_map) / sizeof(rc_map[0]));

    return netif_1port_enet_map_lookup(rc_map, count, enet_rc, other_rc);
}

/* ENET transmit error flags to netif flags, one to one; other bits dropped. */
/* Implements: LLR-NETIF-104 */
static uint32_t map_errors(uint32_t enet_errors)
{
    uint32_t errors = 0u;

    if ((enet_errors & ENET_TXERR_UNDERRUN) != 0u) {
        errors |= NETIF_TXERR_UNDERRUN;
    }
    if ((enet_errors & ENET_TXERR_LATE_COLLISION) != 0u) {
        errors |= NETIF_TXERR_LATE_COLLISION;
    }
    if ((enet_errors & ENET_TXERR_RETRY_LIMIT) != 0u) {
        errors |= NETIF_TXERR_RETRY_LIMIT;
    }
    if ((enet_errors & ENET_TXERR_BUS_ERROR) != 0u) {
        errors |= NETIF_TXERR_BUS_ERROR;
    }
    return errors;
}

/* Implements: LLR-NETIF-005, LLR-NETIF-021, LLR-NETIF-023, LLR-NETIF-026,
 * LLR-NETIF-101, LLR-NETIF-103, LLR-NETIF-118 */
int32_t netif_init(void)
{
    /* Network A only; network B is not configured. enet_init() sets no link speed (PHY powered
     * down) and leaves the MAC disabled. The stop mark is cleared (LLR-NETIF-118): netif_init()
     * runs only from board_init(), before any schedule level. */
    const int32_t rc = (enet_init() == ENET_RC_OK) ? NETIF_RC_OK : NETIF_RC_INIT_FAILED;

    netif_1port_enet_stop_mark = 0u;
    return rc;
}

/* Checks the network, then the length, then calls the driver, which has its own checks. */
/* Implements: LLR-NETIF-008, LLR-NETIF-009, LLR-NETIF-011, LLR-NETIF-012,
 * LLR-NETIF-018, LLR-NETIF-019, LLR-NETIF-020, LLR-NETIF-022, LLR-NETIF-101, LLR-NETIF-103,
 * LLR-NETIF-107 */
int32_t netif_tx_submit(netif_id_t net, const uint8_t *frame, uint32_t len)
{
    int32_t rc = netif_1port_enet_net_check(net);

    if (rc == NETIF_RC_OK) {
        if ((len < NETIF_FRAME_MIN_BYTES) || (len > NETIF_FRAME_MAX_BYTES)) {
            rc = NETIF_RC_BAD_LEN;      /* driver not called */
        } else {
            rc = map_rc(enet_tx_submit(frame, len), NETIF_RC_HW_ERROR);
        }
    }
    return rc;
}

/* Checks the network, then calls the driver, which checks status NULL, ready, then decodes the
 * bus error. */
/* Implements: LLR-NETIF-013, LLR-NETIF-014, LLR-NETIF-018, LLR-NETIF-019, LLR-NETIF-020,
 * LLR-NETIF-022, LLR-NETIF-023, LLR-NETIF-026, LLR-NETIF-101, LLR-NETIF-103, LLR-NETIF-104 */
int32_t netif_tx_poll(netif_id_t net, netif_tx_status_t *status)
{
    int32_t rc = netif_1port_enet_net_check(net);

    if (rc == NETIF_RC_OK) {
        enet_tx_status_t st = { 0u, 0u, 0u };
        /* NULL status is passed on: the driver answers ENET_RC_BAD_ARG. */
        const int32_t enet_rc = enet_tx_poll((status != NULL) ? &st : NULL);

        if ((status != NULL) && ((enet_rc == ENET_RC_OK) || (enet_rc == ENET_RC_BUS_ERROR))) {
            status->completed = st.completed;
            status->pending = st.pending;
            status->errors = map_errors(st.errors);
        }
        rc = map_rc(enet_rc, NETIF_RC_HW_ERROR);
    }
    return rc;
}

/* Checks the network, then calls the driver, which checks up NULL and ready, then reads the
 * PHY. */
/* Implements: LLR-NETIF-015, LLR-NETIF-016, LLR-NETIF-018, LLR-NETIF-019, LLR-NETIF-022,
 * LLR-NETIF-101, LLR-NETIF-103 */
int32_t netif_link(netif_id_t net, bool *up)
{
    int32_t rc = netif_1port_enet_net_check(net);

    if (rc == NETIF_RC_OK) {
        rc = map_rc(enet_link(up), NETIF_RC_LINK_READ_FAILED);
        if ((rc == NETIF_RC_LINK_READ_FAILED) && (up != NULL)) {
            *up = false;
        }
    }
    return rc;
}

/* NETIF_SPEED_* bit of a link speed of the driver in Mb/s, 0 for any other value (also 1000). */
/* Implements: LLR-NETIF-022, LLR-NETIF-024 */
static uint32_t speed_set_bit(uint32_t mbps)
{
    uint32_t bit = 0u;

    if (mbps == ENET_SPEED_10) {
        bit = NETIF_SPEED_10;
    } else if (mbps == ENET_SPEED_100) {
        bit = NETIF_SPEED_100;
    } else {
        /* not a link speed of the driver: no bit */
    }
    return bit;
}

/* Checks in this sequence: network, speed in the ES set (no driver call), then the driver's
 * startable state (enet_start() returns ENET_RC_NOT_READY when the network is not initialised or
 * already started) and its speed set-up (ENET_RC_MDIO_TIMEOUT: NETIF_RC_HW_ERROR,
 * LLR-NETIF-103). */
/* Implements: LLR-NETIF-022, LLR-NETIF-023, LLR-NETIF-024, LLR-NETIF-101, LLR-NETIF-103,
 * LLR-NETIF-105 */
int32_t netif_start(netif_id_t net, uint32_t mbps)
{
    int32_t rc = netif_1port_enet_net_check(net);

    if (rc == NETIF_RC_OK) {
        if ((speed_set_bit(mbps) & ES_SPEEDS) == 0u) {
            rc = NETIF_RC_BAD_ARG;      /* driver not called, network state unchanged */
        } else {
            rc = map_rc(enet_start(mbps), NETIF_RC_HW_ERROR);
        }
    }
    return rc;
}

/* Checks the network only; the driver stops in any state (an initialised, not
 * started network too: nothing to discard, not startable afterwards). */
/* Implements: LLR-NETIF-017, LLR-NETIF-022, LLR-NETIF-023, LLR-NETIF-026, LLR-NETIF-047,
 * LLR-NETIF-101, LLR-NETIF-103, LLR-NETIF-118 */
int32_t netif_stop(netif_id_t net)
{
    int32_t rc = netif_1port_enet_net_check(net);

    if (rc == NETIF_RC_OK) {
        netif_1port_enet_stop_mark = 1u;    /* before the driver stop: the start path keeps off */
        rc = map_rc(enet_stop(NULL), NETIF_RC_HW_ERROR);    /* count not part of the netif API */
    }
    return rc;
}

/* Network A only (network B is not configured). No network check and no result: the driver stop
 * does not wait and changes no driver state (enet.h). */
/* Implements: LLR-NETIF-027, LLR-NETIF-109 */
void netif_fatal_stop(void)
{
    enet_fatal_stop();
}

/* Constant of the hardware configuration: no driver call, no state. */
/* Implements: LLR-NETIF-030, LLR-NETIF-111 */
uint32_t netif_supported_speeds(void)
{
    return ES_SPEEDS;
}

/* Constant of the hardware configuration (network A only): no driver call, no state. */
/* Implements: LLR-NETIF-031, LLR-NETIF-112 */
uint32_t netif_configured(void)
{
    return NETIF_1PORT_ENET_CONFIGURED_NETS;
}
