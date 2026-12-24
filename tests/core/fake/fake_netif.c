/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host test fake of the netif piece pointers for the TX core tests (see fake_netif.h). */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "netif.h"
#include "fake_netif.h"

uint8_t fake_pool[FAKE_NETIF_VLS][FAKE_NETIF_BODIES][FAKE_NETIF_BODY_BYTES];
uint32_t fake_netif_body_limit = FAKE_NETIF_BODIES;
void (*fake_netif_body_hook)(void);
uint32_t fake_netif_body_skip;

void fake_netif_reset(void)
{
    memset(fake_pool, FAKE_NETIF_FILL, sizeof fake_pool);
    fake_netif_body_limit = FAKE_NETIF_BODIES;
    fake_netif_body_hook = NULL;
    fake_netif_body_skip = 0u;
}

uint8_t *netif_tx_body(uint32_t vl, uint32_t body)
{
    void (*hook)(void) = fake_netif_body_hook;

    if (hook != NULL) {
        if (fake_netif_body_skip > 0u) {
            fake_netif_body_skip--;
        } else {
            fake_netif_body_hook = NULL;     /* one preemption */
            hook();
        }
    }
    return ((vl < FAKE_NETIF_VLS) && (body < fake_netif_body_limit) &&
            (body < FAKE_NETIF_BODIES)) ? fake_pool[vl][body] : NULL;
}
