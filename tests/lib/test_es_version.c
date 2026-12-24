/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host unit test: product version of the shared library (es_version; LLR-LIB-008). */
#include "unity.h"
#include "es_version.h"
#include "version_file.h"

#define VERSION_MAX_BYTES 64u

void setUp(void)
{
}

void tearDown(void)
{
}

/* LLR-LIB-008: the product version is the text of the file VERSION. */
static void test_version(void)
{
    char want[VERSION_MAX_BYTES];

    version_file_read(want, sizeof(want));
    TEST_ASSERT_EQUAL_STRING(want, es_version());
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_version);
    return UNITY_END();
}
