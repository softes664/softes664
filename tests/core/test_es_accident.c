/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: accident stop and accident count (core/es_accident.c), with the fake kept reset
 * information of tests/core/fake/fake_board.c and the fake decoded tables of
 * tests/core/fake/fake_config.c. A hook inside the fake board_reset_info_set() plays a
 * schedule-level stop that preempts an RX-level stop at that point.
 */
#include <stdbool.h>
#include <stdint.h>
#include "unity.h"
#include "es_accident.h"
#include "es_config.h"
#include "fake_board.h"
#include "fake_config.h"

#if (FAKE_CFG_VLS < 3u)
#error "test_es_accident needs FAKE_CFG_VLS of at least 3"
#endif

static bool latched_at_set;              /* es_accident_latched() seen inside the last set call */

static void probe_latch(void)
{
    latched_at_set = es_accident_latched();
}

static void preempt_sched_late(void)
{
    es_accident_stop_sched((uint32_t)ES_ACCIDENT_REASON_LATE);
}

/* VL i of the fake table: direction and networks bits. */
static void vl(uint32_t i, uint8_t dir, uint8_t networks)
{
    fake_cfg_vl[i].dir = dir;
    fake_cfg_vl[i].networks = networks;
    fake_cfg_vl[i].lmax = 200u;
    fake_cfg_vl[i].bag_ms = 1u;
    fake_cfg_vl[i].sub_vl_count = 1u;
    if (fake_cfg_global.vl_count <= i) {
        fake_cfg_global.vl_count = i + 1u;
    }
}

void setUp(void)
{
    fake_board_reset();
    fake_config_reset();
    latched_at_set = false;
    vl(0u, (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_NET_A);
    es_accident_init();
    (void)es_accident_start(5u, NULL);
    fake_ri_set_calls = 0u;
}

void tearDown(void)
{
}

/* LLR-TX-058: the kept reason values. */
static void test_reason_values(void)
{
    TEST_ASSERT_EQUAL_INT(0, ES_ACCIDENT_REASON_NONE);
    TEST_ASSERT_EQUAL_INT(1, ES_ACCIDENT_REASON_RUN);
    TEST_ASSERT_EQUAL_INT(2, ES_ACCIDENT_REASON_LATE);
    TEST_ASSERT_EQUAL_INT(3, ES_ACCIDENT_REASON_STEP);
    TEST_ASSERT_EQUAL_INT(4, ES_ACCIDENT_REASON_NETS);
}

/* LLR-TX-059: power-on (0, 0): count 0, RUN and 0 written below the limit; reason 0 returned. */
static void test_start_power_on(void)
{
    uint32_t r = 99u;

    fake_ri_reason = 0u;
    fake_ri_count = 0u;
    TEST_ASSERT_EQUAL_UINT32(0u, es_accident_start(3u, &r));
    TEST_ASSERT_EQUAL_UINT32(0u, r);
    TEST_ASSERT_EQUAL_UINT32(1u, fake_ri_set_calls);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_RUN, fake_ri_reason);
    TEST_ASSERT_EQUAL_UINT32(0u, fake_ri_count);
}

/* LLR-TX-059: reason NONE with a count kept: count 0 all the same. */
static void test_start_none_ignores_count(void)
{
    fake_ri_reason = (uint32_t)ES_ACCIDENT_REASON_NONE;
    fake_ri_count = 7u;
    TEST_ASSERT_EQUAL_UINT32(0u, es_accident_start(3u, NULL));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_ri_count);
}

/* LLR-TX-059: any other reason: count c + 1, written back with RUN below the limit. */
static void test_start_counts_reset(void)
{
    uint32_t r = 0u;

    fake_ri_reason = (uint32_t)ES_ACCIDENT_REASON_LATE;
    fake_ri_count = 1u;
    TEST_ASSERT_EQUAL_UINT32(2u, es_accident_start(3u, &r));
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_LATE, r);
    TEST_ASSERT_EQUAL_UINT32(1u, fake_ri_set_calls);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_RUN, fake_ri_reason);
    TEST_ASSERT_EQUAL_UINT32(2u, fake_ri_count);
}

/* LLR-TX-059: at and above the limit nothing is written (the kept reason stays). */
static void test_start_at_limit_writes_nothing(void)
{
    fake_ri_reason = (uint32_t)ES_ACCIDENT_REASON_STEP;
    fake_ri_count = 2u;
    TEST_ASSERT_EQUAL_UINT32(3u, es_accident_start(3u, NULL));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_ri_set_calls);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_STEP, fake_ri_reason);
    TEST_ASSERT_EQUAL_UINT32(2u, fake_ri_count);
    fake_ri_count = 9u;
    TEST_ASSERT_EQUAL_UINT32(10u, es_accident_start(3u, NULL));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_ri_set_calls);
}

