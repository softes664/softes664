/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Configuration table check, module es_config, VL part (es_config_priv.h): rule group 6, the VL
 * records: decoding into the storage, the field and record rules 0x160 to 0x16B and the duplicate
 * vl_id rule 0x168. Thread level, start-up only. Every loop is bounded by the VL count checked in
 * rule group 4 or by a fixed count.
 */
#include <stdbool.h>
#include <stdint.h>
#include "es_config.h"
#include "es_config_priv.h"
#include "es_byteorder.h"

/* VL record field offsets, relative to the record (HLR-CFG-005, HLR-CFG-031). */
#define VL_ID               0u
#define VL_LMAX             2u
#define VL_RESERVED4        4u      /* reserved bytes 4 and 5 */
#define VL_RESERVED4_BYTES  2u
#define VL_DIR              6u
#define VL_BAG              7u
#define VL_NETWORKS         8u
#define VL_SUB_VL_COUNT     9u
#define VL_SRC_PARTITION    10u
#define VL_RX_SLOTS         11u
#define VL_RESERVED12       12u     /* reserved bytes 12 to the end of the record */

/* Ranges (HLR-CFG-005, HLR-CFG-016, HLR-CFG-017). */
#define LMAX_MIN_BYTES      64u
#define LMAX_MAX_BYTES      1518u
#define RX_SLOTS_MAX        4u      /* rx_slots of a receive VL: 1 to 4 */

/* Decode the VL record at rec into vl. */
/* Implements: LLR-CFG-025 */
static void decode_vl(const uint8_t *rec, es_cfg_vl_t *vl)
{
    vl->vl_id = es_be_u16(&rec[VL_ID]);
    vl->lmax = es_be_u16(&rec[VL_LMAX]);
    vl->dir = es_be_u8(&rec[VL_DIR]);
    vl->bag_ms = es_be_u8(&rec[VL_BAG]);
    vl->networks = es_be_u8(&rec[VL_NETWORKS]);
    vl->sub_vl_count = es_be_u8(&rec[VL_SUB_VL_COUNT]);
    vl->src_partition = es_be_u8(&rec[VL_SRC_PARTITION]);
    vl->rx_slots = es_be_u8(&rec[VL_RX_SLOTS]);
}

/* Returns true when the networks field is 1, 2 or 3 and names only configured networks (bits of
 * the target networks). */
/* Implements: LLR-CFG-020.4 */
static bool networks_ok(uint32_t networks, uint32_t configured)
{
    return (networks != 0u) && ((networks & ~ES_CFG_NET_ALL) == 0u) &&
           ((networks & ~configured) == 0u);
}

/* First failed field rule of a VL record (dir, lmax, bag_ms, networks against the configured
 * networks), or ES_CONFIG_RULE_PASS. */
/* Implements: LLR-CFG-020.1, LLR-CFG-020.2, LLR-CFG-020.3, LLR-CFG-020.4 */
static int32_t vl_rule_kind(const es_cfg_vl_t *vl, uint32_t configured)
{
    uint32_t bag = vl->bag_ms;
    int32_t rule = ES_CONFIG_RULE_PASS;

    if ((vl->dir != (uint8_t)ES_CFG_DIR_TX) && (vl->dir != (uint8_t)ES_CFG_DIR_RX)) {
        rule = ES_CFG_RULE_VL_DIR;
    } else if ((vl->lmax < LMAX_MIN_BYTES) || (vl->lmax > LMAX_MAX_BYTES)) {
        rule = ES_CFG_RULE_VL_LMAX;
    } else if ((bag == 0u) || ((bag & (bag - 1u)) != 0u)) {
        rule = ES_CFG_RULE_VL_BAG;  /* a power of two of 8 bits: 1 to 128 */
    } else if (!networks_ok(vl->networks, configured)) {
        rule = ES_CFG_RULE_VL_NETWORKS;
    } else {
        /* every rule of the group passed: rule stays ES_CONFIG_RULE_PASS */
    }
    return rule;
}

