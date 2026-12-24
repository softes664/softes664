/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
#ifndef CORE_ES_CONFIG_PRIV_H
#define CORE_ES_CONFIG_PRIV_H

/*
 * Internal header of the configuration table check (module es_config, split over es_config.c,
 * es_config_vl.c, es_config_port.c, es_config_entry.c, es_config_sort.c, es_config_time.c and
 * es_config_board.c): the decoded table state, the functions, the helpers and the macros the part
 * files share. Included only by these files. Public interface: es_config.h. Thread level, start-up
 * only.
 */
#include <stdbool.h>
#include <stdint.h>
#include "es_config.h"
#include "es_storage.h"
#include "es_byteorder.h"

/* Layout and ranges (HLR-CFG-003 to HLR-CFG-005, HLR-CFG-016, HLR-CFG-017). */
#define ES_CONFIG_RULE_PASS ((int32_t)0)  /* no rule failed (every rule code is 0x100 or above) */
#define ES_CONFIG_US_PER_MS 1000u  /* us of one ms (the BAG unit; ticks per ms of the target) */
#define ES_CONFIG_UDP_OVERHEAD_BYTES 47u /* sampling max_msg <= lmax - 47 (MAC, IP, UDP, SN, FCS) */
#define ES_CONFIG_PARTITION_MAX 31u  /* partition fields of the VL and port records: 0 to 31 */

/* Decoded header (es_config.c): assigned whole by decode_header() of a check whose rule groups 1
 * and 2 passed; then k by rule group 9 (es_config_check_board()), j_ns[] by es_config_derive_j()
 * and ticks_per_ms by es_config_convert_times(). A check refused before (bad argument, rule group
 * 1 or 2) leaves the header of an earlier check in place: valid only after a passed check. */
extern es_cfg_global_t es_config_cfg_global;

/* Storage of the board (es_config.c): set to target->storage by check_table() once the arguments
 * are accepted, before rule group 1 (a check refused for its arguments keeps the pointer of an
 * earlier check; NULL before the first); the rule groups write its tables and work arrays. The
 * decoded tables are valid only after a passed check. */
extern const es_storage_t *es_config_cfg_store;

/* Section offsets of HLR-CFG-003 (VL records at ES_CFG_HEADER_BYTES). */
typedef struct {
    uint32_t port_off;                  /* port records */
    uint32_t entry_off;                 /* schedule entries */
} es_config_layout_t;

/* Layout of the table (es_config.c): set by rule group 4 (check_counts()) of every check that
 * reaches it, read by the record rules of the later groups (es_config_port.c,
 * es_config_entry.c). */
extern es_config_layout_t es_config_cfg_layout;

/* Reader (es_config.c). Writes the rule and the detail (index1 << 16) | index2 of a failed check
 * into *res. */
void es_config_reject(es_cfg_result_t *res, int32_t rule, uint32_t index1, uint32_t index2);

/* True when rule is ES_CONFIG_RULE_PASS; else false, and *res gets rule with detail 0. */
bool es_config_passed(es_cfg_result_t *res, int32_t rule);

/* Returns true when lo <= value <= hi. */
/* Implements: LLR-CFG-020.5, LLR-CFG-020.6, LLR-CFG-020.7, LLR-CFG-021.5, LLR-CFG-021.6,
 * LLR-CFG-021.9 */
static inline bool es_config_in_range(uint32_t value, uint32_t lo, uint32_t hi)
{
    return (value >= lo) && (value <= hi);
}

/* Returns true when the count bytes at p are all 0. */
/* Implements: LLR-CFG-020.8, LLR-CFG-021.11 */
static inline bool es_config_all_zero(const uint8_t *p, uint32_t count)
{
    uint32_t bits = 0u;
    uint32_t i;

    for (i = 0u; i < count; i++) {
        bits |= (uint32_t)es_be_u8(&p[i]);
    }
    return bits == 0u;
}

/* VL records (es_config_vl.c). Rule group 6, records: decodes each VL record of the table at
 * table into the storage and checks it before the next, in index order, the networks against the
 * target networks configured; true when all pass, else false with *res set (detail (i, 0) of the
 * first failed record i; the records after it not decoded). After rule group 4. */
bool es_config_check_vl_records(const uint8_t *table, uint32_t configured, es_cfg_result_t *res);

/* Rule group 6, vl_id unique (after a passed es_config_check_vl_records()): true when no two
 * decoded VL records have the same vl_id, else false with *res set (lowest i with the vl_id of a
 * j < i, detail (i, j)). Overwrites the work array vl_sort of the storage. */
bool es_config_check_vl_ids(es_cfg_result_t *res);

/* Port records (es_config_port.c). Rule group 7, records (after a passed rule group 6): decodes
 * each port record of the table at table into the storage and checks it before the next, in
 * index order; true when all pass, else false with *res set (detail (i, 0) of the first failed
 * record i; the records after it not decoded). */
bool es_config_check_port_records(const uint8_t *table, es_cfg_result_t *res);

