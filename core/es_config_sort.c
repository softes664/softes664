/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Configuration table check, module es_config, sort part (es_config_priv.h): the bottom-up merge
 * sort of record indices and the neighbour comparison of the duplicate rules 0x168, 0x17C, 0x17D
 * and 0x17E (LLR-CFG-054): their time grows with n log2 n, not with the number of pairs. Reads the
 * decoded records, writes only the work array of the storage; thread level, start-up only. Never
 * changes with the table format. The passes of the sort are bounded by the logarithm of a record
 * count checked in rule group 4.
 */
#include <stdbool.h>
#include <stdint.h>
#include "es_config.h"
#include "es_config_priv.h"

/* Sort key of a port address (rules 0x17D and 0x17E): width of the field below another one. */
#define U16_BITS            16u
#define U8_BITS             8u

/*
 * Duplicate rules 0x168 (vl_id), 0x17C (port name), 0x17D and 0x17E (port address): the record
 * indices are sorted by the fields the rule compares, so records with equal fields become
 * neighbours and only neighbours are compared at the end. The functions take the rule code to
 * choose the fields; ES_CFG_RULE_PORT_TX_DUP stands for both address rules.
 */

/* Order of two numbers: below 0 when a is below b, 0 when they are equal, above 0 else. */
/* Implements: LLR-CFG-020.9, LLR-CFG-021.12, LLR-CFG-021.13, LLR-CFG-021.14, LLR-CFG-054 */
static int32_t number_order(uint32_t a, uint32_t b)
{
    int32_t order = 0;

    if (a < b) {
        order = -1;
    } else if (a > b) {
        order = 1;
    } else {
        /* equal: order stays 0 */
    }
    return order;
}

/* Order of the names of a and b, decided by the first of the 32 bytes that differs. */
/* Implements: LLR-CFG-021.12, LLR-CFG-054 */
static int32_t name_order(const es_cfg_port_t *a, const es_cfg_port_t *b)
{
    int32_t order = 0;
    bool same = true;       /* no different byte so far */
    uint32_t k;

    for (k = 0u; (k < ES_CFG_NAME_BYTES) && same; k++) {
        order = number_order((uint8_t)a->name[k], (uint8_t)b->name[k]);
        same = (order == 0);
    }
    return order;
}

/* Order of the addresses of a and b: vl_index, dst_udp, then for transmit ports src_udp, dst_kind,
 * dst_user_id, dst_partition; fields next to each other in this order are compared as one number.
 * Ports on the same VL have its direction (LLR-CFG-021.4), so the direction of a is that of b when
 * the further fields are compared, and a transmit port is never equal to a receive port. */
/* Implements: LLR-CFG-021.13, LLR-CFG-021.14, LLR-CFG-054 */
static int32_t address_order(const es_cfg_port_t *a, const es_cfg_port_t *b)
{
    int32_t order = number_order(((uint32_t)a->vl_index << U16_BITS) | a->dst_udp,
                                 ((uint32_t)b->vl_index << U16_BITS) | b->dst_udp);

    if ((order == 0) && (a->dir == (uint8_t)ES_CFG_DIR_TX)) {
        order = number_order(((uint32_t)a->src_udp << U8_BITS) | a->dst_kind,
                             ((uint32_t)b->src_udp << U8_BITS) | b->dst_kind);
        if (order == 0) {
            order = number_order(((uint32_t)a->dst_user_id << U8_BITS) | a->dst_partition,
                                 ((uint32_t)b->dst_user_id << U8_BITS) | b->dst_partition);
        }
    }
    return order;
}

/* Order of the records a and b (VL records for 0x168, else port records) by the fields of rule. */
/* Implements: LLR-CFG-020.9, LLR-CFG-021.12, LLR-CFG-021.13, LLR-CFG-021.14, LLR-CFG-054 */
static int32_t record_order(int32_t rule, uint16_t a, uint16_t b)
{
    int32_t order;

    if (rule == ES_CFG_RULE_VL_ID_DUP) {
        order = number_order(es_config_cfg_store->vl[a].vl_id, es_config_cfg_store->vl[b].vl_id);
    } else if (rule == ES_CFG_RULE_PORT_NAME_DUP) {
        order = name_order(&es_config_cfg_store->port[a], &es_config_cfg_store->port[b]);
    } else {
        order = address_order(&es_config_cfg_store->port[a], &es_config_cfg_store->port[b]);
    }
    return order;
}