/* First failed field rule of a VL record (sub_vl_count, src_partition, rx_slots, reserved bytes 4,
 * 5 and 12 to 15): sub_vl_count and src_partition in the ranges of a transmit VL and 0 for a
 * receive VL, rx_slots 1 to 4 for a receive VL and 0 for a transmit VL. */
/* Implements: LLR-CFG-020.5, LLR-CFG-020.6, LLR-CFG-020.7, LLR-CFG-020.8 */
static int32_t vl_rule_tx(const es_cfg_vl_t *vl, const uint8_t *rec)
{
    uint32_t sub_min = 0u;
    uint32_t sub_max = 0u;
    uint32_t part_max = 0u;
    uint32_t slots_min = 1u;
    uint32_t slots_max = RX_SLOTS_MAX;
    int32_t rule = ES_CONFIG_RULE_PASS;

    if (vl->dir == (uint8_t)ES_CFG_DIR_TX) {
        sub_min = 1u;
        sub_max = ES_CFG_SUB_VL_MAX;
        part_max = ES_CONFIG_PARTITION_MAX;
        slots_min = 0u;
        slots_max = 0u;
    }
    if (!es_config_in_range(vl->sub_vl_count, sub_min, sub_max)) {
        rule = ES_CFG_RULE_VL_SUB_VL;
    } else if (!es_config_in_range(vl->src_partition, 0u, part_max)) {
        rule = ES_CFG_RULE_VL_PARTITION;
    } else if (!es_config_in_range(vl->rx_slots, slots_min, slots_max)) {
        rule = ES_CFG_RULE_VL_RX_SLOTS;
    } else if (!es_config_all_zero(&rec[VL_RESERVED4], VL_RESERVED4_BYTES) ||
               !es_config_all_zero(&rec[VL_RESERVED12],
                                   ES_CFG_VL_BYTES - VL_RESERVED12)) {
        rule = ES_CFG_RULE_VL_RESERVED;
    } else {
        /* every rule of the group passed: rule stays ES_CONFIG_RULE_PASS */
    }
    return rule;
}

/* Rule group 6, records: decode and check every VL record in index order (networks against the
 * configured networks). */
/* Implements: LLR-CFG-020.1, LLR-CFG-020.2, LLR-CFG-020.3, LLR-CFG-020.4, LLR-CFG-020.5,
 * LLR-CFG-020.6, LLR-CFG-020.7, LLR-CFG-020.8 */
bool es_config_check_vl_records(const uint8_t *table, uint32_t configured,
                                es_cfg_result_t *res)
{
    bool ok = true;
    uint32_t i;

    for (i = 0u; (i < es_config_cfg_global.vl_count) && ok; i++) {
        const uint8_t *rec =
            &table[ES_CFG_HEADER_BYTES + (ES_CFG_VL_BYTES * i)];
        es_cfg_vl_t *vl = &es_config_cfg_store->vl[i];
        int32_t rule;

        decode_vl(rec, vl);
        rule = vl_rule_kind(vl, configured);
        if (rule == ES_CONFIG_RULE_PASS) {
            rule = vl_rule_tx(vl, rec);
        }
        if (rule != ES_CONFIG_RULE_PASS) {
            es_config_reject(res, rule, i, 0u);
            ok = false;
        }
    }
    return ok;
}

/* Rule group 6, vl_id unique: rejects with the lowest i that has the vl_id of a j < i, and j. */
/* Implements: LLR-CFG-020.9 */
bool es_config_check_vl_ids(es_cfg_result_t *res)
{
    const uint32_t n = es_config_cfg_global.vl_count;
    uint16_t *const work = es_config_cfg_store->vl_sort;
    uint32_t j;
    const uint32_t i = es_config_first_duplicate(ES_CFG_RULE_VL_ID_DUP, work, n, &j);
    const bool ok = (i == n);

    if (!ok) {
        es_config_reject(res, ES_CFG_RULE_VL_ID_DUP, i, j);
    }
    return ok;
}
