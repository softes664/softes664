/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host test fakes of board.h services for the TX core tests (see fake_board.h). */
#include <stddef.h>
#include <stdint.h>
#include "board.h"
#include "fake_board.h"

uint32_t fake_ri_reason;
uint32_t fake_ri_count;
uint32_t fake_ri_set_calls;
fake_hook_t fake_ri_set_hook;
uint32_t fake_barrier_calls;
fake_hook_t fake_barrier_hook;

void fake_board_reset(void)
{
    fake_ri_reason = 0u;
    fake_ri_count = 0u;
    fake_ri_set_calls = 0u;
    fake_ri_set_hook = NULL;
    fake_barrier_calls = 0u;
    fake_barrier_hook = NULL;
}

void board_reset_info_set(uint32_t reason, uint32_t count)
{
    fake_hook_t hook = fake_ri_set_hook;

    fake_ri_set_calls++;
    if (hook != NULL) {
        fake_ri_set_hook = NULL;     /* one preemption */
        hook();
    }
    fake_ri_reason = reason;
    fake_ri_count = count;
}

void board_reset_info_get(uint32_t *reason, uint32_t *count)
{
    if ((reason != NULL) && (count != NULL)) {
        *reason = fake_ri_reason;
        *count = fake_ri_count;
    }
}

void board_publish_barrier(void)
{
    fake_hook_t hook = fake_barrier_hook;

    fake_barrier_calls++;
    if (hook != NULL) {
        fake_barrier_hook = NULL;    /* one preemption */
        hook();
    }
}
