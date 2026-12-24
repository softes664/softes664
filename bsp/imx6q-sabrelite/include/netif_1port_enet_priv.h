/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
#ifndef BSP_NETIF_1PORT_ENET_PRIV_H
#define BSP_NETIF_1PORT_ENET_PRIV_H

/*
 * Internal header of the netif binding of sabrelite-1port (module netif_1port_enet, split over
 * netif_1port_enet.c and netif_1port_enet_tx_start.c): the stop mark, the configured networks and
 * the two helpers both files use, with the module prefix. Not included outside these files. Public
 * interface: netif.h. The helpers are static inline, so the image build (-O2) puts them into every
 * caller without a call.
 */
#include <stdint.h>
#include "netif.h"

/* netif_1port_enet_net_check() handles exactly the networks NETIF_A and NETIF_B. */
#if NETIF_COUNT != 2u
#error "netif_1port_enet_priv.h: NETIF_COUNT must be 2 (networks A and B)"
#endif

/* Configured networks of sabrelite-1port: bit 0 (network A) only. */
/* Implements: LLR-NETIF-112 */
#define NETIF_1PORT_ENET_CONFIGURED_NETS    (1u << NETIF_A)

/* Stop mark of network A (LLR-NETIF-118; defined in netif_1port_enet_tx_start.c): 1 from
 * netif_stop() (before enet_stop()) to netif_init() (netif_1port_enet.c). One aligned 32-bit word,
 * written at the thread level, read by the start path at the schedule level. */
extern volatile uint32_t netif_1port_enet_stop_mark;

/* One entry of an ENET to netif status code table of netif_1port_enet_map_lookup(). */
typedef struct {
    int32_t enet_rc;
    int32_t netif_rc;
} netif_1port_enet_rc_map_t;

/* Network check common to the per-network functions: NETIF_RC_OK only for NETIF_A. */
/* Implements: LLR-NETIF-006, LLR-NETIF-007, LLR-NETIF-102 */
static inline int32_t netif_1port_enet_net_check(netif_id_t net)
{
    int32_t rc;

    if (net == NETIF_A) {
        rc = NETIF_RC_OK;
    } else if (net == NETIF_B) {
        rc = NETIF_RC_NOT_CONFIGURED;
    } else {
        rc = NETIF_RC_BAD_NET;          /* net >= NETIF_COUNT */
    }
    return rc;
}

/* Status code of enet_rc in the count rows of map; codes outside the table give other_rc.
 * A table instead of a switch: one short loop, whatever the number of codes. */
/* Implements: LLR-NETIF-103, LLR-NETIF-114 */
static inline int32_t netif_1port_enet_map_lookup(const netif_1port_enet_rc_map_t map[],
                                                  uint32_t count, int32_t enet_rc,
                                                  int32_t other_rc)
{
    int32_t rc = other_rc;
    uint32_t i;

    for (i = 0u; i < count; i++) {
        if (map[i].enet_rc == enet_rc) {
            rc = map[i].netif_rc;
            break;
        }
    }
    return rc;
}

#endif /* BSP_NETIF_1PORT_ENET_PRIV_H */
