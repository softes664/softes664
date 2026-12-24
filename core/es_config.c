/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Configuration table check (module es_config, host-tested: tests/core/test_es_config.c): the
 * start-up check es_config_check() of the configuration table (HLR-CFG: format version 5, times in
 * us, event timeline without a slot time), the accessors of the decoded tables and the start-up
 * glue es_config_init(). Check and glue run at the thread level at start-up; the accessors only
 * read.
 *
 * The module is in part files that share es_config_priv.h. This file: the header rules (groups 1
 * to 5), the rule group sequencers, the public functions. The records, each with its decoding and
 * rules: es_config_vl.c (group 6), es_config_port.c (group 7 without the storage rule),
 * es_config_entry.c (the entries of group 8); these four are the parts that change with the table
 * format. es_config_sort.c: the sort of the duplicate rules (LLR-CFG-054); es_config_time.c: speed
 * and time arithmetic, the conversion into ticks; es_config_board.c: the transmit storage rule,
 * the schedule and board feasibility rules (groups 8 and 9) and J.
 *
 * No / or % by a variable: no runtime library is linked. Every loop is bounded by a count already
 * checked against its limit in rule group 4, by the region size or by a fixed count.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "es_config.h"
#include "es_config_priv.h"
#include "es_byteorder.h"
#include "es_crc32.h"

/* Header field offsets (HLR-CFG-004, HLR-CFG-029, HLR-CFG-030, HLR-CFG-038). */
#define HDR_MAGIC           0u
#define HDR_VERSION         4u
#define HDR_HEADER_SIZE     6u
#define HDR_TOTAL_SIZE      8u
#define HDR_CRC             12u
#define HDR_CONFIG_ID       16u
#define HDR_BSP_ID          20u
#define HDR_LATE_REACTION   24u
#define HDR_LATE_M          25u
#define HDR_ACCIDENT_LIMIT  26u
#define HDR_RESERVED27      27u     /* reserved u8, 0 */
#define HDR_RESERVED28      28u     /* reserved u32, 0 */
#define HDR_RESERVED32      32u     /* reserved u32, 0 */
#define HDR_SPEED           36u
#define HDR_MAC_CONST       40u
#define HDR_USER_ID         44u
#define HDR_IP_TTL          46u
#define HDR_IP_TOS          47u
#define HDR_VL_COUNT        48u
#define HDR_PORT_COUNT      50u
#define HDR_SCHED_COUNT     52u
#define HDR_VL_OFF          56u
#define HDR_PORT_OFF        60u

/* Layout and ranges (HLR-CFG-003 to HLR-CFG-005, HLR-CFG-016, HLR-CFG-017). */
#define DETAIL_SHIFT        16u     /* detail = (index1 << 16) | index2 */
#define MAC_GROUP_LOCAL     0x03000000u   /* mac_const bits 24 (group) and 25 (locally admin.) */

/* Board requirements (rule group 0, HLR-CFG-023) and the conversion into ticks (HLR-CFG-024). */
#define HZ_PER_KHZ          1000u   /* board_time_hz() / 1000 = ticks per ms */
#define TPM_MAX             4294967u  /* largest ticks per ms of a 32-bit rate */
/* two schedule periods, ms */
#define WDOG_MIN_MS ((2u * ES_CFG_PERIOD_US) / ES_CONFIG_US_PER_MS)

es_cfg_global_t es_config_cfg_global;

/* storage of the last check; NULL before the first one */
const es_storage_t *es_config_cfg_store;

static bool cfg_valid;                  /* decoded tables valid: the last check passed */

/* Section offsets of the port records and the entries, set by rule group 4. */
es_config_layout_t es_config_cfg_layout;

/* Write the rule and the detail (index1 << 16) | index2 of a failed check. */
/* Implements: LLR-CFG-014 */
void es_config_reject(es_cfg_result_t *res, int32_t rule, uint32_t index1, uint32_t index2)
{
    res->rule = rule;
    res->detail = (index1 << DETAIL_SHIFT) | index2;
}

