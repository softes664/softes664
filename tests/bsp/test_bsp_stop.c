/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: fatal stop step of the BSP (bsp/imx6q-sabrelite/board/bsp_stop.c, LLR-BSP-088).
 * Fake irq_mask_all(), board_indicate(), wdog_start() and netif_fatal_stop() record each call with
 * its arguments in a call log. The entry count is a static of the code under test (0 after the
 * start-up .bss clear, the host's zero-initialised object here): it cannot be reset between tests,
 * so each build walks one sequence of entries in one test, in order. Build test_bsp_stop: first
 * entry by bsp_fatal_stop() (with the indication), then later entries. Build test_bsp_stop_quiet
 * (-DBSP_STOP_TEST_QUIET_FIRST): first entry by bsp_quiet_stop() (bsp_exit(0), no indication),
 * then a fault on the exit path: the second entry by bsp_fatal_stop() shows the indication. Build
 * test_bsp_stop_quiet_twice (-DBSP_STOP_TEST_QUIET_TWICE): the first two entries by
 * bsp_quiet_stop(), without any indication. A count value no entry writes (corrupted RAM) is
 * verified by review (no host access to the static).
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "unity.h"
#include "board.h"
#include "netif.h"
#include "bsp.h"
#include "irq.h"
#include "wdog.h"

/* ------------------------------------------------------------------ call log */

#define LOG_BYTES 512u

static char call_log[LOG_BYTES];

static void log_text(const char *text)
{
    size_t used = strlen(call_log);
    (void)snprintf(&call_log[used], LOG_BYTES - used, "%s%s", (used == 0u) ? "" : " ", text);
}

/* ------------------------------------------------------------------ fakes */

void irq_mask_all(void)
{
    log_text("irq_mask_all");
}

void board_indicate(board_ind_t state, int32_t code, uint32_t detail)
{
    char text[64];
    (void)snprintf(text, sizeof(text), "board_indicate(%d,%ld,%lu)", (int)state, (long)code,
                   (unsigned long)detail);
    log_text(text);
}

int32_t wdog_start(uint32_t timeout_ms)
{
    char text[32];
    (void)snprintf(text, sizeof(text), "wdog_start(%lu)", (unsigned long)timeout_ms);
    log_text(text);
    return WDOG_RC_OK;
}

void netif_fatal_stop(void)
{
    log_text("netif_fatal_stop");
}

/* ------------------------------------------------------------------ tests */

void setUp(void)
{
    call_log[0] = '\0';
}

void tearDown(void)
{
}

#if defined(BSP_STOP_TEST_QUIET_TWICE)

/* LLR-BSP-088: entries 1 and 2 by bsp_quiet_stop(): entry 2 (count 1) masks and starts WDOG1 0.5 s
 * again, without the indication although no earlier entry showed it; false. Entry 3 by
 * bsp_fatal_stop() (count 2): mask only; false. */
static void test_quiet_twice(void)
{
    TEST_ASSERT_TRUE(bsp_quiet_stop());
    TEST_ASSERT_EQUAL_STRING("irq_mask_all wdog_start(500) netif_fatal_stop", call_log);

    call_log[0] = '\0';
    TEST_ASSERT_FALSE(bsp_quiet_stop());
    TEST_ASSERT_EQUAL_STRING("irq_mask_all wdog_start(500)", call_log);

    call_log[0] = '\0';
    TEST_ASSERT_FALSE(bsp_fatal_stop((int32_t)BSP_RC_EXCEPTION, 4u));
    TEST_ASSERT_EQUAL_STRING("irq_mask_all", call_log);
}

#elif defined(BSP_STOP_TEST_QUIET_FIRST)

/* LLR-BSP-088, LLR-BSP-082: bsp_exit(0) takes the stop step by bsp_quiet_stop(): entry 1 without
 * the indication (mask, WDOG1 0.5 s, network stop; true). A fault on that exit path: entry 2 by
 * bsp_fatal_stop() shows FATAL with its code and detail (no earlier entry showed it), then WDOG1
 * 0.5 s; false. A further entry 2-like call cannot follow (the count is then 2): entry 3 by
 * bsp_fatal_stop() makes no further call, so the indication is shown once. */
static void test_quiet_first_then_fatal(void)
{
    char want[160];

    TEST_ASSERT_TRUE(bsp_quiet_stop());
    TEST_ASSERT_EQUAL_STRING("irq_mask_all wdog_start(500) netif_fatal_stop", call_log);

    call_log[0] = '\0';
    TEST_ASSERT_FALSE(bsp_fatal_stop((int32_t)BSP_RC_EXCEPTION, 1u));
    (void)snprintf(want, sizeof(want), "irq_mask_all board_indicate(%d,238,1) wdog_start(500)",
                   (int)BOARD_IND_FATAL);
    TEST_ASSERT_EQUAL_STRING(want, call_log);

    call_log[0] = '\0';
    TEST_ASSERT_FALSE(bsp_fatal_stop((int32_t)BSP_RC_EXCEPTION, 4u));
    TEST_ASSERT_EQUAL_STRING("irq_mask_all", call_log);
}

#else

/* LLR-BSP-088: entry sequence from the reset, all by bsp_fatal_stop().
 * Entry 1 (count 0): mask first, then FATAL with the caller's code and detail, WDOG1 0.5 s,
 * network stop, in this order; true.
 * Entry 2 (count 1): mask, WDOG1 0.5 s only (the indication was shown by entry 1); false.
 * Entry 3 (count 2): mask only, no hardware access; false.
 * Entries 4 and 5 (count held at 3): mask only; false (no wrap back to a first entry). */
static void test_fatal_stop_entries(void)
{
    char want[160];

    TEST_ASSERT_TRUE(bsp_fatal_stop((int32_t)BSP_RC_EXCEPTION, 4u));
    (void)snprintf(want, sizeof(want), "irq_mask_all board_indicate(%d,238,4) wdog_start(500) "
                   "netif_fatal_stop", (int)BOARD_IND_FATAL);
    TEST_ASSERT_EQUAL_STRING(want, call_log);

    call_log[0] = '\0';
    TEST_ASSERT_FALSE(bsp_fatal_stop((int32_t)BSP_RC_INIT, 7u));
    TEST_ASSERT_EQUAL_STRING("irq_mask_all wdog_start(500)", call_log);

    call_log[0] = '\0';
    TEST_ASSERT_FALSE(bsp_fatal_stop((int32_t)BSP_RC_INIT, 0u));
    TEST_ASSERT_EQUAL_STRING("irq_mask_all", call_log);

    call_log[0] = '\0';
    TEST_ASSERT_FALSE(bsp_quiet_stop());
    TEST_ASSERT_EQUAL_STRING("irq_mask_all", call_log);

    call_log[0] = '\0';
    TEST_ASSERT_FALSE(bsp_fatal_stop((int32_t)BSP_RC_EXCEPTION, 1u));
    TEST_ASSERT_EQUAL_STRING("irq_mask_all", call_log);
}

#endif

int main(void)
{
    UNITY_BEGIN();
#if defined(BSP_STOP_TEST_QUIET_TWICE)
    RUN_TEST(test_quiet_twice);
#elif defined(BSP_STOP_TEST_QUIET_FIRST)
    RUN_TEST(test_quiet_first_then_fatal);
#else
    RUN_TEST(test_fatal_stop_entries);
#endif
    return UNITY_END();
}
