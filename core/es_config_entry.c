/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Configuration table check, module es_config, entry part (es_config_priv.h): the schedule entries
 * of rule group 8 (decoding into the storage, the entry rules 0x184 to 0x186 and 0x18F). The
 * schedule rules over the entries follow in es_config_board.c. Thread level, start-up only. The
 * loop is bounded by the entry count checked in rule group 4.
 */
#include <stdbool.h>
#include <stdint.h>
#include "es_config.h"
#include "es_config_priv.h"
#include "es_byteorder.h"

/* Schedule entry field offsets, relative to the entry (HLR-CFG-008). */
#define ENTRY_TIME          0u
#define ENTRY_VL_INDEX      4u
#define ENTRY_ACTIONS       6u
#define ENTRY_RESERVED      7u

/* Ranges (HLR-CFG-008, HLR-CFG-017). */
#define TIME_MAX_US         (ES_CFG_PERIOD_US - 1u)  /* largest entry time in us */

/* Decode the schedule entry at rec into entry (time_ticks holds the time in us while the check
 * runs; converted into ticks after the last rule, es_config_convert_times()). */
/* Implements: LLR-CFG-025 */
static void decode_entry(const uint8_t *rec, es_cfg_entry_t *entry)
{
    entry->time_ticks = es_be_u32(&rec[ENTRY_TIME]);
    entry->vl_index = es_be_u16(&rec[ENTRY_VL_INDEX]);
    entry->actions = es_be_u8(&rec[ENTRY_ACTIONS]);
}

/* Time of entry i (decoded, in us): 0 to 127999 and, for i above 0, above the time of entry i - 1
 * (entry i - 1 passed this check before). */
/* Implements: LLR-CFG-022.1 */
static bool entry_time_ok(uint32_t i)
{
    /* us until es_config_convert_times() */
    uint32_t t = es_config_cfg_store->entry[i].time_ticks;

    return (t <= TIME_MAX_US) && ((i == 0u) || (t > es_config_cfg_store->entry[i - 1u].time_ticks));
}

/* vl_index of an entry: a transmit VL with the TX action, else ES_CFG_NO_VL. */
/* Implements: LLR-CFG-036.2 */
static bool entry_vl_ok(const es_cfg_entry_t *entry)
{
    bool ok;

    if ((entry->actions & (uint8_t)ES_CFG_ACT_TX) != 0u) {
        ok = (entry->vl_index < es_config_cfg_global.vl_count) &&
             (es_config_cfg_store->vl[entry->vl_index].dir == (uint8_t)ES_CFG_DIR_TX);
    } else {
        ok = (entry->vl_index == (uint16_t)ES_CFG_NO_VL);
    }
    return ok;
}

/* First failed check of entry i at rec (decoded: es_config_cfg_store->entry[i]) in the order time,
 * actions, reserved byte, vl_index, or ES_CONFIG_RULE_PASS. */
/* Implements: LLR-CFG-022.1, LLR-CFG-022.2, LLR-CFG-036.1, LLR-CFG-036.2 */
static int32_t entry_rule(uint32_t i, const uint8_t *rec)
{
    const es_cfg_entry_t *entry = &es_config_cfg_store->entry[i];
    uint32_t actions = entry->actions;
    int32_t rule = ES_CONFIG_RULE_PASS;

    if (!entry_time_ok(i)) {
        rule = ES_CFG_RULE_ENTRY_TIME;
    } else if ((actions == 0u) || ((actions & ~ES_CFG_ACT_ALL) != 0u)) {
        rule = ES_CFG_RULE_ACTIONS;
    } else if (es_be_u8(&rec[ENTRY_RESERVED]) != 0u) {
        rule = ES_CFG_RULE_ENTRY_RESERVED;
    } else if (!entry_vl_ok(entry)) {
        rule = ES_CFG_RULE_ENTRY_VL;
    } else {
        /* every check passed: rule stays ES_CONFIG_RULE_PASS */
    }
    return rule;
}

/* Rule group 8, entries: decode and check every entry in index order, all checks of entry i before
 * entry i + 1; detail (i, 0). */
/* Implements: LLR-CFG-022.1, LLR-CFG-022.2, LLR-CFG-036.1, LLR-CFG-036.2 */
bool es_config_check_entries(const uint8_t *table, es_cfg_result_t *res)
{
    bool ok = true;
    uint32_t i;

    for (i = 0u; (i < es_config_cfg_global.sched_count) && ok; i++) {
        const uint8_t *rec =
            &table[es_config_cfg_layout.entry_off + (ES_CFG_ENTRY_BYTES * i)];
        es_cfg_entry_t *entry = &es_config_cfg_store->entry[i];
        int32_t rule;

        decode_entry(rec, entry);
        rule = entry_rule(i, rec);
        if (rule != ES_CONFIG_RULE_PASS) {
            es_config_reject(res, rule, i, 0u);
            ok = false;
        }
    }
    return ok;
}
