/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Cache geometry and set/way operands (pure C, host-testable) for the cache maintenance by set/way
 * of mmu_init(). ARM Architecture Reference Manual ARMv7-A/R: CCSIDR (Cache Size ID Register) and
 * the set/way operand format of DCISW.
 * Requirements: LLR-BSP-190, 191.
 */
#ifndef BSP_CACHE_CALC_H
#define BSP_CACHE_CALC_H

#include <stdint.h>

/*
 * Returns the number of sets of the cache described by the CCSIDR value ccsidr: NumSets field
 * (bits 27:13) plus 1 (1..32768). Preconditions: none. Pure function.
 */
uint32_t cache_calc_sets(uint32_t ccsidr);

/*
 * Returns the number of ways of the cache described by the CCSIDR value ccsidr: Associativity
 * field (bits 12:3) plus 1 (1..1024). Preconditions: none. Pure function.
 */
uint32_t cache_calc_ways(uint32_t ccsidr);

/*
 * Returns the level 1 set/way operand (DCISW, DCCSW, DCCISW) for set `set` and way `way` of the
 * cache described by ccsidr: (way << (32 - A)) | (set << L), with L = LineSize field (bits 2:0)
 * plus 4 (log2 of the line length in bytes) and A the smallest integer with 2^A >= the way count;
 * the way term is 0 when A is 0 (one way); level field (bits 3:1) 0.
 * Preconditions: set < cache_calc_sets(ccsidr), way < cache_calc_ways(ccsidr). Pure function.
 */
uint32_t cache_calc_setway(uint32_t ccsidr, uint32_t set, uint32_t way);

#endif /* BSP_CACHE_CALC_H */
