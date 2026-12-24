/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host test fake of board_storage() (see fake_storage.h). */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "es_storage.h"
#include "fake_storage.h"

#define ARRAYS 17u                       /* pointer members of es_storage_t */

es_storage_t fake_storage;
void (*fake_storage_called)(void);
static void *block[ARRAYS];              /* blocks of the last call (a test may change the members) */
static uint32_t blocks;

static void *array(uint32_t count, size_t bytes)
{
    void *p = malloc((size_t)count * bytes);

    if ((p == NULL) || (blocks >= ARRAYS)) {
        printf("fake_storage: no memory, or more than %u arrays\n", ARRAYS);
        exit(1);
    }
    memset(p, (int)FAKE_STORAGE_FILL, (size_t)count * bytes);
    block[blocks] = p;
    blocks++;
    return p;
}

void fake_storage_init(uint32_t vl_cap, uint32_t port_cap, uint32_t entry_cap, uint32_t msg_cap,
                       uint32_t body_cap)
{
    es_storage_t *s = &fake_storage;

    while (blocks > 0u) {
        blocks--;
        free(block[blocks]);
    }
    s->vl = array(vl_cap, sizeof *s->vl);
    s->vl_work = array(vl_cap, sizeof *s->vl_work);
    s->span = array(vl_cap, sizeof *s->span);
    s->tx_vl = array(vl_cap, sizeof *s->tx_vl);
    s->tx_vl_counts = array(vl_cap, sizeof *s->tx_vl_counts);
    s->layout_vl = array(vl_cap, sizeof *s->layout_vl);
    s->needs = array(vl_cap, sizeof *s->needs);
    s->body_id0 = array(vl_cap, sizeof *s->body_id0);
    s->tx_sub = array(vl_cap * ES_CFG_SUB_VL_MAX, sizeof *s->tx_sub);
    s->port = array(port_cap, sizeof *s->port);
    s->tx_port = array(port_cap, sizeof *s->tx_port);
    s->entry = array(entry_cap, sizeof *s->entry);
    s->vl_sort = array(2u * vl_cap, sizeof *s->vl_sort);
    s->port_sort = array(2u * port_cap, sizeof *s->port_sort);
    s->order_ring = array(msg_cap, sizeof *s->order_ring);
    s->place_ring = array(port_cap, sizeof *s->place_ring);
    s->use_ring = array(body_cap, sizeof *s->use_ring);
    s->vl_cap = vl_cap;
    s->port_cap = port_cap;
    s->entry_cap = entry_cap;
    s->msg_cap = msg_cap;
    s->body_cap = body_cap;
}

const es_storage_t *board_storage(void)
{
    if (fake_storage_called != NULL) {
        fake_storage_called();
    }
    return &fake_storage;
}