/* Returns true when rule is ES_CONFIG_RULE_PASS, else rejects with rule and detail 0. */
/* Implements: LLR-CFG-014 */
bool es_config_passed(es_cfg_result_t *res, int32_t rule)
{
    bool ok = true;

    if (rule != ES_CONFIG_RULE_PASS) {
        es_config_reject(res, rule, 0u, 0u);
        ok = false;
    }
    return ok;
}

/* Rule group 1: region size, then total_size (reads bytes 8 to 11 only, once: *total is the value
 * the later groups use, so the CRC and the layout rule use the total_size this rule bounded). */
/* Implements: LLR-CFG-015.1, LLR-CFG-015.2 */
static bool check_size(const uint8_t *table, uint32_t region_bytes, uint32_t *total,
                       es_cfg_result_t *res)
{
    int32_t rule = ES_CONFIG_RULE_PASS;

    *total = 0u;
    if (region_bytes < ES_CFG_HEADER_BYTES) {
        rule = ES_CFG_RULE_REGION_SIZE;
    } else {
        *total = es_be_u32(&table[HDR_TOTAL_SIZE]);
        if ((*total < ES_CFG_HEADER_BYTES) || (*total > region_bytes)) {
            rule = ES_CFG_RULE_TOTAL_SIZE;
        }
    }
    return es_config_passed(res, rule);
}

/* Rule group 2: magic, format version, header size, CRC over offset 16 to total - 1 (total: the
 * total_size bounded by rule group 1). */
/* Implements: LLR-CFG-016.1, LLR-CFG-016.2, LLR-CFG-016.3, LLR-CFG-016.4 */
static bool check_identity(const uint8_t *table, uint32_t total, es_cfg_result_t *res)
{
    uint32_t start = ES_CFG_CRC_START;
    int32_t rule = ES_CONFIG_RULE_PASS;

    if (es_be_u32(&table[HDR_MAGIC]) != ES_CFG_MAGIC) {
        rule = ES_CFG_RULE_MAGIC;
    } else if ((uint32_t)es_be_u16(&table[HDR_VERSION]) != ES_CFG_VERSION) {
        rule = ES_CFG_RULE_VERSION;
    } else if ((uint32_t)es_be_u16(&table[HDR_HEADER_SIZE]) != ES_CFG_HEADER_BYTES) {
        rule = ES_CFG_RULE_HEADER_SIZE;
    } else if (es_crc32(&table[start], total - start) != es_be_u32(&table[HDR_CRC])) {
        rule = ES_CFG_RULE_CRC;
    } else {
        /* every rule of the group passed: rule stays ES_CONFIG_RULE_PASS */
    }
    return es_config_passed(res, rule);
}

/* Decode the header fields of the global values (bytes 0 to 63, in the region after group 1). */
/* Implements: LLR-CFG-025 */
static void decode_header(const uint8_t *table)
{
    es_cfg_global_t *g = &es_config_cfg_global;

    g->config_id = es_be_u32(&table[HDR_CONFIG_ID]);
    g->crc32 = es_be_u32(&table[HDR_CRC]);
    g->bsp_id = es_be_u32(&table[HDR_BSP_ID]);
    g->ticks_per_ms = 0u;                   /* set by the conversion after the last rule */
    g->mac_const = es_be_u32(&table[HDR_MAC_CONST]);
    g->speed_mbps = es_be_u32(&table[HDR_SPEED]);
    g->k = 0u;                              /* derived values: after the last rule */
    g->j_ns[0] = 0u;
    g->j_ns[1] = 0u;
    g->user_id = es_be_u16(&table[HDR_USER_ID]);
    g->late_reaction = es_be_u8(&table[HDR_LATE_REACTION]);
    g->late_m = es_be_u8(&table[HDR_LATE_M]);
    g->accident_limit = es_be_u8(&table[HDR_ACCIDENT_LIMIT]);
    g->ip_ttl = es_be_u8(&table[HDR_IP_TTL]);
    g->ip_tos = es_be_u8(&table[HDR_IP_TOS]);
    g->vl_count = es_be_u16(&table[HDR_VL_COUNT]);
    g->port_count = es_be_u16(&table[HDR_PORT_COUNT]);
    g->sched_count = es_be_u32(&table[HDR_SCHED_COUNT]);
}

