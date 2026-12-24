/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: the duplicate rules of the configuration table check (es_config): vl_id 0x168
 * (LLR-CFG-020.9), port name 0x17C, transmit port 0x17D and receive port 0x17E (LLR-CFG-021.12 to
 * LLR-CFG-021.14), against a reference: the plain search over every pair of records, in this file
 * only (ref_vl_ids(), ref_ports()). For the lowest i, in the order name, transmit, receive, it
 * gives the lowest j below i with a match.
 * Every generated table passes all other rules: es_config_check() has to report the rule, i and j
 * of the reference, and ES_CFG_RC_OK when the reference finds no duplicate. Rule 0x168 belongs to
 * rule group 6, so it is reported before a duplicate port of the same table.
 * After each check the sorted record indices of the VL IDs and of the port addresses are compared
 * with the order of LLR-CFG-054 (expect_sorted()). The order of the names is no longer there: the
 * addresses are sorted after them in the same array; its evidence is the verdict.
 * Tables: all tables of up to 3 ports with few keys and of up to 5 VLs, the sizes at and around
 * the powers of two up to 257 records in several orders, and 24000 tables of up to 200 VLs and
 * ports from a generator with a fixed seed. Where the expected verdict is written down in a case,
 * the reference is held against it too.
 * The check decodes into a fake storage of exactly the counts of each table (fake_storage.h),
 * under AddressSanitizer. Records are written big-endian with the offsets of this file.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "unity.h"
#include "es_config.h"
#include "es_crc32.h"
#include "fake_storage.h"

/* Record sizes and header, VL, port and entry fields (HLR-CFG-003 to HLR-CFG-008). */
#define HDR_BYTES      64u
#define VL_BYTES       16u
#define PORT_BYTES     56u
#define ENTRY_BYTES    8u
#define NAME_BYTES     32u
#define TX             1u
#define RX             2u
#define SAMPLING       1u
#define QUEUING        2u
#define SAP            3u
#define MULTICAST      1u
#define UNICAST        2u
#define ES_USER_ID     0x0102u
#define TX_PARTITION   3u               /* src_partition of every transmit VL */

#define MAX_RECORDS    257u             /* VLs, ports and entries of a table at most */
#define RANDOM_RECORDS 200u             /* of a table of the generator */
#define RANDOM_TABLES  24000u
#define RANDOM_SEED    0x20261214u
#define RX_RING        1024u            /* above the receive frames of MAX_RECORDS VLs (0x195) */
#define ELEMENTS       (4u * MAX_RECORDS)  /* message and body elements: depth 1, one frame */

#define BUF_BYTES (HDR_BYTES + ((VL_BYTES + PORT_BYTES + ENTRY_BYTES) * MAX_RECORDS))

typedef struct {
    uint16_t vl_index, src_udp, dst_udp, dst_user_id;
    uint8_t mode, dir, partition, sub_vl, dst_kind, dst_partition;
    char name[NAME_BYTES];
} t_port_t;

/* Outcome of a check: rule 0 without a duplicate, else the rule and the records i and j. */
typedef struct {
    int32_t rule;
    uint32_t i, j;
} t_verdict_t;

static uint32_t n_vl;
static uint32_t n_port;
static uint16_t vl_id[MAX_RECORDS];
static uint8_t vl_dir[MAX_RECORDS];
static t_port_t port[MAX_RECORDS];
static uint8_t buf[BUF_BYTES];

/* Verdicts since setUp(): tables, per rule, and those reported for the name where the address of
 * port i has a match too (both at the same i), in all and with a lower j than the name. */
static uint32_t count_tables;
static uint32_t count_ok;
static uint32_t count_vl_id;
static uint32_t count_name;
static uint32_t count_tx;
static uint32_t count_rx;
static uint32_t count_tie;
static uint32_t count_tie_higher_j;

/* ------------------------------------------------------------ board and netif functions */

/* es_config_init() is not called here: its board and netif functions end the test. */
static void stub_called(const char *name)
{
    printf("test_es_config_dups: unexpected call of %s\n", name);
    exit(1);
}

const uint8_t *board_config_area(uint32_t *size)
{
    (void)size;
    stub_called("board_config_area()");
    return NULL;
}

uint32_t board_time_hz(void)
{
    stub_called("board_time_hz()");
    return 0u;
}

const board_platform_t *board_platform(void)
{
    stub_called("board_platform()");
    return NULL;
}

uint32_t board_tx_time_ns(uint32_t x, uint32_t s)
{
    (void)x;
    (void)s;
    stub_called("board_tx_time_ns()");
    return 0u;
}

uint32_t board_rx_time_ns(uint32_t k, uint32_t s)
{
    (void)k;
    (void)s;
    stub_called("board_rx_time_ns()");
    return 0u;
}

void board_warn_bsp_id(uint32_t table_id, uint32_t board_id)
{
    (void)table_id;
    (void)board_id;
    stub_called("board_warn_bsp_id()");
}

void board_idle(int32_t code, uint32_t detail)
{
    (void)code;
    (void)detail;
    stub_called("board_idle()");
}

uint32_t netif_supported_speeds(void)
{
    stub_called("netif_supported_speeds()");
    return 0u;
}

uint32_t netif_configured(void)
{
    stub_called("netif_configured()");
    return 0u;
}

/* T(x) and R(k) of the target: 0 ns, so rule group 9 passes. */
static uint32_t zero_ns(uint32_t x, uint32_t s)
{
    (void)x;
    (void)s;
    return 0u;
}

/* ------------------------------------------------------------ table writer */

static void put16(uint32_t off, uint32_t v)
{
    buf[off] = (uint8_t)(v >> 8);
    buf[off + 1u] = (uint8_t)v;
}

static void put32(uint32_t off, uint32_t v)
{
    put16(off, v >> 16);
    put16(off + 2u, v);
}

