/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * CRC-32 (es_crc32) of the configuration table (HLR-CFG-009): IEEE 802.3 polynomial 0x04C11DB7 in
 * reflected form (0xEDB88320), initial value 0xFFFFFFFF, final XOR 0xFFFFFFFF; check value of the
 * ASCII bytes "123456789" = 0xCBF43926 (the same CRC as Python zlib.crc32). Computed bit by bit
 * in mask form: one loop over the bytes, 8 steps per byte, each step shifts the CRC right by 1 and
 * XORs the polynomial ANDed with a mask of all ones or all zeros made from its low bit, with no
 * data-dependent branch. No table; the time is proportional to the length and independent of the
 * byte values. Pure function: no state, callable at any level.
 */
#ifndef CORE_ES_CRC32_H
#define CORE_ES_CRC32_H

#include <stdint.h>

/*
 * Returns the CRC-32 of the len bytes at data (0x00000000 for len 0, data not read).
 * Precondition: data points to len readable bytes (any alignment). Side effects: none.
 */
uint32_t es_crc32(const uint8_t *data, uint32_t len);

#endif /* CORE_ES_CRC32_H */
