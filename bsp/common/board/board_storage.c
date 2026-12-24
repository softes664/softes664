/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Storage of core/, common to every board (es_storage.h board_storage()): the arrays of the decoded
 * configuration table and of the transmit state, as static objects of this file, and the constant
 * descriptor with their addresses and capacities. Nothing else of the board uses them.
 *
 * Capacities: the five CORE_*_CAP values of the board configuration header board_config.h of the
 * board (VLs, ports, schedule entries, message elements of the order ring and body elements of the
 * use ring), checked here against the index ranges of es_storage.h.
 *
 * Placement: the linker script of the board puts the zero-initialised data of this file, and
 * nothing else, into its region for the storage of core/ (CPU only, no DMA), and the startup code
 * clears it before main(). This file must hold no initialised writable object. An image that does
 * not call board_storage() holds none of the arrays.
 */
#include <stdbool.h>
#include <stdint.h>
#include "board_config.h"
#include "es_storage.h"
#include "netif.h"

/* Ranges of es_storage.h: index fields of 16 bits, 0xFFFF is "no VL". */
/* Implements: LLR-BOARD-127 */
#if (CORE_VL_CAP < 1u) || (CORE_VL_CAP > 65534u)
#error "board_storage.c: CORE_VL_CAP out of range 1..65534"
#endif
#if (CORE_PORT_CAP < 1u) || (CORE_PORT_CAP > 65535u)
#error "board_storage.c: CORE_PORT_CAP out of range 1..65535"
#endif
#if (CORE_ENTRY_CAP < 1u) || (CORE_ENTRY_CAP > 65535u)
#error "board_storage.c: CORE_ENTRY_CAP out of range 1..65535"
#endif
#if (CORE_MSG_CAP < 1u) || (CORE_MSG_CAP > 65535u)
#error "board_storage.c: CORE_MSG_CAP out of range 1..65535"
#endif
#if (CORE_BODY_CAP < 1u) || (CORE_BODY_CAP > 65535u)
#error "board_storage.c: CORE_BODY_CAP out of range 1..65535"
#endif

/* Implements: LLR-BOARD-064 */
const es_storage_t *board_storage(void)
{
    /* block scope: only the descriptor below names the arrays (MISRA 8.9) */
    static es_cfg_vl_t vl[CORE_VL_CAP];
    static es_cfg_vl_work_t vl_work[CORE_VL_CAP];
    static uint32_t span[CORE_VL_CAP];
    static es_tx_vl_state_t tx_vl[CORE_VL_CAP];
    static volatile es_tx_vl_counts_t tx_vl_counts[CORE_VL_CAP];
    static uint16_t layout_vl[CORE_VL_CAP];
    static netif_tx_vl_need_t needs[CORE_VL_CAP];
    static uint32_t body_id0[CORE_VL_CAP];
    static es_txport_sub_t tx_sub[CORE_VL_CAP * ES_CFG_SUB_VL_MAX];
    static es_cfg_port_t port[CORE_PORT_CAP];
    static es_txport_port_t tx_port[CORE_PORT_CAP];
    static es_cfg_entry_t entry[CORE_ENTRY_CAP];
    static uint16_t vl_sort[2u * CORE_VL_CAP];
    static uint16_t port_sort[2u * CORE_PORT_CAP];
    static volatile uint16_t order_ring[CORE_MSG_CAP];
    static uint16_t place_ring[CORE_PORT_CAP];
    static volatile uint16_t use_ring[CORE_BODY_CAP];
    /* designated initializers: one member per line, checked by name */
    static const es_storage_t storage = {
        .vl           = vl,
        .vl_work      = vl_work,
        .span         = span,
        .tx_vl        = tx_vl,
        .tx_vl_counts = tx_vl_counts,
        .layout_vl    = layout_vl,
        .needs        = needs,
        .body_id0     = body_id0,
        .tx_sub       = tx_sub,
        .port         = port,
        .tx_port      = tx_port,
        .entry        = entry,
        .vl_sort      = vl_sort,
        .port_sort    = port_sort,
        .order_ring   = order_ring,
        .place_ring   = place_ring,
        .use_ring     = use_ring,
        .vl_cap       = CORE_VL_CAP,
        .port_cap     = CORE_PORT_CAP,
        .entry_cap    = CORE_ENTRY_CAP,
        .msg_cap      = CORE_MSG_CAP,
        .body_cap     = CORE_BODY_CAP,
    };

    return &storage;
}