static void write_header(uint32_t n_sched, uint32_t total)
{
    put32(0u, 0x45534354u);                     /* magic */
    put16(4u, 5u);                              /* format version */
    put16(6u, HDR_BYTES);
    put32(8u, total);
    buf[24] = 1u;                               /* late_reaction, late_m, accident_limit */
    buf[25] = 1u;
    buf[26] = 1u;
    put32(36u, 1000u);                          /* speed */
    put32(40u, 0x03000000u);                    /* mac_const */
    put16(44u, ES_USER_ID);
    buf[46] = 1u;                               /* ip_ttl */
    put16(48u, n_vl);
    put16(50u, n_port);
    put32(52u, n_sched);
    put32(56u, HDR_BYTES);
    put32(60u, HDR_BYTES + (VL_BYTES * n_vl));
    put32(12u, es_crc32(&buf[16], total - 16u));
}

/* VL: Lmax 64, BAG 128 ms, network A. */
static void write_vl(uint32_t o, uint32_t v)
{
    const bool tx = (vl_dir[v] == TX);

    put16(o, vl_id[v]);
    put16(o + 2u, 64u);
    buf[o + 6u] = vl_dir[v];
    buf[o + 7u] = 128u;
    buf[o + 8u] = 1u;
    buf[o + 9u] = tx ? 2u : 0u;                 /* sub_vl_count */
    buf[o + 10u] = tx ? TX_PARTITION : 0u;
    buf[o + 11u] = tx ? 0u : 1u;                /* rx_slots */
}

/* Port: max_msg 1, queue_depth 1 when it has a queue. */
static void write_port(uint32_t o, const t_port_t *p)
{
    put16(o, 1u);
    put16(o + 2u, (p->mode == SAMPLING) ? 0u : 1u);
    put16(o + 4u, p->vl_index);
    put16(o + 6u, p->src_udp);
    put16(o + 8u, p->dst_udp);
    put16(o + 10u, p->dst_user_id);
    buf[o + 12u] = p->mode;
    buf[o + 13u] = p->dir;
    buf[o + 15u] = p->partition;
    buf[o + 16u] = p->sub_vl;
    buf[o + 17u] = p->dst_kind;
    buf[o + 18u] = p->dst_partition;
    memcpy(&buf[o + 24u], p->name, NAME_BYTES);
}

/* Write the table of the VLs and ports: one entry with the TX and RX actions per transmit VL,
 * evenly spread over the period, or one RX entry without a transmit VL. Returns the entries. */
static uint32_t write_table(uint32_t *total)
{
    const uint32_t port_off = HDR_BYTES + (VL_BYTES * n_vl);
    const uint32_t entry_off = port_off + (PORT_BYTES * n_port);
    uint32_t n_tx = 0u;
    uint32_t n_sched;
    uint32_t e = 0u;
    uint32_t i;

    memset(buf, 0, sizeof(buf));
    for (i = 0u; i < n_vl; i++) {
        write_vl(HDR_BYTES + (VL_BYTES * i), i);
        n_tx += (vl_dir[i] == TX) ? 1u : 0u;
    }
    for (i = 0u; i < n_port; i++) {
        write_port(port_off + (PORT_BYTES * i), &port[i]);
    }
    n_sched = (n_tx == 0u) ? 1u : n_tx;
    if (n_tx == 0u) {
        put16(entry_off + 4u, 0xFFFFu);
        buf[entry_off + 6u] = 2u;
    }
    for (i = 0u; i < n_vl; i++) {
        if (vl_dir[i] == TX) {
            const uint32_t o = entry_off + (ENTRY_BYTES * e);
            put32(o, (e * 128000u) / n_sched);
            put16(o + 4u, i);
            buf[o + 6u] = 3u;
            e++;
        }
    }
    *total = entry_off + (ENTRY_BYTES * n_sched);
    write_header(n_sched, *total);
    return n_sched;
}

/* ------------------------------------------------------------ reference: every pair */

/* 0x168: the lowest i, its lowest j < i with the same vl_id. */
static t_verdict_t ref_vl_ids(void)
{
    t_verdict_t v = { 0, 0u, 0u };
    uint32_t i;
    uint32_t j;

    for (i = 1u; (i < n_vl) && (v.rule == 0); i++) {
        for (j = 0u; (j < i) && (v.rule == 0); j++) {
            if (vl_id[j] == vl_id[i]) {
                v.rule = ES_CFG_RULE_VL_ID_DUP;
                v.i = i;
                v.j = j;
            }
        }
    }
    return v;
}

static bool ref_name_same(const t_port_t *a, const t_port_t *b)
{
    return memcmp(a->name, b->name, NAME_BYTES) == 0;
}

static bool ref_tx_same(const t_port_t *a, const t_port_t *b)
{
    return (a->dir == TX) && (b->dir == TX) && (a->vl_index == b->vl_index) &&
           (a->src_udp == b->src_udp) && (a->dst_udp == b->dst_udp) &&
           (a->dst_kind == b->dst_kind) && (a->dst_user_id == b->dst_user_id) &&
           (a->dst_partition == b->dst_partition);
}

static bool ref_rx_same(const t_port_t *a, const t_port_t *b)
{
    return (a->dir == RX) && (b->dir == RX) && (a->vl_index == b->vl_index) &&
           (a->dst_udp == b->dst_udp);
}

/* The lowest j < i that matches port i for the rule, i without a match. */
static uint32_t ref_port_match(uint32_t i, int32_t rule)
{
    uint32_t found = i;
    uint32_t j;

    for (j = 0u; (j < i) && (found == i); j++) {
        const bool same = (rule == ES_CFG_RULE_PORT_NAME_DUP) ? ref_name_same(&port[i], &port[j]) :
                          (rule == ES_CFG_RULE_PORT_TX_DUP) ? ref_tx_same(&port[i], &port[j]) :
                          ref_rx_same(&port[i], &port[j]);
        if (same) {
            found = j;
        }
    }
    return found;
}

