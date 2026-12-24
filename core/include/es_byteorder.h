/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Byte-order helpers (es_byteorder): read and write unsigned big-endian (network order) values in a
 * byte array, byte by byte, so the result does not depend on the alignment of the bytes or on the
 * byte order of the processor (the configuration table is big-endian on every target; the IPv4 and
 * UDP header fields and the EtherType of a transmitted frame are in network order). No state,
 * callable at any level.
 */
#ifndef CORE_ES_BYTEORDER_H
#define CORE_ES_BYTEORDER_H

#include <stdint.h>

/*
 * Returns the byte at p.
 * Precondition: p points to 1 readable byte. Side effects: none.
 */
uint8_t es_be_u8(const uint8_t *p);

/*
 * Returns the big-endian 16-bit value at p: p[0] is the most significant byte.
 * Precondition: p points to 2 readable bytes (any alignment). Side effects: none.
 */
uint16_t es_be_u16(const uint8_t *p);

/*
 * Returns the big-endian 32-bit value at p: p[0] is the most significant byte.
 * Precondition: p points to 4 readable bytes (any alignment). Side effects: none.
 */
uint32_t es_be_u32(const uint8_t *p);

/*
 * Writes v at p big-endian: p[0] the most significant byte, one byte at a time.
 * Precondition: p points to 2 writable bytes (any alignment). Side effects: p[0], p[1] only.
 */
void es_be_put_u16(uint8_t *p, uint16_t v);

/*
 * Writes v at p big-endian: p[0] the most significant byte, one byte at a time.
 * Precondition: p points to 4 writable bytes (any alignment). Side effects: p[0] to p[3] only.
 */
void es_be_put_u32(uint8_t *p, uint32_t v);

#endif /* CORE_ES_BYTEORDER_H */
