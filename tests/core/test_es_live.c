/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: liveness check and watchdog kick in the RX service (core/es_live.c), with the
 * fake decoded tables of tests/core/fake/fake_config.c and link-time fakes in this file of
 * board_time_now(), board_wdog_kick(), es_main_stamp() and es_accident (latch reads, stop at the
 * RX level). The latch fake returns a scripted value per read, so a test sets the latch between
 * the first and the second read (a schedule-level accident stop preempting es_rx_service()).
 * 3000 ticks per ms: P = 384000 ticks.
 */
#include <stdbool.h>
#include <stdint.h>
#include "unity.h"
#include "board.h"
#include "es_accident.h"
#include "es_config.h"
#include "es_live.h"
#include "es_main.h"
#include "fake_config.h"

#define P_TICKS  384000u
#define READS    4u

static uint32_t fake_now;
static uint32_t fake_stamp;
static uint32_t kicks;
static uint32_t stops;
static uint32_t stop_reason;
static bool latch_seq[READS];            /* value of the n-th latch read of a call */
static uint32_t latch_reads;
static uint32_t kick_at_read;            /* latch reads before the kick */

uint32_t board_time_now(void)
{
    return fake_now;
}

void board_wdog_kick(void)
{
    kicks++;
    kick_at_read = latch_reads;
}

uint32_t es_main_stamp(void)
{
    return fake_stamp;
}

bool es_accident_latched(void)
{
    const bool v = (latch_reads < READS) ? latch_seq[latch_reads] : latch_seq[READS - 1u];

    latch_reads++;
    return v;
}

void es_accident_stop_rx(uint32_t reason)
{
    stops++;
    stop_reason = reason;
}

static void latch_all(bool v)
{
    uint32_t i;

    for (i = 0u; i < READS; i++) {
        latch_seq[i] = v;
    }
}

void setUp(void)
{
    fake_config_reset();
    fake_now = 1000000u;
    fake_stamp = 1000000u;
    kicks = 0u;
    stops = 0u;
    stop_reason = 0u;
    latch_reads = 0u;
    kick_at_read = 0u;
    latch_all(false);
}

void tearDown(void)
{
}

/* LLR-TX-051: a stamp not older than P: kick, directly after a second latch read. */
static void test_fresh_stamp_kicks(void)
{
    fake_now = fake_stamp + P_TICKS;
    es_rx_service();
    TEST_ASSERT_EQUAL_UINT32(1u, kicks);
    TEST_ASSERT_EQUAL_UINT32(0u, stops);
    TEST_ASSERT_EQUAL_UINT32(2u, latch_reads);
    TEST_ASSERT_EQUAL_UINT32(2u, kick_at_read);
}

/* LLR-TX-051: a stamp older than P: accident stop with ES_ACCIDENT_REASON_STEP, no kick. */
static void test_stale_stamp_stops(void)
{
    fake_now = fake_stamp + P_TICKS + 1u;
    es_rx_service();
    TEST_ASSERT_EQUAL_UINT32(0u, kicks);
    TEST_ASSERT_EQUAL_UINT32(1u, stops);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_STEP, stop_reason);
}

/* LLR-TX-051: the age is taken modulo 2^32 across the counter wrap. */
static void test_stamp_across_wrap(void)
{
    fake_stamp = 0xFFFFFF00u;
    fake_now = 0x100u;
    es_rx_service();
    TEST_ASSERT_EQUAL_UINT32(1u, kicks);
    fake_now = fake_stamp + P_TICKS + 1u;
    es_rx_service();
    TEST_ASSERT_EQUAL_UINT32(1u, kicks);
    TEST_ASSERT_EQUAL_UINT32(1u, stops);
}

/* LLR-TX-051: a stamp newer than the counter (age negative as a signed tick difference, here
 * 2^32 - 1) is not older than P: kick, no stop. */
static void test_stamp_newer_than_counter_kicks(void)
{
    fake_stamp = fake_now + 1u;
    es_rx_service();
    TEST_ASSERT_EQUAL_UINT32(1u, kicks);
    TEST_ASSERT_EQUAL_UINT32(0u, stops);
}

/* LLR-TX-051: an age of exactly 2^31 ticks is negative as a signed tick difference: kick, no
 * stop (2^31 - 1 above P is stale, test_stale_stamp_stops covers the positive side). */
static void test_age_half_range_kicks(void)
{
    fake_now = fake_stamp + 0x80000000u;
    es_rx_service();
    TEST_ASSERT_EQUAL_UINT32(1u, kicks);
    TEST_ASSERT_EQUAL_UINT32(0u, stops);
    latch_reads = 0u;
    fake_now = fake_stamp + 0x7FFFFFFFu;
    es_rx_service();
    TEST_ASSERT_EQUAL_UINT32(1u, kicks);
    TEST_ASSERT_EQUAL_UINT32(1u, stops);
}

/* LLR-TX-051: latched before the call: nothing (no check, no kick, no stop). */
static void test_latched_nothing(void)
{
    latch_all(true);
    fake_now = fake_stamp + P_TICKS + 1u;
    es_rx_service();
    TEST_ASSERT_EQUAL_UINT32(0u, kicks);
    TEST_ASSERT_EQUAL_UINT32(0u, stops);
    TEST_ASSERT_EQUAL_UINT32(1u, latch_reads);
}

/* LLR-TX-050, LLR-TX-051: an accident stop latched by the schedule level between the check and the
 * kick (preemption after the first latch read): the second read sees it, no kick. */
static void test_preempted_before_second_read(void)
{
    latch_seq[0] = false;
    latch_seq[1] = true;
    es_rx_service();
    TEST_ASSERT_EQUAL_UINT32(0u, kicks);
    TEST_ASSERT_EQUAL_UINT32(0u, stops);
}

/* LLR-TX-050, LLR-TX-051: a latch after the second read (inside the kick call) lets this one kick
 * complete (HLR-TX-051); the next run kicks no more. */
static void test_preempted_in_kick(void)
{
    es_rx_service();                     /* second read false: kick */
    TEST_ASSERT_EQUAL_UINT32(1u, kicks);
    latch_all(true);                     /* latched from then on */
    latch_reads = 0u;
    es_rx_service();
    TEST_ASSERT_EQUAL_UINT32(1u, kicks);
}

/* Without a checked table nothing is done. */
static void test_no_table(void)
{
    fake_cfg_valid = false;
    es_rx_service();
    TEST_ASSERT_EQUAL_UINT32(0u, kicks);
    TEST_ASSERT_EQUAL_UINT32(0u, stops);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_fresh_stamp_kicks);
    RUN_TEST(test_stale_stamp_stops);
    RUN_TEST(test_stamp_across_wrap);
    RUN_TEST(test_stamp_newer_than_counter_kicks);
    RUN_TEST(test_age_half_range_kicks);
    RUN_TEST(test_latched_nothing);
    RUN_TEST(test_preempted_before_second_read);
    RUN_TEST(test_preempted_in_kick);
    RUN_TEST(test_no_table);
    return UNITY_END();
}