/* One pass of the merge sort (sort_records() fills it once per pass): the rule whose fields order
 * the records, the half of the work that holds the runs and the half the pass writes. */
typedef struct {
    int32_t rule;                       /* duplicate rule: the fields of the order */
    const uint16_t *from;               /* sorted runs of the pass */
    uint16_t *to;                       /* merged runs of the pass */
} sort_pass_t;

/* Merge the sorted runs pass->from[lo .. mid - 1] and pass->from[mid .. hi - 1] into
 * pass->to[lo .. hi - 1] (lo < mid <= hi; mid equal to hi: no right run, the left one is copied).
 * At equal fields the left element goes first: it has the lower record index. hi - lo steps of one
 * element, each with one comparison at most, made only while both runs have elements left. */
/* Implements: LLR-CFG-054 */
static void merge_runs(const sort_pass_t *pass, uint32_t lo, uint32_t mid, uint32_t hi)
{
    const uint16_t *const from = pass->from;
    uint16_t *const to = pass->to;
    uint32_t left = lo;
    uint32_t right = mid;
    uint32_t k;

    for (k = lo; k < hi; k++) {
        if ((right == hi) ||
            ((left < mid) && (record_order(pass->rule, from[left], from[right]) <= 0))) {
            to[k] = from[left];
            left++;
        } else {
            to[k] = from[right];
            right++;
        }
    }
}

/* The lower of a and b. */
/* Implements: LLR-CFG-054 */
static uint32_t lower_of(uint32_t a, uint32_t b)
{
    return (a < b) ? a : b;
}

/*
 * Sort the record indices 0 to n - 1 by the fields of rule, equal ones by index: a merge sort from
 * runs of one element upwards. The halves of work, n elements at 0 and n at n, hold the order in
 * turn; returns the one with the result.
 * Bounds: n is a count checked in rule group 4, at most 65535. The width doubles each pass, so
 * there are p passes, p the smallest integer with 2^p not below n: at most 16, none for n of 0 or
 * 1. A pass writes each of the n elements once. Merging two runs of m elements together takes at
 * most m - 1 comparisons, and n - 1 such merges turn n runs into one: at most n x p - n + 1
 * comparisons for n of 1 or more (45057 for 4096), none for 0. The last width can be 65536, the
 * sums stay below 2^17.
 */
/* Implements: LLR-CFG-054 */
static const uint16_t *sort_records(int32_t rule, uint16_t *work, uint32_t n)
{
    uint16_t *from = work;
    uint16_t *to = &work[n];
    uint32_t width;
    uint32_t i;

    for (i = 0u; i < n; i++) {
        from[i] = (uint16_t)i;
    }
    for (width = 1u; width < n; width *= 2u) {
        uint16_t *const sorted = to;
        const sort_pass_t pass = { rule, from, to };

        for (i = 0u; i < n; i += 2u * width) {
            merge_runs(&pass, i, lower_of(i + width, n), lower_of(i + (2u * width), n));
        }
        to = from;
        from = sorted;
    }
    return from;
}

/*
 * First duplicate of rule among the records 0 to n - 1: returns the lowest index i with an equal
 * record of a lower index and that index in *j, or n (*j 0) when there is none; work: 2 x n
 * elements. Of a group of equal records j0 < j1 < j2 .. only j1 can be the lowest i, and its
 * neighbour j0 is the only lower one. After the sort n - 1 steps for n of 1 or more (none for 0),
 * each with one comparison at most: with those of the sort at most n x p for one call.
 */
/* Implements: LLR-CFG-020.9, LLR-CFG-021.12, LLR-CFG-021.13, LLR-CFG-021.14, LLR-CFG-054 */
uint32_t es_config_first_duplicate(int32_t rule, uint16_t *work, uint32_t n, uint32_t *j)
{
    const uint16_t *sorted = sort_records(rule, work, n);
    uint32_t i = n;
    uint32_t k;

    *j = 0u;
    for (k = 1u; k < n; k++) {
        if ((sorted[k] < i) && (record_order(rule, sorted[k - 1u], sorted[k]) == 0)) {
            i = sorted[k];
            *j = sorted[k - 1u];
        }
    }
    return i;
}