/* 0x17C, 0x17D, 0x17E: the lowest i, there the first of the rules with a match, its lowest j. */
static t_verdict_t ref_ports(void)
{
    static const int32_t rules[] = {
        ES_CFG_RULE_PORT_NAME_DUP, ES_CFG_RULE_PORT_TX_DUP, ES_CFG_RULE_PORT_RX_DUP
    };
    t_verdict_t v = { 0, 0u, 0u };
    uint32_t i;
    uint32_t r;

    for (i = 1u; (i < n_port) && (v.rule == 0); i++) {
        for (r = 0u; (r < 3u) && (v.rule == 0); r++) {
            const uint32_t j = ref_port_match(i, rules[r]);
            if (j < i) {
                v.rule = rules[r];
                v.i = i;
                v.j = j;
            }
        }
    }
    return v;
}

static t_verdict_t reference(void)
{
    t_verdict_t v = ref_vl_ids();

    if (v.rule == 0) {
        v = ref_ports();
    }
    return v;
}

/* ------------------------------------------------------------ order of the sort */

/* Fields of port i in the order in which the sort compares them (LLR-CFG-054 rationale). */
static void address_fields(uint32_t i, uint32_t field[6])
{
    const t_port_t *p = &port[i];
    const bool tx = (p->dir == TX);

    field[0] = p->vl_index;
    field[1] = p->dst_udp;
    field[2] = tx ? p->src_udp : 0u;            /* not compared for a receive port */
    field[3] = tx ? p->dst_kind : 0u;
    field[4] = tx ? p->dst_user_id : 0u;
    field[5] = tx ? p->dst_partition : 0u;
}

/* Record a before record b: by the VL ID or by the first address field that differs, at equal
 * fields by the index. */
static bool sorted_before(bool vl, uint32_t a, uint32_t b)
{
    uint32_t fa[6] = { 0u };
    uint32_t fb[6] = { 0u };
    uint32_t k = 0u;

    if (vl) {
        fa[0] = vl_id[a];
        fb[0] = vl_id[b];
    } else {
        address_fields(a, fa);
        address_fields(b, fb);
    }
    while ((k < 5u) && (fa[k] == fb[k])) {
        k++;
    }
    return (fa[k] < fb[k]) || ((fa[k] == fb[k]) && (a < b));
}

/* LLR-CFG-054: the half of work (n elements at 0 and n at n) that the last pass wrote, the second
 * one after an odd number of passes, holds 0 to n - 1 in order: each element below n and before
 * the next one, so none twice. */
static void expect_sorted(bool vl, const uint16_t *work, uint32_t n, int line)
{
    const char *const what = vl ? "order of the VL IDs" : "order of the port addresses";
    const uint16_t *half = work;
    uint32_t width;
    uint32_t k;

    for (width = 1u; width < n; width *= 2u) {
        half = (half == work) ? &work[n] : work;
    }
    for (k = 0u; k < n; k++) {
        UNITY_TEST_ASSERT(half[k] < n, (UNITY_LINE_TYPE)line, what);
        UNITY_TEST_ASSERT((k == 0u) || sorted_before(vl, half[k - 1u], half[k]),
                          (UNITY_LINE_TYPE)line, what);
    }
}

/* ------------------------------------------------------------ one table */

static void count_verdict(t_verdict_t v)
{
    count_tables++;
    switch (v.rule) {
    case 0:
        count_ok++;
        break;
    case ES_CFG_RULE_VL_ID_DUP:
        count_vl_id++;
        break;
    case ES_CFG_RULE_PORT_NAME_DUP: {
        const uint32_t tx = ref_port_match(v.i, ES_CFG_RULE_PORT_TX_DUP);
        const uint32_t rx = ref_port_match(v.i, ES_CFG_RULE_PORT_RX_DUP);
        const uint32_t j = (tx < rx) ? tx : rx;
        count_name++;
        count_tie += (j < v.i) ? 1u : 0u;
        count_tie_higher_j += (j < v.j) ? 1u : 0u;
        break;
    }
    case ES_CFG_RULE_PORT_TX_DUP:
        count_tx++;
        break;
    default:
        count_rx++;
        break;
    }
}

/* Check the table of the VLs and ports: the verdict of es_config_check() is that of the reference,
 * which is returned. A receive VL stays without a port; a VL without a port is made one. */
static t_verdict_t check_table(int line)
{
    bool used[MAX_RECORDS] = { false };
    t_verdict_t ref;
    es_cfg_result_t res = { 0, 0u };
    es_cfg_target_t tgt;
    uint32_t n_sched;
    uint32_t total;
    uint32_t i;
    int32_t rc;
    char text[160];

    for (i = 0u; i < n_port; i++) {
        used[port[i].vl_index] = true;
    }
    for (i = 0u; i < n_vl; i++) {
        vl_dir[i] = used[i] ? vl_dir[i] : RX;
    }
    n_sched = write_table(&total);
    fake_storage_init(n_vl, (n_port == 0u) ? 1u : n_port, n_sched, ELEMENTS, ELEMENTS);
    memset(&tgt, 0, sizeof(tgt));
    tgt.storage = &fake_storage;
    tgt.ticks_per_ms = 3000u;
    tgt.speeds = NETIF_SPEED_1000;
    tgt.networks = 1u;
    tgt.platform.rx_ring[0] = RX_RING;
    tgt.platform.rx_ring_total = RX_RING;
    tgt.platform.rx_dma_bytes = 0xFFFFFFC0u;
    tgt.t_ns = &zero_ns;
    tgt.r_ns = &zero_ns;
    rc = es_config_check(buf, total, &tgt, &res);
    ref = reference();
    count_verdict(ref);
    if ((rc != ((ref.rule == 0) ? ES_CFG_RC_OK : ES_CFG_RC_REJECTED)) || (res.rule != ref.rule) ||
        (res.detail != ((ref.i << 16) | ref.j))) {
        (void)snprintf(text, sizeof(text), "table %u, %u VLs, %u ports: expected 0x%X (%u, %u), "
                       "was %d 0x%X (%u, %u)", (unsigned)count_tables, (unsigned)n_vl,
                       (unsigned)n_port, (unsigned)ref.rule, (unsigned)ref.i, (unsigned)ref.j,
                       (int)rc, (unsigned)res.rule, (unsigned)(res.detail >> 16),
                       (unsigned)(res.detail & 0xFFFFu));
        UNITY_TEST_FAIL((UNITY_LINE_TYPE)line, text);
    }
    expect_sorted(true, fake_storage.vl_sort, n_vl, line);
    if (ref.rule != ES_CFG_RULE_VL_ID_DUP) {    /* else the ports are not looked at */
        expect_sorted(false, fake_storage.port_sort, n_port, line);
    }
    return ref;
}

