/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Board binding of the i.MX6Q SABRE Lite, platform and timing values (module board_timing;
 * board.h): the platform values board_platform() and the board timing functions of the table check
 * and of gate (A) of the TX core, board_tx_frame_ns() f(x), board_tx_time_ns() T(x),
 * board_tx_var_ns() V and board_rx_time_ns() R(k).
 * Pure: no hardware access, no state, only the values of board_config.h, which says how each was
 * found; any level.
 */
#include <stdint.h>
#include "board.h"
#include "board_config.h"

/* Platform values of the SABRE Lite (board_platform()) and board timing values: board_config.h
 * (provisional until worst-case measurements set them). Network B is not configured (one ENET), so
 * the RX ring total is the ring of network A. */
#define SABRELITE_RING_TOTAL    (SABRELITE_RING_A + SABRELITE_RING_B)

#define SPEED_IDX_10            0u          /* link speed index of 10 Mb/s (NETIF_SPEED_10 bit) */
#define SPEED_IDX_100           1u          /* link speed index of 100 Mb/s (NETIF_SPEED_100 bit) */
#define TX_LEN_MIN              64u         /* frame length range of f(x), bytes */
#define TX_LEN_MAX              1518u

/* Platform characterization of the SABRE Lite: wdog_ms the smallest WDOG1 time-out (0.5 to 128 s
 * in 0.5 s steps) that is 256 ms or more; bsp_id, rx_ring, rx_ring_total and rx_dma_bytes the
 * provisional values of board_config.h. */
/* Implements: LLR-BOARD-027, LLR-BOARD-107 */
const board_platform_t *board_platform(void)
{
    /* designated initializers: one member per line, checked by name */
    static const board_platform_t sabrelite_platform = {
        .wdog_ms = SABRELITE_WDOG_MS,
        .bsp_id = SABRELITE_BSP_ID,
        .rx_ring = { SABRELITE_RING_A, SABRELITE_RING_B },  /* network A, network B */
        .rx_ring_total = SABRELITE_RING_TOTAL,
        .rx_dma_bytes = RX_DMA_BYTES
    };

    return &sabrelite_platform;
}

/* f(x) of the SABRE Lite (board_config.h), the one formula of board_tx_frame_ns() and
 * board_tx_time_ns(): k x + n of the speed; BOARD_NS_NONE outside its range. 800 x 1518 + n fits
 * in 32 bits. */
/* Implements: LLR-BOARD-061, LLR-BOARD-125 */
static uint32_t sabrelite_tx_frame(uint32_t x, uint32_t s)
{
    uint32_t f = BOARD_NS_NONE;

    if ((x >= TX_LEN_MIN) && (x <= TX_LEN_MAX)) {
        if (s == SPEED_IDX_100) {
            f = (SABRELITE_TX_K_100_NS * x) + SABRELITE_TX_N_100_NS;
        } else if (s == SPEED_IDX_10) {
            f = (SABRELITE_TX_K_10_NS * x) + SABRELITE_TX_N_10_NS;
        } else {
            /* 1000 Mb/s or no speed index: BOARD_NS_NONE */
        }
    }
    return f;
}

/* Pure, no hardware access, no state. */
/* Implements: LLR-BOARD-061, LLR-BOARD-125 */
uint32_t board_tx_frame_ns(uint32_t x, uint32_t s)
{
    return sabrelite_tx_frame(x, s);
}

/* T(x) of the SABRE Lite (board_config.h): T(0), or f(x) plus m of the speed. Pure, no hardware
 * access, no state. */
/* Implements: LLR-BOARD-041, LLR-BOARD-112, LLR-BOARD-125 */
uint32_t board_tx_time_ns(uint32_t x, uint32_t s)
{
    const uint32_t f = sabrelite_tx_frame(x, s);
    uint32_t t = BOARD_NS_NONE;

    if (s == SPEED_IDX_100) {
        if (x == 0u) {
            t = SABRELITE_TX_T0_100_NS;
        } else if (f != BOARD_NS_NONE) {
            t = f + SABRELITE_TX_M_100_NS;
        } else {
            /* outside the range: BOARD_NS_NONE */
        }
    } else if (s == SPEED_IDX_10) {
        if (x == 0u) {
            t = SABRELITE_TX_T0_10_NS;
        } else if (f != BOARD_NS_NONE) {
            t = f + SABRELITE_TX_M_10_NS;
        } else {
            /* outside the range: BOARD_NS_NONE */
        }
    } else {
        /* 1000 Mb/s or no speed index: BOARD_NS_NONE */
    }
    return t;
}

/* V of the SABRE Lite (board_config.h): pure, no hardware access, no state. */
/* Implements: LLR-BOARD-042, LLR-BOARD-113 */
uint32_t board_tx_var_ns(uint32_t s)
{
    uint32_t v = BOARD_NS_NONE;

    if (s == SPEED_IDX_100) {
        v = SABRELITE_TX_V_100_NS;
    } else if (s == SPEED_IDX_10) {
        v = SABRELITE_TX_V_10_NS;
    } else {
        /* 1000 Mb/s or no speed index: BOARD_NS_NONE */
    }
    return v;
}

/* R(k) of the SABRE Lite (board_config.h), linear in k and so non-decreasing; k up to
 * rx_ring_total (SABRELITE_RING_TOTAL, the ring of network A); 26234 + 2667 x 64 fits in 32 bits.
 * Pure, no hardware access, no state. */
/* Implements: LLR-BOARD-043, LLR-BOARD-114 */
uint32_t board_rx_time_ns(uint32_t k, uint32_t s)
{
    uint32_t r = BOARD_NS_NONE;

    if (((s == SPEED_IDX_10) || (s == SPEED_IDX_100)) && (k <= SABRELITE_RING_TOTAL)) {
        r = SABRELITE_RX_R0_NS + SABRELITE_CONSOLE_NS + (SABRELITE_RX_RF_NS * k);
    }
    return r;
}