/* Rule group 3: the speed field a link speed of the ES set of the target, then the reserved header
 * fields (the byte at offset 27, the u32 at offsets 28 and 32) 0, one rule and detail 0 for any. */
/* Implements: LLR-CFG-017.1, LLR-CFG-017.2 */
static bool check_compat(const uint8_t *table, const es_cfg_target_t *target,
                         es_cfg_result_t *res)
{
    const es_cfg_global_t *g = &es_config_cfg_global;
    int32_t rule = ES_CONFIG_RULE_PASS;

    if ((es_config_table_speed_bit(g->speed_mbps) & target->speeds) == 0u) {
        rule = ES_CFG_RULE_SPEED;
    } else if ((es_be_u8(&table[HDR_RESERVED27]) != 0u) ||
               (es_be_u32(&table[HDR_RESERVED28]) != 0u) ||
               (es_be_u32(&table[HDR_RESERVED32]) != 0u)) {
        rule = ES_CFG_RULE_HDR_RESERVED;
    } else {
        /* every rule of the group passed: rule stays ES_CONFIG_RULE_PASS */
    }
    return es_config_passed(res, rule);
}

/* Rule group 4: counts against the capacities of the storage, then the layout of HLR-CFG-003
 * against total (the total_size of rule group 1; its section offsets kept in es_config_cfg_layout
 * for the later groups), then at least one VL (last: a table without VLs and a wrong layout
 * reports the layout). The layout sum is exact for every value of the three counts (64 bits,
 * below 2^36). */
/* Implements: LLR-CFG-018.1, LLR-CFG-018.2, LLR-CFG-018.3, LLR-CFG-018.4, LLR-CFG-018.5 */
static bool check_counts(const uint8_t *table, uint32_t total, es_cfg_result_t *res)
{
    const es_cfg_global_t *g = &es_config_cfg_global;
    const uint64_t port_off = (uint64_t)ES_CFG_HEADER_BYTES +
                              ((uint64_t)ES_CFG_VL_BYTES * g->vl_count);
    const uint64_t entry_off = port_off + ((uint64_t)ES_CFG_PORT_BYTES * g->port_count);
    int32_t rule = ES_CONFIG_RULE_PASS;

    /* both offsets below 2^23: vl_count and port_count are u16 fields */
    es_config_cfg_layout.port_off = (uint32_t)port_off;
    es_config_cfg_layout.entry_off = (uint32_t)entry_off;
    if (g->vl_count > es_config_cfg_store->vl_cap) {
        rule = ES_CFG_RULE_VL_COUNT;
    } else if (g->port_count > es_config_cfg_store->port_cap) {
        rule = ES_CFG_RULE_PORT_COUNT;
    } else if ((g->sched_count == 0u) || (g->sched_count > es_config_cfg_store->entry_cap)) {
        rule = ES_CFG_RULE_SCHED_COUNT;
    } else if ((es_be_u32(&table[HDR_VL_OFF]) != ES_CFG_HEADER_BYTES) ||
               (es_be_u32(&table[HDR_PORT_OFF]) != port_off) ||
               (total != (entry_off + ((uint64_t)ES_CFG_ENTRY_BYTES * g->sched_count)))) {
        rule = ES_CFG_RULE_LAYOUT;
    } else if (g->vl_count == 0u) {
        rule = ES_CFG_RULE_VL_COUNT_ZERO;
    } else {
        /* every rule of the group passed: rule stays ES_CONFIG_RULE_PASS */
    }
    return es_config_passed(res, rule);
}

/* Rule group 5: mac_const, ip_ttl, late_reaction (1 or 2, no default), late_m and accident_limit
 * not 0 (u8 fields: 255 is their upper end without a check). */
