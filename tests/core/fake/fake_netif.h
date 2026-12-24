/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host test fake of the netif piece pointers used by the TX core (netif.h netif_tx_body()): body
 * piece b of layout VL v is fake_pool[v][b] (FAKE_NETIF_BODY_BYTES bytes) for v below
 * FAKE_NETIF_VLS and b below fake_netif_body_limit (FAKE_NETIF_BODIES after fake_netif_reset(); a
 * test lowers it to play a layout without that piece), NULL otherwise. fake_netif_reset() fills
 * the pool with FAKE_NETIF_FILL so that every byte core/ writes is seen. A hook (test code only)
 * set in fake_netif_body_hook runs once, inside the netif_tx_body() call after
 * fake_netif_body_skip others, as a preemption at that point.
 */
#ifndef TESTS_CORE_FAKE_NETIF_H
#define TESTS_CORE_FAKE_NETIF_H

#include <stdint.h>

#define FAKE_NETIF_VLS         4u
#define FAKE_NETIF_BODIES      708u      /* the largest VL of the fixtures of test_es_txport */
#define FAKE_NETIF_BODY_BYTES  1504u
#define FAKE_NETIF_FILL        0xEEu

extern uint8_t fake_pool[FAKE_NETIF_VLS][FAKE_NETIF_BODIES][FAKE_NETIF_BODY_BYTES];
extern uint32_t fake_netif_body_limit;
extern void (*fake_netif_body_hook)(void);
extern uint32_t fake_netif_body_skip;

void fake_netif_reset(void);

#endif /* TESTS_CORE_FAKE_NETIF_H */