/* LLR-TX-059: the count saturates at 0xFFFFFFFF (reason RUN kept, count at the top). */
static void test_start_saturates(void)
{
    fake_ri_reason = (uint32_t)ES_ACCIDENT_REASON_RUN;
    fake_ri_count = 0xFFFFFFFEu;
    TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFFu, es_accident_start(255u, NULL));
    fake_ri_reason = (uint32_t)ES_ACCIDENT_REASON_RUN;
    fake_ri_count = 0xFFFFFFFFu;
    TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFFu, es_accident_start(255u, NULL));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_ri_set_calls);
}

/* LLR-TX-059: every start-up case of kept reason and count: the count, the reason returned and what
 * is kept afterwards (RUN and the count below the limit, else the words as found). */
static void test_start_table(void)
{
    static const struct {
        uint32_t r;                      /* kept words at start-up */
        uint32_t c;
        uint32_t limit;
        uint32_t count;                  /* expected count */
        uint32_t sets;                   /* 1: RUN and the count kept, 0: words unchanged */
    } row[] = {
        { 0u, 0u, 1u, 0u, 1u },          /* power-on, erased, not intact, cleared */
        { 0u, 0u, 255u, 0u, 1u },
        { 0u, 1u, 1u, 0u, 1u },          /* reason 0: the count is not used */
        { 0u, 0xFFFFFFFFu, 3u, 0u, 1u },
        { (uint32_t)ES_ACCIDENT_REASON_RUN, 0u, 3u, 1u, 1u },
        { (uint32_t)ES_ACCIDENT_REASON_LATE, 0u, 3u, 1u, 1u },
        { (uint32_t)ES_ACCIDENT_REASON_STEP, 1u, 3u, 2u, 1u },
        { (uint32_t)ES_ACCIDENT_REASON_NETS, 1u, 3u, 2u, 1u },
        { 5u, 1u, 3u, 2u, 1u },          /* a value core/ does not write */
        { 0xFFFFFFFFu, 253u, 255u, 254u, 1u },
        { (uint32_t)ES_ACCIDENT_REASON_RUN, 0u, 1u, 1u, 0u },    /* at the limit */
        { (uint32_t)ES_ACCIDENT_REASON_LATE, 2u, 3u, 3u, 0u },
        { (uint32_t)ES_ACCIDENT_REASON_STEP, 254u, 255u, 255u, 0u },
        { (uint32_t)ES_ACCIDENT_REASON_NETS, 9u, 3u, 10u, 0u },  /* above it */
        { 5u, 2u, 3u, 3u, 0u },
        { (uint32_t)ES_ACCIDENT_REASON_RUN, 0xFFFFFFFEu, 255u, 0xFFFFFFFFu, 0u },
        { (uint32_t)ES_ACCIDENT_REASON_RUN, 0xFFFFFFFFu, 255u, 0xFFFFFFFFu, 0u }
    };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof row / sizeof row[0]); i++) {
        const bool sets = (row[i].sets != 0u);
        uint32_t r = ~row[i].r;

        fake_ri_reason = row[i].r;
        fake_ri_count = row[i].c;
        fake_ri_set_calls = 0u;
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(row[i].count, es_accident_start(row[i].limit, &r),
                                         "count");
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(row[i].r, r, "reason");
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(row[i].sets, fake_ri_set_calls, "set calls");
        TEST_ASSERT_EQUAL_UINT32(sets ? (uint32_t)ES_ACCIDENT_REASON_RUN : row[i].r,
                                 fake_ri_reason);
        TEST_ASSERT_EQUAL_UINT32(sets ? row[i].count : row[i].c, fake_ri_count);
    }
}

/* LLR-TX-050: no stop latched after init; a schedule-level stop writes reason and the count of this
 * start-up first, then latches. */
static void test_stop_sched_reason_before_latch(void)
{
    fake_ri_reason = (uint32_t)ES_ACCIDENT_REASON_RUN;
    fake_ri_count = 1u;
    (void)es_accident_start(5u, NULL);           /* count 2 */
    fake_ri_set_calls = 0u;
    TEST_ASSERT_FALSE(es_accident_latched());
    fake_ri_set_hook = probe_latch;
    es_accident_stop_sched((uint32_t)ES_ACCIDENT_REASON_LATE);
    TEST_ASSERT_FALSE(latched_at_set);
    TEST_ASSERT_TRUE(es_accident_latched());
    TEST_ASSERT_EQUAL_UINT32(1u, fake_ri_set_calls);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_LATE, fake_ri_reason);
    TEST_ASSERT_EQUAL_UINT32(2u, fake_ri_count);
}

/* LLR-TX-050: the RX-level stop likewise. */
static void test_stop_rx_reason_before_latch(void)
{
    fake_ri_set_hook = probe_latch;
    es_accident_stop_rx((uint32_t)ES_ACCIDENT_REASON_STEP);
    TEST_ASSERT_FALSE(latched_at_set);
    TEST_ASSERT_TRUE(es_accident_latched());
    TEST_ASSERT_EQUAL_UINT32(1u, fake_ri_set_calls);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_STEP, fake_ri_reason);
    TEST_ASSERT_EQUAL_UINT32(0u, fake_ri_count);
}