/* Implements: LLR-CFG-019.1, LLR-CFG-019.2, LLR-CFG-019.3, LLR-CFG-019.4, LLR-CFG-019.5 */
static bool check_global(es_cfg_result_t *res)
{
    const es_cfg_global_t *g = &es_config_cfg_global;
    int32_t rule = ES_CONFIG_RULE_PASS;

    if ((g->mac_const & MAC_GROUP_LOCAL) != MAC_GROUP_LOCAL) {
        rule = ES_CFG_RULE_MAC_CONST;
    } else if (g->ip_ttl == 0u) {
        rule = ES_CFG_RULE_IP_TTL;
    } else if ((g->late_reaction != (uint8_t)ES_CFG_LATE_CONTINUE) &&
               (g->late_reaction != (uint8_t)ES_CFG_LATE_ACCIDENT)) {
        rule = ES_CFG_RULE_LATE_REACTION;
    } else if (g->late_m == 0u) {
        rule = ES_CFG_RULE_LATE_M;
    } else if (g->accident_limit == 0u) {
        rule = ES_CFG_RULE_ACCIDENT_LIMIT;
    } else {
        /* every rule of the group passed: rule stays ES_CONFIG_RULE_PASS */
    }
    return es_config_passed(res, rule);
}

/* Rule groups 1 to 5 (header) in their order; the first failed rule ends the check. */
/* Implements: LLR-CFG-014 */
static bool check_header(const uint8_t *table, uint32_t region_bytes,
                         const es_cfg_target_t *target, es_cfg_result_t *res)
{
    uint32_t total;                         /* total_size, read once by rule group 1 */
    bool ok = check_size(table, region_bytes, &total, res);

    if (ok) {
        ok = check_identity(table, total, res);
    }
    if (ok) {
        decode_header(table);
        ok = check_compat(table, target, res);
    }
    if (ok) {
        ok = check_counts(table, total, res);
    }
    if (ok) {
        ok = check_global(res);
    }
    return ok;
}

/* Rule group 6: VL records (networks against the target networks), duplicate vl_id. */
/* Implements: LLR-CFG-014 */
static bool check_vls(const uint8_t *table, const es_cfg_target_t *target, es_cfg_result_t *res)
{
    bool ok = es_config_check_vl_records(table, target->networks, res);

    if (ok) {
        ok = es_config_check_vl_ids(res);
    }
    return ok;
}

/* Rule group 7: port records, duplicates, transmit VLs without port, transmit SAP ports, transmit
 * storage. */
/* Implements: LLR-CFG-014 */
static bool check_ports(const uint8_t *table, es_cfg_result_t *res)
{
    bool ok = es_config_check_port_records(table, res);

    if (ok) {
        ok = es_config_check_port_dups(res);
    }
    if (ok) {
        ok = es_config_check_vl_ports(res);
    }
    if (ok) {
        ok = es_config_check_tx_sap(res);
    }
    if (ok) {
        ok = es_config_check_tx_storage(res);
    }
    return ok;
}

/* Rule group 8: the entries, then the schedule properties against the VL list. */
/* Implements: LLR-CFG-014 */
static bool check_schedule(const uint8_t *table, es_cfg_result_t *res)
{
    bool ok = es_config_check_entries(table, res);

    if (ok) {
        es_config_vl_last_entries();
        ok = es_config_check_vl_spacing(res);
    }
    if (ok) {
        ok = es_config_check_vl_entries(res);
    }
    return ok;
}

/* Rule groups 1 to 9 in their order; the first failed rule ends the check. */
/* Implements: LLR-CFG-014 */
static bool check_groups(const uint8_t *table, uint32_t region_bytes,
                         const es_cfg_target_t *target, es_cfg_result_t *res)
{
    bool ok = check_header(table, region_bytes, target, res);

    if (ok) {
        ok = check_vls(table, target, res);
    }
    if (ok) {
        ok = check_ports(table, res);
    }
    if (ok) {
        ok = check_schedule(table, res);
    }
    if (ok) {
        ok = es_config_check_board(target, res);
    }
    return ok;
}