/* The same, and the verdict is the one written down in the case. */
static void expect_at(int32_t rule, uint32_t i, uint32_t j, int line)
{
    const t_verdict_t v = check_table(line);

    UNITY_TEST_ASSERT_EQUAL_HEX32(rule, v.rule, (UNITY_LINE_TYPE)line, "rule");
    UNITY_TEST_ASSERT_EQUAL_UINT32(i, v.i, (UNITY_LINE_TYPE)line, "i");
    UNITY_TEST_ASSERT_EQUAL_UINT32(j, v.j, (UNITY_LINE_TYPE)line, "j");
}

#define CHECK()            ((void)check_table(__LINE__))
#define EXPECT(r, i, j)    expect_at((r), (i), (j), __LINE__)
#define EXPECT_PASS()      expect_at(0, 0u, 0u, __LINE__)

/* ------------------------------------------------------------ records */

/* n VLs with the IDs 1 to n, the first n_tx of them transmit VLs. */
static void set_vls(uint32_t n, uint32_t n_tx)
{
    uint32_t v;

    n_vl = n;
    for (v = 0u; v < n; v++) {
        vl_id[v] = (uint16_t)(v + 1u);
        vl_dir[v] = (v < n_tx) ? TX : RX;
    }
}

/* Port i on VL v, sampling, with the name "<name>" and the multicast address key a: src_udp
 * 1 + a of a transmit port, dst_udp 1 + a of a receive port. */
static void set_port(uint32_t i, uint32_t v, uint32_t a, uint32_t name)
{
    t_port_t *p = &port[i];
    const bool tx = (vl_dir[v] == TX);

    memset(p, 0, sizeof(*p));
    p->vl_index = (uint16_t)v;
    p->src_udp = tx ? (uint16_t)(1u + a) : 0u;
    p->dst_udp = tx ? 2000u : (uint16_t)(1u + a);
    p->mode = SAMPLING;
    p->dir = vl_dir[v];
    p->partition = TX_PARTITION;
    p->dst_kind = MULTICAST;
    (void)snprintf(p->name, NAME_BYTES, "%u", (unsigned)name);
}

void setUp(void)
{
    memset(port, 0, sizeof(port));
    count_tables = 0u;
    count_ok = 0u;
    count_vl_id = 0u;
    count_name = 0u;
    count_tx = 0u;
    count_rx = 0u;
    count_tie = 0u;
    count_tie_higher_j = 0u;
}

void tearDown(void)
{
}

static void print_counts(const char *what)
{
    printf("%s: %u tables: pass %u, 0x168 %u, 0x17C %u (address at the same i %u, with a lower j "
           "%u), 0x17D %u, 0x17E %u\n", what, (unsigned)count_tables, (unsigned)count_ok,
           (unsigned)count_vl_id, (unsigned)count_name, (unsigned)count_tie,
           (unsigned)count_tie_higher_j, (unsigned)count_tx, (unsigned)count_rx);
}

/* ------------------------------------------------------------ directed cases */

/* LLR-CFG-020.9: verdicts written down: one VL, none equal, all equal, several groups, the pair at
 * both ends and at the last two records, a duplicate VL before any duplicate port. */
static void test_vl_verdicts(void)
{
    static const uint16_t groups[8] = { 9u, 4u, 7u, 2u, 7u, 4u, 9u, 4u };
    uint32_t v;

    n_port = 0u;
    set_vls(1u, 0u);
    EXPECT_PASS();
    set_vls(2u, 0u);
    EXPECT_PASS();
    vl_id[1] = vl_id[0];
    EXPECT(ES_CFG_RULE_VL_ID_DUP, 1u, 0u);
    set_vls(8u, 0u);
    EXPECT_PASS();
    vl_id[7] = vl_id[0];
    EXPECT(ES_CFG_RULE_VL_ID_DUP, 7u, 0u);
    vl_id[7] = vl_id[6];
    EXPECT(ES_CFG_RULE_VL_ID_DUP, 7u, 6u);
    memcpy(vl_id, groups, sizeof(groups));      /* pairs (4, 2), (5, 1), (6, 0), (7, 1) */
    EXPECT(ES_CFG_RULE_VL_ID_DUP, 4u, 2u);
    for (v = 0u; v < 8u; v++) {
        vl_id[v] = 0xFFFFu;
    }
    EXPECT(ES_CFG_RULE_VL_ID_DUP, 1u, 0u);
    set_vls(3u, 1u);                            /* ports 0 and 1 equal, VLs 2 and 0 equal */
    vl_id[2] = vl_id[0];
    n_port = 2u;
    set_port(0u, 0u, 5u, 5u);
    set_port(1u, 0u, 5u, 5u);
    EXPECT(ES_CFG_RULE_VL_ID_DUP, 2u, 0u);
}