/* LLR-TX-050: a stop when one is latched (at either level) writes nothing. */
static void test_stop_once(void)
{
    es_accident_stop_rx((uint32_t)ES_ACCIDENT_REASON_STEP);
    es_accident_stop_sched((uint32_t)ES_ACCIDENT_REASON_LATE);
    es_accident_stop_rx((uint32_t)ES_ACCIDENT_REASON_STEP);
    TEST_ASSERT_EQUAL_UINT32(1u, fake_ri_set_calls);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_STEP, fake_ri_reason);
    es_accident_init();
    TEST_ASSERT_FALSE(es_accident_latched());
    es_accident_stop_sched((uint32_t)ES_ACCIDENT_REASON_NETS);
    es_accident_stop_rx((uint32_t)ES_ACCIDENT_REASON_STEP);
    TEST_ASSERT_EQUAL_UINT32(2u, fake_ri_set_calls);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_NETS, fake_ri_reason);
}

/* LLR-TX-050: an RX-level stop preempted inside its set call by a schedule-level stop: both write,
 * both latch; the reason of the later set (here the RX one, which completes last) is kept. */
static void test_stop_preempted(void)
{
    fake_ri_set_hook = preempt_sched_late;
    es_accident_stop_rx((uint32_t)ES_ACCIDENT_REASON_STEP);
    TEST_ASSERT_TRUE(es_accident_latched());
    TEST_ASSERT_EQUAL_UINT32(2u, fake_ri_set_calls);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_STEP, fake_ri_reason);
}

/* LLR-TX-066: one transmit VL on A: A lost is an accident stop with NETS; B lost alone is not. */
static void test_nets_lost_single(void)
{
    es_accident_nets_lost(0x2u);
    TEST_ASSERT_FALSE(es_accident_latched());
    es_accident_nets_lost(0x1u);
    TEST_ASSERT_TRUE(es_accident_latched());
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_NETS, fake_ri_reason);
}

/* LLR-TX-066: transmit VLs on A and on B: one lost network is no accident, both are. */
static void test_nets_lost_both_needed(void)
{
    vl(1u, (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_NET_B);
    es_accident_init();
    es_accident_nets_lost(0x1u);
    TEST_ASSERT_FALSE(es_accident_latched());
    es_accident_nets_lost(0x2u);
    TEST_ASSERT_FALSE(es_accident_latched());
    es_accident_nets_lost(0x3u);
    TEST_ASSERT_TRUE(es_accident_latched());
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_NETS, fake_ri_reason);
}

/* LLR-TX-066: one transmit VL on both networks: the same. */
static void test_nets_lost_vl_on_both(void)
{
    vl(0u, (uint8_t)ES_CFG_DIR_TX, (uint8_t)(ES_CFG_NET_A | ES_CFG_NET_B));
    es_accident_init();
    es_accident_nets_lost(0x1u);
    TEST_ASSERT_FALSE(es_accident_latched());
    es_accident_nets_lost(0x3u);
    TEST_ASSERT_TRUE(es_accident_latched());
}

/* LLR-TX-066: a network with receive VLs only does not count. */
static void test_nets_lost_receive_network(void)
{
    vl(1u, (uint8_t)ES_CFG_DIR_RX, (uint8_t)ES_CFG_NET_B);
    es_accident_init();
    es_accident_nets_lost(0x1u);
    TEST_ASSERT_TRUE(es_accident_latched());
}

/* LLR-TX-066: no transmit VL: no accident stop whatever is lost; invalid tables likewise. */
static void test_nets_lost_no_tx_vl(void)
{
    vl(0u, (uint8_t)ES_CFG_DIR_RX, (uint8_t)(ES_CFG_NET_A | ES_CFG_NET_B));
    es_accident_init();
    es_accident_nets_lost(0x3u);
    TEST_ASSERT_FALSE(es_accident_latched());
    fake_cfg_valid = false;
    es_accident_init();
    es_accident_nets_lost(0x3u);
    TEST_ASSERT_FALSE(es_accident_latched());
    TEST_ASSERT_EQUAL_UINT32(0u, fake_ri_set_calls);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_reason_values);
    RUN_TEST(test_start_power_on);
    RUN_TEST(test_start_none_ignores_count);
    RUN_TEST(test_start_counts_reset);
    RUN_TEST(test_start_at_limit_writes_nothing);
    RUN_TEST(test_start_saturates);
    RUN_TEST(test_start_table);
    RUN_TEST(test_stop_sched_reason_before_latch);
    RUN_TEST(test_stop_rx_reason_before_latch);
    RUN_TEST(test_stop_once);
    RUN_TEST(test_stop_preempted);
    RUN_TEST(test_nets_lost_single);
    RUN_TEST(test_nets_lost_both_needed);
    RUN_TEST(test_nets_lost_vl_on_both);
    RUN_TEST(test_nets_lost_receive_network);
    RUN_TEST(test_nets_lost_no_tx_vl);
    return UNITY_END();
}