/* Rule group 7, duplicates (after a passed es_config_check_port_records()): true when no port
 * name and no port address is used twice, else false with *res set (the first duplicate name or
 * address, the name at the same index; detail (i, j)). Overwrites the work array port_sort of
 * the storage. */
bool es_config_check_port_dups(es_cfg_result_t *res);

/* Rule group 7, transmit VL without port (after a passed es_config_check_port_dups()): true when
 * every transmit VL has a transmit port, else false with *res set (lowest such VL v, detail
 * (v, 0)). Writes tx_port of vl_work of the storage. */
bool es_config_check_vl_ports(es_cfg_result_t *res);

/* Rule group 7, transmit SAP port (after a passed es_config_check_vl_ports(); temporary until
 * transmission through SAP ports is implemented): true when no port is a transmit SAP port, else
 * false with *res set (lowest such port p, detail (p, 0)). */
bool es_config_check_tx_sap(es_cfg_result_t *res);

/* Entries (es_config_entry.c). Rule group 8, entries (after a passed rule group 7): decodes each
 * schedule entry of the table at table into the storage (times still in us) and checks it before
 * the next, in index order; true when all pass, else false with *res set (detail (i, 0) of the
 * first failed entry i; the entries after it not decoded). */
bool es_config_check_entries(const uint8_t *table, es_cfg_result_t *res);

/* Sort (es_config_sort.c). First duplicate of rule among the decoded records 0 to n - 1 (n checked
 * in rule group 4; work: 2 x n elements, overwritten): the lowest index i with an equal record of a
 * lower index, that index in *j; n and *j 0 when there is none. */
uint32_t es_config_first_duplicate(int32_t rule, uint16_t *work, uint32_t n, uint32_t *j);

/* Time (es_config_time.c). ns of one byte on the wire at the speed field mbps (10, 100 or 1000
 * after rule group 3). No side effect. */
uint32_t es_config_ns_per_byte(uint32_t mbps);

/* NETIF_SPEED_* bit of a link speed in Mb/s (10, 100 or 1000), 0 for any other value. */
uint32_t es_config_table_speed_bit(uint32_t mbps);

/* frames(m, v) of a message of m bytes on a VL of Lmax lmax (64 to 1518 after rule group 6) into
 * *frames. Returns false when udiv_u32() refuses (*frames 0 then), else true. */
bool es_config_msg_frames(uint32_t m, uint32_t lmax, uint32_t *frames);

/* nets(v): the number of networks of VL vl (vl not NULL). */
uint32_t es_config_nets_of(const es_cfg_vl_t *vl);

/* Link speed index of the board timing functions for the speed field mbps (10, 100 or 1000 after
 * rule group 3): 0, 1 or 2. */
uint32_t es_config_speed_index(uint32_t mbps);

/* up(t): the time t in ns in ticks of tpm ticks per ms, rounded up, exact; below 2^36. */
uint64_t es_config_ticks_up(uint32_t t, uint32_t tpm);

/* D(a, b) in ticks of tpm ticks per ms between the entries a and b of the decoded schedule (times
 * still in us, increasing after rule group 8; before es_config_convert_times()), P for b = a. */
uint32_t es_config_ticks_between(uint32_t a, uint32_t b, uint32_t tpm);

/* Frames a receive VL of bag_ms ms (a power of two, 1 to 128, after rule group 6) can bring in
 * g_us us (at most 128000). */
uint32_t es_config_rx_frames_in(uint32_t g_us, uint32_t bag_ms);

/* After the last rule passed: every entry time of the storage (us) replaced in place by its time
 * in ticks of tpm ticks per ms, rounded down; ticks_per_ms of the decoded header set to tpm. */
void es_config_convert_times(uint32_t tpm);

/* Board (es_config_board.c). Rule group 7, transmit storage (after the other port rules): true
 * when the transmit ports fit msg_cap and body_cap of the storage, else false with *res set (also
 * when udiv_u32() refuses a frames() quotient). */
bool es_config_check_tx_storage(es_cfg_result_t *res);

/* Rule group 8 preparation (after the entry checks): first sets entries and time_us of vl_work[v]
 * to 0 for every VL v (receive VLs too), then per TX entry of the schedule adds 1 to entries of its
 * VL and writes its time (us) into time_us: the time of the VL's TX entry of the highest index. */
void es_config_vl_last_entries(void);

/* Rule group 8, BAG spacing of the TX entries (after es_config_vl_last_entries()): true when it
 * holds, else false with *res set; updates time_us of vl_work. */
bool es_config_check_vl_spacing(es_cfg_result_t *res);

/* Rule group 8: true when every transmit VL has 128 / bag_ms entries, else false with *res set. */
bool es_config_check_vl_entries(es_cfg_result_t *res);

/* Rule group 9 in its order with the board functions of *target (after rule groups 1 to 8): true
 * when every rule passes, else false with *res set; writes K and the rx_msg work of the storage. */
bool es_config_check_board(const es_cfg_target_t *target, es_cfg_result_t *res);

/* After the last rule passed: writes j_ns[] of the decoded header (J per network). */
void es_config_derive_j(void);

#endif /* CORE_ES_CONFIG_PRIV_H */
