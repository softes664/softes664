/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Byte-order helpers (es_byteorder, host-tested: tests/core/test_es_byteorder.c): big-endian reads
 * and writes byte by byte, independent of the alignment of the bytes and of the byte order of the
 * processor; for the configuration table and the frame headers.
 */
#include <stdint.h>
#include "es_byteorder.h"

/* Implements: LLR-CFG-009 */
uint8_t es_be_u8(const uint8_t *p)
{
    return p[0];
}

/* Implements: LLR-CFG-010 */
uint16_t es_be_u16(const uint8_t *p)
{
    uint32_t v = (uint32_t)p[0] << 8;

    v |= (uint32_t)p[1];
    return (uint16_t)v;
}

/* Implements: LLR-CFG-011 */
uint32_t es_be_u32(const uint8_t *p)
{
    uint32_t v = (uint32_t)p[0] << 24;

    v |= (uint32_t)p[1] << 16;
    v |= (uint32_t)p[2] << 8;
    v |= (uint32_t)p[3];
    return v;
}

/* Implements: LLR-CFG-041 */
void es_be_put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFu);
}

/* Implements: LLR-CFG-042 */
void es_be_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}
