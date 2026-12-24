/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host unit tests: big-endian reads and writes (es_byteorder). */
#include <stdint.h>
#include "unity.h"
#include "es_byteorder.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* Bytes 0x01..0x09 after one leading byte, so the reads below sit at odd and even offsets. */
static const uint8_t seq[10] = { 0xA5u, 0x01u, 0x02u, 0x03u, 0x04u, 0x05u, 0x06u, 0x07u, 0x08u,
                                 0x09u };

/* LLR-CFG-009: es_be_u8() returns the byte at p, at any offset. */
static void test_u8_byte(void)
{
    static const uint8_t edge[3] = { 0x00u, 0xFFu, 0x80u };

    TEST_ASSERT_EQUAL_HEX8(0xA5u, es_be_u8(&seq[0]));
    TEST_ASSERT_EQUAL_HEX8(0x01u, es_be_u8(&seq[1]));
    TEST_ASSERT_EQUAL_HEX8(0x09u, es_be_u8(&seq[9]));
    TEST_ASSERT_EQUAL_HEX8(0x00u, es_be_u8(&edge[0]));
    TEST_ASSERT_EQUAL_HEX8(0xFFu, es_be_u8(&edge[1]));
    TEST_ASSERT_EQUAL_HEX8(0x80u, es_be_u8(&edge[2]));
}

/* LLR-CFG-010: es_be_u16() takes p[0] as the most significant byte, at odd and even offsets. */
static void test_u16_offsets(void)
{
    TEST_ASSERT_EQUAL_HEX16(0xA501u, es_be_u16(&seq[0]));
    TEST_ASSERT_EQUAL_HEX16(0x0102u, es_be_u16(&seq[1]));
    TEST_ASSERT_EQUAL_HEX16(0x0203u, es_be_u16(&seq[2]));
    TEST_ASSERT_EQUAL_HEX16(0x0304u, es_be_u16(&seq[3]));
    TEST_ASSERT_EQUAL_HEX16(0x0809u, es_be_u16(&seq[8]));
}

/* LLR-CFG-010: edge values 0, all ones, only the top bit, only the bottom bit. */
static void test_u16_edges(void)
{
    static const uint8_t v[9] = { 0x00u, 0x00u, 0xFFu, 0xFFu, 0x80u, 0x00u, 0x00u, 0x01u, 0xFFu };

    TEST_ASSERT_EQUAL_HEX16(0x0000u, es_be_u16(&v[0]));
    TEST_ASSERT_EQUAL_HEX16(0xFFFFu, es_be_u16(&v[2]));
    TEST_ASSERT_EQUAL_HEX16(0x8000u, es_be_u16(&v[4]));
    TEST_ASSERT_EQUAL_HEX16(0x0001u, es_be_u16(&v[6]));
    TEST_ASSERT_EQUAL_HEX16(0x01FFu, es_be_u16(&v[7]));   /* odd offset */
    TEST_ASSERT_EQUAL_HEX16(0xFF80u, es_be_u16(&v[3]));   /* odd offset */
}

/* LLR-CFG-011: es_be_u32() takes p[0] as the most significant byte, at every offset mod 4. */
static void test_u32_offsets(void)
{
    TEST_ASSERT_EQUAL_HEX32(0xA5010203u, es_be_u32(&seq[0]));
    TEST_ASSERT_EQUAL_HEX32(0x01020304u, es_be_u32(&seq[1]));
    TEST_ASSERT_EQUAL_HEX32(0x02030405u, es_be_u32(&seq[2]));
    TEST_ASSERT_EQUAL_HEX32(0x03040506u, es_be_u32(&seq[3]));
    TEST_ASSERT_EQUAL_HEX32(0x06070809u, es_be_u32(&seq[6]));
}

/* LLR-CFG-011: edge values 0, all ones, only the top bit, only the bottom bit. */
static void test_u32_edges(void)
{
    static const uint8_t v[17] = { 0x00u, 0x00u, 0x00u, 0x00u, 0xFFu, 0xFFu, 0xFFu, 0xFFu,
                                   0x80u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x01u, 0xFEu };

    TEST_ASSERT_EQUAL_HEX32(0x00000000u, es_be_u32(&v[0]));
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFu, es_be_u32(&v[4]));
    TEST_ASSERT_EQUAL_HEX32(0x80000000u, es_be_u32(&v[8]));
    TEST_ASSERT_EQUAL_HEX32(0x00000001u, es_be_u32(&v[12]));
    TEST_ASSERT_EQUAL_HEX32(0x000001FEu, es_be_u32(&v[13]));  /* odd offset */
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFF80u, es_be_u32(&v[5]));   /* odd offset */
}

/* LLR-CFG-041: es_be_put_u16() writes the most significant byte first, at odd and even offsets,
 * and touches no other byte. */
static void test_put_u16(void)
{
    uint8_t b[6];
    static const uint16_t v[4] = { 0x0000u, 0xFFFFu, 0x8001u, 0x1234u };
    uint32_t i;
    uint32_t off;

    for (off = 0u; off < 2u; off++) {
        for (i = 0u; i < 4u; i++) {
            uint32_t k;

            for (k = 0u; k < 6u; k++) {
                b[k] = 0xA5u;
            }
            es_be_put_u16(&b[off + 1u], v[i]);
            TEST_ASSERT_EQUAL_HEX8((uint8_t)(v[i] >> 8), b[off + 1u]);
            TEST_ASSERT_EQUAL_HEX8((uint8_t)(v[i] & 0xFFu), b[off + 2u]);
            TEST_ASSERT_EQUAL_HEX16(v[i], es_be_u16(&b[off + 1u]));
            TEST_ASSERT_EQUAL_HEX8(0xA5u, b[off]);
            TEST_ASSERT_EQUAL_HEX8(0xA5u, b[off + 3u]);
        }
    }
}

/* LLR-CFG-042: es_be_put_u32() writes the most significant byte first, at every offset mod 4, and
 * touches no other byte. */
static void test_put_u32(void)
{
    uint8_t b[10];
    static const uint32_t v[5] = { 0x00000000u, 0xFFFFFFFFu, 0x80000001u, 0x0A0B0C0Du,
                                   0xE0E00102u };
    uint32_t i;
    uint32_t off;

    for (off = 0u; off < 4u; off++) {
        for (i = 0u; i < 5u; i++) {
            uint32_t k;

            for (k = 0u; k < 10u; k++) {
                b[k] = 0x5Au;
            }
            es_be_put_u32(&b[off + 1u], v[i]);
            TEST_ASSERT_EQUAL_HEX8((uint8_t)(v[i] >> 24), b[off + 1u]);
            TEST_ASSERT_EQUAL_HEX8((uint8_t)((v[i] >> 16) & 0xFFu), b[off + 2u]);
            TEST_ASSERT_EQUAL_HEX8((uint8_t)((v[i] >> 8) & 0xFFu), b[off + 3u]);
            TEST_ASSERT_EQUAL_HEX8((uint8_t)(v[i] & 0xFFu), b[off + 4u]);
            TEST_ASSERT_EQUAL_HEX32(v[i], es_be_u32(&b[off + 1u]));
            TEST_ASSERT_EQUAL_HEX8(0x5Au, b[off]);
            TEST_ASSERT_EQUAL_HEX8(0x5Au, b[off + 5u]);
        }
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_u8_byte);
    RUN_TEST(test_u16_offsets);
    RUN_TEST(test_u16_edges);
    RUN_TEST(test_u32_offsets);
    RUN_TEST(test_u32_edges);
    RUN_TEST(test_put_u16);
    RUN_TEST(test_put_u32);
    return UNITY_END();
}
