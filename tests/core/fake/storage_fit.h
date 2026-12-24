/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host test helper: a fake storage (fake_storage.h) with exactly the elements that the fake decoded
 * tables (fake_config.h) need, so an access past a count of the table is one past an array
 * (AddressSanitizer). Message and body elements as the table check counts them (rule 0x19A),
 * frames by the reference of frames_ref.h. A capacity is 1 at least.
 */
#ifndef TESTS_CORE_STORAGE_FIT_H
#define TESTS_CORE_STORAGE_FIT_H

#include <stdint.h>
#include "fake_config.h"
#include "fake_storage.h"
#include "frames_ref.h"

static inline uint32_t storage_at_least_1(uint32_t n)
{
    return (n == 0u) ? 1u : n;
}

/* Message elements (order ring) and body elements (use ring) of the transmit ports. */
static inline void storage_needs(uint32_t *msgs, uint32_t *bodies)
{
    uint32_t i;

    *msgs = 0u;
    *bodies = 0u;
    for (i = 0u; i < fake_cfg_global.port_count; i++) {
        const es_cfg_port_t *p = &fake_cfg_port[i];
        const es_cfg_vl_t *vl = &fake_cfg_vl[p->vl_index];

        if ((p->dir == (uint8_t)ES_CFG_DIR_TX) && (p->mode == (uint8_t)ES_CFG_MODE_QUEUING)) {
            *msgs += (uint32_t)p->queue_depth + 1u;
            *bodies += (((uint32_t)p->queue_depth + 1u) * frames_ref(p->max_msg, vl->lmax)) +
                       (vl->networks & 1u) + ((vl->networks >> 1) & 1u);
        } else if ((p->dir == (uint8_t)ES_CFG_DIR_TX) &&
                   (p->mode == (uint8_t)ES_CFG_MODE_SAMPLING)) {
            *msgs += 1u;
        } else {
            /* no element */
        }
    }
}

/* New arrays, each of exactly the size the fake tables need, filled with FAKE_STORAGE_FILL. */
static inline void storage_fit(void)
{
    uint32_t msgs;
    uint32_t bodies;

    storage_needs(&msgs, &bodies);
    fake_storage_init(storage_at_least_1(fake_cfg_global.vl_count),
                      storage_at_least_1(fake_cfg_global.port_count),
                      storage_at_least_1(fake_cfg_global.sched_count), storage_at_least_1(msgs),
                      storage_at_least_1(bodies));
}

#endif /* TESTS_CORE_STORAGE_FIT_H */
