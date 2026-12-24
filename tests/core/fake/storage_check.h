/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host test helper (AddressSanitizer builds only): an array given by its first element has exactly
 * n elements: every byte of them may be accessed and the byte after them may not.
 */
#ifndef TESTS_CORE_STORAGE_CHECK_H
#define TESTS_CORE_STORAGE_CHECK_H

#include <sanitizer/asan_interface.h>
#include <stdint.h>
#include "es_storage.h"
#include "unity.h"

#define CHECK_LENGTH(p, n) check_length((uintptr_t)(p), (size_t)(n) * sizeof *(p), #p)

static inline void check_length(uintptr_t first, size_t bytes, const char *name)
{
    TEST_ASSERT_TRUE_MESSAGE(first != 0u, name);
    TEST_ASSERT_TRUE_MESSAGE(__asan_region_is_poisoned((void *)first, bytes) == NULL, name);
    TEST_ASSERT_TRUE_MESSAGE(__asan_address_is_poisoned((void *)(first + bytes)) != 0, name);
}

/* Every array of *s has the number of elements that its capacity states (es_storage.h). */
static inline void check_storage_lengths(const es_storage_t *s)
{
    CHECK_LENGTH(s->vl, s->vl_cap);
    CHECK_LENGTH(s->vl_work, s->vl_cap);
    CHECK_LENGTH(s->span, s->vl_cap);
    CHECK_LENGTH(s->tx_vl, s->vl_cap);
    CHECK_LENGTH(s->tx_vl_counts, s->vl_cap);
    CHECK_LENGTH(s->layout_vl, s->vl_cap);
    CHECK_LENGTH(s->needs, s->vl_cap);
    CHECK_LENGTH(s->body_id0, s->vl_cap);
    CHECK_LENGTH(s->tx_sub, 4u * s->vl_cap);
    CHECK_LENGTH(s->port, s->port_cap);
    CHECK_LENGTH(s->tx_port, s->port_cap);
    CHECK_LENGTH(s->entry, s->entry_cap);
    CHECK_LENGTH(s->vl_sort, 2u * s->vl_cap);
    CHECK_LENGTH(s->port_sort, 2u * s->port_cap);
    CHECK_LENGTH(s->order_ring, s->msg_cap);
    CHECK_LENGTH(s->place_ring, s->port_cap);
    CHECK_LENGTH(s->use_ring, s->body_cap);
}

#endif /* TESTS_CORE_STORAGE_CHECK_H */