/* LLR-CFG-021.12, LLR-CFG-021.13, LLR-CFG-021.14: verdicts written down for 6 ports, 0, 2 and 4 on
 * transmit VL 0, 1, 3 and 5 on receive VL 1: the lowest i of the three rules; at the same i the
 * name before the address, also with a higher j; the lowest j of a group. */
static void test_port_verdicts(void)
{
    uint32_t i;

    set_vls(2u, 1u);
    n_port = 6u;
    for (i = 0u; i < n_port; i++) {
        set_port(i, i % 2u, 10u + i, 20u + i);
    }
    EXPECT_PASS();
    set_port(4u, 0u, 10u, 24u);                 /* address of port 0 */
    EXPECT(ES_CFG_RULE_PORT_TX_DUP, 4u, 0u);
    set_port(4u, 0u, 10u, 23u);                 /* and the name of port 3: higher j */
    EXPECT(ES_CFG_RULE_PORT_NAME_DUP, 4u, 3u);
    set_port(4u, 0u, 12u, 20u);                 /* address of port 2, name of port 0: lower j */
    EXPECT(ES_CFG_RULE_PORT_NAME_DUP, 4u, 0u);
    set_port(3u, 1u, 11u, 23u);                 /* receive pair (3, 1) before (4, 0) */
    EXPECT(ES_CFG_RULE_PORT_RX_DUP, 3u, 1u);
    set_port(3u, 1u, 11u, 22u);                 /* name of port 2 at the same port 3 */
    EXPECT(ES_CFG_RULE_PORT_NAME_DUP, 3u, 2u);
    set_port(2u, 0u, 10u, 22u);                 /* transmit pair (2, 0) before all */
    EXPECT(ES_CFG_RULE_PORT_TX_DUP, 2u, 0u);
    for (i = 0u; i < n_port; i++) {
        set_port(i, i % 2u, 10u + i, 20u + i);
    }
    set_port(5u, 1u, 11u, 25u);                 /* group of receive ports 1, 3, 5 */
    EXPECT(ES_CFG_RULE_PORT_RX_DUP, 5u, 1u);
    set_port(3u, 1u, 11u, 23u);
    EXPECT(ES_CFG_RULE_PORT_RX_DUP, 3u, 1u);
    set_port(5u, 1u, 15u, 20u);                 /* name of port 0 at both ends */
    set_port(3u, 1u, 13u, 23u);
    EXPECT(ES_CFG_RULE_PORT_NAME_DUP, 5u, 0u);
}

/* LLR-CFG-020.9: every table of 1 to 5 VLs with IDs of as many values. */
static void test_small_vls(void)
{
    uint32_t n;

    n_port = 0u;
    for (n = 1u; n <= 5u; n++) {
        uint32_t all = 1u;
        uint32_t k;
        uint32_t v;
        for (v = 0u; v < n; v++) {
            all *= n;
        }
        for (k = 0u; k < all; k++) {
            uint32_t rest = k;
            set_vls(n, 0u);
            for (v = 0u; v < n; v++) {
                vl_id[v] = (uint16_t)(rest % n);
                rest /= n;
            }
            CHECK();
        }
    }
    print_counts("small VLs");
    TEST_ASSERT_EQUAL_UINT32(1u + 4u + 27u + 256u + 3125u, count_tables);
    TEST_ASSERT_EQUAL_UINT32(1u + 2u + 6u + 24u + 120u, count_ok);  /* the permutations */
}

/* LLR-CFG-021.12, LLR-CFG-021.13, LLR-CFG-021.14: every table of 0 to 3 ports, each with one of 3
 * names and one of 3 addresses on a transmit or a receive VL. */
static void test_small_ports(void)
{
    uint32_t all = 1u;

    for (n_port = 0u; n_port <= 3u; n_port++) {
        uint32_t k;
        for (k = 0u; k < all; k++) {
            uint32_t rest = k;
            uint32_t i;
            set_vls(2u, 1u);
            for (i = 0u; i < n_port; i++) {
                set_port(i, rest % 2u, (rest / 2u) % 3u, (rest / 6u) % 3u);
                rest /= 18u;
            }
            CHECK();
        }
        all *= 18u;
    }
    print_counts("small ports");
    TEST_ASSERT_EQUAL_UINT32(1u + 18u + 324u + 5832u, count_tables);
}

/* Key of record i of n in an order: 0 sorted, 1 reversed, 2 all equal, 3 the two halves mixed,
 * 4 half as many keys, each twice. */
#define ORDERS 5u
static uint32_t key_of(uint32_t order, uint32_t i, uint32_t n)
{
    const uint32_t half = (n + 1u) / 2u;
    uint32_t key = i;

    if (order == 1u) {
        key = n - 1u - i;
    } else if (order == 2u) {
        key = 0u;
    } else if (order == 3u) {
        key = ((i % 2u) == 0u) ? (i / 2u) : (half + (i / 2u));
    } else if (order == 4u) {
        key = i % half;
    } else {
        /* sorted: key stays i */
    }
    return key;
}

/* The sizes 1 to MAX_RECORDS at and around the powers of two. */
static uint32_t size_of(uint32_t k)
{
    static const uint32_t sizes[] = {
        1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 15u, 16u, 17u, 31u, 32u, 33u, 63u, 64u, 65u, 127u,
        128u, 129u, 255u, 256u, MAX_RECORDS
    };

    return (k < (uint32_t)(sizeof(sizes) / sizeof(sizes[0]))) ? sizes[k] : 0u;
}

/* LLR-CFG-020.9: each size in each order, and with one pair planted at both ends, at the first and
 * at the last two records. */
