/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host self-check of the test fake tests/core/fake/fake_storage.c (no requirement): the exact
 * lengths and the fill the tests with a fake storage rely on. Built with AddressSanitizer.
 */
#include <stddef.h>
#include <stdint.h>
#include "unity.h"
#include "fake_storage.h"
#include "storage_check.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* Capacities and exact lengths, odd ones too, and again after a second call; the fill of the first
 * and of the last array. */
static void test_lengths_and_fill(void)
{
    const uint8_t *first;
    const volatile uint8_t *last;
    uint32_t i;

    fake_storage_init(3u, 5u, 7u, 11u, 13u);
    check_storage_lengths(board_storage());
    fake_storage.port = NULL;
    fake_storage_init(1u, 2u, 1u, 3u, 1u);
    TEST_ASSERT_EQUAL_PTR(&fake_storage, board_storage());
    TEST_ASSERT_EQUAL_UINT32(1u, fake_storage.vl_cap);
    TEST_ASSERT_EQUAL_UINT32(2u, fake_storage.port_cap);
    TEST_ASSERT_EQUAL_UINT32(1u, fake_storage.entry_cap);
    TEST_ASSERT_EQUAL_UINT32(3u, fake_storage.msg_cap);
    TEST_ASSERT_EQUAL_UINT32(1u, fake_storage.body_cap);
    check_storage_lengths(board_storage());
    first = (const uint8_t *)fake_storage.vl;
    for (i = 0u; i < sizeof(es_cfg_vl_t); i++) {
        TEST_ASSERT_EQUAL_HEX8(FAKE_STORAGE_FILL, first[i]);
    }
    last = (const volatile uint8_t *)fake_storage.use_ring;
    TEST_ASSERT_EQUAL_HEX8(FAKE_STORAGE_FILL, last[0]);
    TEST_ASSERT_EQUAL_HEX8(FAKE_STORAGE_FILL, last[1]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_lengths_and_fill);
    return UNITY_END();
}
