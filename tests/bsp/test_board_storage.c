/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: storage of core/ (bsp/common/board/board_storage.c) with the capacities of the
 * SABRE Lite (board_config.h). Built with AddressSanitizer: the red zones around each static array
 * show its length (storage_check.h).
 * The compile-time bounds of the capacities are tested by make test-config, the placement in the
 * CORE region by make image-check (core-link-check).
 */
#include <stdint.h>
#include "unity.h"
#include "board_config.h"
#include "es_storage.h"
#include "../core/fake/storage_check.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* LLR-BOARD-064: the same object on every call, no pointer NULL, each array with exactly the
 * number of elements of its capacity. */
static void test_arrays(void)
{
    const es_storage_t *s = board_storage();

    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL_PTR(s, board_storage());
    check_storage_lengths(s);
}

/* LLR-BOARD-126: the capacities of the board configuration header; message and body elements: the
 * TX pool of 786432 bytes in pieces of 48. */
static void test_capacities(void)
{
    const es_storage_t *s = board_storage();

    TEST_ASSERT_EQUAL_UINT32(4096u, s->vl_cap);
    TEST_ASSERT_EQUAL_UINT32(4096u, s->port_cap);
    TEST_ASSERT_EQUAL_UINT32(16384u, s->entry_cap);
    TEST_ASSERT_EQUAL_UINT32(786432u, TX_POOL_BYTES);
    TEST_ASSERT_EQUAL_UINT32(16384u, s->msg_cap);
    TEST_ASSERT_EQUAL_UINT32(16384u, s->body_cap);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_arrays);
    RUN_TEST(test_capacities);
    return UNITY_END();
}
