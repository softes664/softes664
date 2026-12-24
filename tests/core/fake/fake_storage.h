/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host test fake of board_storage() (es_storage.h) with capacities chosen by the test.
 * fake_storage_init() gives each array a heap block of exactly its size, so AddressSanitizer stops
 * at any access past an array, and fills it with 0xA5, so a read of an element never written shows.
 * board_storage() returns &fake_storage; the test reaches the arrays through its pointers and may
 * change a member (e.g. a NULL pointer).
 */
#ifndef TESTS_CORE_FAKE_STORAGE_H
#define TESTS_CORE_FAKE_STORAGE_H

#include <stdint.h>
#include "es_storage.h"

#define FAKE_STORAGE_FILL 0xA5u          /* every byte of the arrays after fake_storage_init() */

extern es_storage_t fake_storage;

/* Called by board_storage() when not NULL (a test that logs the calls of the board functions). */
extern void (*fake_storage_called)(void);

/* New arrays for these capacities (each 1 or more); the arrays of the call before are freed. */
void fake_storage_init(uint32_t vl_cap, uint32_t port_cap, uint32_t entry_cap, uint32_t msg_cap,
                       uint32_t body_cap);

#endif /* TESTS_CORE_FAKE_STORAGE_H */