static void test_vl_orders(void)
{
    uint32_t k;

    n_port = 0u;
    for (k = 0u; size_of(k) != 0u; k++) {
        const uint32_t n = size_of(k);
        uint32_t order;
        for (order = 0u; order < ORDERS; order++) {
            uint32_t v;
            set_vls(n, 0u);
            for (v = 0u; v < n; v++) {
                vl_id[v] = (uint16_t)(0x00F0u + key_of(order, v, n));
            }
            CHECK();
            if ((n >= 2u) && (order != 2u) && (order != 4u)) {
                const uint16_t last = vl_id[n - 1u];
                vl_id[n - 1u] = vl_id[0];
                EXPECT(ES_CFG_RULE_VL_ID_DUP, n - 1u, 0u);
                vl_id[n - 1u] = vl_id[n - 2u];
                EXPECT(ES_CFG_RULE_VL_ID_DUP, n - 1u, n - 2u);
                vl_id[n - 1u] = last;
                vl_id[1] = vl_id[0];
                EXPECT(ES_CFG_RULE_VL_ID_DUP, 1u, 0u);
            }
        }
    }
    print_counts("VL orders");
}

/* One rule's duplicates planted into the n ports of dup_ports(): port n - 1 equal to port 0, then
 * to port n - 2, then port 1 equal to port 0 (n 2 or more, the keys all different). */
static void plant_port_pairs(int32_t rule, uint32_t n)
{
    const t_port_t last = port[n - 1u];
    const bool name = (rule == ES_CFG_RULE_PORT_NAME_DUP);
    const uint32_t from[3] = { 0u, n - 2u, 0u };
    const uint32_t to[3] = { n - 1u, n - 1u, 1u };
    uint32_t k;

    for (k = 0u; k < 3u; k++) {
        if (name) {
            memcpy(port[to[k]].name, port[from[k]].name, NAME_BYTES);
        } else {
            port[to[k]].src_udp = port[from[k]].src_udp;
            port[to[k]].dst_udp = port[from[k]].dst_udp;
        }
        EXPECT(rule, to[k], from[k]);
        port[n - 1u] = last;
    }
}

/* LLR-CFG-021.12, LLR-CFG-021.13, LLR-CFG-021.14: each size with the names and the addresses in
 * each pair of orders, all ports on one transmit or one receive VL; with all names and addresses
 * different also one pair of names or addresses planted at both ends, at the first and at the last
 * two ports. */
static void test_port_orders(void)
{
    uint32_t k;

    for (k = 0u; size_of(k) != 0u; k++) {
        const uint32_t n = size_of(k);
        uint32_t c;
        for (c = 0u; c < (2u * ORDERS * ORDERS); c++) {
            const uint32_t v = c % 2u;
            const uint32_t by_name = (c / 2u) % ORDERS;
            const uint32_t by_addr = (c / 2u) / ORDERS;
            const int32_t addr_rule = (v == 0u) ? ES_CFG_RULE_PORT_TX_DUP : ES_CFG_RULE_PORT_RX_DUP;
            uint32_t plant;
            for (plant = 0u; plant < 3u; plant++) {
                const bool unique = (by_name != 2u) && (by_name != 4u) && (by_addr != 2u) &&
                                    (by_addr != 4u) && (n >= 2u);
                uint32_t i;
                set_vls(2u, 1u);
                n_port = n;
                for (i = 0u; i < n; i++) {
                    set_port(i, v, key_of(by_addr, i, n), key_of(by_name, i, n));
                }
                if (plant == 0u) {
                    CHECK();
                } else if (unique) {
                    plant_port_pairs((plant == 1u) ? ES_CFG_RULE_PORT_NAME_DUP : addr_rule, n);
                } else {
                    /* duplicates in the table already */
                }
            }
        }
    }
    print_counts("port orders");
}

/* LLR-CFG-021.12: names equal up to their last or from their second character, names that are the
 * begin of another, and names that differ in case: no duplicate reported. */
static void test_near_names(void)
{
    static const char *const names[] = {
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ01234", "ABCDEFGHIJKLMNOPQRSTUVWXYZ01235",
        "BBCDEFGHIJKLMNOPQRSTUVWXYZ01234", "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123", "A", "AB", "a", "B",
        "!", "~"
    };
    const uint32_t n = (uint32_t)(sizeof(names) / sizeof(names[0]));
    uint32_t i;

    set_vls(1u, 1u);
    n_port = n;
    for (i = 0u; i < n; i++) {
        set_port(i, 0u, i, 0u);
        memset(port[i].name, 0, NAME_BYTES);
        memcpy(port[i].name, names[i], strlen(names[i]));
    }
    EXPECT_PASS();
    memcpy(port[n - 1u].name, port[0].name, NAME_BYTES);
    EXPECT(ES_CFG_RULE_PORT_NAME_DUP, n - 1u, 0u);
}

/* LLR-CFG-021.13, LLR-CFG-021.14: pairs of ports that differ in one compared field only (no
 * duplicate reported) and pairs that differ only in fields not compared (reported). */
static void test_near_addresses(void)
{
    uint32_t field;

    for (field = 0u; field < 7u; field++) {
        set_vls(3u, 2u);
        n_port = 3u;
        set_port(0u, 0u, 1u, 0u);
        set_port(1u, 0u, 1u, 1u);
        set_port(2u, 1u, 7u, 2u);               /* VL 1 is a transmit VL too */
        port[0].dst_kind = UNICAST;
        port[0].dst_user_id = 0x0201u;
        port[0].dst_partition = 4u;
        port[1].dst_kind = UNICAST;
        port[1].dst_user_id = 0x0201u;
        port[1].dst_partition = 4u;
        port[1].vl_index = (field == 0u) ? 1u : 0u;
        port[1].src_udp += (field == 1u) ? 256u : 0u;
        port[1].dst_udp += (field == 2u) ? 1u : 0u;
        port[1].dst_user_id += (field == 3u) ? 1u : 0u;
        port[1].dst_partition += (field == 4u) ? 1u : 0u;
        if (field < 5u) {
            EXPECT_PASS();
        } else {
            port[1].mode = (field == 5u) ? QUEUING : SAMPLING;
            EXPECT(ES_CFG_RULE_PORT_TX_DUP, 1u, 0u);
        }
    }
    port[0].dst_user_id = 0u;                   /* only dst_kind differs */
    port[0].dst_partition = 0u;
    port[1].dst_user_id = 0u;
    port[1].dst_partition = 0u;
    port[1].dst_kind = MULTICAST;
    EXPECT_PASS();
    set_vls(2u, 0u);
    n_port = 2u;
    set_port(0u, 0u, 1u, 0u);
    set_port(1u, 0u, 1u, 1u);
    port[1].mode = QUEUING;
    port[1].partition = 9u;
    port[1].dst_kind = UNICAST;
    port[1].dst_user_id = ES_USER_ID;
    port[1].dst_partition = 9u;
    EXPECT(ES_CFG_RULE_PORT_RX_DUP, 1u, 0u);
    port[1].vl_index = 1u;
    EXPECT_PASS();
    port[1].vl_index = 0u;
    port[1].dst_udp += 256u;
    EXPECT_PASS();
}