/* Returns true when no pointer of s to an array of vl_cap or 2 x vl_cap elements is NULL. */
/* Implements: LLR-CFG-013 */
static bool vl_arrays_set(const es_storage_t *s)
{
    return (s->vl != NULL) && (s->vl_work != NULL) && (s->span != NULL) && (s->tx_vl != NULL) &&
           (s->tx_vl_counts != NULL) && (s->layout_vl != NULL) && (s->needs != NULL) &&
           (s->body_id0 != NULL) && (s->vl_sort != NULL);
}

/* Returns true when no pointer of s to another array is NULL. */
/* Implements: LLR-CFG-013 */
static bool other_arrays_set(const es_storage_t *s)
{
    return (s->tx_sub != NULL) && (s->port != NULL) && (s->tx_port != NULL) && (s->entry != NULL) &&
           (s->port_sort != NULL) && (s->order_ring != NULL) && (s->place_ring != NULL) &&
           (s->use_ring != NULL);
}

/* Returns true when s and every pointer in it is not NULL (the arrays of the transmit modules too:
 * the start-up after a passed check uses them). */
/* Implements: LLR-CFG-013 */
static bool storage_set(const es_storage_t *s)
{
    return (s != NULL) && vl_arrays_set(s) && other_arrays_set(s);
}

/* The check of es_config_check(), also called by es_config_init() (one external caller of
 * es_config_check() per image: MISRA C:2012 rule 8.7). */
/* Implements: LLR-CFG-013, LLR-CFG-014, LLR-CFG-025, LLR-CFG-027, LLR-CFG-032 */
static int32_t check_table(const uint8_t *table, uint32_t region_bytes,
                           const es_cfg_target_t *target, es_cfg_result_t *result)
{
    int32_t rc = ES_CFG_RC_BAD_ARG;

    cfg_valid = false;
    if ((target != NULL) && (result != NULL) && (target->t_ns != NULL) &&
        (target->r_ns != NULL) && (target->ticks_per_ms != 0u) &&
        (target->ticks_per_ms <= TPM_MAX) && storage_set(target->storage)) {
        es_cfg_result_t res = { ES_CONFIG_RULE_PASS, 0u };
        uint32_t region = (table == NULL) ? 0u : region_bytes;

        es_config_cfg_store = target->storage;
        if (check_groups(table, region, target, &res)) {
            es_config_derive_j();
            es_config_convert_times(target->ticks_per_ms);
            cfg_valid = true;
            rc = ES_CFG_RC_OK;
        } else {
            *result = res;
            rc = ES_CFG_RC_REJECTED;
        }
    }
    return rc;
}

/* Implements: LLR-CFG-013, LLR-CFG-014 */
int32_t es_config_check(const uint8_t *table, uint32_t region_bytes,
                        const es_cfg_target_t *target, es_cfg_result_t *result)
{
    return check_table(table, region_bytes, target, result);
}

/* Implements: LLR-CFG-026 */
const es_cfg_global_t *es_config_global(void)
{
    const es_cfg_global_t *g = NULL;

    if (cfg_valid) {
        g = &es_config_cfg_global;
    }
    return g;
}

/* Implements: LLR-CFG-026 */
const es_cfg_vl_t *es_config_vl(uint32_t index)
{
    const es_cfg_vl_t *vl = NULL;

    if (cfg_valid && (index < es_config_cfg_global.vl_count)) {
        vl = &es_config_cfg_store->vl[index];
    }
    return vl;
}

/* Implements: LLR-CFG-026 */
const es_cfg_port_t *es_config_port(uint32_t index)
{
    const es_cfg_port_t *port = NULL;

    if (cfg_valid && (index < es_config_cfg_global.port_count)) {
        port = &es_config_cfg_store->port[index];
    }
    return port;
}

