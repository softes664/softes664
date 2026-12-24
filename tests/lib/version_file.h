/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host test helper: the product version as the file VERSION holds it, read at run time, so the
 * expected value does not come through the build under test. The tests run in the root folder of
 * the repository, as make starts them. */
#ifndef TESTS_LIB_VERSION_FILE_H
#define TESTS_LIB_VERSION_FILE_H

#include <stddef.h>
#include <stdio.h>
#include "unity.h"

/* Reads VERSION without its line feed into out[size]; fails the test when it cannot be read, does
 * not fit or does not end in a line feed. */
static inline void version_file_read(char *out, size_t size)
{
    FILE *f = fopen("VERSION", "rb");
    size_t n;

    TEST_ASSERT_NOT_NULL_MESSAGE(f, "file VERSION");
    n = fread(out, 1u, size, f);
    (void)fclose(f);
    TEST_ASSERT_TRUE((n > 1u) && (n < size));
    TEST_ASSERT_EQUAL_CHAR('\n', out[n - 1u]);
    out[n - 1u] = '\0';
}

#endif /* TESTS_LIB_VERSION_FILE_H */