/* LLR-CFG-021.13: two transmit ports with equal addresses on different sub-VLs of one VL:
 * reported as a duplicate. */
static void test_other_sub_vl(void)
{
    set_vls(1u, 1u);
    n_port = 2u;
    set_port(0u, 0u, 1u, 0u);
    set_port(1u, 0u, 2u, 1u);
    port[1].sub_vl = 1u;
    EXPECT_PASS();
    port[1].src_udp = port[0].src_udp;
    EXPECT(ES_CFG_RULE_PORT_TX_DUP, 1u, 0u);
}

/* LLR-CFG-021.13: two transmit SAP ports (no destination in the record) with the same source port
 * on one VL: 0x17D, before rule 0x199 rejects a transmit SAP port at all. */
static void test_sap_source_port(void)
{
    uint32_t i;

    set_vls(1u, 1u);
    n_port = 2u;
    for (i = 0u; i < n_port; i++) {
        set_port(i, 0u, 1u, i);
        port[i].mode = SAP;
        port[i].dst_udp = 0u;
        port[i].dst_kind = 0u;
    }
    EXPECT(ES_CFG_RULE_PORT_TX_DUP, 1u, 0u);
}

/* ------------------------------------------------------------ generated tables */

static uint32_t random_state;

/* xorshift32, the upper bits folded in; 0 to n - 1 (n 1 or more). */
static uint32_t rnd(uint32_t n)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return (random_state ^ (random_state >> 16)) % n;
}

/* 1 to RANDOM_RECORDS, small sizes as often as large ones. */
static uint32_t random_size(void)
{
    const uint32_t n = 1u + rnd(1u << (1u + rnd(8u)));

    return (n > RANDOM_RECORDS) ? RANDOM_RECORDS : n;
}

/* Keys of n records: sorted, reversed or mixed and all different, or (few) drawn from 1 to 32768
 * values, so from all equal to mostly different. */
static void random_keys(uint32_t *key, uint32_t n, bool few)
{
    const uint32_t values = 1u << rnd(16u);
    const uint32_t order = rnd(4u);
    uint32_t i;

    for (i = 0u; i < n; i++) {
        key[i] = few ? rnd(values) : ((order == 1u) ? (n - 1u - i) : i);
    }
    for (i = n - 1u; (order >= 2u) && (i > 0u); i--) {
        const uint32_t other = rnd(i + 1u);
        const uint32_t k = key[i];
        key[i] = key[other];
        key[other] = k;
    }
}

/* A number of 16 bits for a key below 65535, not 0, different for different keys (the factors have
 * no common divisor with 65535): the keys in the low byte, in the high byte or over both. */
static uint16_t number_of(uint32_t key, uint32_t style)
{
    static const uint32_t factor[3] = { 1u, 256u, 4099u };

    return (uint16_t)(1u + ((key * factor[style]) % 65535u));
}

/* Name for a key: short, 31 characters different at the end or at the begin, or one character
 * repeated (a name is then the begin of others). */
static void set_name(t_port_t *p, uint32_t key, uint32_t style)
{
    memset(p->name, 0, NAME_BYTES);
    if (style == 0u) {
        (void)snprintf(p->name, NAME_BYTES, "P%u", (unsigned)key);
    } else if (style == 1u) {
        (void)snprintf(p->name, NAME_BYTES, "SAME_BEGIN_OF_ALL_NAMES___%05u", (unsigned)key);
    } else if (style == 2u) {
        (void)snprintf(p->name, NAME_BYTES, "%05u___SAME_END_OF_ALL_NAMES__", (unsigned)key);
    } else {
        memset(p->name, (int)(0x21u + ((key / 31u) % 94u)), (key % 31u) + 1u);
    }
}

/* Address for a key: transmit by src_udp, dst_udp, both, dst_user_id or dst_user_id and
 * dst_partition; receive by dst_udp, the fields not compared drawn. */
static void set_address(t_port_t *p, uint32_t key, uint32_t style, uint32_t number)
{
    p->src_udp = 0u;
    p->dst_udp = 2000u;
    p->dst_kind = MULTICAST;
    p->dst_user_id = 0u;
    p->dst_partition = 0u;
    if (p->dir == RX) {
        p->partition = (uint8_t)rnd(32u);
        p->dst_udp = number_of(key, number);
        if (rnd(2u) == 0u) {
            p->dst_kind = UNICAST;
            p->dst_user_id = ES_USER_ID;
            p->dst_partition = p->partition;
        }
    } else {
        p->partition = TX_PARTITION;
        p->src_udp = 1000u;
        if (style == 0u) {
            p->src_udp = number_of(key, number);
        } else if (style == 1u) {
            p->dst_udp = number_of(key, number);
        } else if (style == 2u) {
            p->src_udp = (uint16_t)(1u + (key / 8u));
            p->dst_udp = (uint16_t)(1u + (key % 8u));
        } else {
            p->dst_kind = UNICAST;
            p->dst_user_id = (style == 3u) ? number_of(key, number) : (uint16_t)(key / 32u);
            p->dst_partition = (style == 3u) ? 0u : (uint8_t)(key % 32u);
        }
    }
}

