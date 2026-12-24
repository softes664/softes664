/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
#ifndef BSP_BOARD_CONFIG_H
#define BSP_BOARD_CONFIG_H

/*
 * Board configuration of the SABRE Lite: the one place to change a SABRE Lite build parameter.
 * mmu.h, the board binding, the storage of core/, the ENET driver and, through the Makefile, the
 * linker script take the values from here. Values marked provisional are to be set again with the
 * receive driver, not implemented yet, and with worst-case measurements. The configs/ files hold no
 * parameter. The Makefile reads RX_DMA_BYTES, TX_POOL_BYTES, CORE_MEM_BYTES, CORE_VL_CAP,
 * CORE_PORT_CAP and CORE_ENTRY_CAP with sed: keep the form '#define NAME 0x...u' of these.
 */

/* Memory: size of the RX DMA region below the DMA region (a multiple of 1 MB; provisional 1 MB), of
 * the TX pool in the DMA region (a multiple of 16; provisional 768 KB) and of the region above the
 * configuration region that holds the storage of core/ (a multiple of 1 MB; 4 MB, our own choice).
 * Checked in mmu.h; a storage larger than its region stops the link. */
/* Implements: LLR-BSP-233 */
#define RX_DMA_BYTES  0x00100000u
#define TX_POOL_BYTES  0x000C0000u
#define CORE_MEM_BYTES  0x00400000u

/* ENET start path: every piece offset in the TX pool a multiple of ENET_PIECE_ALIGN_BYTES (found on
 * the board: the ENET DMA garbles pieces at other offsets). ENET_BODY_SLOT_MIN_BYTES: pool bytes of
 * the smallest body piece, NETIF_BODY_MIN_BYTES (45) rounded up to a multiple of it (checked in
 * netif_1port_enet_tx_start.c, which places the bodies so). */
/* Implements: LLR-BSP-233 */
#define ENET_PIECE_ALIGN_BYTES  16u
#define ENET_BODY_SLOT_MIN_BYTES  48u

/* Capacities of the storage of core/ (board_storage.c): VLs (4096, at most 65534), ports (4096) and
 * schedule entries (16384, both at most 65535) of the largest configuration table; our own choice,
 * raised here when a table needs more. Message elements (order ring) and body elements
 * (use ring): as many as body pieces of the smallest slot fit the TX pool, 786432 / 48 = 16384. The
 * pool then holds fewer bodies than that beside the header and sequence number pieces, and a
 * queuing port has at least one body per message and a spare one, a sampling port three bodies and
 * one message element: a table whose frames the pool can hold never needs more elements. Checked in
 * board_storage.c. */
/* Implements: LLR-BSP-233, LLR-BOARD-126 */
#define CORE_VL_CAP  0x00001000u
#define CORE_PORT_CAP  0x00001000u
#define CORE_ENTRY_CAP  0x00004000u
#define CORE_BODY_CAP  (TX_POOL_BYTES / ENET_BODY_SLOT_MIN_BYTES)
#define CORE_MSG_CAP  (CORE_BODY_CAP)

/* Console buffer (console.h), bytes, a power of two: the start-up text is below 1 KB. Cap of one
 * drain, bytes: the smaller of the UART FIFO size (32) and the bytes the line sends in the largest
 * RX gap of the tables (86.8 us each; 5.253 ms: 61). RX gaps up to 32 x 86.8 us = 2.78 ms keep the
 * line rate, longer ones make the console slower. Checked in bsp/common/console/console.c. */
/* Implements: LLR-BSP-233, LLR-CON-101 */
#define CONSOLE_BUF_BYTES  4096u
#define CONSOLE_DRAIN_MAX_BYTES  32u

/* Platform values (board_platform()): BSP ID (provisional: an unassigned prototype ID), RX ring of
 * network A in frames (provisional: the ring of the receive measurements), network B not configured
 * (0), WDOG1 time-out in ms (the smallest WDOG1 time-out of at least 256 ms). */
#define SABRELITE_BSP_ID        0x00000001u
#define SABRELITE_RING_A        64u
#define SABRELITE_RING_B        0u
#define SABRELITE_WDOG_MS       500u

/* Board timing values in ns (board_tx_time_ns(), board_tx_frame_ns(), board_tx_var_ns(),
 * board_rx_time_ns()), link speeds 10 and 100 Mb/s only; T(0), m, V and R(k) are provisional until
 * worst-case measurements with the schedule handler and a complete RX service of core/ set them, on
 * the heaviest schedules and with the largest load (m has the value measured without RX load):
 * - T(0): worst-case time of a prototype of the schedule handler, measured with reception.
 * - T(x), x = 64..1518: f(x) + m, f(x) alone by board_tx_frame_ns(). Both measured on the board.
 *   f(x) = k x + n: k the wire time per byte, n from the largest release time of 26 lengths (caches
 *   emptied and warm, with and without a link) plus 1.0 us. m: the largest part of the distance
 *   between two starts that the variation of the handler used, 10.667 us, plus 1.0 us, rounded up
 *   so that T(64) is a whole number of us in counter ticks (29 and 92 us).
 * - V: path variation from the start command to the TX time stamp of the MAC, measured with the
 *   prototype handler over all frame lengths, cache states and loads.
 * - R(k) = R_0 + R_C + R_F x k: the measured line of a prototype RX service rounded up to ns, both
 *   speeds, and R_C (SABRELITE_CONSOLE_NS), the longest console drain (CONSOLE_DRAIN_MAX_BYTES)
 *   plus 1.0 us. */
#define SABRELITE_TX_T0_100_NS  19000u
#define SABRELITE_TX_T0_10_NS   18667u
#define SABRELITE_TX_K_100_NS   80u         /* k, ns per byte */
#define SABRELITE_TX_K_10_NS    800u
#define SABRELITE_TX_N_100_NS   11700u      /* n */
#define SABRELITE_TX_N_10_NS    28400u
#define SABRELITE_TX_M_100_NS   12000u
#define SABRELITE_TX_M_10_NS    12400u
#define SABRELITE_TX_V_100_NS   1775u
#define SABRELITE_TX_V_10_NS    2295u
#define SABRELITE_RX_R0_NS      3334u
#define SABRELITE_CONSOLE_NS    22900u
#define SABRELITE_RX_RF_NS      2667u

#endif /* BSP_BOARD_CONFIG_H */