/* Implements: LLR-CFG-026 */
const es_cfg_entry_t *es_config_entry(uint32_t index)
{
    const es_cfg_entry_t *entry = NULL;

    if (cfg_valid && (index < es_config_cfg_global.sched_count)) {
        entry = &es_config_cfg_store->entry[index];
    }
    return entry;
}

/* Table path of the start-up glue (after the board checks passed): board_config_area(),
 * netif_supported_speeds(), netif_configured() and board_storage() in this order, then the check of
 * es_config_check() with target ticks_per_ms = hz / 1000, the platform values pf, the storage of
 * the board and the board timing functions board_tx_time_ns() and board_rx_time_ns() as t_ns and
 * r_ns. After a passed check, and only then, the BSP ID warning board_warn_bsp_id(table, board)
 * once when the decoded bsp_id differs from the platform's (a warning: the status stays
 * ES_CFG_RC_OK). */
/* Implements: LLR-CFG-027, LLR-CFG-031 */
static int32_t init_table(uint32_t hz, const board_platform_t *pf, es_cfg_result_t *result)
{
    es_cfg_target_t target;
    uint32_t region_bytes = 0u;
    const uint8_t *table = board_config_area(&region_bytes);
    int32_t rc;

    target.ticks_per_ms = hz / HZ_PER_KHZ;  /* constant divisor, 32-bit operand */
    target.speeds = netif_supported_speeds();
    target.networks = netif_configured();
    target.platform = *pf;
    target.storage = board_storage();
    target.t_ns = &board_tx_time_ns;
    target.r_ns = &board_rx_time_ns;
    rc = check_table(table, region_bytes, &target, result);
    if ((rc == ES_CFG_RC_OK) && (es_config_cfg_global.bsp_id != target.platform.bsp_id)) {
        board_warn_bsp_id(es_config_cfg_global.bsp_id, target.platform.bsp_id);
    }
    return rc;
}

/* Start-up glue: rule group 0 first (board_time_hz() 0 or not a multiple of 1000: 0x100; then
 * wdog_ms of board_platform() below 256: 0x101; before any table byte is read), then the check of
 * es_config_check() on the configuration area with the board values; on a passed check ES_CFG_RC_OK
 * after the BSP ID warning (init_table()); else board_idle() (does not return on the board), and
 * ES_CFG_RC_REJECTED should it return (tables invalid). check_table() gives ES_CFG_RC_BAD_ARG here
 * only for a NULL pointer in the storage of the board, which es_storage.h excludes (target and
 * result are local; hz, a multiple of 1000 that is not 0, gives ticks_per_ms 1 to 4294967): it ends
 * in the same idle with code 0, never in a start. With a correct board board_idle() always gets the
 * code of a failed rule (0x100 to 0x1FF). Nothing else is called: no netif function other than
 * netif_supported_speeds() and netif_configured() (no netif_start(): the caller starts the
 * networks), no board_wdog_start(), no board_fatal(). */
/* Implements: LLR-CFG-027, LLR-CFG-028, LLR-CFG-030.1, LLR-CFG-030.2, LLR-CFG-040 */
int32_t es_config_init(void)
{
    es_cfg_result_t result = { ES_CONFIG_RULE_PASS, 0u };
    const uint32_t hz = board_time_hz();
    int32_t rc = ES_CFG_RC_REJECTED;

    cfg_valid = false;
    if ((hz == 0u) || ((hz % HZ_PER_KHZ) != 0u)) {
        result.rule = ES_CFG_RULE_BOARD_TIME;
    } else {
        const board_platform_t *pf = board_platform();

        if (pf->wdog_ms < WDOG_MIN_MS) {
            result.rule = ES_CFG_RULE_BOARD_WDOG;
        } else {
            rc = init_table(hz, pf, &result);
        }
    }
    if (rc != ES_CFG_RC_OK) {
        board_idle(result.rule, result.detail);
        rc = ES_CFG_RC_REJECTED;
    }
    return rc;
}