/* The address of port j for port i, with its VL; changed in one field when near. */
static void copy_address(uint32_t i, uint32_t j, bool near)
{
    const t_port_t own = port[i];
    t_port_t *p = &port[i];

    *p = port[j];
    memcpy(p->name, own.name, NAME_BYTES);
    p->mode = own.mode;
    if (near && ((p->dir == RX) || (rnd(2u) == 0u))) {
        p->dst_udp ^= (p->dst_udp == 1u) ? 2u : 1u;
    } else if (near && (p->dst_kind == UNICAST)) {
        p->dst_user_id ^= 256u;
    } else if (near) {
        p->src_udp ^= (p->src_udp == 256u) ? 1u : 256u;
    } else {
        /* equal */
    }
}

/* Records i > j of n: both ends, the last two, the first two or drawn (n 2 or more). */
static void random_pair(uint32_t n, uint32_t *i, uint32_t *j)
{
    const uint32_t where = rnd(6u);

    *i = (where == 2u) ? 1u : (n - 1u);
    *j = (where == 1u) ? (n - 2u) : 0u;
    if (where > 2u) {
        *i = 1u + rnd(n - 1u);
        *j = rnd(*i);
    }
}

static void random_vls(bool dups)
{
    uint32_t key[MAX_RECORDS];
    const uint32_t style = rnd(3u);
    const uint32_t tx_share = rnd(5u);          /* of 4: only receive VLs to only transmit VLs */
    const bool few = dups && (rnd(2u) == 0u);
    uint32_t pairs = dups ? (1u + rnd(3u)) : 0u;
    uint32_t v;

    n_vl = random_size();
    random_keys(key, n_vl, few);
    for (v = 0u; v < n_vl; v++) {
        vl_id[v] = number_of(key[v], style);
        vl_dir[v] = (rnd(4u) < tx_share) ? TX : RX;
    }
    for (; (pairs > 0u) && !few && (n_vl >= 2u); pairs--) {
        uint32_t i;
        uint32_t j;
        random_pair(n_vl, &i, &j);
        vl_id[i] = vl_id[j];
    }
}

/* Ports on the VLs: no duplicate, few keys of the names or of the addresses, or up to 3 planted
 * pairs (name, address, both, or an address that differs in one field). */
static void random_ports(void)
{
    uint32_t name[MAX_RECORDS];
    uint32_t addr[MAX_RECORDS];
    const uint32_t kind = rnd(8u);              /* 0 none, 1 to 4 few, 5 to 7 planted */
    const uint32_t name_style = rnd(4u);
    const uint32_t addr_style = rnd(5u);
    const uint32_t number = rnd(3u);
    const uint32_t vls = 1u + rnd((rnd(2u) == 0u) ? n_vl : 1u);  /* the ports are on the first */
    uint32_t pairs = (kind >= 5u) ? (1u + rnd(3u)) : 0u;
    uint32_t i;

    n_port = (rnd(50u) == 0u) ? 0u : random_size();
    random_keys(name, (n_port == 0u) ? 1u : n_port, (kind == 1u) || (kind == 4u));
    random_keys(addr, (n_port == 0u) ? 1u : n_port, (kind >= 2u) && (kind <= 4u));
    for (i = 0u; i < n_port; i++) {
        t_port_t *p = &port[i];
        p->vl_index = (uint16_t)rnd(vls);
        p->dir = vl_dir[p->vl_index];
        p->mode = (rnd(2u) == 0u) ? SAMPLING : QUEUING;
        set_name(p, name[i], name_style);
        set_address(p, addr[i], addr_style, number);
    }
    for (; (pairs > 0u) && (n_port >= 2u); pairs--) {
        const uint32_t what = rnd(5u);
        uint32_t j;
        random_pair(n_port, &i, &j);
        if (what != 1u) {
            copy_address(i, j, what == 4u);
        }
        if ((what == 1u) || (what == 2u)) {
            memcpy(port[i].name, port[j].name, NAME_BYTES);
        } else if (what == 3u) {
            memcpy(port[i].name, port[rnd(i)].name, NAME_BYTES);
        } else {
            /* the address only */
        }
    }
}

/* LLR-CFG-020.9, LLR-CFG-021.12, LLR-CFG-021.13, LLR-CFG-021.14: RANDOM_TABLES generated tables,
 * one in five with duplicate VL IDs; every verdict often enough, also that of the name at a port
 * whose address has a match with a lower j. */
static void test_random_tables(void)
{
    uint32_t t;

    random_state = RANDOM_SEED;
    for (t = 0u; t < RANDOM_TABLES; t++) {
        random_vls(rnd(5u) == 0u);
        random_ports();
        CHECK();
    }
    print_counts("generated");
    TEST_ASSERT_EQUAL_UINT32(RANDOM_TABLES, count_tables);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(3000u, count_ok);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(3000u, count_vl_id);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(3000u, count_name);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(1500u, count_tx);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(1500u, count_rx);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(1000u, count_tie);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(200u, count_tie_higher_j);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_vl_verdicts);
    RUN_TEST(test_port_verdicts);
    RUN_TEST(test_small_vls);
    RUN_TEST(test_small_ports);
    RUN_TEST(test_vl_orders);
    RUN_TEST(test_port_orders);
    RUN_TEST(test_near_names);
    RUN_TEST(test_near_addresses);
    RUN_TEST(test_other_sub_vl);
    RUN_TEST(test_sap_source_port);
    RUN_TEST(test_random_tables);
    return UNITY_END();
}
