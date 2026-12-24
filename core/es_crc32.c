/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * CRC-32 of the configuration table (es_crc32, host-tested: tests/core/test_es_crc32.c),
 * HLR-CFG-009: IEEE 802.3 polynomial in reflected form, computed bit by bit (no table) in mask
 * form: no data-dependent branch, the time depends on the length only. The compiler option
 * -fno-optimize-crc (Makefile) keeps the loop: the compiler would turn it into a table.
 */
#include <stdint.h>
#include "es_crc32.h"

#define CRC32_POLY_REFLECTED 0xEDB88320u    /* 0x04C11DB7 bit-reversed */
#define CRC32_INIT           0xFFFFFFFFu    /* initial value */
#define CRC32_XOR_OUT        0xFFFFFFFFu    /* final XOR */
#define CRC32_BITS_PER_BYTE  8u

/* Implements: LLR-CFG-012 */
uint32_t es_crc32(const uint8_t *data, uint32_t len)
{
    uint32_t crc = CRC32_INIT;
    uint32_t i;
    uint32_t bit;

    for (i = 0u; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (bit = 0u; bit < CRC32_BITS_PER_BYTE; bit++) {
            /* 0u - (crc & 1u): all ones when the low bit is 1, all zeros when it is 0 (unsigned
             * wrap-around, defined); the polynomial is XORed only through this mask, no branch. */
            crc = (crc >> 1) ^ (CRC32_POLY_REFLECTED & (0u - (crc & 1u)));
        }
    }
    return crc ^ CRC32_XOR_OUT;
}
