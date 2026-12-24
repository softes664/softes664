/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host test fakes of the board services used by the TX core modules (board.h): kept reset
 * information and the publication barrier. Link-time symbols; each test resets them with
 * fake_board_reset() in its setUp(). A hook (test code only) lets a test run code of another level
 * inside a call, as a preemption at that point.
 */
#ifndef TESTS_CORE_FAKE_BOARD_H
#define TESTS_CORE_FAKE_BOARD_H

#include <stdint.h>

typedef void (*fake_hook_t)(void);

/* board_reset_info_get() returns these; board_reset_info_set() stores into them. */
extern uint32_t fake_ri_reason;
extern uint32_t fake_ri_count;
extern uint32_t fake_ri_set_calls;
/* Run inside board_reset_info_set(), before the values are stored (NULL: none). */
extern fake_hook_t fake_ri_set_hook;

/* board_publish_barrier() calls and the hook run inside it (NULL: none). */
extern uint32_t fake_barrier_calls;
extern fake_hook_t fake_barrier_hook;

void fake_board_reset(void);

#endif /* TESTS_CORE_FAKE_BOARD_H */
