/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host unit tests: CRC-32 of the configuration table (es_crc32). Expected values from Python
 * zlib.crc32, and from a test-local reference of the if-form bit loop (crc_ref(), with a branch
 * where es_crc32() uses a mask): the same result on every bit path. */
#include <stdint.h>
#include "unity.h"
#include "es_crc32.h"

#define MB_BYTES 1048576u   /* 1 MB: size of the SABRE Lite configuration region */

#define RUN_MAX  64u        /* longest 0x00 and 0xFF run checked against the reference */
/* CRC-32 of IEEE 802.3 (reference only): reflected polynomial, initial value, final XOR, bit
 * steps per byte. */
#define CRC_POLY    0xEDB88320u
#define CRC_INIT    0xFFFFFFFFu
#define CRC_XOR_OUT 0xFFFFFFFFu
#define CRC_BITS    8u

static uint8_t big[MB_BYTES];

/* Test-local reference: the if-form bit loop (branch on the low bit of the CRC). */
static uint32_t crc_ref(const uint8_t *data, uint32_t len)
{
    uint32_t crc = CRC_INIT;
    uint32_t i;
    uint32_t bit;

    for (i = 0u; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (bit = 0u; bit < CRC_BITS; bit++) {
            if ((crc & 1u) != 0u) {
                crc = (crc >> 1) ^ CRC_POLY;
            } else {
                crc >>= 1;
            }
        }
    }
    return crc ^ CRC_XOR_OUT;
}

void setUp(void)
{
}

void tearDown(void)
{
}

/* LLR-CFG-012: check value of the ASCII bytes "123456789", also at an odd address. */
static void test_check_value(void)
{
    static const uint8_t check[10] = { 0x00u, '1', '2', '3', '4', '5', '6', '7', '8', '9' };

    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, es_crc32(&check[1], 9u));
}

/* LLR-CFG-012: length 0 gives 0 and does not read data (NULL is accepted). */
static void test_empty(void)
{
    static const uint8_t one[1] = { 0xFFu };

    TEST_ASSERT_EQUAL_HEX32(0x00000000u, es_crc32(NULL, 0u));
    TEST_ASSERT_EQUAL_HEX32(0x00000000u, es_crc32(one, 0u));
}

/* LLR-CFG-012: one byte: 0x00, 0xFF and 'a'. */
static void test_one_byte(void)
{
    static const uint8_t b[3] = { 0x00u, 0xFFu, 'a' };

    TEST_ASSERT_EQUAL_HEX32(0xD202EF8Du, es_crc32(&b[0], 1u));
    TEST_ASSERT_EQUAL_HEX32(0xFF000000u, es_crc32(&b[1], 1u));
    TEST_ASSERT_EQUAL_HEX32(0xE8B7BE43u, es_crc32(&b[2], 1u));
}

/* LLR-CFG-012: 32 zero bytes (all the bits of the length are used, not only the first). */
static void test_zeros(void)
{
    static const uint8_t z[32] = { 0u };

    TEST_ASSERT_EQUAL_HEX32(0x190A55ADu, es_crc32(z, 32u));
}

/* LLR-CFG-012: 1 MB (the region size): bytes i mod 256, then all bytes 0xFF. */
static void test_one_megabyte(void)
{
    uint32_t i;

    for (i = 0u; i < MB_BYTES; i++) {
        big[i] = (uint8_t)(i & 0xFFu);
    }
    TEST_ASSERT_EQUAL_HEX32(0x04D0E435u, es_crc32(big, MB_BYTES));
    for (i = 0u; i < MB_BYTES; i++) {
        big[i] = 0xFFu;
    }
    TEST_ASSERT_EQUAL_HEX32(0x956BAC74u, es_crc32(big, MB_BYTES));
}

/* LLR-CFG-012: every byte value 0..255 alone equals the if-form reference (every path of the 8
 * bit steps of one byte). */
static void test_every_byte_value(void)
{
    uint32_t v;
    uint8_t b[1];

    for (v = 0u; v < 256u; v++) {
        b[0] = (uint8_t)v;
        TEST_ASSERT_EQUAL_HEX32(crc_ref(b, 1u), es_crc32(b, 1u));
    }
}

/* LLR-CFG-012: runs of 0x00 and of 0xFF of length 1..RUN_MAX equal the if-form reference (the low
 * bit 0 and 1 kept over many steps). */
static void test_runs(void)
{
    static uint8_t zeros[RUN_MAX];
    static uint8_t ones[RUN_MAX];
    uint32_t n;

    for (n = 0u; n < RUN_MAX; n++) {
        zeros[n] = 0x00u;
        ones[n] = 0xFFu;
    }
    for (n = 1u; n <= RUN_MAX; n++) {
        TEST_ASSERT_EQUAL_HEX32(crc_ref(zeros, n), es_crc32(zeros, n));
        TEST_ASSERT_EQUAL_HEX32(crc_ref(ones, n), es_crc32(ones, n));
    }
}

/* LLR-CFG-012: the reference itself gives the check value (it is the CRC of HLR-CFG-009). */
static void test_reference_check_value(void)
{
    static const uint8_t check[9] = { '1', '2', '3', '4', '5', '6', '7', '8', '9' };

    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, crc_ref(check, 9u));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_check_value);
    RUN_TEST(test_empty);
    RUN_TEST(test_one_byte);
    RUN_TEST(test_zeros);
    RUN_TEST(test_one_megabyte);
    RUN_TEST(test_every_byte_value);
    RUN_TEST(test_runs);
    RUN_TEST(test_reference_check_value);
    return UNITY_END();
}
