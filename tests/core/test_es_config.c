/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: start-up check of the configuration table (es_config, format version 5: the time
 * of each schedule entry in us from the period start), rule groups 1 to 9 (group 9: TX and entry
 * spacing by T, RX room and K by R, RX load, receive buffers), the conversion of the entry times
 * into ticks (rounded down), decoded tables and accessors, and the start-up glue es_config_init()
 * (rule group 0 first) with fake board and netif functions (link-time symbols of this file, below).
 * Tables are byte arrays written by the big-endian writer of this file (own offsets, from
 * HLR-CFG-003 to HLR-CFG-008; not shared with es_config.c). Built four times by the Makefile, each
 * with a storage of other capacities (TEST_VL_CAP, TEST_PORT_CAP, TEST_ENTRY_CAP): those of the
 * SABRE Lite (test_es_config, under AddressSanitizer), small ones (test_es_config_small) and the
 * largest an ES can have (test_es_config_wide: 65534 VLs, 65535 ports and entries, under
 * AddressSanitizer), so the "count = capacity passes, capacity + 1 fails" cases run at each, all
 * with lib/udiv.c (es_config calls udiv_u32() for frames(m, v) of the transmit storage and receive
 * buffer rules), and with the small capacities and -DES_CONFIG_TEST_REFUSED
 * (test_es_config_refused): lib/udiv.c is not linked, a fake udiv_u32() of this file (below) gives
 * the real quotient or refuses every division (mode set by the case), so the refusal outcome of
 * frames(m, v) is executed.
 * Every check runs on a heap copy of exactly region bytes at an odd address (exact_copy()): under
 * AddressSanitizer a read at or after region_bytes aborts the test, and no table is aligned.
 * The check decodes into the storage of tests/core/fake/fake_storage.c: arrays of exactly the
 * capacities of the build or of the case, filled with 0xA5 (new_storage()); the message and body
 * elements are as many as on the SABRE Lite (rule 0x19A uses their numbers, no check the arrays).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "unity.h"
#include "es_config.h"
#include "es_crc32.h"
#include "fake_storage.h"
#include "frames_ref.h"
#ifdef ES_CONFIG_TEST_REFUSED
#include "udiv.h"
#endif

/* Smallest capacities the fixtures of this file fit (the small build test_es_config_small): the
 * fixture arrays below are sized by them, and fixtures such as tbl_rx_only() (128 entries) and good
 * tables of 129 entries write a fixed number of records. */
#if (TEST_VL_CAP < 3u) || (TEST_PORT_CAP < 3u) || (TEST_ENTRY_CAP < 130u)
#error "test_es_config: the fixtures need 3 VLs, 3 ports and 130 entries"
#endif

/* ------------------------------------------------------------ table writer (test data) */

/* Header offsets (HLR-CFG-004). */
#define H_MAGIC        0u
#define H_VERSION      4u
#define H_HEADER_SIZE  6u
#define H_TOTAL_SIZE   8u
#define H_CRC          12u
#define H_CONFIG_ID    16u
#define H_BSP_ID       20u
#define H_LATE_REACTION 24u
#define H_LATE_M       25u
#define H_ACCIDENT_LIMIT 26u
#define H_RESERVED27   27u    /* reserved u8 = 0 */
#define H_RESERVED28   28u    /* reserved u32 = 0 */
#define H_RESERVED32   32u    /* reserved u32 = 0 */
#define H_SPEED        36u
#define H_MAC_CONST    40u
#define H_USER_ID      44u
#define H_IP_TTL       46u
#define H_IP_TOS       47u
#define H_VL_COUNT     48u
#define H_PORT_COUNT   50u
#define H_SCHED_COUNT  52u
#define H_VL_OFF       56u
#define H_PORT_OFF     60u

/* Record sizes and VL, port and entry field offsets (HLR-CFG-003, 005, 006, 008, 031). */
#define HDR_BYTES      64u
#define VL_BYTES       16u
#define PORT_BYTES     56u
#define ENTRY_BYTES    8u
#define NAME_BYTES     32u

#define V_ID           0u
#define V_LMAX         2u
#define V_RESERVED4    4u     /* 4 and 5 */
#define V_DIR          6u
#define V_BAG          7u
#define V_NETWORKS     8u
#define V_SUB_VL_COUNT 9u
#define V_SRC_PART     10u
#define V_RX_SLOTS     11u
#define V_RESERVED     12u    /* 12 to 15 */

#define P_MAX_MSG      0u
#define P_DEPTH        2u
#define P_VL_INDEX     4u
#define P_SRC_UDP      6u
#define P_DST_UDP      8u
#define P_DST_USER_ID  10u
#define P_MODE         12u
#define P_DIR          13u
#define P_RESERVED14   14u    /* reserved u8 = 0 */
#define P_PARTITION    15u
#define P_SUB_VL       16u
#define P_DST_KIND     17u
#define P_DST_PART     18u
#define P_RESERVED     19u    /* 19 to 23 */
#define P_NAME         24u

#define E_TIME         0u
#define E_VL_INDEX     4u
#define E_ACTIONS      6u
#define E_RESERVED     7u

/* Field values (HLR-CFG-005, 006, 008). */
#define TX             1u
#define RX             2u
#define NET_A          1u
#define NET_B          2u
#define SAMPLING       1u
#define QUEUING        2u
#define SAP            3u
#define MULTICAST      1u
#define UNICAST        2u
#define ACT_TX         1u
#define ACT_RX         2u
#define ACT_BIT2       4u     /* an unknown bit: no action of the format */
#define NO_VL          0xFFFFu
#define LATE_CONTINUE  1u     /* late_reaction values */
#define LATE_ACCIDENT  2u

/* Test platform: SABRE Lite counter rate (3000 ticks per ms), ES set of link speeds 10, 100 and
 * 1000 Mb/s, network A configured, B not configured. Table times in us from the period start, the
 * period 128000 us; ROWS and ROW only place the fixture entries (128 steps of 1000 us; the format
 * has no rows); STEP: the short distance of the fixtures (10 us). */
#define TPM            3000u
#define HZ             (TPM * 1000u)
#define ROWS           128u
#define ROW            1000u
#define PERIOD         (ROWS * ROW)
#define TIME_MAX       (PERIOD - 1u)  /* largest entry time, us */
#define STEP           10u
#define TPM_MAX        4294967u
#define SPEEDS_ALL     (NETIF_SPEED_10 | NETIF_SPEED_100 | NETIF_SPEED_1000)
#define RX_DMA_LARGE   0xFFFFFFC0u  /* largest RX DMA area, a multiple of 64 (test default) */
#define RX_BUF         1536u        /* ES_CFG_RX_BUF_BYTES (HLR-CFG-037), own value */
#define BSP_ID_BASE    0x5A000001u  /* bsp_id of the base tables and of the test platform */

/* Buffer for a table one record above every capacity, plus slack. */
#define BUF_BYTES (HDR_BYTES + (VL_BYTES * (TEST_VL_CAP + 1u)) + \
                   (PORT_BYTES * (TEST_PORT_CAP + 1u)) + \
                   (ENTRY_BYTES * (TEST_ENTRY_CAP + 1u)) + 64u)

typedef struct {
    uint32_t config_id, bsp_id, reserved28, reserved32, mac_const;
    uint32_t speed;
    uint16_t user_id;
    uint8_t late_reaction, late_m, accident_limit, reserved27;
    uint8_t ip_ttl, ip_tos;
    uint32_t vl_count, port_count, sched_count;
} t_hdr_t;

typedef struct {
    uint16_t vl_id, lmax;
    uint8_t dir, bag_ms, networks, sub_vl_count, src_partition, rx_slots;
} t_vl_t;

typedef struct {
    uint16_t max_msg, queue_depth, vl_index, src_udp, dst_udp, dst_user_id;
    uint8_t mode, dir, partition, sub_vl, dst_kind, dst_partition;
    char name[NAME_BYTES];
} t_port_t;

typedef struct {
    uint32_t time;                      /* us from the period start */
    uint16_t vl_index;
    uint8_t actions;
} t_entry_t;

static t_hdr_t hdr;
static t_vl_t vls[TEST_VL_CAP + 1u];
static t_port_t ports[TEST_PORT_CAP + 1u];
static t_entry_t ents[TEST_ENTRY_CAP + 1u];
static uint8_t buf[BUF_BYTES];
static uint8_t *heap_buf;               /* exact_copy(): region + 1 bytes */
static es_cfg_target_t tgt;
static es_cfg_result_t res;

static void put8(uint32_t off, uint32_t v)
{
    buf[off] = (uint8_t)v;
}

static void put16(uint32_t off, uint32_t v)
{
    buf[off] = (uint8_t)(v >> 8);
    buf[off + 1u] = (uint8_t)v;
}

static void put32(uint32_t off, uint32_t v)
{
    buf[off] = (uint8_t)(v >> 24);
    buf[off + 1u] = (uint8_t)(v >> 16);
    buf[off + 2u] = (uint8_t)(v >> 8);
    buf[off + 3u] = (uint8_t)v;
}

static uint32_t get32(uint32_t off)
{
    return ((uint32_t)buf[off] << 24) | ((uint32_t)buf[off + 1u] << 16) |
           ((uint32_t)buf[off + 2u] << 8) | (uint32_t)buf[off + 3u];
}

/* Recompute the CRC over offset 16 to total_size - 1 (total_size as it is in the buffer). */
static void seal(void)
{
    uint32_t total = get32(H_TOTAL_SIZE);

    if (total > BUF_BYTES) {
        total = BUF_BYTES;
    }
    if (total > 16u) {
        put32(H_CRC, es_crc32(&buf[16], total - 16u));
    }
}

/* Change one field and recompute the CRC. */
static void set8(uint32_t off, uint32_t v)
{
    put8(off, v);
    seal();
}

static void set16(uint32_t off, uint32_t v)
{
    put16(off, v);
    seal();
}

static void set32(uint32_t off, uint32_t v)
{
    put32(off, v);
    seal();
}

static uint32_t vl_at(uint32_t i)
{
    return HDR_BYTES + (VL_BYTES * i);
}

static uint32_t port_at(uint32_t i)
{
    return HDR_BYTES + (VL_BYTES * hdr.vl_count) + (PORT_BYTES * i);
}

static uint32_t entry_at(uint32_t i)
{
    return port_at(hdr.port_count) + (ENTRY_BYTES * i);
}

static void write_records(void)
{
    uint32_t i;

    for (i = 0u; i < hdr.vl_count; i++) {
        uint32_t o = vl_at(i);
        put16(o + V_ID, vls[i].vl_id);
        put16(o + V_LMAX, vls[i].lmax);
        put8(o + V_DIR, vls[i].dir);
        put8(o + V_BAG, vls[i].bag_ms);
        put8(o + V_NETWORKS, vls[i].networks);
        put8(o + V_SUB_VL_COUNT, vls[i].sub_vl_count);
        put8(o + V_SRC_PART, vls[i].src_partition);
        put8(o + V_RX_SLOTS, vls[i].rx_slots);
    }
    for (i = 0u; i < hdr.port_count; i++) {
        uint32_t o = port_at(i);
        put16(o + P_MAX_MSG, ports[i].max_msg);
        put16(o + P_DEPTH, ports[i].queue_depth);
        put16(o + P_VL_INDEX, ports[i].vl_index);
        put16(o + P_SRC_UDP, ports[i].src_udp);
        put16(o + P_DST_UDP, ports[i].dst_udp);
        put16(o + P_DST_USER_ID, ports[i].dst_user_id);
        put8(o + P_MODE, ports[i].mode);
        put8(o + P_DIR, ports[i].dir);
        put8(o + P_PARTITION, ports[i].partition);
        put8(o + P_SUB_VL, ports[i].sub_vl);
        put8(o + P_DST_KIND, ports[i].dst_kind);
        put8(o + P_DST_PART, ports[i].dst_partition);
        memcpy(&buf[o + P_NAME], ports[i].name, NAME_BYTES);
    }
}

/* Schedule entries (HLR-CFG-008: time, vl_index, actions, reserved byte 0). */
static void write_schedule(void)
{
    uint32_t i;

    for (i = 0u; i < hdr.sched_count; i++) {
        uint32_t o = entry_at(i);
        put32(o + E_TIME, ents[i].time);
        put16(o + E_VL_INDEX, ents[i].vl_index);
        put8(o + E_ACTIONS, ents[i].actions);
    }
}

/* Write the table of hdr, vls, ports and ents into buf with its layout and CRC; returns its
 * size. */
static uint32_t build(void)
{
    uint32_t total = entry_at(hdr.sched_count);

    memset(buf, 0, sizeof(buf));
    put32(H_MAGIC, 0x45534354u);
    put16(H_VERSION, 5u);
    put16(H_HEADER_SIZE, HDR_BYTES);
    put32(H_TOTAL_SIZE, total);
    put32(H_CONFIG_ID, hdr.config_id);
    put32(H_BSP_ID, hdr.bsp_id);
    put8(H_LATE_REACTION, hdr.late_reaction);
    put8(H_LATE_M, hdr.late_m);
    put8(H_ACCIDENT_LIMIT, hdr.accident_limit);
    put8(H_RESERVED27, hdr.reserved27);
    put32(H_RESERVED28, hdr.reserved28);
    put32(H_RESERVED32, hdr.reserved32);
    put32(H_SPEED, hdr.speed);
    put32(H_MAC_CONST, hdr.mac_const);
    put16(H_USER_ID, hdr.user_id);
    put8(H_IP_TTL, hdr.ip_ttl);
    put8(H_IP_TOS, hdr.ip_tos);
    put16(H_VL_COUNT, hdr.vl_count);
    put16(H_PORT_COUNT, hdr.port_count);
    put32(H_SCHED_COUNT, hdr.sched_count);
    put32(H_VL_OFF, vl_at(0u));
    put32(H_PORT_OFF, port_at(0u));
    write_records();
    write_schedule();
    seal();
    return total;
}

/* ------------------------------------------------------------ base tables */

static void base_header(void)
{
    memset(&hdr, 0, sizeof(hdr));
    hdr.config_id = 0x00C0FFEEu;
    hdr.bsp_id = BSP_ID_BASE;                   /* any value: no rule */
    hdr.late_reaction = LATE_CONTINUE;
    hdr.late_m = 1u;
    hdr.accident_limit = 1u;
    hdr.speed = 100u;
    hdr.mac_const = 0x03000000u;
    hdr.user_id = 0x0102u;
    hdr.ip_ttl = 1u;
    hdr.ip_tos = 0u;
}

/* Table without any VL: no port, one RX entry at 0. Rejected by ES_CFG_RULE_VL_COUNT_ZERO
 * (0x144, the last rule of group 4: a table needs at least one VL, no idle entry); the base only of
 * cases that reject before the end of rule group 4. */
static void tbl_empty(void)
{
    base_header();
    hdr.sched_count = 1u;
    ents[0].time = 0u;
    ents[0].vl_index = NO_VL;
    ents[0].actions = ACT_RX;
    (void)build();
}

static void set_vl(uint32_t i, uint16_t id, uint8_t dir, uint16_t lmax, uint8_t bag, uint8_t nets)
{
    memset(&vls[i], 0, sizeof(vls[i]));
    vls[i].vl_id = id;
    vls[i].dir = dir;
    vls[i].lmax = lmax;
    vls[i].bag_ms = bag;
    vls[i].networks = nets;
    vls[i].sub_vl_count = (dir == TX) ? 1u : 0u;
    vls[i].rx_slots = (dir == RX) ? 1u : 0u;
}

static void set_port_name(uint32_t i, const char *name)
{
    memset(ports[i].name, 0, NAME_BYTES);
    memcpy(ports[i].name, name, strlen(name));
}

/* One transmit sampling port (multicast, max_msg 17, partition = src_partition of its
 * VL) on each transmit VL of vls[0 .. hdr.vl_count - 1], port i on the i-th transmit VL (src_udp
 * 1000 + i, name "TX_<i>"); port_count = the number of transmit VLs. Tables built with it pass the
 * rules 0x198 (LLR-CFG-043) and 0x199 (LLR-CFG-044). */
static void tx_ports_all(void)
{
    uint32_t n = 0u;
    uint32_t v;

    for (v = 0u; v < hdr.vl_count; v++) {
        if (vls[v].dir == TX) {
            char name[NAME_BYTES];
            memset(&ports[n], 0, sizeof(ports[n]));
            ports[n].max_msg = 17u;
            ports[n].vl_index = (uint16_t)v;
            ports[n].src_udp = (uint16_t)(1000u + n);
            ports[n].dst_udp = 2000u;
            ports[n].mode = SAMPLING;
            ports[n].dir = TX;
            ports[n].partition = vls[v].src_partition;
            ports[n].dst_kind = MULTICAST;
            (void)snprintf(name, sizeof(name), "TX_%u", (unsigned)n);
            set_port_name(n, name);
            n++;
        }
    }
    hdr.port_count = n;
}

/* The smallest valid table: one transmit VL (BAG 128 ms, Lmax 64, network A) with one transmit
 * sampling port and one entry at 0 with the TX and RX actions (rule 0x194 needs an RX entry). */
static void tbl_one_tx(void)
{
    base_header();
    hdr.vl_count = 1u;
    set_vl(0u, 10u, TX, 64u, 128u, NET_A);
    vls[0].src_partition = 1u;
    hdr.port_count = 1u;
    memset(&ports[0], 0, sizeof(ports[0]));
    ports[0].max_msg = 17u;
    ports[0].vl_index = 0u;
    ports[0].src_udp = 1000u;
    ports[0].dst_udp = 2000u;
    ports[0].mode = SAMPLING;
    ports[0].dir = TX;
    ports[0].partition = 1u;
    ports[0].dst_kind = MULTICAST;
    set_port_name(0u, "TX_PORT");
    hdr.sched_count = 1u;
    ents[0].time = 0u;
    ents[0].vl_index = 0u;
    ents[0].actions = ACT_TX | ACT_RX;
    (void)build();
}

/* RX only: one receive VL (BAG 2 ms, Lmax 1518, network A, one reassembly slot) with one receive
 * queuing port and an RX entry every 1000 us from 0 (entry i at i x 1000 us). */
static void tbl_rx_only(void)
{
    uint32_t i;

    base_header();
    hdr.vl_count = 1u;
    set_vl(0u, 20u, RX, 1518u, 2u, NET_A);
    hdr.port_count = 1u;
    memset(&ports[0], 0, sizeof(ports[0]));
    ports[0].max_msg = 100u;
    ports[0].queue_depth = 4u;
    ports[0].vl_index = 0u;
    ports[0].dst_udp = 3000u;
    ports[0].mode = QUEUING;
    ports[0].dir = RX;
    ports[0].partition = 2u;
    ports[0].dst_kind = MULTICAST;
    set_port_name(0u, "RX_PORT");
    hdr.sched_count = ROWS;
    for (i = 0u; i < ROWS; i++) {
        ents[i].time = i * ROW;
        ents[i].vl_index = NO_VL;
        ents[i].actions = ACT_RX;
    }
    (void)build();
}

/*
 * Table of many records (at or above the capacities): n_vl - 1 transmit VLs (BAG 128 ms,
 * Lmax 64, network A at 1000 Mb/s: wire time 672 ns, below the 1 us of the shortest distance) and
 * one receive VL (the last), n_port transmit sampling ports on the transmit VLs, n_sched entries
 * spread evenly over the 128000 us of the period in whole us (entry i at floor(i x 128000 /
 * n_sched): times 1 us or more apart for n_sched up to 65536). Every entry has the RX action (no
 * entry without an action), the first n_vl - 1 also the TX action of VL i. Valid only for
 * n_vl - 1 <= n_sched (one TX entry per VL) and n_vl - 1 <= n_port (port i on VL i modulo
 * n_vl - 1: a transmit port on every transmit VL, rule 0x198).
 */
static void tbl_max(uint32_t n_vl, uint32_t n_port, uint32_t n_sched)
{
    uint32_t n_tx = n_vl - 1u;
    uint32_t i;

    base_header();
    hdr.speed = 1000u;
    hdr.vl_count = n_vl;
    for (i = 0u; i < n_tx; i++) {
        set_vl(i, (uint16_t)(i + 1u), TX, 64u, 128u, NET_A);
    }
    set_vl(n_tx, (uint16_t)n_vl, RX, 64u, 128u, NET_A);
    hdr.port_count = n_port;
    for (i = 0u; i < n_port; i++) {
        char name[NAME_BYTES];
        memset(&ports[i], 0, sizeof(ports[i]));
        ports[i].max_msg = 1u;
        ports[i].vl_index = (uint16_t)(i % n_tx);
        ports[i].src_udp = (uint16_t)(i + 1u);
        ports[i].dst_udp = 1u;
        ports[i].mode = SAMPLING;
        ports[i].dir = TX;
        ports[i].dst_kind = MULTICAST;
        (void)snprintf(name, sizeof(name), "P%u", (unsigned)i);
        set_port_name(i, name);
    }
    hdr.sched_count = n_sched;
    for (i = 0u; i < n_sched; i++) {
        ents[i].time = (uint32_t)(((uint64_t)i * PERIOD) / n_sched);
        ents[i].vl_index = (i < n_tx) ? (uint16_t)i : NO_VL;
        ents[i].actions = (i < n_tx) ? (ACT_TX | ACT_RX) : ACT_RX;
    }
    (void)build();
}

/* ------------------------------------------------------------ fakes of es_config_init() */

/* Link-time fakes of the board.h and netif.h functions es_config_init() may call. Each call is
 * logged in order; board_fatal(), netif_start() and board_wdog_start() are logged too so a call
 * would be seen (LLR-CFG-028). board_idle() returns here (the real one does not): the tests check
 * that nothing follows it. */
typedef enum {
    CALL_AREA, CALL_HZ, CALL_PLATFORM, CALL_SPEEDS, CALL_NETS, CALL_IDLE, CALL_FATAL, CALL_START,
    CALL_WDOG, CALL_NETIF_OTHER, CALL_WARN, CALL_STORAGE
} t_call_t;

#define LOG_MAX 32u

static t_call_t call_log[LOG_MAX];
static uint32_t call_count;
static const uint8_t *fake_area;
static uint32_t fake_area_size;
static uint32_t fake_hz;
static board_platform_t fake_platform;
static uint32_t fake_speeds;
static uint32_t fake_networks;
static int32_t idle_code;
static uint32_t idle_detail;
static uint32_t fake_tx_ns;
static uint32_t fake_tx_x;
static uint32_t fake_tx_s;
static uint32_t fake_rx_ns;
static uint32_t fake_rx_k;
static uint32_t warn_table_id;
static uint32_t warn_board_id;

static void log_call(t_call_t call)
{
    if (call_count < LOG_MAX) {
        call_log[call_count] = call;
    }
    call_count++;
}

static uint32_t calls_of(t_call_t call)
{
    uint32_t n = 0u;
    uint32_t i;

    for (i = 0u; (i < call_count) && (i < LOG_MAX); i++) {
        if (call_log[i] == call) {
            n++;
        }
    }
    return n;
}

const uint8_t *board_config_area(uint32_t *size)
{
    log_call(CALL_AREA);
    if (size != NULL) {
        *size = fake_area_size;
    }
    return fake_area;
}

uint32_t board_time_hz(void)
{
    log_call(CALL_HZ);
    return fake_hz;
}

const board_platform_t *board_platform(void)
{
    log_call(CALL_PLATFORM);
    return &fake_platform;
}

uint32_t netif_supported_speeds(void)
{
    log_call(CALL_SPEEDS);
    return fake_speeds;
}

uint32_t netif_configured(void)
{
    log_call(CALL_NETS);
    return fake_networks;
}

/* board_storage() of fake_storage.c: logged. */
static void log_storage(void)
{
    log_call(CALL_STORAGE);
}

/* Board timing functions: es_config_init() passes their addresses as target t_ns and r_ns.
 * board_tx_time_ns() gives fake_tx_ns for every argument and keeps the last ones;
 * board_rx_time_ns() gives fake_rx_ns for every k (0: the receive rules pass with the test
 * platform) and keeps the last k. Not logged: their calls are not part of the call log of
 * es_config_init() (LLR-CFG-027). */
uint32_t board_tx_time_ns(uint32_t x, uint32_t s)
{
    fake_tx_x = x;
    fake_tx_s = s;
    return fake_tx_ns;
}

uint32_t board_rx_time_ns(uint32_t k, uint32_t s)
{
    (void)s;
    fake_rx_k = k;
    return fake_rx_ns;
}

/* BSP ID warning (LLR-CFG-031): logged with its two arguments. */
void board_warn_bsp_id(uint32_t table_id, uint32_t board_id)
{
    log_call(CALL_WARN);
    warn_table_id = table_id;
    warn_board_id = board_id;
}

void board_idle(int32_t code, uint32_t detail)
{
    log_call(CALL_IDLE);
    idle_code = code;
    idle_detail = detail;
}

void board_fatal(int32_t code, uint32_t detail)
{
    (void)code;
    (void)detail;
    log_call(CALL_FATAL);
}

int32_t netif_start(netif_id_t net, uint32_t mbps)
{
    (void)net;
    (void)mbps;
    log_call(CALL_START);
    return NETIF_RC_OK;
}

int32_t board_wdog_start(uint32_t timeout_ms)
{
    (void)timeout_ms;
    log_call(CALL_WDOG);
    return 0;
}

/* The other netif.h functions: logged as CALL_NETIF_OTHER (es_config calls none of them,
 * LLR-CFG-027, LLR-CFG-028); defined so that a call would link and be seen. */
int32_t netif_init(void)
{
    log_call(CALL_NETIF_OTHER);
    return NETIF_RC_OK;
}

int32_t netif_tx_submit(netif_id_t net, const uint8_t *frame, uint32_t len)
{
    (void)net;
    (void)frame;
    (void)len;
    log_call(CALL_NETIF_OTHER);
    return NETIF_RC_OK;
}

int32_t netif_tx_poll(netif_id_t net, netif_tx_status_t *status)
{
    (void)net;
    (void)status;
    log_call(CALL_NETIF_OTHER);
    return NETIF_RC_OK;
}

int32_t netif_link(netif_id_t net, bool *up)
{
    (void)net;
    (void)up;
    log_call(CALL_NETIF_OTHER);
    return NETIF_RC_OK;
}

int32_t netif_stop(netif_id_t net)
{
    (void)net;
    log_call(CALL_NETIF_OTHER);
    return NETIF_RC_OK;
}

void netif_fatal_stop(void)
{
    log_call(CALL_NETIF_OTHER);
}

#ifdef ES_CONFIG_TEST_REFUSED
/* Fake of lib/ udiv_u32() (link-time symbol of this file; lib/udiv.c not linked in this build).
 * Mode UDIV_FAKE_REAL (set by fakes_reset(), with the counters 0): the udiv.h contract with the
 * quotient and remainder of the host operators / and % (test-local, not the code of lib/udiv.c).
 * UDIV_FAKE_REFUSE_ALL refuses every division, UDIV_FAKE_REFUSE_CALL only call number
 * udiv_refuse_call (1 = the first call after udiv_calls was set to 0): UDIV_RC_DIV_ZERO, nothing
 * written (the refusal of the udiv.h contract). No caller passes a NULL output or a divisor 0 (no
 * case for them here). */
typedef enum { UDIV_FAKE_REAL, UDIV_FAKE_REFUSE_ALL, UDIV_FAKE_REFUSE_CALL } t_udiv_mode_t;

static t_udiv_mode_t udiv_mode;
static uint32_t udiv_refusals;              /* divisions refused since fakes_reset() or a case */
static uint32_t udiv_calls;                 /* calls since fakes_reset() or a case */
static uint32_t udiv_refuse_call;           /* the call UDIV_FAKE_REFUSE_CALL refuses (1 = first) */

int32_t udiv_u32(uint32_t n, uint32_t d, uint32_t *q, uint32_t *r)
{
    int32_t rc = UDIV_RC_OK;

    udiv_calls++;
    if ((udiv_mode == UDIV_FAKE_REFUSE_ALL) ||
        ((udiv_mode == UDIV_FAKE_REFUSE_CALL) && (udiv_calls == udiv_refuse_call))) {
        udiv_refusals++;
        rc = UDIV_RC_DIV_ZERO;
    } else {
        *q = n / d;
        *r = n % d;
    }
    return rc;
}
#endif /* ES_CONFIG_TEST_REFUSED */

/* Fakes as the SABRE Lite build (ES set 10, 100 and 1000 Mb/s, network A only), platform values as
 * the check target of setUp(), configuration area = the test table buffer. */
static void fakes_reset(void)
{
    memset(call_log, 0, sizeof(call_log));
    call_count = 0u;
    fake_area = buf;
    fake_area_size = BUF_BYTES;
    fake_hz = HZ;
    fake_platform = tgt.platform;
    fake_speeds = SPEEDS_ALL;
    fake_networks = NET_A;
    fake_storage_called = &log_storage;
    idle_code = 0;
    idle_detail = 0u;
    fake_tx_ns = 0u;
    fake_tx_x = 0xFFFFFFFFu;
    fake_tx_s = 0xFFFFFFFFu;
    fake_rx_ns = 0u;
    fake_rx_k = 0xFFFFFFFFu;
    warn_table_id = 0u;
    warn_board_id = 0u;
#ifdef ES_CONFIG_TEST_REFUSED
    udiv_mode = UDIV_FAKE_REAL;
    udiv_refusals = 0u;
    udiv_calls = 0u;
    udiv_refuse_call = 0u;
#endif
}


/* ------------------------------------------------------------ expectations */

#define RESULT_UNTOUCHED_RULE   0x7FFF
#define RESULT_UNTOUCHED_DETAIL 0xA5A5A5A5u

/* Copy of the first region bytes of src (bytes beyond BUF_BYTES 0) into a heap block that ends
 * exactly after them, at an odd address (block offset 1); src NULL: nothing copied. Valid until
 * the next call or tearDown(). */
static const uint8_t *exact_copy(const uint8_t *src, uint32_t region)
{
    uint32_t n = (region < BUF_BYTES) ? region : BUF_BYTES;

    free(heap_buf);
    heap_buf = calloc((size_t)region + 1u, 1u);
    TEST_ASSERT_NOT_NULL(heap_buf);
    if (src != NULL) {
        memcpy(&heap_buf[1], src, n);
    }
    return &heap_buf[1];
}

static int32_t run_check(uint32_t region)
{
    res.rule = RESULT_UNTOUCHED_RULE;
    res.detail = RESULT_UNTOUCHED_DETAIL;
    return es_config_check(exact_copy(buf, region), region, &tgt, &res);
}

static void expect_ok_at(uint32_t region, int line)
{
    UNITY_TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_OK, run_check(region), line, "status");
    UNITY_TEST_ASSERT_EQUAL_INT32(RESULT_UNTOUCHED_RULE, res.rule, line, "result written on OK");
    UNITY_TEST_ASSERT_EQUAL_HEX32(RESULT_UNTOUCHED_DETAIL, res.detail, line, "result written");
}

/* Codes of retired rules, not used again (HLR-CFG rule groups) and never reported. Checked for
 * every rejection of this file. */
static bool retired_code(int32_t rule)
{
    static const int32_t retired[] = {
        0x130, 0x131, 0x150, 0x153, 0x154, 0x155, 0x156, 0x166, 0x169, 0x176, 0x17F, 0x180,
        0x181, 0x182, 0x183, 0x187, 0x189, 0x18A, 0x18C, 0x18D, 0x18E, 0x190, 0x191
    };
    bool found = false;
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(retired) / sizeof(retired[0])); i++) {
        if (rule == retired[i]) {
            found = true;
        }
    }
    return found;
}

static void expect_reject_at(uint32_t region, int32_t rule, uint32_t i1, uint32_t i2, int line)
{
    UNITY_TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_REJECTED, run_check(region), line, "status");
    UNITY_TEST_ASSERT(!retired_code(res.rule), line, "retired rule code reported");
    UNITY_TEST_ASSERT_EQUAL_HEX32(rule, res.rule, line, "rule");
    UNITY_TEST_ASSERT_EQUAL_HEX32((i1 << 16) | i2, res.detail, line, "detail");
}

#define EXPECT_OK()              expect_ok_at(BUF_BYTES, __LINE__)
#define EXPECT_REJECT(r, a, b)   expect_reject_at(BUF_BYTES, (r), (a), (b), __LINE__)

/* T(x) of the test target per link speed index s (LLR-CFG-035): t_zero[s] ns for x = 0, else
 * t_fix[s] + t_byte[s] x x ns (BOARD_NS_NONE when above it, and for an index above 2); 0 ns at
 * every index by default (every spacing of rule group 9 passes). The arguments of the last call are
 * kept (t_last_x, t_last_s). */
#define SPEED_IDX_COUNT 3u
static uint32_t t_zero[SPEED_IDX_COUNT];
static uint32_t t_fix[SPEED_IDX_COUNT];
static uint32_t t_byte[SPEED_IDX_COUNT];
static uint32_t t_last_x;
static uint32_t t_last_s;

static uint32_t test_t_ns(uint32_t x, uint32_t s)
{
    uint64_t t = BOARD_NS_NONE;

    t_last_x = x;
    t_last_s = s;
    if (s < SPEED_IDX_COUNT) {
        t = (x == 0u) ? t_zero[s] : (t_fix[s] + ((uint64_t)t_byte[s] * x));
    }
    return (t > BOARD_NS_NONE) ? BOARD_NS_NONE : (uint32_t)t;
}

/* R(k) of the test target (LLR-CFG-035): r_tab[k] for k below r_tab_len, else r_zero + r_byk x k
 * (BOARD_NS_NONE when above it), the same at every speed index; 0 ns by default. Each call is
 * counted (r_calls) and its arguments kept (r_last_k, r_last_s; r_max_k the largest k). */
#define R_TAB_MAX 8u
static uint32_t r_tab[R_TAB_MAX];
static uint32_t r_tab_len;
static uint32_t r_zero;
static uint32_t r_byk;
static uint32_t r_calls;
static uint32_t r_last_k;
static uint32_t r_last_s;
static uint32_t r_max_k;

static uint32_t test_r_ns(uint32_t k, uint32_t s)
{
    uint64_t r = (uint64_t)r_zero + ((uint64_t)r_byk * k);

    r_calls++;
    r_last_k = k;
    r_last_s = s;
    if (k > r_max_k) {
        r_max_k = k;
    }
    if (k < r_tab_len) {
        r = r_tab[k];
    }
    return (r > BOARD_NS_NONE) ? BOARD_NS_NONE : (uint32_t)r;
}

/* R(k) = zero + byk x k at every speed index, no table. */
static void set_r(uint32_t zero, uint32_t byk)
{
    r_zero = zero;
    r_byk = byk;
    r_tab_len = 0u;
}

/* T(x) of the test target at every speed index: T(0) = zero, T(x) = fix + byte x x for x > 0. */
static void set_t(uint32_t zero, uint32_t fix, uint32_t byte)
{
    uint32_t s;

    for (s = 0u; s < SPEED_IDX_COUNT; s++) {
        t_zero[s] = zero;
        t_fix[s] = fix;
        t_byte[s] = byte;
    }
}

#define ELEMENTS  16384u     /* message and body elements of the SABRE Lite (LLR-BOARD-126) */

/* New storage of these capacities and ELEMENTS message and body elements, every byte 0xA5. */
static void new_storage(uint32_t vl_cap, uint32_t port_cap, uint32_t entry_cap)
{
    fake_storage_init(vl_cap, port_cap, entry_cap, ELEMENTS, ELEMENTS);
}

/* Other message and body capacities for rule 0x19A; the two arrays, which the check does not touch,
 * keep their lengths. */
static void set_elements(uint32_t msg_cap, uint32_t body_cap)
{
    fake_storage.msg_cap = msg_cap;
    fake_storage.body_cap = body_cap;
}

void setUp(void)
{
    new_storage(TEST_VL_CAP, TEST_PORT_CAP, TEST_ENTRY_CAP);
    memset(&tgt, 0, sizeof(tgt));
    tgt.storage = &fake_storage;
    tgt.ticks_per_ms = TPM;
    tgt.speeds = SPEEDS_ALL;
    tgt.networks = NET_A;
    tgt.platform.wdog_ms = 500u;                /* passes rule 0x101 of es_config_init() */
    tgt.platform.bsp_id = BSP_ID_BASE;          /* equal to base_header(): no BSP ID warning */
    tgt.platform.rx_ring[0] = 64u;              /* SABRE Lite: ring A 64 frames, B none */
    tgt.platform.rx_ring_total = 64u;
    tgt.platform.rx_dma_bytes = RX_DMA_LARGE;   /* the receive buffers of every fixture fit */
    tgt.t_ns = &test_t_ns;
    tgt.r_ns = &test_r_ns;
    set_t(0u, 0u, 0u);
    t_last_x = 0xFFFFFFFFu;
    t_last_s = 0xFFFFFFFFu;
    set_r(0u, 0u);
    r_calls = 0u;
    r_last_k = 0xFFFFFFFFu;
    r_last_s = 0xFFFFFFFFu;
    r_max_k = 0u;
    fakes_reset();
}

void tearDown(void)
{
    free(heap_buf);
    heap_buf = NULL;
}

/* ------------------------------------------------------------ LLR-CFG-013, LLR-CFG-014 */

static void tbl_ports(void);
static void tbl_starts(uint32_t tpm, uint32_t s1, uint32_t s2);
static void tbl_tx_at(uint32_t speed, uint16_t lmax, uint32_t start);

/* LLR-CFG-013, LLR-CFG-014: the base tables pass every rule (the smallest valid table, RX only,
 * ports); the result is not written (at an odd address, as every check of this file: any
 * alignment). */
static void test_base_tables_pass(void)
{
    tbl_one_tx();
    EXPECT_OK();
    tbl_rx_only();
    EXPECT_OK();
    tbl_ports();
    EXPECT_OK();
}

/* LLR-CFG-013: target or result NULL, target t_ns or r_ns NULL: ES_CFG_RC_BAD_ARG, nothing read
 * (a table of 0 readable bytes), result not written, tables invalid (after a passed check). */
static void test_bad_arg(void)
{
    const uint8_t *none;

    tbl_empty();
    res.rule = RESULT_UNTOUCHED_RULE;
    res.detail = RESULT_UNTOUCHED_DETAIL;
    TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_BAD_ARG, es_config_check(buf, BUF_BYTES, NULL, &res));
    TEST_ASSERT_EQUAL_INT32(RESULT_UNTOUCHED_RULE, res.rule);
    TEST_ASSERT_EQUAL_HEX32(RESULT_UNTOUCHED_DETAIL, res.detail);
    TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_BAD_ARG, es_config_check(buf, BUF_BYTES, &tgt, NULL));
    TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_BAD_ARG, es_config_check(NULL, BUF_BYTES, NULL, NULL));
    tbl_one_tx();
    EXPECT_OK();
    none = exact_copy(NULL, 0u);
    tgt.t_ns = NULL;
    TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_BAD_ARG, es_config_check(none, BUF_BYTES, &tgt, &res));
    TEST_ASSERT_EQUAL_INT32(RESULT_UNTOUCHED_RULE, res.rule);
    TEST_ASSERT_NULL(es_config_global());
    tgt.t_ns = &test_t_ns;
    tgt.r_ns = NULL;
    TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_BAD_ARG, es_config_check(none, BUF_BYTES, &tgt, &res));
    tgt.t_ns = NULL;
    TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_BAD_ARG, es_config_check(none, BUF_BYTES, &tgt, &res));
    TEST_ASSERT_EQUAL_INT32(RESULT_UNTOUCHED_RULE, res.rule);
    TEST_ASSERT_EQUAL_HEX32(RESULT_UNTOUCHED_DETAIL, res.detail);
    tgt.t_ns = &test_t_ns;
    tgt.r_ns = &test_r_ns;
    EXPECT_OK();
}

/* LLR-CFG-013: a NULL table is checked as a region of 0 bytes. */
static void test_null_table(void)
{
    res.rule = RESULT_UNTOUCHED_RULE;
    TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_REJECTED, es_config_check(NULL, BUF_BYTES, &tgt, &res));
    TEST_ASSERT_EQUAL_HEX32(ES_CFG_RULE_REGION_SIZE, res.rule);
    TEST_ASSERT_EQUAL_HEX32(0u, res.detail);
}

/* LLR-CFG-014: tables that fail checks of two neighbouring rule groups at once: the code reported
 * for each pair (magic and version, CRC and reserved field, then groups 3 to 9). */
static void test_group_order(void)
{
    tbl_one_tx();
    put32(H_MAGIC, 0u);
    put16(H_VERSION, 1u);                       /* magic before version, no CRC fix */
    EXPECT_REJECT(ES_CFG_RULE_MAGIC, 0u, 0u);
    tbl_one_tx();
    put32(H_RESERVED28, 1u);                    /* CRC (group 2) before the reserved field */
    EXPECT_REJECT(ES_CFG_RULE_CRC, 0u, 0u);
    tbl_one_tx();
    put32(H_RESERVED28, 1u);
    put32(H_SCHED_COUNT, 0u);
    seal();                                     /* group 3 before group 4 */
    EXPECT_REJECT(ES_CFG_RULE_HDR_RESERVED, 0u, 0u);
    tbl_one_tx();
    put32(H_SCHED_COUNT, 0u);
    put8(H_LATE_REACTION, 0u);
    seal();                                     /* group 4 before group 5 */
    EXPECT_REJECT(ES_CFG_RULE_SCHED_COUNT, 0u, 0u);
    tbl_empty();
    set8(H_LATE_REACTION, 0u);                  /* no VL (group 4) before group 5 */
    EXPECT_REJECT(ES_CFG_RULE_VL_COUNT_ZERO, 0u, 0u);
    tbl_one_tx();
    put8(H_LATE_REACTION, 0u);
    put8(vl_at(0u) + V_DIR, 0u);
    seal();                                     /* group 5 before group 6 */
    EXPECT_REJECT(ES_CFG_RULE_LATE_REACTION, 0u, 0u);
    tbl_one_tx();
    put8(vl_at(0u) + V_DIR, 0u);
    put8(port_at(0u) + P_MODE, 0u);
    seal();                                     /* group 6 before group 7 */
    EXPECT_REJECT(ES_CFG_RULE_VL_DIR, 0u, 0u);
    tbl_one_tx();
    put8(port_at(0u) + P_MODE, 0u);
    put8(entry_at(0u) + E_ACTIONS, 0u);
    seal();                                     /* group 7 before group 8 */
    EXPECT_REJECT(ES_CFG_RULE_PORT_MODE, 0u, 0u);
    tbl_one_tx();
    put8(entry_at(0u) + E_ACTIONS, 0u);
    seal();
    set_t(BOARD_NS_NONE, BOARD_NS_NONE, 0u);    /* group 8 before group 9 */
    EXPECT_REJECT(ES_CFG_RULE_ACTIONS, 0u, 0u);
}

/* ------------------------------------------------------------ group 1 (LLR-CFG-015) */

/* LLR-CFG-015: region below 64 bytes. */
static void test_region_size(void)
{
    tbl_empty();
    expect_reject_at(0u, ES_CFG_RULE_REGION_SIZE, 0u, 0u, __LINE__);
    expect_reject_at(63u, ES_CFG_RULE_REGION_SIZE, 0u, 0u, __LINE__);
}

/* LLR-CFG-015: total_size 0, 15, 63 and above the region; at the region size it passes. */
static void test_total_size(void)
{
    uint32_t total;

    tbl_one_tx();
    set32(H_TOTAL_SIZE, 0u);
    EXPECT_REJECT(ES_CFG_RULE_TOTAL_SIZE, 0u, 0u);
    set32(H_TOTAL_SIZE, 15u);
    EXPECT_REJECT(ES_CFG_RULE_TOTAL_SIZE, 0u, 0u);
    set32(H_TOTAL_SIZE, 63u);
    EXPECT_REJECT(ES_CFG_RULE_TOTAL_SIZE, 0u, 0u);
    total = build();
    expect_reject_at(total - 1u, ES_CFG_RULE_TOTAL_SIZE, 0u, 0u, __LINE__);
    expect_ok_at(total, __LINE__);
    /* 64 bytes in a region of 64: group 1 passes, the layout rule fails */
    set32(H_TOTAL_SIZE, 64u);
    expect_reject_at(64u, ES_CFG_RULE_LAYOUT, 0u, 0u, __LINE__);
}

/* LLR-CFG-015: an all-zero region (no table loaded) fails the size rule. */
static void test_all_zero(void)
{
    memset(buf, 0, sizeof(buf));
    EXPECT_REJECT(ES_CFG_RULE_TOTAL_SIZE, 0u, 0u);
}

/* ------------------------------------------------------------ group 2 (LLR-CFG-016) */

/* HLR-CFG-014, LLR-CFG-016: a wrong magic; format versions 0 to 6 (the earlier formats 1 to 4
 * among them), of which only 5 passes; header sizes 63 and 65; version and header size wrong
 * together. */
static void test_identity(void)
{
    tbl_one_tx();
    set32(H_MAGIC, 0x45534355u);
    EXPECT_REJECT(ES_CFG_RULE_MAGIC, 0u, 0u);
    tbl_one_tx();
    set16(H_VERSION, 0u);
    EXPECT_REJECT(ES_CFG_RULE_VERSION, 0u, 0u);
    set16(H_VERSION, 1u);
    EXPECT_REJECT(ES_CFG_RULE_VERSION, 0u, 0u);
    set16(H_VERSION, 2u);
    EXPECT_REJECT(ES_CFG_RULE_VERSION, 0u, 0u);
    set16(H_VERSION, 3u);
    EXPECT_REJECT(ES_CFG_RULE_VERSION, 0u, 0u);
    set16(H_VERSION, 4u);
    EXPECT_REJECT(ES_CFG_RULE_VERSION, 0u, 0u);
    set16(H_VERSION, 6u);
    EXPECT_REJECT(ES_CFG_RULE_VERSION, 0u, 0u);
    set16(H_VERSION, 5u);
    EXPECT_OK();
    set16(H_HEADER_SIZE, 63u);
    EXPECT_REJECT(ES_CFG_RULE_HEADER_SIZE, 0u, 0u);
    set16(H_HEADER_SIZE, 65u);
    EXPECT_REJECT(ES_CFG_RULE_HEADER_SIZE, 0u, 0u);
    set16(H_VERSION, 1u);                       /* version before header size */
    EXPECT_REJECT(ES_CFG_RULE_VERSION, 0u, 0u);
}

/* LLR-CFG-016: CRC: a bit flipped in the first and in the last covered byte, in the byte after
 * the table (passes) and in the CRC field. */
static void test_crc(void)
{
    uint32_t total;

    tbl_one_tx();
    total = get32(H_TOTAL_SIZE);
    buf[16] ^= 0x01u;
    EXPECT_REJECT(ES_CFG_RULE_CRC, 0u, 0u);
    buf[16] ^= 0x01u;
    EXPECT_OK();
    buf[total - 1u] ^= 0x80u;
    EXPECT_REJECT(ES_CFG_RULE_CRC, 0u, 0u);
    buf[total - 1u] ^= 0x80u;
    buf[total] ^= 0xFFu;                        /* byte after the table: not covered */
    EXPECT_OK();
    put32(H_CRC, get32(H_CRC) + 1u);
    EXPECT_REJECT(ES_CFG_RULE_CRC, 0u, 0u);
}

/* ------------------------------------------------------------ group 3 (LLR-CFG-017) */

/* HLR-CFG-015, HLR-CFG-029, LLR-CFG-017.2: the reserved header bytes 27 to 35 one at a time with
 * 0x01 and 0x80, 1000 in the whole word at 28 and at 32, two fields at once, each also with a wrong
 * speed (reported instead); bsp_id 0 and 0xFFFFFFFF and another board rate pass. */
static void test_hdr_reserved(void)
{
    uint32_t b;

    for (b = H_RESERVED27; b < H_SPEED; b++) {
        tbl_one_tx();
        set8(b, 0x01u);
        EXPECT_REJECT(ES_CFG_RULE_HDR_RESERVED, 0u, 0u);
        set8(b, 0x80u);
        EXPECT_REJECT(ES_CFG_RULE_HDR_RESERVED, 0u, 0u);
    }
    tbl_one_tx();
    set32(H_RESERVED28, 1000u);                 /* 1000 in the whole word */
    EXPECT_REJECT(ES_CFG_RULE_HDR_RESERVED, 0u, 0u);
    set32(H_SPEED, 0u);                         /* speed before the reserved field */
    EXPECT_REJECT(ES_CFG_RULE_SPEED, 0u, 0u);
    tbl_one_tx();
    set32(H_RESERVED32, ROW);                   /* 1000 in the whole word */
    EXPECT_REJECT(ES_CFG_RULE_HDR_RESERVED, 0u, 0u);
    set32(H_RESERVED28, 1000u);                 /* two fields: the same rule and detail */
    set8(H_RESERVED27, 0xFFu);
    EXPECT_REJECT(ES_CFG_RULE_HDR_RESERVED, 0u, 0u);
    set32(H_SPEED, 0u);                         /* speed before the reserved fields */
    EXPECT_REJECT(ES_CFG_RULE_SPEED, 0u, 0u);
    tbl_one_tx();
    set32(H_BSP_ID, 0xFFFFFFFFu);               /* bsp_id: any value */
    EXPECT_OK();
    set32(H_BSP_ID, 0u);
    EXPECT_OK();
    tgt.ticks_per_ms = TPM + 1u;                /* another board rate: no table rule */
    EXPECT_OK();
}

/* The smallest valid table (tbl_one_tx()) with the given speed field, checked with target ticks
 * per ms tpm. */
static void speed_table(uint32_t tpm, uint32_t speed)
{
    tgt.ticks_per_ms = tpm;
    tbl_one_tx();
    hdr.speed = speed;
    (void)build();
}

/* LLR-CFG-017: the speed field: 10, 100 and 1000 against target ES sets with and without their bit
 * (alone, all speeds, all bits, the other two, none), and a list of other values (the NETIF_SPEED_*
 * bit values and 100 in the upper half of the word among them) against every set. */
static void test_speed(void)
{
    static const uint32_t speeds[] = { 10u, 100u, 1000u };
    static const uint32_t bits[] = { NETIF_SPEED_10, NETIF_SPEED_100, NETIF_SPEED_1000 };
    static const uint32_t bad[] = {
        0u, 1u, 2u, 4u, 9u, 11u, 99u, 101u, 999u, 1001u, 10000u, 0x00640000u, 0x80000064u,
        0xFFFFFFFFu
    };
    uint32_t i;

    for (i = 0u; i < 3u; i++) {
        speed_table(TPM, speeds[i]);
        tgt.speeds = SPEEDS_ALL;
        EXPECT_OK();
        tgt.speeds = bits[i];
        EXPECT_OK();
        tgt.speeds = 0xFFFFFFFFu;
        EXPECT_OK();
        tgt.speeds = SPEEDS_ALL & ~bits[i];
        EXPECT_REJECT(ES_CFG_RULE_SPEED, 0u, 0u);
        tgt.speeds = 0u;
        EXPECT_REJECT(ES_CFG_RULE_SPEED, 0u, 0u);
    }
    for (i = 0u; i < (uint32_t)(sizeof(bad) / sizeof(bad[0])); i++) {
        speed_table(TPM, bad[i]);
        tgt.speeds = SPEEDS_ALL;
        EXPECT_REJECT(ES_CFG_RULE_SPEED, 0u, 0u);
        tgt.speeds = 0xFFFFFFFFu;
        EXPECT_REJECT(ES_CFG_RULE_SPEED, 0u, 0u);
    }
}

/* ------------------------------------------------------------ group 4 (LLR-CFG-018) */

/* HLR-CFG-016, LLR-CFG-018: every count at its capacity passes rule group 4, all three at once: the
 * table of all-zero records fails at the first VL rule, with one byte more or less at the layout
 * rule (a table that passes: test_storage_full()). */
static void test_counts_at_capacity(void)
{
    uint32_t size;

    base_header();
    memset(vls, 0, sizeof(vls));
    memset(ports, 0, sizeof(ports));
    memset(ents, 0, sizeof(ents));
    hdr.vl_count = TEST_VL_CAP;
    hdr.port_count = TEST_PORT_CAP;
    hdr.sched_count = TEST_ENTRY_CAP;
    size = build();
    EXPECT_REJECT(ES_CFG_RULE_VL_DIR, 0u, 0u);
    set32(H_TOTAL_SIZE, size + 1u);
    EXPECT_REJECT(ES_CFG_RULE_LAYOUT, 0u, 0u);
    set32(H_TOTAL_SIZE, size - 1u);
    EXPECT_REJECT(ES_CFG_RULE_LAYOUT, 0u, 0u);
}

/* LLR-CFG-018: each count one above its capacity, in the order VL, port, schedule. port_count is a
 * 16-bit field: with a capacity of 65535 a count above it cannot be written (65536 would read as
 * 0), so that step is not built. */
static void test_counts_above_capacity(void)
{
    tbl_max(TEST_VL_CAP + 1u, TEST_PORT_CAP, TEST_ENTRY_CAP);
    EXPECT_REJECT(ES_CFG_RULE_VL_COUNT, 0u, 0u);
#if TEST_PORT_CAP < 65535u
    tbl_max(TEST_VL_CAP, TEST_PORT_CAP + 1u, TEST_ENTRY_CAP);
    EXPECT_REJECT(ES_CFG_RULE_PORT_COUNT, 0u, 0u);
#endif
    tbl_max(TEST_VL_CAP, TEST_PORT_CAP, TEST_ENTRY_CAP + 1u);
    EXPECT_REJECT(ES_CFG_RULE_SCHED_COUNT, 0u, 0u);
    tbl_max(TEST_VL_CAP + 1u, TEST_PORT_CAP + 1u, TEST_ENTRY_CAP + 1u);
    EXPECT_REJECT(ES_CFG_RULE_VL_COUNT, 0u, 0u);
}

/* HLR-CFG-016, LLR-CFG-018: sched_count is a 32-bit field. 0x20000001 entries of 8 bytes are 2^32 +
 * 8 bytes, 8 in 32 bits: with a CRC of the 1-entry table every other field fits. Rejected by the
 * capacity, also by the largest one, and by the layout sum alone when the capacity is above it (no
 * board has one); the same for 2^32 - 1. vl_count and port_count are 16-bit fields: their products
 * (at most 65535 x 16 and 65535 x 56) and the sum of both are far below 2^32. */
static void test_sched_count_wrap(void)
{
    static const uint32_t count[] = { 0x20000001u, 0xFFFFFFFFu };
    uint32_t i;

    for (i = 0u; i < 2u; i++) {
        tbl_one_tx();
        EXPECT_OK();
        set32(H_SCHED_COUNT, count[i]);
        fake_storage.entry_cap = TEST_ENTRY_CAP;
        EXPECT_REJECT(ES_CFG_RULE_SCHED_COUNT, 0u, 0u);
        fake_storage.entry_cap = 65535u;
        EXPECT_REJECT(ES_CFG_RULE_SCHED_COUNT, 0u, 0u);
        fake_storage.entry_cap = 0xFFFFFFFFu;
        EXPECT_REJECT(ES_CFG_RULE_LAYOUT, 0u, 0u);
        TEST_ASSERT_NULL(es_config_global());
        fake_storage.entry_cap = TEST_ENTRY_CAP;
    }
}

/* LLR-CFG-018: sched_count 0. */
static void test_sched_count_zero(void)
{
    tbl_one_tx();
    set32(H_SCHED_COUNT, 0u);
    EXPECT_REJECT(ES_CFG_RULE_SCHED_COUNT, 0u, 0u);
}

/* HLR-CFG-004, HLR-CFG-016, LLR-CFG-018: vl_count 0 (no VL, no port, one entry of 128000 us) fails
 * with ES_CFG_RULE_VL_COUNT_ZERO, 0, 0, the last rule of group 4: a wrong layout and sched_count 0
 * are reported first; vl_count 1 (the smallest valid table) passes. */
static void test_no_vl(void)
{
    tbl_empty();
    EXPECT_REJECT(ES_CFG_RULE_VL_COUNT_ZERO, 0u, 0u);
    set32(H_VL_OFF, HDR_BYTES + 8u);
    EXPECT_REJECT(ES_CFG_RULE_LAYOUT, 0u, 0u);
    tbl_empty();
    set32(H_SCHED_COUNT, 0u);
    EXPECT_REJECT(ES_CFG_RULE_SCHED_COUNT, 0u, 0u);
    tbl_one_tx();
    EXPECT_OK();
}

/* LLR-CFG-018: vl_off, port_off and total_size against the layout from the counts. */
static void test_layout(void)
{
    uint32_t total;

    tbl_one_tx();
    total = get32(H_TOTAL_SIZE);
    set32(H_VL_OFF, HDR_BYTES + 8u);
    EXPECT_REJECT(ES_CFG_RULE_LAYOUT, 0u, 0u);
    tbl_one_tx();
    set32(H_PORT_OFF, HDR_BYTES);
    EXPECT_REJECT(ES_CFG_RULE_LAYOUT, 0u, 0u);
    tbl_one_tx();
    set32(H_TOTAL_SIZE, total + ENTRY_BYTES);
    EXPECT_REJECT(ES_CFG_RULE_LAYOUT, 0u, 0u);
    tbl_one_tx();
    set32(H_TOTAL_SIZE, total - ENTRY_BYTES);
    EXPECT_REJECT(ES_CFG_RULE_LAYOUT, 0u, 0u);
    tbl_one_tx();
    set16(H_PORT_COUNT, 0u);                    /* count changed, sections not */
    EXPECT_REJECT(ES_CFG_RULE_LAYOUT, 0u, 0u);
}

/* ------------------------------------------------------------ group 5 (LLR-CFG-019) */

/* HLR-CFG-016, HLR-CFG-029, LLR-CFG-019.3 to LLR-CFG-019.5: late_reaction 1 (continue) and 2
 * (accident path) pass, 0, 3 and 255 fail with ES_CFG_RULE_LATE_REACTION (no default); late_m 0
 * fails with ES_CFG_RULE_LATE_M, 1 and 255 pass; accident_limit 0 fails with
 * ES_CFG_RULE_ACCIDENT_LIMIT, 1 and 255 pass; detail 0. */
static void test_late_fields(void)
{
    tbl_one_tx();
    set8(H_LATE_REACTION, LATE_ACCIDENT);
    EXPECT_OK();
    set8(H_LATE_REACTION, LATE_CONTINUE);
    EXPECT_OK();
    set8(H_LATE_REACTION, 0u);
    EXPECT_REJECT(ES_CFG_RULE_LATE_REACTION, 0u, 0u);
    set8(H_LATE_REACTION, 3u);
    EXPECT_REJECT(ES_CFG_RULE_LATE_REACTION, 0u, 0u);
    set8(H_LATE_REACTION, 255u);
    EXPECT_REJECT(ES_CFG_RULE_LATE_REACTION, 0u, 0u);
    tbl_one_tx();
    set8(H_LATE_M, 0u);
    EXPECT_REJECT(ES_CFG_RULE_LATE_M, 0u, 0u);
    set8(H_LATE_M, 255u);
    EXPECT_OK();
    tbl_one_tx();
    set8(H_ACCIDENT_LIMIT, 0u);
    EXPECT_REJECT(ES_CFG_RULE_ACCIDENT_LIMIT, 0u, 0u);
    set8(H_ACCIDENT_LIMIT, 255u);
    EXPECT_OK();
}

/* LLR-CFG-019.1, LLR-CFG-019.2: mac_const with each of bits 24 and 25 cleared and with only
 * those set; ip_ttl 0 and 255; ip_tos 0xFF. */
static void test_mac_ttl(void)
{
    tbl_one_tx();
    set32(H_MAC_CONST, 0x01000000u);
    EXPECT_REJECT(ES_CFG_RULE_MAC_CONST, 0u, 0u);
    set32(H_MAC_CONST, 0x02000000u);
    EXPECT_REJECT(ES_CFG_RULE_MAC_CONST, 0u, 0u);
    set32(H_MAC_CONST, 0xFCFFFFFFu);
    EXPECT_REJECT(ES_CFG_RULE_MAC_CONST, 0u, 0u);
    set32(H_MAC_CONST, 0xFFFFFFFFu);
    EXPECT_OK();
    set8(H_IP_TTL, 0u);
    EXPECT_REJECT(ES_CFG_RULE_IP_TTL, 0u, 0u);
    set8(H_IP_TTL, 255u);
    EXPECT_OK();
    set8(H_IP_TOS, 0xFFu);
    EXPECT_OK();
}

/* HLR-CFG-016, LLR-CFG-019: rule group 5 has no rule on a slot time or a CPU budget: the smallest
 * valid table passes at every link speed and at tpm 3000, 19200 and 33333. */
static void test_no_slot_rules(void)
{
    static const uint32_t speeds[] = { 10u, 100u, 1000u };
    static const uint32_t tpm[] = { TPM, 19200u, 33333u };
    uint32_t i;

    for (i = 0u; i < 3u; i++) {
        speed_table(tpm[i], speeds[i]);
        EXPECT_OK();
    }
}

/* HLR-CFG-013 (rule-group text), LLR-CFG-003: no rule constant of es_config.h has a retired code:
 * every constant of rule groups 3 and 5 to 9 is outside the retired set (retired_code()), and some
 * codes of groups 5, 6, 8 and 9 have their HLR-CFG values. Entry times off a 10 us grid, 1 us apart
 * and with a frame sent across a whole ms pass. expect_reject_at() checks every rejection of this
 * file for a retired code. */
static void test_retired_codes(void)
{
    static const int32_t rules[] = {
        ES_CFG_RULE_SPEED, ES_CFG_RULE_HDR_RESERVED, ES_CFG_RULE_MAC_CONST, ES_CFG_RULE_IP_TTL,
        ES_CFG_RULE_LATE_REACTION, ES_CFG_RULE_LATE_M, ES_CFG_RULE_ACCIDENT_LIMIT,
        ES_CFG_RULE_VL_DIR, ES_CFG_RULE_VL_LMAX, ES_CFG_RULE_VL_BAG, ES_CFG_RULE_VL_NETWORKS,
        ES_CFG_RULE_VL_SUB_VL, ES_CFG_RULE_VL_PARTITION, ES_CFG_RULE_VL_RESERVED,
        ES_CFG_RULE_VL_ID_DUP, ES_CFG_RULE_VL_RX_SLOTS, ES_CFG_RULE_PORT_MODE,
        ES_CFG_RULE_PORT_NAME, ES_CFG_RULE_PORT_DIR, ES_CFG_RULE_PORT_VL,
        ES_CFG_RULE_PORT_MAX_MSG, ES_CFG_RULE_PORT_DEPTH, ES_CFG_RULE_PORT_UDP,
        ES_CFG_RULE_PORT_PARTITION, ES_CFG_RULE_PORT_SUB_VL, ES_CFG_RULE_PORT_DST,
        ES_CFG_RULE_PORT_RESERVED, ES_CFG_RULE_PORT_NAME_DUP, ES_CFG_RULE_PORT_TX_DUP,
        ES_CFG_RULE_PORT_RX_DUP,
        ES_CFG_RULE_ENTRY_TIME, ES_CFG_RULE_ACTIONS, ES_CFG_RULE_ENTRY_RESERVED,
        ES_CFG_RULE_ENTRY_VL, ES_CFG_RULE_SPACING, ES_CFG_RULE_VL_ENTRIES,
        ES_CFG_RULE_TX_SPACING, ES_CFG_RULE_ENTRY_SPACING, ES_CFG_RULE_RX_ROOM,
        ES_CFG_RULE_RX_LOAD, ES_CFG_RULE_RX_BUFFERS, ES_CFG_RULE_VL_NO_PORT,
        ES_CFG_RULE_TX_SAP, ES_CFG_RULE_TX_STORAGE
    };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(rules) / sizeof(rules[0])); i++) {
        TEST_ASSERT_FALSE(retired_code(rules[i]));
    }
    TEST_ASSERT_EQUAL_HEX32(0x157, ES_CFG_RULE_LATE_REACTION);
    TEST_ASSERT_EQUAL_HEX32(0x158, ES_CFG_RULE_LATE_M);
    TEST_ASSERT_EQUAL_HEX32(0x159, ES_CFG_RULE_ACCIDENT_LIMIT);
    TEST_ASSERT_EQUAL_HEX32(0x16B, ES_CFG_RULE_VL_RX_SLOTS);
    TEST_ASSERT_EQUAL_HEX32(0x18F, ES_CFG_RULE_ENTRY_TIME);
    TEST_ASSERT_EQUAL_HEX32(0x188, ES_CFG_RULE_SPACING);
    TEST_ASSERT_EQUAL_HEX32(0x18B, ES_CFG_RULE_VL_ENTRIES);
    TEST_ASSERT_EQUAL_HEX32(0x192, ES_CFG_RULE_TX_SPACING);
    TEST_ASSERT_EQUAL_HEX32(0x193, ES_CFG_RULE_ENTRY_SPACING);
    TEST_ASSERT_EQUAL_HEX32(0x194, ES_CFG_RULE_RX_ROOM);
    TEST_ASSERT_EQUAL_HEX32(0x195, ES_CFG_RULE_RX_LOAD);
    TEST_ASSERT_EQUAL_HEX32(0x196, ES_CFG_RULE_RX_BUFFERS);
    tbl_starts(TPM, 3u, 17u);                   /* starts off a 10 us grid */
    EXPECT_OK();
    tbl_starts(TPM, 1u, 2u);                    /* 1 us apart */
    EXPECT_OK();
    tbl_tx_at(10u, 1518u, ROW - 1u);            /* sent across a whole ms */
    EXPECT_OK();
}

/* ------------------------------------------------------------ group 6 (LLR-CFG-020) */

/* LLR-CFG-020: dir and lmax ranges. */
static void test_vl_dir_lmax(void)
{
    tbl_one_tx();
    set8(vl_at(0u) + V_DIR, 0u);
    EXPECT_REJECT(ES_CFG_RULE_VL_DIR, 0u, 0u);
    set8(vl_at(0u) + V_DIR, 3u);
    EXPECT_REJECT(ES_CFG_RULE_VL_DIR, 0u, 0u);
    set16(vl_at(0u) + V_LMAX, 63u);             /* dir before lmax */
    EXPECT_REJECT(ES_CFG_RULE_VL_DIR, 0u, 0u);
    set8(vl_at(0u) + V_DIR, TX);
    EXPECT_REJECT(ES_CFG_RULE_VL_LMAX, 0u, 0u);
    set16(vl_at(0u) + V_LMAX, 1519u);
    EXPECT_REJECT(ES_CFG_RULE_VL_LMAX, 0u, 0u);
    set16(vl_at(0u) + V_LMAX, 64u);
    EXPECT_OK();
    tbl_rx_only();
    set16(vl_at(0u) + V_LMAX, 1518u);
    EXPECT_OK();
}

/* LLR-CFG-020: bag_ms: 1, 2, 4 and so on up to 128, and a list of other values. */
static void test_vl_bag(void)
{
    static const uint8_t bad[] = { 0u, 3u, 5u, 6u, 127u, 129u, 192u, 255u };
    uint32_t i;
    uint32_t bag;

    tbl_rx_only();
    for (i = 0u; i < sizeof(bad); i++) {
        set8(vl_at(0u) + V_BAG, bad[i]);
        EXPECT_REJECT(ES_CFG_RULE_VL_BAG, 0u, 0u);
    }
    for (bag = 1u; bag <= 128u; bag *= 2u) {
        set8(vl_at(0u) + V_BAG, bag);
        EXPECT_OK();
    }
}

static void tbl_three_vl(uint16_t id0, uint16_t id1, uint16_t id2);

/* LLR-CFG-020: networks field values 0 to 5 against target network sets A, B, A and B, all bits
 * and none (a VL on B with B not configured as on sabrelite-1port); the detail of a failing third
 * record and of two failing records. */
static void test_vl_networks(void)
{
    tbl_one_tx();
    set8(vl_at(0u) + V_NETWORKS, 0u);
    EXPECT_REJECT(ES_CFG_RULE_VL_NETWORKS, 0u, 0u);
    set8(vl_at(0u) + V_NETWORKS, 4u);
    EXPECT_REJECT(ES_CFG_RULE_VL_NETWORKS, 0u, 0u);
    set8(vl_at(0u) + V_NETWORKS, 5u);
    EXPECT_REJECT(ES_CFG_RULE_VL_NETWORKS, 0u, 0u);
    set8(vl_at(0u) + V_NETWORKS, NET_B);
    EXPECT_REJECT(ES_CFG_RULE_VL_NETWORKS, 0u, 0u);
    set8(vl_at(0u) + V_NETWORKS, NET_A | NET_B);
    EXPECT_REJECT(ES_CFG_RULE_VL_NETWORKS, 0u, 0u);
    tgt.networks = NET_A | NET_B;
    EXPECT_OK();
    set8(vl_at(0u) + V_NETWORKS, NET_B);
    EXPECT_OK();
    tgt.networks = 0xFFFFFFFFu;                 /* other target bits: still 1, 2 or 3 only */
    set8(vl_at(0u) + V_NETWORKS, 4u);
    EXPECT_REJECT(ES_CFG_RULE_VL_NETWORKS, 0u, 0u);
    set8(vl_at(0u) + V_NETWORKS, NET_A | NET_B);
    EXPECT_OK();
    tgt.networks = NET_B;                       /* A not configured */
    set8(vl_at(0u) + V_NETWORKS, NET_A);
    EXPECT_REJECT(ES_CFG_RULE_VL_NETWORKS, 0u, 0u);
    set8(vl_at(0u) + V_NETWORKS, NET_B);
    EXPECT_OK();
    tgt.networks = 0u;
    EXPECT_REJECT(ES_CFG_RULE_VL_NETWORKS, 0u, 0u);
    tgt.networks = NET_A;
    tbl_three_vl(1u, 2u, 3u);                   /* receive VL 2 on B: index 2 */
    set8(vl_at(2u) + V_NETWORKS, NET_A | NET_B);
    EXPECT_REJECT(ES_CFG_RULE_VL_NETWORKS, 2u, 0u);
    set8(vl_at(1u) + V_NETWORKS, NET_B);        /* the lower record first */
    EXPECT_REJECT(ES_CFG_RULE_VL_NETWORKS, 1u, 0u);
}

/* LLR-CFG-020: sub_vl_count and src_partition per direction. */
static void test_vl_sub_vl_partition(void)
{
    tbl_one_tx();
    set8(vl_at(0u) + V_SUB_VL_COUNT, 0u);
    EXPECT_REJECT(ES_CFG_RULE_VL_SUB_VL, 0u, 0u);
    set8(vl_at(0u) + V_SUB_VL_COUNT, 5u);
    EXPECT_REJECT(ES_CFG_RULE_VL_SUB_VL, 0u, 0u);
    set8(vl_at(0u) + V_SUB_VL_COUNT, 4u);
    EXPECT_OK();
    set8(vl_at(0u) + V_SRC_PART, 32u);
    EXPECT_REJECT(ES_CFG_RULE_VL_PARTITION, 0u, 0u);
    vls[0].src_partition = 31u;
    ports[0].partition = 31u;
    (void)build();
    EXPECT_OK();
    vls[0].src_partition = 0u;
    ports[0].partition = 0u;
    (void)build();
    EXPECT_OK();
    tbl_rx_only();
    set8(vl_at(0u) + V_SUB_VL_COUNT, 1u);
    EXPECT_REJECT(ES_CFG_RULE_VL_SUB_VL, 0u, 0u);
    set8(vl_at(0u) + V_SUB_VL_COUNT, 0u);
    set8(vl_at(0u) + V_SRC_PART, 1u);
    EXPECT_REJECT(ES_CFG_RULE_VL_PARTITION, 0u, 0u);
}

/* HLR-CFG-031, HLR-CFG-032, LLR-CFG-020.7: rx_slots (record offset 11) of a receive VL with 0, 1,
 * 4, 5 and 0xFF and of a transmit VL with 0, 1 and 4; together with a wrong src_partition; index1
 * of a failing third record. */
static void test_vl_rx_slots(void)
{
    tbl_rx_only();
    set8(vl_at(0u) + V_RX_SLOTS, 0u);
    EXPECT_REJECT(ES_CFG_RULE_VL_RX_SLOTS, 0u, 0u);
    set8(vl_at(0u) + V_RX_SLOTS, 5u);
    EXPECT_REJECT(ES_CFG_RULE_VL_RX_SLOTS, 0u, 0u);
    set8(vl_at(0u) + V_RX_SLOTS, 0xFFu);
    EXPECT_REJECT(ES_CFG_RULE_VL_RX_SLOTS, 0u, 0u);
    set8(vl_at(0u) + V_RX_SLOTS, 4u);
    EXPECT_OK();
    set8(vl_at(0u) + V_RX_SLOTS, 1u);
    EXPECT_OK();
    set8(vl_at(0u) + V_SRC_PART, 1u);           /* src_partition before rx_slots */
    set8(vl_at(0u) + V_RX_SLOTS, 0u);
    EXPECT_REJECT(ES_CFG_RULE_VL_PARTITION, 0u, 0u);
    tbl_one_tx();
    set8(vl_at(0u) + V_RX_SLOTS, 1u);
    EXPECT_REJECT(ES_CFG_RULE_VL_RX_SLOTS, 0u, 0u);
    set8(vl_at(0u) + V_RX_SLOTS, 4u);
    EXPECT_REJECT(ES_CFG_RULE_VL_RX_SLOTS, 0u, 0u);
    set8(vl_at(0u) + V_RX_SLOTS, 0u);
    EXPECT_OK();
    tbl_three_vl(1u, 2u, 3u);                   /* index1 = the record: receive VL 2 */
    set8(vl_at(2u) + V_RX_SLOTS, 5u);
    EXPECT_REJECT(ES_CFG_RULE_VL_RX_SLOTS, 2u, 0u);
}

/* HLR-CFG-032, LLR-CFG-020.8: reserved bytes 4, 5 and 12 to 15 of a VL record, each alone, after
 * the other fields (rx_slots wrong too: rx_slots reported). */
static void test_vl_reserved(void)
{
    static const uint32_t off[] = { 4u, 5u, 12u, 13u, 14u, 15u };
    uint32_t b;

    for (b = 0u; b < (uint32_t)(sizeof(off) / sizeof(off[0])); b++) {
        tbl_one_tx();
        set8(vl_at(0u) + off[b], 0x01u);
        EXPECT_REJECT(ES_CFG_RULE_VL_RESERVED, 0u, 0u);
        set8(vl_at(0u) + off[b], 0x80u);
        EXPECT_REJECT(ES_CFG_RULE_VL_RESERVED, 0u, 0u);
        set8(vl_at(0u) + V_RX_SLOTS, 1u);       /* rx_slots before reserved */
        EXPECT_REJECT(ES_CFG_RULE_VL_RX_SLOTS, 0u, 0u);
    }
    tbl_one_tx();
    set16(vl_at(0u) + V_RESERVED4, 100u);       /* 100 in the 16-bit word at 4 */
    EXPECT_REJECT(ES_CFG_RULE_VL_RESERVED, 0u, 0u);
}

/* Three VLs: two transmit VLs (Lmax 64 and 1518, network A) and one receive VL (Lmax 1518), no
 * port; entries: TX of VL 0 + RX at 0, TX of VL 1 at 10 us, RX at 1000 to 127000 us (entry i at
 * (i - 1) x 1000 us for i = 2 to 128). */
static void tbl_three_vl(uint16_t id0, uint16_t id1, uint16_t id2)
{
    uint32_t i;

    base_header();
    hdr.vl_count = 3u;
    set_vl(0u, id0, TX, 64u, 128u, NET_A);
    set_vl(1u, id1, TX, 1518u, 128u, NET_A);
    set_vl(2u, id2, RX, 1518u, 128u, NET_A);
    tx_ports_all();
    hdr.sched_count = ROWS + 1u;
    ents[0].time = 0u;
    ents[0].vl_index = 0u;
    ents[0].actions = ACT_TX | ACT_RX;
    ents[1].time = STEP;
    ents[1].vl_index = 1u;
    ents[1].actions = ACT_TX;
    for (i = 2u; i <= ROWS; i++) {
        ents[i].time = (i - 1u) * ROW;
        ents[i].vl_index = NO_VL;
        ents[i].actions = ACT_RX;
    }
    (void)build();
}

/* LLR-CFG-020: record fields of every VL before the duplicate vl_id search; index1 = record. */
static void test_vl_index_and_order(void)
{
    tbl_three_vl(5u, 5u, 7u);
    set8(vl_at(2u) + V_DIR, 0u);                /* record 2 bad, record 1 a duplicate */
    EXPECT_REJECT(ES_CFG_RULE_VL_DIR, 2u, 0u);
    tbl_three_vl(5u, 6u, 7u);
    set16(vl_at(1u) + V_LMAX, 2000u);
    set8(vl_at(2u) + V_DIR, 0u);                /* lower record first */
    EXPECT_REJECT(ES_CFG_RULE_VL_LMAX, 1u, 0u);
}

/* LLR-CFG-020: duplicate vl_id in three VL records: the pair reported for each placement of the
 * duplicates; IDs 0 and 0xFFFF pass. */
static void test_vl_id_dup(void)
{
    tbl_three_vl(5u, 6u, 5u);
    EXPECT_REJECT(ES_CFG_RULE_VL_ID_DUP, 2u, 0u);
    tbl_three_vl(5u, 6u, 6u);
    EXPECT_REJECT(ES_CFG_RULE_VL_ID_DUP, 2u, 1u);
    tbl_three_vl(7u, 7u, 7u);
    EXPECT_REJECT(ES_CFG_RULE_VL_ID_DUP, 1u, 0u);
    tbl_three_vl(0u, 0xFFFFu, 1u);
    EXPECT_OK();
}

/* ------------------------------------------------------------ group 7 (LLR-CFG-021) */

/* Port i: transmit sampling port (multicast) on VL v, partition = src_partition of v. */
static void set_tx_port(uint32_t i, uint16_t v, uint16_t src_udp, const char *name)
{
    memset(&ports[i], 0, sizeof(ports[i]));
    ports[i].max_msg = 17u;
    ports[i].vl_index = v;
    ports[i].src_udp = src_udp;
    ports[i].dst_udp = 2000u;
    ports[i].mode = SAMPLING;
    ports[i].dir = TX;
    ports[i].partition = vls[v].src_partition;
    ports[i].dst_kind = MULTICAST;
    set_port_name(i, name);
}

/* Port i: receive queuing port (depth 1, max_msg 100, multicast, partition 2) on VL v. */
static void set_rx_port(uint32_t i, uint16_t v, uint16_t dst_udp, const char *name)
{
    memset(&ports[i], 0, sizeof(ports[i]));
    ports[i].max_msg = 100u;
    ports[i].queue_depth = 1u;
    ports[i].vl_index = v;
    ports[i].dst_udp = dst_udp;
    ports[i].mode = QUEUING;
    ports[i].dir = RX;
    ports[i].partition = 2u;
    ports[i].dst_kind = MULTICAST;
    set_port_name(i, name);
}

/*
 * Ports table: VL 0 transmit (BAG 128 ms, Lmax 200, sub_vl_count 2, src_partition 3), VL 1
 * receive (BAG 128 ms, Lmax 1518); port 0 transmit sampling on VL 0 (max_msg 17), port 1 receive
 * queuing on VL 1, port 2 transmit queuing on VL 0 (depth 1, max_msg 100); entry 0: TX of VL 0 +
 * RX at 0, then RX at 1000 to 127000 us (entry i at i x 1000 us). Three ports: the small
 * build holds them.
 */
static void tbl_ports(void)
{
    uint32_t i;

    base_header();
    hdr.vl_count = 2u;
    set_vl(0u, 10u, TX, 200u, 128u, NET_A);
    vls[0].sub_vl_count = 2u;
    vls[0].src_partition = 3u;
    set_vl(1u, 11u, RX, 1518u, 128u, NET_A);
    hdr.port_count = 3u;
    set_tx_port(0u, 0u, 1000u, "TX_SAMPLING");
    set_rx_port(1u, 1u, 3000u, "RX_QUEUING");
    set_tx_port(2u, 0u, 1001u, "TX_QUEUING");
    ports[2].mode = QUEUING;
    ports[2].queue_depth = 1u;
    ports[2].max_msg = 100u;
    hdr.sched_count = ROWS;
    for (i = 0u; i < ROWS; i++) {
        ents[i].time = i * ROW;
        ents[i].vl_index = NO_VL;
        ents[i].actions = ACT_RX;
    }
    ents[0].vl_index = 0u;
    ents[0].actions = ACT_TX | ACT_RX;
    (void)build();
}

/* LLR-CFG-021: the ports table passes (base of the group 7 tests). */
static void test_ports_pass(void)
{
    tbl_ports();
    EXPECT_OK();
}

/* LLR-CFG-021: mode 0 and 4, also with a bad name (mode reported). */
static void test_port_mode(void)
{
    tbl_ports();
    set8(port_at(1u) + P_MODE, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_MODE, 1u, 0u);
    set8(port_at(1u) + P_MODE, 4u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_MODE, 1u, 0u);
    set8(port_at(1u) + P_NAME, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_MODE, 1u, 0u);
}

/* Set the 32 name bytes of port i to the given bytes (rest 0) and recompute the CRC. */
static void set_name_bytes(uint32_t i, const uint8_t *bytes, uint32_t len)
{
    uint32_t k;

    for (k = 0u; k < NAME_BYTES; k++) {
        put8(port_at(i) + P_NAME + k, (k < len) ? bytes[k] : 0u);
    }
    seal();
}

/* LLR-CFG-021: port names: empty, with a space, DEL, a control byte, a byte above 0x7F, the two
 * edge characters, 31 and 32 characters, a nonzero byte after the terminator, a bad name with a bad
 * dir. */
static void test_port_name(void)
{
    static const uint8_t empty[1] = { 0u };
    static const uint8_t space[3] = { 0x41u, 0x20u, 0x42u };
    static const uint8_t del[2] = { 0x41u, 0x7Fu };
    static const uint8_t low[2] = { 0x1Fu, 0x41u };
    static const uint8_t high[2] = { 0x41u, 0x80u };
    static const uint8_t edge[2] = { 0x21u, 0x7Eu };
    uint8_t name[NAME_BYTES];

    tbl_ports();
    set_name_bytes(1u, empty, 1u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_NAME, 1u, 0u);
    set_name_bytes(1u, space, 3u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_NAME, 1u, 0u);
    set_name_bytes(1u, del, 2u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_NAME, 1u, 0u);
    set_name_bytes(1u, low, 2u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_NAME, 1u, 0u);
    set_name_bytes(1u, high, 2u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_NAME, 1u, 0u);
    set_name_bytes(1u, edge, 2u);
    EXPECT_OK();
    memset(name, 'A', sizeof(name));
    set_name_bytes(1u, name, 31u);              /* 31 characters, byte 31 is 0 */
    EXPECT_OK();
    set_name_bytes(1u, name, 32u);              /* no 0 byte */
    EXPECT_REJECT(ES_CFG_RULE_PORT_NAME, 1u, 0u);
    set_name_bytes(1u, name, 3u);
    set8(port_at(1u) + P_NAME + 31u, 0x41u);    /* nonzero after the terminator */
    EXPECT_REJECT(ES_CFG_RULE_PORT_NAME, 1u, 0u);
    set8(port_at(1u) + P_NAME + 31u, 0u);
    set8(port_at(1u) + P_NAME + 4u, 0x01u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_NAME, 1u, 0u);
    set8(port_at(1u) + P_DIR, 0u);              /* name before dir */
    EXPECT_REJECT(ES_CFG_RULE_PORT_NAME, 1u, 0u);
}

/* LLR-CFG-021: dir 0 and 3 (also with a bad vl_index); vl_index equal to vl_count, 0xFFFF, and a
 * VL of the opposite direction for a transmit and a receive port. */
static void test_port_dir_vl(void)
{
    tbl_ports();
    set8(port_at(0u) + P_DIR, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DIR, 0u, 0u);
    set8(port_at(0u) + P_DIR, 3u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DIR, 0u, 0u);
    set16(port_at(0u) + P_VL_INDEX, 2u);        /* dir before vl_index */
    EXPECT_REJECT(ES_CFG_RULE_PORT_DIR, 0u, 0u);
    set8(port_at(0u) + P_DIR, TX);
    EXPECT_REJECT(ES_CFG_RULE_PORT_VL, 0u, 0u); /* vl_index = vl_count */
    set16(port_at(0u) + P_VL_INDEX, 0xFFFFu);
    EXPECT_REJECT(ES_CFG_RULE_PORT_VL, 0u, 0u);
    set16(port_at(0u) + P_VL_INDEX, 1u);        /* transmit port on the receive VL */
    EXPECT_REJECT(ES_CFG_RULE_PORT_VL, 0u, 0u);
    tbl_ports();
    set16(port_at(1u) + P_VL_INDEX, 0u);        /* receive port on the transmit VL */
    EXPECT_REJECT(ES_CFG_RULE_PORT_VL, 1u, 0u);
}

/* LLR-CFG-021: max_msg 0 and the values on both sides of the largest one for transmit sampling
 * (Lmax 200), transmit queuing and receive sampling (Lmax 1518) ports; with a bad queue_depth. */
static void test_port_max_msg(void)
{
    tbl_ports();
    set16(port_at(0u) + P_MAX_MSG, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_MAX_MSG, 0u, 0u);
    set16(port_at(0u) + P_MAX_MSG, 153u);       /* Lmax 200 - 47 */
    EXPECT_OK();
    set16(port_at(0u) + P_MAX_MSG, 154u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_MAX_MSG, 0u, 0u);
    set16(port_at(0u) + P_DEPTH, 1u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_MAX_MSG, 0u, 0u);
    tbl_ports();
    set16(port_at(2u) + P_MAX_MSG, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_MAX_MSG, 2u, 0u);
    set16(port_at(2u) + P_MAX_MSG, 8193u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_MAX_MSG, 2u, 0u);
    set16(port_at(2u) + P_MAX_MSG, 8192u);
    EXPECT_OK();
    tbl_ports();                                /* receive sampling on the Lmax 1518 VL */
    ports[1].mode = SAMPLING;
    ports[1].queue_depth = 0u;
    ports[1].max_msg = 1471u;
    (void)build();
    EXPECT_OK();
    set16(port_at(1u) + P_MAX_MSG, 1472u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_MAX_MSG, 1u, 0u);
}

/* HLR-CFG-006, LLR-CFG-021.6: queue_depth of a sampling port 1 and 65535, of receive queuing and
 * SAP ports 0 and a list up to 65535, of a transmit queuing port 0 and 1024; with a bad dst_udp. */
static void test_port_depth(void)
{
    static const uint32_t depth[] = { 1u, 255u, 256u, 257u, 1024u, 65534u, 65535u };
    uint32_t i;

    tbl_ports();
    set16(port_at(0u) + P_DEPTH, 1u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DEPTH, 0u, 0u);
    set16(port_at(0u) + P_DEPTH, 65535u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DEPTH, 0u, 0u);
    tbl_ports();
    set16(port_at(1u) + P_DEPTH, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DEPTH, 1u, 0u);
    for (i = 0u; i < (uint32_t)(sizeof(depth) / sizeof(depth[0])); i++) {
        set16(port_at(1u) + P_DEPTH, depth[i]);
        EXPECT_OK();                            /* receive queuing */
    }
    set8(port_at(1u) + P_MODE, SAP);
    EXPECT_OK();                                /* receive SAP, depth 65535 */
    set16(port_at(1u) + P_DEPTH, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DEPTH, 1u, 0u);
    set16(port_at(1u) + P_DST_UDP, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DEPTH, 1u, 0u);
    tbl_ports();
    set16(port_at(2u) + P_DEPTH, 0u);           /* transmit queuing */
    EXPECT_REJECT(ES_CFG_RULE_PORT_DEPTH, 2u, 0u);
    set16(port_at(2u) + P_DEPTH, 1024u);
    EXPECT_OK();                                /* 1025 messages and bodies of 16384 */
}

/* LLR-CFG-021: src_udp and dst_udp 0 and 0xFFFF on a transmit port, src_udp 1 and dst_udp 0 on a
 * receive port, with a bad partition. */
static void test_port_udp(void)
{
    tbl_ports();
    set16(port_at(0u) + P_SRC_UDP, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_UDP, 0u, 0u);
    set16(port_at(0u) + P_SRC_UDP, 0xFFFFu);
    set16(port_at(0u) + P_DST_UDP, 0xFFFFu);
    EXPECT_OK();
    set16(port_at(0u) + P_DST_UDP, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_UDP, 0u, 0u);
    tbl_ports();
    set16(port_at(1u) + P_SRC_UDP, 1u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_UDP, 1u, 0u);
    set16(port_at(1u) + P_SRC_UDP, 0u);
    set16(port_at(1u) + P_DST_UDP, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_UDP, 1u, 0u);
    set8(port_at(1u) + P_PARTITION, 32u);       /* UDP before partition */
    EXPECT_REJECT(ES_CFG_RULE_PORT_UDP, 1u, 0u);
}

/* LLR-CFG-021: partition 0, 31 and 32 on receive and transmit ports, a second transmit port of
 * the VL with another partition, with a bad sub_vl. */
static void test_port_partition(void)
{
    tbl_ports();
    set8(port_at(1u) + P_PARTITION, 32u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_PARTITION, 1u, 0u);
    set8(port_at(1u) + P_PARTITION, 31u);
    EXPECT_OK();
    set8(port_at(1u) + P_PARTITION, 0u);
    EXPECT_OK();
    set8(port_at(2u) + P_PARTITION, 4u);        /* second transmit port of VL 0, other partition */
    EXPECT_REJECT(ES_CFG_RULE_PORT_PARTITION, 2u, 0u);
    tbl_ports();
    vls[0].src_partition = 31u;
    ports[0].partition = 31u;
    ports[2].partition = 31u;
    (void)build();
    EXPECT_OK();
    set8(port_at(0u) + P_PARTITION, 32u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_PARTITION, 0u, 0u);
    set8(port_at(0u) + P_SUB_VL, 2u);           /* partition before sub_vl */
    EXPECT_REJECT(ES_CFG_RULE_PORT_PARTITION, 0u, 0u);
}

/* LLR-CFG-021: sub_vl 1 and 2 on a transmit port of a VL with two sub-VLs (also with a bad
 * dst_kind), 1 on a receive port. */
static void test_port_sub_vl(void)
{
    tbl_ports();
    set8(port_at(0u) + P_SUB_VL, 1u);
    EXPECT_OK();
    set8(port_at(0u) + P_SUB_VL, 2u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_SUB_VL, 0u, 0u);
    set8(port_at(0u) + P_DST_KIND, 0u);         /* sub_vl before dst */
    EXPECT_REJECT(ES_CFG_RULE_PORT_SUB_VL, 0u, 0u);
    tbl_ports();
    set8(port_at(1u) + P_SUB_VL, 1u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_SUB_VL, 1u, 0u);
}

/* LLR-CFG-021: dst_kind 0 and 3; multicast with a dst_user_id or dst_partition set; transmit
 * unicast with dst_partition 0, 31 and 32 and dst_user_id 0 and 0xABCD; with bad reserved bytes. */
static void test_port_dst(void)
{
    tbl_ports();
    set8(port_at(0u) + P_DST_KIND, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DST, 0u, 0u);
    set8(port_at(0u) + P_DST_KIND, 3u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DST, 0u, 0u);
    set8(port_at(0u) + P_DST_KIND, MULTICAST);
    set16(port_at(0u) + P_DST_USER_ID, 1u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DST, 0u, 0u);
    set16(port_at(0u) + P_DST_USER_ID, 0u);
    set8(port_at(0u) + P_DST_PART, 1u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DST, 0u, 0u);
    set8(port_at(0u) + P_DST_KIND, UNICAST);
    set16(port_at(0u) + P_DST_USER_ID, 0xABCDu);
    set8(port_at(0u) + P_DST_PART, 31u);
    EXPECT_OK();
    set16(port_at(0u) + P_DST_USER_ID, 0u);
    set8(port_at(0u) + P_DST_PART, 0u);
    EXPECT_OK();
    set8(port_at(0u) + P_DST_PART, 32u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DST, 0u, 0u);
    set8(port_at(0u) + P_RESERVED, 1u);         /* dst before both reserved fields */
    set8(port_at(0u) + P_RESERVED14, 1u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DST, 0u, 0u);
}

/* LLR-CFG-021: a receive unicast port with the user_id of the header and its own partition, then
 * with another dst_user_id, another dst_partition and dst_partition 0. */
static void test_port_rx_unicast(void)
{
    tbl_ports();
    ports[1].dst_kind = UNICAST;
    ports[1].dst_user_id = hdr.user_id;
    ports[1].dst_partition = ports[1].partition;
    (void)build();
    EXPECT_OK();
    set16(port_at(1u) + P_DST_USER_ID, hdr.user_id + 1u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DST, 1u, 0u);
    set16(port_at(1u) + P_DST_USER_ID, hdr.user_id);
    set8(port_at(1u) + P_DST_PART, ports[1].partition + 1u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DST, 1u, 0u);
    set8(port_at(1u) + P_DST_PART, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DST, 1u, 0u);
}

/* LLR-CFG-021: a transmit SAP port with valid fields (rejected by the temporary rule 0x199,
 * LLR-CFG-044), then with dst_udp, dst_kind, dst_user_id, dst_partition, depth and max_msg wrong
 * one after the other; a receive SAP port valid, with dst_kind 0 and with dst_udp 0. */
static void test_port_sap(void)
{
    tbl_ports();
    ports[2].mode = SAP;
    ports[2].dst_udp = 0u;
    ports[2].dst_kind = 0u;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_TX_SAP, 2u, 0u);
    set16(port_at(2u) + P_DST_UDP, 1u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_UDP, 2u, 0u);
    set16(port_at(2u) + P_DST_UDP, 0u);
    set8(port_at(2u) + P_DST_KIND, MULTICAST);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DST, 2u, 0u);
    set8(port_at(2u) + P_DST_KIND, UNICAST);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DST, 2u, 0u);
    set8(port_at(2u) + P_DST_KIND, 0u);
    set16(port_at(2u) + P_DST_USER_ID, 1u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DST, 2u, 0u);
    set16(port_at(2u) + P_DST_USER_ID, 0u);
    set8(port_at(2u) + P_DST_PART, 1u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DST, 2u, 0u);
    set8(port_at(2u) + P_DST_PART, 0u);
    set16(port_at(2u) + P_DEPTH, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DEPTH, 2u, 0u);
    set16(port_at(2u) + P_DEPTH, 1u);
    set16(port_at(2u) + P_MAX_MSG, 8193u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_MAX_MSG, 2u, 0u);
    tbl_ports();                                /* receive SAP */
    ports[1].mode = SAP;
    (void)build();
    EXPECT_OK();
    set8(port_at(1u) + P_DST_KIND, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_DST, 1u, 0u);
    set8(port_at(1u) + P_DST_KIND, MULTICAST);
    set16(port_at(1u) + P_DST_UDP, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_UDP, 1u, 0u);
}

/* HLR-CFG-018, HLR-CFG-041, HLR-CFG-043, LLR-CFG-021.11: reserved bytes 14 and 19 to 23 of a port
 * record, each alone with 1, 2 and 0xFF, for every mode and direction: transmit and receive
 * sampling, queuing and SAP. With the bytes 0 every one of them passes, a transmit SAP port up to
 * the temporary rule 0x199. */
static void test_port_reserved(void)
{
    static const uint8_t values[] = { 1u, 2u, 0xFFu };
    uint32_t c;

    for (c = 0u; c < 6u; c++) {
        uint32_t i = ((c & 1u) == 0u) ? 0u : 1u;    /* port 0 transmit, port 1 receive */
        uint8_t mode = (uint8_t)(SAMPLING + (c / 2u));
        bool tx_sap = (i == 0u) && (mode == SAP);
        uint32_t b;

        tbl_ports();
        ports[i].mode = mode;
        ports[i].queue_depth = (mode == SAMPLING) ? 0u : 1u;
        ports[i].max_msg = 17u;
        if (tx_sap) {
            ports[i].dst_udp = 0u;
            ports[i].dst_kind = 0u;
        }
        (void)build();
        if (tx_sap) {
            EXPECT_REJECT(ES_CFG_RULE_TX_SAP, 0u, 0u);
        } else {
            EXPECT_OK();
        }
        for (b = P_RESERVED14; b < P_NAME; b++) {
            if ((b == P_RESERVED14) || (b >= P_RESERVED)) {
                uint32_t k;

                for (k = 0u; k < (uint32_t)sizeof(values); k++) {
                    set8(port_at(i) + b, values[k]);
                    EXPECT_REJECT(ES_CFG_RULE_PORT_RESERVED, i, 0u);
                }
                set8(port_at(i) + b, 0u);
            }
        }
    }
}

/* LLR-CFG-021: a duplicate name together with a bad field of a later port, and two ports with
 * bad fields: the port and rule reported. */
static void test_port_order(void)
{
    tbl_ports();
    set_port_name(1u, "TX_SAMPLING");           /* port 1: same name as port 0 */
    ports[2].mode = 0u;                         /* port 2: bad field */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_PORT_MODE, 2u, 0u);
    tbl_ports();
    ports[1].sub_vl = 1u;
    ports[2].mode = 0u;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_PORT_SUB_VL, 1u, 0u);
}

/* LLR-CFG-021: duplicate port names in several placements (the pair reported), names that
 * differ in case or length only, a name duplicate together with a transmit duplicate. */
static void test_port_name_dup(void)
{
    tbl_ports();
    set_port_name(2u, "TX_SAMPLING");
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_PORT_NAME_DUP, 2u, 0u);
    set_port_name(2u, "RX_QUEUING");
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_PORT_NAME_DUP, 2u, 1u);
    set_port_name(1u, "TX_SAMPLING");
    set_port_name(2u, "TX_SAMPLING");
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_PORT_NAME_DUP, 1u, 0u);
    set_port_name(1u, "tx_sampling");
    set_port_name(2u, "TX_SAMPLINGX");
    (void)build();
    EXPECT_OK();
    tbl_ports();                                /* name before the transmit duplicate */
    ports[2].src_udp = ports[0].src_udp;
    set_port_name(2u, "TX_SAMPLING");
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_PORT_NAME_DUP, 2u, 0u);
}

/* LLR-CFG-021: two transmit ports with equal source fields, then each compared field changed in
 * turn (dst_udp, dst_user_id, dst_partition, dst_kind), multicast and unicast. */
static void test_port_tx_dup(void)
{
    tbl_ports();
    set16(port_at(2u) + P_SRC_UDP, 1000u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_TX_DUP, 2u, 0u);
    set16(port_at(2u) + P_DST_UDP, 2001u);
    EXPECT_OK();
    tbl_ports();
    ports[0].dst_kind = UNICAST;
    ports[2].dst_kind = UNICAST;
    ports[2].src_udp = 1000u;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_PORT_TX_DUP, 2u, 0u);
    set16(port_at(2u) + P_DST_USER_ID, 1u);
    EXPECT_OK();
    set16(port_at(2u) + P_DST_USER_ID, 0u);
    set8(port_at(2u) + P_DST_PART, 1u);
    EXPECT_OK();
    set8(port_at(2u) + P_DST_PART, 0u);
    set8(port_at(2u) + P_DST_KIND, MULTICAST);
    EXPECT_OK();
}

/* LLR-CFG-021: two receive ports on one VL with equal and different dst_udp, the same dst_udp on
 * a transmit port and on another receive VL. */
static void test_port_rx_dup(void)
{
    tbl_ports();
    set_rx_port(2u, 1u, 3000u, "RX_TWO");
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_PORT_RX_DUP, 2u, 1u);
    set16(port_at(2u) + P_DST_UDP, 3001u);
    EXPECT_OK();
    tbl_ports();
    set16(port_at(0u) + P_DST_UDP, 3000u);      /* transmit port 0 with the dst_udp of port 1 */
    EXPECT_OK();
    tbl_ports();                                /* same dst_udp on another receive VL */
    hdr.vl_count = 3u;
    set_vl(2u, 12u, RX, 1518u, 128u, NET_A);
    set_rx_port(2u, 2u, 3000u, "RX_TWO");
    (void)build();
    EXPECT_OK();
}

/* HLR-CFG-034, LLR-CFG-021: no rule on the sum of queue_depth x max_msg (0x17F, retired): the
 * transmit queuing port of 1024 messages of 8192 bytes passes when its bodies fit. */
static void test_no_queue_bytes_rule(void)
{
    tbl_ports();
    ports[2].queue_depth = 1024u;
    ports[2].max_msg = 8192u;                   /* Lmax 200: parts of 160 bytes, 52 frames */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_TX_STORAGE, 0u, 1u);
    set_elements(ELEMENTS, (1025u * 52u) + 1u);
    EXPECT_OK();
}

/* ----------------------------------------------- group 7 transmit VL without port (LLR-CFG-043) */

/* tbl_ports() with VL 2 a transmit VL (Lmax 200, src_partition 3) and its TX entry at the start of
 * row 1, port 2 moved to it (transmit queuing, depth 1, max_msg 100): VL 0 keeps port 0. */
static void tbl_ports_vl2(void)
{
    tbl_ports();
    hdr.vl_count = 3u;
    set_vl(2u, 12u, TX, 200u, 128u, NET_A);
    vls[2].src_partition = 3u;
    ents[1].vl_index = 2u;
    ents[1].actions = ACT_TX | ACT_RX;
    ports[2].vl_index = 2u;
    (void)build();
}

/* Port i (transmit) made a transmit SAP port (no destination UDP port and kind). */
static void make_tx_sap(uint32_t i)
{
    ports[i].mode = SAP;
    ports[i].queue_depth = 1u;
    ports[i].max_msg = 1u;
    ports[i].dst_udp = 0u;
    ports[i].dst_kind = 0u;
}

/* HLR-CFG-040, LLR-CFG-043: transmit VL 2 with a transmit queuing, sampling or SAP port (SAP:
 * then reported by the temporary rule 0x199 at port 2, LLR-CFG-044) and without any port (2, 0);
 * receive VL 1 without its receive port; port 2 moved to receive VL 1 (VL 2 then (2, 0)). */
static void test_vl_no_port(void)
{
    tbl_ports_vl2();
    EXPECT_OK();                                /* VL 2: transmit queuing port 2 */
    set_tx_port(2u, 2u, 1001u, "TX_SAMPLING_2");
    (void)build();
    EXPECT_OK();                                /* VL 2: transmit sampling port 2 */
    make_tx_sap(2u);
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_TX_SAP, 2u, 0u);  /* VL 2: SAP only passes 0x198 */
    hdr.port_count = 2u;                        /* VL 2: no port at all */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_VL_NO_PORT, 2u, 0u);
    TEST_ASSERT_EQUAL_HEX32(0x198, ES_CFG_RULE_VL_NO_PORT);
    tbl_ports();                                /* receive VL 1 without its receive port */
    set_tx_port(1u, 0u, 1002u, "TX_SAMPLING_B");
    (void)build();
    EXPECT_OK();
    tbl_ports_vl2();                            /* a receive port counts for no transmit VL */
    set_rx_port(2u, 1u, 3001u, "RX_QUEUING_2"); /* port 2 a receive port: VL 2 without port */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_VL_NO_PORT, 2u, 0u);
}

/* LLR-CFG-043: which VL is reported: VL 0 with a SAP port only and VL 2 without port (2, 0); VL 0
 * without port and VL 2 with one (0, 0); VLs 0 and 2 both without port (0, 0). */
static void test_vl_no_port_lowest(void)
{
    tbl_ports_vl2();
    hdr.port_count = 2u;                        /* VL 2 without port */
    make_tx_sap(0u);                            /* VL 0: SAP only */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_VL_NO_PORT, 2u, 0u);
    tbl_ports_vl2();
    set_rx_port(0u, 1u, 3001u, "RX_QUEUING_B"); /* VL 0 loses port 0: only VL 2 has one */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_VL_NO_PORT, 0u, 0u);
    hdr.port_count = 2u;                        /* VL 2 loses port 2: VLs 0 and 2 without port */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_VL_NO_PORT, 0u, 0u);
}

/* LLR-CFG-014, LLR-CFG-043: order in rule group 7 and before rule group 8: a duplicate port
 * name 0x17C comes first; a missing TX entry of the transmit VL without port (0x18B of
 * group 8) comes after: the same table with port 2 back on VL 2 fails 0x18B. */
static void test_vl_no_port_order(void)
{
    tbl_ports_vl2();
    hdr.port_count = 2u;                        /* VL 2 without port */
    ents[1].vl_index = NO_VL;                   /* and without its TX entry (rule 0x18B) */
    ents[1].actions = ACT_RX;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_VL_NO_PORT, 2u, 0u);
    hdr.port_count = 3u;                        /* port 2 on VL 2 again: group 8 is reached */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_VL_ENTRIES, 2u, 0u);
    hdr.port_count = 2u;
    set_port_name(1u, "TX_SAMPLING");           /* name of port 0 */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_PORT_NAME_DUP, 1u, 0u);
    set_port_name(1u, "RX_QUEUING");
}

/* ------------------------------------- group 7 transmit SAP port, temporary (LLR-CFG-044) */

/* HLR-CFG-044, LLR-CFG-044: transmit sampling and queuing ports pass; a transmit SAP port fails
 * with (p, 0): on VL 0 next to its sampling port 0 (port 2), and as the only port of VL 2 (port 2;
 * VL 2 passes 0x198); a receive SAP port passes; ES_CFG_RULE_TX_SAP is 0x199. */
static void test_tx_sap(void)
{
    tbl_ports();
    EXPECT_OK();                                /* transmit sampling port 0, queuing port 2 */
    make_tx_sap(2u);                            /* VL 0: sampling port 0 and SAP port 2 */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_TX_SAP, 2u, 0u);
    tbl_ports_vl2();
    make_tx_sap(2u);                            /* VL 2: SAP port 2 only */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_TX_SAP, 2u, 0u);
    tbl_ports();
    ports[1].mode = SAP;                        /* receive SAP port 1 */
    (void)build();
    EXPECT_OK();
    TEST_ASSERT_EQUAL_HEX32(0x199, ES_CFG_RULE_TX_SAP);
}

/* LLR-CFG-044: the transmit SAP port with the lowest record index: ports 0 and 2 transmit SAP give
 * (0, 0), also with port 0 on VL 2 and port 2 on VL 0 (the record index decides, not the VL); a
 * receive SAP port 1 below the transmit SAP port 2 is not reported: (2, 0). */
static void test_tx_sap_lowest(void)
{
    tbl_ports();
    make_tx_sap(0u);
    make_tx_sap(2u);
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_TX_SAP, 0u, 0u);
    tbl_ports_vl2();
    ports[0].vl_index = 2u;                     /* SAP port 0 on VL 2, SAP port 2 on VL 0 */
    ports[2].vl_index = 0u;
    make_tx_sap(0u);
    make_tx_sap(2u);
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_TX_SAP, 0u, 0u);
    tbl_ports();
    ports[1].mode = SAP;
    make_tx_sap(2u);
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_TX_SAP, 2u, 0u);
}

/* LLR-CFG-014, LLR-CFG-044: order 0x198 < 0x199 < rule group 8:
 * a transmit VL without port (VL 2) is reported 0x198 before the transmit SAP port 0 (0x198 is the
 * permanent rule: deleting 0x199 changes no other result); a transmit SAP port before a missing TX
 * entry (0x18B of group 8) of its VL: the same table with port 2 a sampling port fails 0x18B. */
static void test_tx_sap_order(void)
{
    tbl_ports_vl2();
    hdr.port_count = 2u;                        /* VL 2 without port */
    make_tx_sap(0u);                            /* port 0 transmit SAP */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_VL_NO_PORT, 2u, 0u);
    tbl_ports_vl2();
    make_tx_sap(2u);                            /* VL 2: SAP port 2 only */
    ents[1].vl_index = NO_VL;                   /* and no TX entry of VL 2 (rule 0x18B) */
    ents[1].actions = ACT_RX;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_TX_SAP, 2u, 0u);
    set_tx_port(2u, 2u, 1001u, "TX_SAMPLING_2");
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_VL_ENTRIES, 2u, 0u);
}

/* ------------------------------------------------- group 7 transmit storage (LLR-CFG-053) */

/* Table in buf: passes with msgs message elements and bodies body elements, and fails with 0x19A
 * detail 0 with one message element less (with any number of body elements: the messages first) and
 * detail 1 with one body element less. */
static void expect_elements_at(uint32_t msgs, uint32_t bodies, int line)
{
    set_elements(msgs, bodies);
    expect_ok_at(BUF_BYTES, line);
    set_elements(msgs - 1u, bodies);
    expect_reject_at(BUF_BYTES, ES_CFG_RULE_TX_STORAGE, 0u, 0u, line);
    set_elements(msgs - 1u, 0u);
    expect_reject_at(BUF_BYTES, ES_CFG_RULE_TX_STORAGE, 0u, 0u, line);
    set_elements(0xFFFFFFFFu, bodies - 1u);
    expect_reject_at(BUF_BYTES, ES_CFG_RULE_TX_STORAGE, 0u, 1u, line);
}

#define EXPECT_ELEMENTS(msgs, bodies) expect_elements_at((msgs), (bodies), __LINE__)

/* HLR-CFG-048, LLR-CFG-053: message and body elements of tables with sampling, queuing and receive
 * ports of several depths, lengths and networks, each checked at its expected need (accepted) and
 * one element below it (rejected, EXPECT_ELEMENTS()); a table without transmit port needs none. */
static void test_tx_storage(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x19A, ES_CFG_RULE_TX_STORAGE);
    tbl_ports();                                /* sampling port 0, queuing port 2 of depth 1 */
    EXPECT_ELEMENTS(1u + 2u, 2u + 1u);
    ports[1].queue_depth = 4u;                  /* receive queuing */
    (void)build();
    EXPECT_ELEMENTS(1u + 2u, 2u + 1u);
    ports[2].queue_depth = 4u;
    (void)build();
    EXPECT_ELEMENTS(1u + 5u, 5u + 1u);
    ports[2].queue_depth = 2u;
    ports[2].max_msg = 153u;                    /* Lmax 200 - 47: the last length of one frame */
    (void)build();
    EXPECT_ELEMENTS(1u + 3u, 3u + 1u);
    ports[2].max_msg = 154u;                    /* 162 bytes in parts of 160: two frames */
    (void)build();
    EXPECT_ELEMENTS(1u + 3u, (3u * 2u) + 1u);
    tgt.networks = NET_A | NET_B;
    vls[0].networks = NET_B;
    (void)build();
    EXPECT_ELEMENTS(1u + 3u, (3u * 2u) + 1u);
    vls[0].networks = NET_A | NET_B;
    (void)build();
    EXPECT_ELEMENTS(1u + 3u, (3u * 2u) + 2u);
    set_tx_port(2u, 0u, 1001u, "TX_SAMPLING_2");
    (void)build();                              /* sampling ports only: no body element */
    set_elements(2u, 0u);
    EXPECT_OK();
    set_elements(1u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_TX_STORAGE, 0u, 0u);
    hdr.vl_count = 1u;                          /* no transmit port: nothing needed */
    set_vl(0u, 11u, RX, 1518u, 128u, NET_A);
    set_rx_port(0u, 0u, 3000u, "RX_QUEUING");
    hdr.port_count = 1u;
    ents[0].vl_index = NO_VL;
    ents[0].actions = ACT_RX;
    (void)build();
    set_elements(0u, 0u);
    EXPECT_OK();
}

/* LLR-CFG-053: frames and networks of the VL of each port: queuing ports of 100 bytes on VL 0
 * (Lmax 200: one frame, network A) and on VL 2 (Lmax 64: 108 bytes in parts of 24, five frames;
 * networks A and B), summed over the port records. */
static void test_tx_storage_vl(void)
{
    tbl_ports_vl2();
    tgt.networks = NET_A | NET_B;
    vls[2].lmax = 64u;
    vls[2].networks = NET_A | NET_B;
    ports[0].mode = QUEUING;
    ports[0].queue_depth = 2u;
    ports[0].max_msg = 100u;
    (void)build();
    EXPECT_ELEMENTS(3u + 2u, ((3u * 1u) + 1u) + ((2u * 5u) + 2u));
}

/* LLR-CFG-014, LLR-CFG-053: the last rule of group 7: a transmit SAP port (0x199) is reported
 * before it, a missing TX entry (0x18B of group 8) after it. */
static void test_tx_storage_order(void)
{
    tbl_ports_vl2();
    make_tx_sap(2u);
    (void)build();
    set_elements(0u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_TX_SAP, 2u, 0u);
    tbl_ports_vl2();
    ents[1].vl_index = NO_VL;                   /* no TX entry of VL 2 */
    ents[1].actions = ACT_RX;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_TX_STORAGE, 0u, 0u);
    set_elements(3u, 2u);
    EXPECT_REJECT(ES_CFG_RULE_TX_STORAGE, 0u, 1u);
    set_elements(3u, 3u);
    EXPECT_REJECT(ES_CFG_RULE_VL_ENTRIES, 2u, 0u);
}

/* LLR-CFG-053: no need is cut to 16 bits: a queuing port of depth 65535 needs 65536 messages, and
 * with 8192 bytes on Lmax 64 (342 frames) 65536 x 342 + 1 bodies. With the largest storage of an ES
 * (65535 messages and bodies) depth 65533 passes, 65534 fails at the bodies, 65535 at the messages
 * (the depth rule 0x175 accepts each). */
static void test_tx_storage_wide(void)
{
    tbl_one_tx();
    ports[0].mode = QUEUING;
    ports[0].queue_depth = 65535u;
    (void)build();
    EXPECT_ELEMENTS(65536u, 65536u + 1u);
    set_elements(65535u, 65535u);
    EXPECT_REJECT(ES_CFG_RULE_TX_STORAGE, 0u, 0u);
    set16(port_at(0u) + P_DEPTH, 65534u);
    EXPECT_REJECT(ES_CFG_RULE_TX_STORAGE, 0u, 1u);
    set16(port_at(0u) + P_DEPTH, 65533u);
    EXPECT_OK();
    ports[0].queue_depth = 65535u;
    ports[0].max_msg = 8192u;
    (void)build();
    EXPECT_ELEMENTS(65536u, (65536u * 342u) + 1u);
}

/* LLR-CFG-039, LLR-CFG-053: frames(m, v) equal to the reference of frames_ref.h at both sides of
 * every step for every Lmax, seen through the body need of one queuing port of depth 1 (2 x frames
 * + 1). test_es_txport compares the port memory with the same reference, so the check and the port
 * memory agree for every table that passes. */
static void test_tx_storage_frames(void)
{
    static uint32_t m[FRAMES_REF_POINTS];
    uint32_t lmax;

    tbl_one_tx();
    ports[0].mode = QUEUING;
    ports[0].queue_depth = 1u;
    (void)build();
    for (lmax = FRAMES_REF_LMAX_MIN; lmax <= FRAMES_REF_LMAX_MAX; lmax++) {
        const uint32_t n = frames_ref_points(lmax, m);
        uint32_t i;

        put16(vl_at(0u) + V_LMAX, lmax);
        for (i = 0u; i < n; i++) {
            const uint32_t need = (2u * frames_ref(m[i], lmax)) + 1u;

            set16(port_at(0u) + P_MAX_MSG, m[i]);
            set_elements(2u, need);
            TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_OK, es_config_check(buf, BUF_BYTES, &tgt, &res));
            set_elements(2u, need - 1u);
            TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_REJECTED,
                                    es_config_check(buf, BUF_BYTES, &tgt, &res));
            TEST_ASSERT_EQUAL_HEX32(ES_CFG_RULE_TX_STORAGE, res.rule);
            TEST_ASSERT_EQUAL_HEX32(1u, res.detail);
        }
    }
}

#ifdef ES_CONFIG_TEST_REFUSED
/* LLR-CFG-053, LLR-LIB-003 (refusing-fake build): a refused frames(m, v) of a transmit queuing port
 * (tbl_ports() with 200 bytes on Lmax 200: two frames, the only division of the table) rejects with
 * detail 1, and with detail 0 when the messages are above their capacity as well; a sampling port
 * divides nothing. */
static void test_refused_tx_storage(void)
{
    tbl_ports();
    ports[2].max_msg = 200u;
    (void)build();
    EXPECT_ELEMENTS(1u + 2u, (2u * 2u) + 1u);
    set_elements(ELEMENTS, ELEMENTS);
    udiv_calls = 0u;
    EXPECT_OK();
    TEST_ASSERT_EQUAL_UINT32(1u, udiv_calls);
    udiv_mode = UDIV_FAKE_REFUSE_ALL;
    EXPECT_REJECT(ES_CFG_RULE_TX_STORAGE, 0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(1u, udiv_refusals);
    set_elements(2u, ELEMENTS);
    EXPECT_REJECT(ES_CFG_RULE_TX_STORAGE, 0u, 0u);
    tbl_one_tx();
    set_elements(1u, 0u);
    udiv_calls = 0u;
    EXPECT_OK();
    TEST_ASSERT_EQUAL_UINT32(0u, udiv_calls);
}
#endif

/* ------------------------------------------------- group 8 entries (LLR-CFG-022, LLR-CFG-036) */

/* HLR-CFG-008, HLR-CFG-019, LLR-CFG-022.1: entry times 127999, 128000 and 2^32 - 1 for the last
 * and the only entry; a time equal to and below the one before; two failing entries (the lower
 * reported); entry 0 at 999 us; entries at 1 and 2 us. */
static void test_entry_time(void)
{
    tbl_rx_only();                              /* entry i at i x 1000 us */
    set32(entry_at(127u) + E_TIME, TIME_MAX);
    EXPECT_OK();
    set32(entry_at(127u) + E_TIME, PERIOD);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_TIME, 127u, 0u);
    set32(entry_at(127u) + E_TIME, 0xFFFFFFFFu);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_TIME, 127u, 0u);
    set32(entry_at(127u) + E_TIME, 127000u);
    set32(entry_at(5u) + E_TIME, 4000u);        /* equal to entry 4 */
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_TIME, 5u, 0u);
    set32(entry_at(5u) + E_TIME, 3999u);        /* below entry 4 */
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_TIME, 5u, 0u);
    set32(entry_at(3u) + E_TIME, PERIOD);       /* lower entry first */
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_TIME, 3u, 0u);
    tbl_rx_only();
    set32(entry_at(0u) + E_TIME, 999u);         /* entry 0 at 999 us, 1 us before entry 1 */
    EXPECT_OK();
    set32(entry_at(0u) + E_TIME, 1000u);        /* entry 0 in range: entry 1 fails the order */
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_TIME, 1u, 0u);
    set32(entry_at(0u) + E_TIME, TIME_MAX);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_TIME, 1u, 0u);
    set32(entry_at(0u) + E_TIME, 1u);
    set32(entry_at(1u) + E_TIME, 2u);           /* 1 and 2 us: off any grid */
    EXPECT_OK();
    tbl_one_tx();
    set32(entry_at(0u) + E_TIME, TIME_MAX);     /* the only entry at 127999 us */
    EXPECT_OK();
    set32(entry_at(0u) + E_TIME, PERIOD);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_TIME, 0u, 0u);
}

/* HLR-CFG-008, HLR-CFG-019, LLR-CFG-022.2, LLR-CFG-036.1: actions 0, bit 2 (no action of the
 * format) and each of bits 3 to 7 with RX and TX, a bad reserved byte with and without bad actions,
 * two failing entries. */
static void test_actions(void)
{
    uint32_t bit;

    tbl_rx_only();
    set8(entry_at(7u) + E_ACTIONS, 0u);
    EXPECT_REJECT(ES_CFG_RULE_ACTIONS, 7u, 0u);
    set8(entry_at(7u) + E_ACTIONS, ACT_BIT2);
    EXPECT_REJECT(ES_CFG_RULE_ACTIONS, 7u, 0u);
    set8(entry_at(7u) + E_ACTIONS, ACT_RX | ACT_BIT2);
    EXPECT_REJECT(ES_CFG_RULE_ACTIONS, 7u, 0u);
    for (bit = 3u; bit < 8u; bit++) {
        set8(entry_at(7u) + E_ACTIONS, ACT_RX | (1u << bit));
        EXPECT_REJECT(ES_CFG_RULE_ACTIONS, 7u, 0u);
    }
    set8(entry_at(7u) + E_RESERVED, 1u);        /* actions before reserved */
    EXPECT_REJECT(ES_CFG_RULE_ACTIONS, 7u, 0u);
    set8(entry_at(7u) + E_ACTIONS, ACT_RX);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_RESERVED, 7u, 0u);
    set8(entry_at(7u) + E_RESERVED, 0x80u);
    set8(entry_at(4u) + E_ACTIONS, 0u);         /* lower entry first */
    EXPECT_REJECT(ES_CFG_RULE_ACTIONS, 4u, 0u);
    set8(entry_at(4u) + E_ACTIONS, ACT_RX);
    set8(entry_at(7u) + E_RESERVED, 0u);
    EXPECT_OK();
    tbl_one_tx();                               /* the TX entry: TX with bit 2 */
    set8(entry_at(0u) + E_ACTIONS, ACT_TX | ACT_BIT2);
    EXPECT_REJECT(ES_CFG_RULE_ACTIONS, 0u, 0u);
}

/* HLR-CFG-019, LLR-CFG-036.2: vl_index of a TX entry 0xFFFF, vl_count and a receive VL; of an
 * RX-only entry a VL index; RX actions in a table without receive VL, in a TX + RX entry and in an
 * RX-only entry (no rule forbids them, 0x187 is retired). */
static void test_entry_vl(void)
{
    tbl_three_vl(1u, 2u, 3u);
    set16(entry_at(0u) + E_VL_INDEX, NO_VL);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_VL, 0u, 0u);
    set16(entry_at(0u) + E_VL_INDEX, 3u);       /* = vl_count */
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_VL, 0u, 0u);
    set16(entry_at(0u) + E_VL_INDEX, 2u);       /* TX on the receive VL */
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_VL, 0u, 0u);
    tbl_three_vl(1u, 2u, 3u);
    set16(entry_at(5u) + E_VL_INDEX, 0u);       /* no TX action, vl_index not 0xFFFF */
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_VL, 5u, 0u);
    tbl_one_tx();                               /* no receive VL */
    set8(entry_at(0u) + E_ACTIONS, ACT_TX | ACT_RX);
    EXPECT_OK();
    set16(entry_at(0u) + E_VL_INDEX, NO_VL);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_VL, 0u, 0u);
    tbl_one_tx();
    hdr.sched_count = 2u;                       /* an RX-only entry at 1000 us */
    ents[1].time = ROW;
    ents[1].vl_index = NO_VL;
    ents[1].actions = ACT_RX;
    (void)build();
    EXPECT_OK();
}

/* LLR-CFG-022, LLR-CFG-036, LLR-CFG-014: an entry with bad time, actions, reserved byte and
 * vl_index, mended one field at a time (the rule reported at each step); a bad vl_index of entry 1
 * with a bad time of entry 2, a bad reserved byte of entry 1 with bad actions of entry 2. */
static void test_entry_order(void)
{
    tbl_three_vl(1u, 2u, 3u);                   /* entry 1: TX of VL 1 at 10 us */
    put32(entry_at(1u) + E_TIME, 0u);
    put8(entry_at(1u) + E_ACTIONS, ACT_BIT2);
    put8(entry_at(1u) + E_RESERVED, 1u);
    put16(entry_at(1u) + E_VL_INDEX, 2u);       /* the receive VL */
    seal();
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_TIME, 1u, 0u);
    set32(entry_at(1u) + E_TIME, STEP);
    EXPECT_REJECT(ES_CFG_RULE_ACTIONS, 1u, 0u);
    set8(entry_at(1u) + E_ACTIONS, ACT_TX);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_RESERVED, 1u, 0u);
    set8(entry_at(1u) + E_RESERVED, 0u);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_VL, 1u, 0u);
    set16(entry_at(1u) + E_VL_INDEX, 1u);
    EXPECT_OK();
    put16(entry_at(1u) + E_VL_INDEX, NO_VL);
    put32(entry_at(2u) + E_TIME, STEP);         /* equal to entry 1 */
    seal();
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_VL, 1u, 0u);
    set16(entry_at(1u) + E_VL_INDEX, 1u);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_TIME, 2u, 0u);
    tbl_three_vl(1u, 2u, 3u);
    put8(entry_at(1u) + E_RESERVED, 0x80u);
    put8(entry_at(2u) + E_ACTIONS, 0u);
    seal();
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_RESERVED, 1u, 0u);
}

/* ------------------------------------------------------------ group 8 properties (LLR-CFG-023) */

/*
 * Two transmit VLs (Lmax 64, network A): VL 0 BAG 128 ms with one TX entry at 0, VL 1 BAG bag ms
 * with one entry per BAG, 10 us after the start of every BAG (entries 1 to 128 / bag at
 * 10 + (k - 1) x bag x 1000 us).
 */
static void tbl_tx_bag(uint8_t bag)
{
    uint32_t n = ROWS / bag;
    uint32_t k;

    base_header();
    hdr.vl_count = 2u;
    set_vl(0u, 1u, TX, 64u, 128u, NET_A);
    set_vl(1u, 2u, TX, 64u, bag, NET_A);
    tx_ports_all();
    hdr.sched_count = n + 1u;
    ents[0].time = 0u;
    ents[0].vl_index = 0u;
    ents[0].actions = ACT_TX | ACT_RX;
    for (k = 1u; k <= n; k++) {
        ents[k].time = STEP + ((k - 1u) * (uint32_t)bag * ROW);
        ents[k].vl_index = 1u;
        ents[k].actions = ACT_TX;
    }
    (void)build();
}

/* HLR-CFG-020, LLR-CFG-023.1: tbl_tx_bag() at BAG 4, 1 and 128 ms: entries exactly one BAG apart,
 * one entry 1 us early and 1 us late, the last entry late and the first early across the period
 * end, a VL with one entry; the detail (i, v) of each failure. */
static void test_spacing(void)
{
    tbl_tx_bag(4u);                             /* VL 1: entries 1 to 32, 4000 us apart */
    EXPECT_OK();
    ents[3].time -= 1u;                         /* 3999 us after entry 2 */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_SPACING, 3u, 1u);
    ents[3].time += 2u;                         /* 4001 after entry 2, 3999 before entry 4 */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_SPACING, 4u, 1u);
    tbl_tx_bag(4u);
    ents[32].time += 1u;                        /* last entry late: wrap gap 3999 us */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_SPACING, 1u, 1u);
    tbl_tx_bag(4u);
    ents[1].time -= 1u;                         /* first entry early: wrap gap 3999 us */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_SPACING, 1u, 1u);
    tbl_tx_bag(1u);                             /* BAG 1 ms: 128 entries 1000 us apart */
    EXPECT_OK();
    ents[128].time -= 1u;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_SPACING, 128u, 1u);
    tbl_tx_bag(128u);                           /* VL 1 with one entry, at 10 us */
    EXPECT_OK();
}

/* HLR-CFG-020, LLR-CFG-023.2: entry counts per transmit VL: one entry missing at BAG 32 (gaps
 * 32000, 32000 and 64000 us), one entry more (the spacing rule reports it), a VL of BAG 64 with one
 * entry; detail (v, 0). */
static void test_vl_entries(void)
{
    tbl_tx_bag(32u);                            /* VL 1 at 10, 32010, 64010, 96010 */
    hdr.sched_count = 4u;                       /* VL 1: 3 entries */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_VL_ENTRIES, 1u, 0u);
    tbl_tx_bag(32u);
    set16(entry_at(0u) + E_VL_INDEX, 1u);       /* VL 1: 5 entries (wrap gap 31990), VL 0: none */
    EXPECT_REJECT(ES_CFG_RULE_SPACING, 0u, 1u);
    tbl_tx_bag(32u);
    set_vl(0u, 1u, TX, 64u, 64u, NET_A);        /* VL 0 BAG 64: one entry of 2 */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_VL_ENTRIES, 0u, 0u);
    set8(vl_at(1u) + V_BAG, 64u);               /* VL 1 BAG 64: 32000 us apart, spacing first */
    EXPECT_REJECT(ES_CFG_RULE_SPACING, 1u, 1u);
}

/* LLR-CFG-023: the spacing of every TX entry (023.1) before the entry count of any VL (023.2): a
 * count failure of VL 0 is reported after the spacing failure of entry 5 (VL 1); RX-only entries
 * between the entries of a VL take no part (tbl_three_vl(): VL 0 and VL 1 one entry each among 127
 * RX-only entries). */
static void test_property_order(void)
{
    tbl_tx_bag(4u);
    set_vl(0u, 1u, TX, 64u, 64u, NET_A);        /* VL 0: one entry of 2 */
    ents[5].time -= 1u;                         /* VL 1: entry 5 3999 us after entry 4 */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_SPACING, 5u, 1u);
    ents[5].time += 1u;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_VL_ENTRIES, 0u, 0u);
    tbl_three_vl(1u, 2u, 3u);
    EXPECT_OK();
}

/* Transmit VL 0 under test (BAG 128, Lmax lmax) at the given speed with its TX entry 1 at start us;
 * entry 0 at 0 is the TX entry of a second transmit VL 1 (BAG 128, Lmax 64) with the RX action
 * (the RX entry of rule 0x194). */
static void tbl_tx_at(uint32_t speed, uint16_t lmax, uint32_t start)
{
    base_header();
    hdr.speed = speed;
    hdr.vl_count = 2u;
    set_vl(0u, 1u, TX, lmax, 128u, NET_A);
    set_vl(1u, 2u, TX, 64u, 128u, NET_A);
    tx_ports_all();
    hdr.sched_count = 2u;
    ents[0].time = 0u;
    ents[0].vl_index = 1u;
    ents[0].actions = ACT_TX | ACT_RX;
    ents[1].time = start;
    ents[1].vl_index = 0u;
    ents[1].actions = ACT_TX;
    (void)build();
}

/* Wrap-pair fixture at 100 Mb/s, 130 entries: VL 0 (TX, Lmax 64), VL 1 (TX, Lmax 1518), VL 2
 * (RX), RX-only entries at 1000 to 127000 us. rx_after false: entry 0 RX only at 0, the TX entry
 * of VL 0 at 5 us (entry 1, the first TX entry), the TX entry of VL 1 at t (entry 129, the last TX
 * entry and the last entry). rx_after true: the TX entry of VL 0 with RX at 0 (entry 0), the TX
 * entry of VL 1 at t (entry 128, the last TX entry), RX only at 127990 us (entry 129, after it). t
 * above 127000 us, below 127990 us. */
static void tbl_wrap_inner(bool rx_after, uint32_t t)
{
    uint32_t n = 0u;
    uint32_t r;

    base_header();
    hdr.speed = 100u;
    hdr.vl_count = 3u;
    set_vl(0u, 1u, TX, 64u, 128u, NET_A);
    set_vl(1u, 2u, TX, 1518u, 128u, NET_A);
    set_vl(2u, 3u, RX, 1518u, 128u, NET_A);
    tx_ports_all();
    if (!rx_after) {
        ents[n].time = 0u;
        ents[n].vl_index = NO_VL;
        ents[n].actions = ACT_RX;
        n++;
        ents[n].time = 5u;
        ents[n].vl_index = 0u;
        ents[n].actions = ACT_TX;
        n++;
    } else {
        ents[n].time = 0u;
        ents[n].vl_index = 0u;
        ents[n].actions = ACT_TX | ACT_RX;
        n++;
    }
    for (r = 1u; r < ROWS; r++) {
        ents[n].time = r * ROW;
        ents[n].vl_index = NO_VL;
        ents[n].actions = ACT_RX;
        n++;
    }
    ents[n].time = t;
    ents[n].vl_index = 1u;
    ents[n].actions = ACT_TX;
    n++;
    if (rx_after) {
        ents[n].time = PERIOD - STEP;
        ents[n].vl_index = NO_VL;
        ents[n].actions = ACT_RX;
        n++;
    }
    TEST_ASSERT_EQUAL_UINT32(ROWS + 2u, n);
    hdr.sched_count = n;
    (void)build();
}

/* HLR-CFG-020, LLR-CFG-023: no wire-time rule in group 8 (0x189 retired; the frame spacing is rule
 * group 9) and no row rule (0x18A retired): a single TX entry of Lmax 1518 at 10 Mb/s (1230.4 us on
 * the wire) passes; Lmax 1518 at 10 Mb/s 1 us before a whole ms (6 ms and the period end less its
 * wire time) and at 100 Mb/s, on A and on A and B, pass. */
static void test_frame_across_row(void)
{
    tbl_one_tx();
    hdr.speed = 10u;
    vls[0].lmax = 1518u;
    (void)build();
    EXPECT_OK();
    tbl_tx_at(10u, 1518u, (6u * ROW) - 1u);
    EXPECT_OK();
    tbl_tx_at(10u, 1518u, PERIOD - 1231u);      /* ends at the period end */
    EXPECT_OK();
    tbl_tx_at(100u, 1518u, (6u * ROW) - 1u);
    EXPECT_OK();
    tgt.networks = NET_A | NET_B;               /* on A and B: the same wire time */
    vls[0].networks = NET_A | NET_B;
    (void)build();
    EXPECT_OK();
}

/* HLR-CFG-020, LLR-CFG-023, LLR-CFG-037: no watchdog entry is needed (rule 0x18E retired), but an
 * RX entry is: a TX-only schedule of one transmit VL (BAG 128, one TX entry at 0) passes rule group
 * 8 and fails the RX room rule with (0xFFFF, 0) (no RX entry); with the RX action on that entry it
 * passes. */
static void test_tx_only(void)
{
    const es_cfg_entry_t *e;

    tbl_one_tx();
    ents[0].actions = ACT_TX;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0xFFFFu, 0u);
    TEST_ASSERT_EQUAL_UINT32(0u, r_calls);
    ents[0].actions = ACT_TX | ACT_RX;
    (void)build();
    EXPECT_OK();
    e = es_config_entry(0u);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL_UINT8(ACT_TX | ACT_RX, e->actions);
    TEST_ASSERT_NULL(es_config_entry(1u));
}

/* ------------------------------------------------------------ LLR-CFG-013, 025, 026 */

/* LLR-CFG-026: before any check the accessors return NULL (first test of the run). */
static void test_accessors_before_check(void)
{
    TEST_ASSERT_NULL(es_config_global());
    TEST_ASSERT_NULL(es_config_vl(0u));
    TEST_ASSERT_NULL(es_config_port(0u));
    TEST_ASSERT_NULL(es_config_entry(0u));
}

/* LLR-CFG-005, LLR-CFG-034, LLR-CFG-025: after a passed check the decoded tables hold every value
 * of the table (bsp_id, late_reaction, late_m, accident_limit, rx_slots; ticks_per_ms of the
 * target, entry times in ticks). */
static void test_decoded_tables(void)
{
    const es_cfg_global_t *g;
    const es_cfg_vl_t *v;
    const es_cfg_port_t *p;
    const es_cfg_entry_t *e;

    tbl_ports();
    hdr.config_id = 0xDEADBEEFu;
    hdr.mac_const = 0x03ABCDEFu;
    hdr.user_id = 0xA55Au;
    hdr.ip_ttl = 64u;
    hdr.ip_tos = 0x5Au;
    hdr.bsp_id = 0xFEDCBA98u;
    hdr.late_reaction = LATE_ACCIDENT;
    hdr.late_m = 7u;
    hdr.accident_limit = 255u;
    vls[1].rx_slots = 4u;
    ports[1].dst_kind = UNICAST;
    ports[1].dst_user_id = 0xA55Au;
    ports[1].dst_partition = 2u;
    ports[0].sub_vl = 1u;
    (void)build();
    EXPECT_OK();
    g = es_config_global();
    TEST_ASSERT_NOT_NULL(g);
    TEST_ASSERT_EQUAL_HEX32(0xDEADBEEFu, g->config_id);
    TEST_ASSERT_EQUAL_HEX32(get32(H_CRC), g->crc32);
    TEST_ASSERT_EQUAL_HEX32(0xFEDCBA98u, g->bsp_id);
    TEST_ASSERT_EQUAL_UINT32(TPM, g->ticks_per_ms);
    TEST_ASSERT_EQUAL_UINT8(LATE_ACCIDENT, g->late_reaction);
    TEST_ASSERT_EQUAL_UINT8(7u, g->late_m);
    TEST_ASSERT_EQUAL_UINT8(255u, g->accident_limit);
    TEST_ASSERT_EQUAL_HEX32(0x03ABCDEFu, g->mac_const);
    TEST_ASSERT_EQUAL_UINT32(100u, g->speed_mbps);
    TEST_ASSERT_EQUAL_HEX16(0xA55Au, g->user_id);
    TEST_ASSERT_EQUAL_UINT8(64u, g->ip_ttl);
    TEST_ASSERT_EQUAL_HEX8(0x5Au, g->ip_tos);
    TEST_ASSERT_EQUAL_UINT32(2u, g->vl_count);
    TEST_ASSERT_EQUAL_UINT32(3u, g->port_count);
    TEST_ASSERT_EQUAL_UINT32(ROWS, g->sched_count);
    v = es_config_vl(0u);
    TEST_ASSERT_NOT_NULL(v);
    TEST_ASSERT_EQUAL_UINT16(10u, v->vl_id);
    TEST_ASSERT_EQUAL_UINT16(200u, v->lmax);
    TEST_ASSERT_EQUAL_UINT8(TX, v->dir);
    TEST_ASSERT_EQUAL_UINT8(128u, v->bag_ms);
    TEST_ASSERT_EQUAL_UINT8(NET_A, v->networks);
    TEST_ASSERT_EQUAL_UINT8(2u, v->sub_vl_count);
    TEST_ASSERT_EQUAL_UINT8(3u, v->src_partition);
    TEST_ASSERT_EQUAL_UINT8(0u, v->rx_slots);
    v = es_config_vl(1u);
    TEST_ASSERT_NOT_NULL(v);
    TEST_ASSERT_EQUAL_UINT16(11u, v->vl_id);
    TEST_ASSERT_EQUAL_UINT8(RX, v->dir);
    TEST_ASSERT_EQUAL_UINT8(4u, v->rx_slots);
    p = es_config_port(0u);
    TEST_ASSERT_NOT_NULL(p);
    TEST_ASSERT_EQUAL_UINT16(17u, p->max_msg);
    TEST_ASSERT_EQUAL_UINT16(0u, p->queue_depth);
    TEST_ASSERT_EQUAL_UINT16(0u, p->vl_index);
    TEST_ASSERT_EQUAL_UINT16(1000u, p->src_udp);
    TEST_ASSERT_EQUAL_UINT16(2000u, p->dst_udp);
    TEST_ASSERT_EQUAL_UINT8(SAMPLING, p->mode);
    TEST_ASSERT_EQUAL_UINT8(TX, p->dir);
    TEST_ASSERT_EQUAL_UINT8(3u, p->partition);
    TEST_ASSERT_EQUAL_UINT8(1u, p->sub_vl);
    TEST_ASSERT_EQUAL_UINT8(MULTICAST, p->dst_kind);
    TEST_ASSERT_EQUAL_MEMORY(ports[0].name, p->name, NAME_BYTES);
    TEST_ASSERT_EQUAL_STRING("TX_SAMPLING", p->name);
    p = es_config_port(1u);
    TEST_ASSERT_NOT_NULL(p);
    TEST_ASSERT_EQUAL_UINT16(100u, p->max_msg);
    TEST_ASSERT_EQUAL_UINT16(1u, p->queue_depth);
    TEST_ASSERT_EQUAL_UINT16(1u, p->vl_index);
    TEST_ASSERT_EQUAL_UINT16(0u, p->src_udp);
    TEST_ASSERT_EQUAL_UINT16(3000u, p->dst_udp);
    TEST_ASSERT_EQUAL_HEX16(0xA55Au, p->dst_user_id);
    TEST_ASSERT_EQUAL_UINT8(QUEUING, p->mode);
    TEST_ASSERT_EQUAL_UINT8(RX, p->dir);
    TEST_ASSERT_EQUAL_UINT8(2u, p->partition);
    TEST_ASSERT_EQUAL_UINT8(UNICAST, p->dst_kind);
    TEST_ASSERT_EQUAL_UINT8(2u, p->dst_partition);
    TEST_ASSERT_EQUAL_STRING("RX_QUEUING", p->name);
    p = es_config_port(2u);
    TEST_ASSERT_NOT_NULL(p);
    TEST_ASSERT_EQUAL_STRING("TX_QUEUING", p->name);
    e = es_config_entry(0u);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL_UINT32(0u, e->time_ticks);
    TEST_ASSERT_EQUAL_UINT16(0u, e->vl_index);
    TEST_ASSERT_EQUAL_UINT8(ACT_TX | ACT_RX, e->actions);
    e = es_config_entry(1u);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL_UINT32(TPM, e->time_ticks);       /* 1000 us = 3000 ticks */
    e = es_config_entry(127u);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL_UINT32(127u * TPM, e->time_ticks);
    TEST_ASSERT_EQUAL_UINT16(NO_VL, e->vl_index);
    TEST_ASSERT_EQUAL_UINT8(ACT_RX, e->actions);
}

/* LLR-CFG-026: index at or above the count gives NULL. */
static void test_accessor_bounds(void)
{
    tbl_ports();
    EXPECT_OK();
    TEST_ASSERT_NOT_NULL(es_config_vl(1u));
    TEST_ASSERT_NULL(es_config_vl(2u));
    TEST_ASSERT_NULL(es_config_vl(0xFFFFFFFFu));
    TEST_ASSERT_NOT_NULL(es_config_port(2u));
    TEST_ASSERT_NULL(es_config_port(3u));
    TEST_ASSERT_NOT_NULL(es_config_entry(127u));
    TEST_ASSERT_NULL(es_config_entry(128u));
    tbl_one_tx();                               /* one VL, one port, one entry */
    EXPECT_OK();
    TEST_ASSERT_NOT_NULL(es_config_global());
    TEST_ASSERT_NOT_NULL(es_config_vl(0u));
    TEST_ASSERT_NULL(es_config_vl(1u));
    TEST_ASSERT_NOT_NULL(es_config_port(0u));
    TEST_ASSERT_NULL(es_config_port(1u));
    TEST_ASSERT_NOT_NULL(es_config_entry(0u));
    TEST_ASSERT_NULL(es_config_entry(1u));
    tbl_rx_only();                              /* no port (a receive VL needs none) */
    hdr.port_count = 0u;
    (void)build();
    EXPECT_OK();
    TEST_ASSERT_NULL(es_config_port(0u));
}

/* HLR-CFG-012, LLR-CFG-013, LLR-CFG-026: a passed check then a failed one (or BAD_ARG) leaves no
 * valid table (nothing converted is visible): every accessor returns NULL; also when the failure
 * is in the last rule group. */
static void test_validity(void)
{
    tbl_ports();
    EXPECT_OK();
    TEST_ASSERT_NOT_NULL(es_config_global());
    set32(H_MAGIC, 0u);
    EXPECT_REJECT(ES_CFG_RULE_MAGIC, 0u, 0u);
    TEST_ASSERT_NULL(es_config_global());
    TEST_ASSERT_NULL(es_config_vl(0u));
    TEST_ASSERT_NULL(es_config_port(0u));
    TEST_ASSERT_NULL(es_config_entry(0u));
    tbl_ports();
    EXPECT_OK();
    set_t(0u, BOARD_NS_NONE, 0u);              /* T(200) of the only TX entry */
    EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 0u, 0u);
    TEST_ASSERT_NULL(es_config_global());
    TEST_ASSERT_NULL(es_config_entry(0u));
    set_t(0u, 0u, 0u);
    EXPECT_OK();
    TEST_ASSERT_NOT_NULL(es_config_global());
    TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_BAD_ARG, es_config_check(buf, BUF_BYTES, &tgt, NULL));
    TEST_ASSERT_NULL(es_config_global());
    TEST_ASSERT_NULL(es_config_vl(0u));
}

/* -------------------------------------------- es_config_init() (LLR-CFG-027, 028, 030) */

/* The start-up glue passed every rule: no board_idle(), board_fatal(), netif_start() or
 * board_wdog_start() call, each value source asked once (the ES set of link speeds and the
 * configured networks too), no other netif call. */
/* es_config_init() with the area of the fakes as an exact copy (exact_copy()). */
static int32_t run_init(void)
{
    const uint8_t *area = fake_area;
    int32_t rc;

    if (fake_area != NULL) {
        fake_area = exact_copy(fake_area, fake_area_size);
    }
    rc = es_config_init();
    fake_area = area;
    return rc;
}

static void expect_init_ok_at(int line)
{
    UNITY_TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_OK, run_init(), line, "status");
    UNITY_TEST_ASSERT_EQUAL_UINT32(0u, calls_of(CALL_IDLE), line, "board_idle() called");
    UNITY_TEST_ASSERT_EQUAL_UINT32(0u, calls_of(CALL_FATAL), line, "board_fatal() called");
    UNITY_TEST_ASSERT_EQUAL_UINT32(0u, calls_of(CALL_START), line, "netif_start() called");
    UNITY_TEST_ASSERT_EQUAL_UINT32(0u, calls_of(CALL_WDOG), line, "board_wdog_start() called");
    UNITY_TEST_ASSERT_EQUAL_UINT32(1u, calls_of(CALL_AREA), line, "board_config_area() calls");
    UNITY_TEST_ASSERT_EQUAL_UINT32(1u, calls_of(CALL_SPEEDS), line, "netif_supported_speeds()");
    UNITY_TEST_ASSERT_EQUAL_UINT32(1u, calls_of(CALL_NETS), line, "netif_configured() calls");
    UNITY_TEST_ASSERT_EQUAL_UINT32(1u, calls_of(CALL_STORAGE), line, "board_storage() calls");
    UNITY_TEST_ASSERT_EQUAL_UINT32(0u, calls_of(CALL_NETIF_OTHER), line, "other netif call");
    UNITY_TEST_ASSERT(calls_of(CALL_WARN) <= 1u, line, "board_warn_bsp_id() more than once");
    UNITY_TEST_ASSERT_NOT_NULL(es_config_global(), line, "tables not valid");
}

/* The start-up glue rejected the table: exactly one board_idle() with the rule and detail, as the
 * last call (nothing after it), no board_fatal(), netif_start() or board_wdog_start(), tables
 * invalid, and ES_CFG_RC_REJECTED returned after the (fake) board_idle() returned. */
static void expect_init_idle_at(int32_t rule, uint32_t i1, uint32_t i2, int line)
{
    UNITY_TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_REJECTED, run_init(), line, "status");
    UNITY_TEST_ASSERT(!retired_code(idle_code), line, "retired rule code reported");
    UNITY_TEST_ASSERT_EQUAL_UINT32(1u, calls_of(CALL_IDLE), line, "board_idle() calls");
    UNITY_TEST_ASSERT_EQUAL_HEX32(rule, idle_code, line, "idle code");
    UNITY_TEST_ASSERT_EQUAL_HEX32((i1 << 16) | i2, idle_detail, line, "idle detail");
    UNITY_TEST_ASSERT(call_count <= LOG_MAX, line, "call log overflow");
    UNITY_TEST_ASSERT_EQUAL_INT(CALL_IDLE, call_log[call_count - 1u], line, "call after idle");
    UNITY_TEST_ASSERT_EQUAL_UINT32(0u, calls_of(CALL_FATAL), line, "board_fatal() called");
    UNITY_TEST_ASSERT_EQUAL_UINT32(0u, calls_of(CALL_START), line, "netif_start() called");
    UNITY_TEST_ASSERT_EQUAL_UINT32(0u, calls_of(CALL_WDOG), line, "board_wdog_start() called");
    UNITY_TEST_ASSERT_EQUAL_UINT32(1u, calls_of(CALL_SPEEDS), line, "netif_supported_speeds()");
    UNITY_TEST_ASSERT_EQUAL_UINT32(1u, calls_of(CALL_NETS), line, "netif_configured() calls");
    UNITY_TEST_ASSERT_EQUAL_UINT32(1u, calls_of(CALL_STORAGE), line, "board_storage() calls");
    UNITY_TEST_ASSERT_EQUAL_UINT32(0u, calls_of(CALL_NETIF_OTHER), line, "other netif call");
    UNITY_TEST_ASSERT_EQUAL_UINT32(0u, calls_of(CALL_WARN), line, "BSP ID warning on a rejection");
    UNITY_TEST_ASSERT_NULL(es_config_global(), line, "tables valid after a rejection");
}

/* The call log of the fakes is exactly the n calls of log (in this order). */
static void expect_log_at(const t_call_t *log, uint32_t n, int line)
{
    uint32_t i;

    UNITY_TEST_ASSERT_EQUAL_UINT32(n, call_count, line, "number of calls");
    for (i = 0u; (i < n) && (i < LOG_MAX); i++) {
        UNITY_TEST_ASSERT_EQUAL_INT(log[i], call_log[i], line, "call log");
    }
}

/* A failed board requirement (rule group 0): ES_CFG_RC_REJECTED, board_idle(rule, 0) as the last
 * call, tables invalid, call log exactly board_time_hz(), board_idle() (0x100) or board_time_hz(),
 * board_platform(), board_idle() (0x101): no table byte read (no board_config_area() call), no
 * netif call, no board_wdog_start(), no board_fatal(). */
static void expect_init_board_at(int32_t rule, int line)
{
    static const t_call_t log_time[] = { CALL_HZ, CALL_IDLE };
    static const t_call_t log_wdog[] = { CALL_HZ, CALL_PLATFORM, CALL_IDLE };

    UNITY_TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_REJECTED, run_init(), line, "status");
    UNITY_TEST_ASSERT_EQUAL_HEX32(rule, idle_code, line, "idle code");
    UNITY_TEST_ASSERT_EQUAL_HEX32(0u, idle_detail, line, "idle detail");
    if (rule == ES_CFG_RULE_BOARD_TIME) {
        expect_log_at(log_time, 2u, line);
    } else {
        expect_log_at(log_wdog, 3u, line);
    }
    UNITY_TEST_ASSERT_NULL(es_config_global(), line, "tables valid after a board rule");
}

#define EXPECT_INIT_OK()               expect_init_ok_at(__LINE__)
#define EXPECT_INIT_IDLE(r, a, b)      expect_init_idle_at((r), (a), (b), __LINE__)
#define EXPECT_INIT_BOARD(r)           expect_init_board_at((r), __LINE__)

/* Pass the ports table through the start-up glue (tables valid), then reset the fakes. */
static void init_after_pass(void)
{
    tbl_ports();
    fakes_reset();
    EXPECT_INIT_OK();
    fakes_reset();
}

/* LLR-CFG-027: a valid table in the configuration area passes with the board values: tables
 * valid and decoded from the area, ticks_per_ms = board_time_hz() / 1000 (3000000 -> 3000;
 * 19200000 -> 19200, the times converted with it: 127999 us -> 2457580.8 -> 2457580 ticks). */
static void test_init_good(void)
{
    tbl_ports();
    EXPECT_INIT_OK();
    TEST_ASSERT_EQUAL_HEX32(0x00C0FFEEu, es_config_global()->config_id);
    TEST_ASSERT_EQUAL_UINT32(2u, es_config_global()->vl_count);
    TEST_ASSERT_EQUAL_UINT32(3u, es_config_global()->port_count);
    TEST_ASSERT_EQUAL_UINT32(ROWS, es_config_global()->sched_count);
    TEST_ASSERT_EQUAL_UINT32(TPM, es_config_global()->ticks_per_ms);
    TEST_ASSERT_EQUAL_UINT32(TPM, es_config_entry(1u)->time_ticks);
    tbl_one_tx();
    ents[0].time = TIME_MAX;
    (void)build();
    fakes_reset();
    fake_hz = 19200000u;
    EXPECT_INIT_OK();
    TEST_ASSERT_EQUAL_UINT32(1u, es_config_global()->sched_count);
    TEST_ASSERT_EQUAL_UINT32(19200u, es_config_global()->ticks_per_ms);
    TEST_ASSERT_EQUAL_UINT32(2457580u, es_config_entry(0u)->time_ticks);
}

/* LLR-CFG-027: the region checked is the area and size of board_config_area() (a size below
 * total_size, a NULL area). */
static void test_init_area(void)
{
    uint32_t total;

    tbl_one_tx();
    total = get32(H_TOTAL_SIZE);
    fake_area_size = total;
    EXPECT_INIT_OK();
    fakes_reset();
    fake_area_size = total - 1u;
    EXPECT_INIT_IDLE(ES_CFG_RULE_TOTAL_SIZE, 0u, 0u);
    fakes_reset();
    fake_area = NULL;
    EXPECT_INIT_IDLE(ES_CFG_RULE_REGION_SIZE, 0u, 0u);
    fakes_reset();
    fake_area_size = 63u;
    EXPECT_INIT_IDLE(ES_CFG_RULE_REGION_SIZE, 0u, 0u);
}

/* HLR-CFG-023, LLR-CFG-030: board_time_hz() 0, 999, 1500, 2999999 and 2^32 - 1: the call log
 * board_time_hz(), board_idle(ES_CFG_RULE_BOARD_TIME, 0) and no table byte read; 3000000, 19200000,
 * 100000000, 4294967000 and 1000 (ticks_per_ms 1): the board check and the table pass. */
static void test_init_board_time(void)
{
    static const uint32_t bad[] = { 0u, 999u, 1500u, 2999999u, 0xFFFFFFFFu };
    static const uint32_t good[] = { 3000000u, 19200000u, 100000000u, 4294967000u };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(bad) / sizeof(bad[0])); i++) {
        init_after_pass();
        fake_hz = bad[i];
        EXPECT_INIT_BOARD(ES_CFG_RULE_BOARD_TIME);
    }
    for (i = 0u; i < (uint32_t)(sizeof(good) / sizeof(good[0])); i++) {
        tbl_ports();
        fakes_reset();
        fake_hz = good[i];
        EXPECT_INIT_OK();
        TEST_ASSERT_EQUAL_UINT32(good[i] / 1000u, es_config_global()->ticks_per_ms);
    }
    tbl_ports();
    fakes_reset();
    fake_hz = 1000u;
    EXPECT_INIT_OK();
    TEST_ASSERT_EQUAL_UINT32(1u, es_config_global()->ticks_per_ms);
}

/* HLR-CFG-023, LLR-CFG-030: wdog_ms of board_platform() 0 and 255: the call log board_time_hz(),
 * board_platform(), board_idle(ES_CFG_RULE_BOARD_WDOG, 0) and no table byte read; 256 and 500
 * pass. */
static void test_init_board_wdog(void)
{
    init_after_pass();
    fake_platform.wdog_ms = 0u;
    EXPECT_INIT_BOARD(ES_CFG_RULE_BOARD_WDOG);
    init_after_pass();
    fake_platform.wdog_ms = 255u;
    EXPECT_INIT_BOARD(ES_CFG_RULE_BOARD_WDOG);
    fakes_reset();
    fake_platform.wdog_ms = 256u;
    EXPECT_INIT_OK();
    fakes_reset();
    fake_platform.wdog_ms = 500u;
    EXPECT_INIT_OK();
}

/* HLR-CFG-023, LLR-CFG-027, LLR-CFG-030: order: the counter rate (0x100) before the watchdog
 * time-out (0x101), both before the table (a bad table with a bad wdog_ms: 0x101); the call log of
 * a passing start-up is exactly board_time_hz(), board_platform(), board_config_area(),
 * netif_supported_speeds(), netif_configured(), board_storage(). */
static void test_init_order(void)
{
    static const t_call_t log_pass[] = {
        CALL_HZ, CALL_PLATFORM, CALL_AREA, CALL_SPEEDS, CALL_NETS, CALL_STORAGE
    };

    tbl_ports();
    fakes_reset();
    EXPECT_INIT_OK();
    expect_log_at(log_pass, 6u, __LINE__);
    fakes_reset();
    fake_hz = 1500u;
    fake_platform.wdog_ms = 0u;
    EXPECT_INIT_BOARD(ES_CFG_RULE_BOARD_TIME);
    tbl_ports();
    set32(H_MAGIC, 0u);
    fakes_reset();
    fake_platform.wdog_ms = 0u;
    EXPECT_INIT_BOARD(ES_CFG_RULE_BOARD_WDOG);
}

/* LLR-CFG-027, LLR-CFG-028: target speeds = netif_supported_speeds() and target networks =
 * netif_configured(), each asked once, no other netif call (on a pass and on a rejection). */
static void test_init_speeds(void)
{
    tbl_one_tx();                               /* speed 100, VL 0 on network A */
    fake_speeds = NETIF_SPEED_10 | NETIF_SPEED_1000;
    EXPECT_INIT_IDLE(ES_CFG_RULE_SPEED, 0u, 0u);
    fakes_reset();
    fake_speeds = NETIF_SPEED_100;
    EXPECT_INIT_OK();
    TEST_ASSERT_EQUAL_UINT32(100u, es_config_global()->speed_mbps);
    fakes_reset();
    fake_networks = NET_B;
    EXPECT_INIT_IDLE(ES_CFG_RULE_VL_NETWORKS, 0u, 0u);
    tbl_one_tx();
    set8(vl_at(0u) + V_NETWORKS, NET_A | NET_B);
    fakes_reset();
    EXPECT_INIT_IDLE(ES_CFG_RULE_VL_NETWORKS, 0u, 0u);
    fakes_reset();
    fake_networks = NET_A | NET_B;
    EXPECT_INIT_OK();
    TEST_ASSERT_EQUAL_UINT32(NET_A | NET_B, es_config_vl(0u)->networks);
}

/* LLR-CFG-027: target t_ns = board_tx_time_ns(): its value decides rule 0x192 of the only TX
 * entry (tbl_ports(): Lmax 200 at 100 Mb/s, called with x 200 and speed index 1); then T(0) of
 * rule 0x193. */
static void test_init_platform(void)
{
    tbl_ports();                                /* RX entry in every row */
    fake_tx_ns = BOARD_NS_NONE;
    EXPECT_INIT_IDLE(ES_CFG_RULE_TX_SPACING, 0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(200u, fake_tx_x);
    TEST_ASSERT_EQUAL_UINT32(1u, fake_tx_s);
    fakes_reset();
    EXPECT_INIT_OK();
    TEST_ASSERT_EQUAL_UINT32(0u, fake_tx_x);    /* the last call: T(0) of rule 0x193 */
    TEST_ASSERT_NOT_EQUAL_UINT32(0xFFFFFFFFu, fake_rx_k);   /* R(k) asked by the room rule */
    fakes_reset();
    fake_rx_ns = BOARD_NS_NONE;                 /* target r_ns = board_rx_time_ns() */
    EXPECT_INIT_IDLE(ES_CFG_RULE_RX_ROOM, 0u, 0u);
    TEST_ASSERT_NOT_EQUAL_UINT32(0xFFFFFFFFu, fake_rx_k);
}

/* LLR-CFG-027, LLR-CFG-028: es_config_init() after a passed table with a failing table of several
 * rule groups and with an all-zero area: the call log, the board_idle() arguments, the return code
 * of the fake's returning board_idle() and the tables (EXPECT_INIT_IDLE()). */
static void test_init_failure(void)
{
    init_after_pass();
    set32(H_MAGIC, 0u);
    EXPECT_INIT_IDLE(ES_CFG_RULE_MAGIC, 0u, 0u);
    init_after_pass();
    put32(H_CRC, get32(H_CRC) ^ 1u);
    EXPECT_INIT_IDLE(ES_CFG_RULE_CRC, 0u, 0u);
    init_after_pass();
    set16(vl_at(1u) + V_LMAX, 1519u);
    EXPECT_INIT_IDLE(ES_CFG_RULE_VL_LMAX, 1u, 0u);
    init_after_pass();
    set16(port_at(2u) + P_DEPTH, 0u);
    EXPECT_INIT_IDLE(ES_CFG_RULE_PORT_DEPTH, 2u, 0u);
    init_after_pass();
    memset(buf, 0, sizeof(buf));                /* no table: all-zero area */
    EXPECT_INIT_IDLE(ES_CFG_RULE_TOTAL_SIZE, 0u, 0u);
}

/* LLR-CFG-031, LLR-CFG-040: a passed check with equal BSP IDs returns ES_CFG_RC_OK with the call
 * log of LLR-CFG-027 alone (no warning); with different IDs board_warn_bsp_id(table bsp_id,
 * platform bsp_id) once, as the last call, and still ES_CFG_RC_OK (the IDs decide nothing: any
 * value, 0 and 0xFFFFFFFF on either side); a rejected table with different IDs gives no warning
 * (LLR-CFG-028), nor does a failed board check. */
static void test_init_bsp_id(void)
{
    static const t_call_t log_pass[] = {
        CALL_HZ, CALL_PLATFORM, CALL_AREA, CALL_SPEEDS, CALL_NETS, CALL_STORAGE
    };
    static const t_call_t log_warn[] = {
        CALL_HZ, CALL_PLATFORM, CALL_AREA, CALL_SPEEDS, CALL_NETS, CALL_STORAGE, CALL_WARN
    };
    static const uint32_t ids[][2] = {   /* { table, board } */
        { BSP_ID_BASE, 0x5A000002u }, { 0u, 1u }, { 0xFFFFFFFFu, 0u }, { 1u, 0xFFFFFFFFu }
    };
    uint32_t i;

    tbl_ports();
    fakes_reset();
    EXPECT_INIT_OK();
    expect_log_at(log_pass, 6u, __LINE__);
    TEST_ASSERT_EQUAL_HEX32(BSP_ID_BASE, es_config_global()->bsp_id);
    for (i = 0u; i < (uint32_t)(sizeof(ids) / sizeof(ids[0])); i++) {
        tbl_ports();
        set32(H_BSP_ID, ids[i][0]);
        fakes_reset();
        fake_platform.bsp_id = ids[i][1];
        EXPECT_INIT_OK();
        expect_log_at(log_warn, 7u, __LINE__);
        TEST_ASSERT_EQUAL_HEX32(ids[i][0], warn_table_id);
        TEST_ASSERT_EQUAL_HEX32(ids[i][1], warn_board_id);
        TEST_ASSERT_EQUAL_HEX32(ids[i][0], es_config_global()->bsp_id);
    }
    tbl_ports();
    set32(H_BSP_ID, 0u);
    fakes_reset();
    fake_platform.bsp_id = 0u;                  /* equal again, both 0 */
    EXPECT_INIT_OK();
    expect_log_at(log_pass, 6u, __LINE__);
    tbl_ports();
    set32(H_BSP_ID, 7u);
    set16(port_at(2u) + P_DEPTH, 0u);           /* rejected table, IDs differ */
    fakes_reset();
    EXPECT_INIT_IDLE(ES_CFG_RULE_PORT_DEPTH, 2u, 0u);
    tbl_ports();
    set32(H_BSP_ID, 7u);
    fakes_reset();
    fake_platform.wdog_ms = 0u;                 /* failed board check, IDs differ */
    EXPECT_INIT_BOARD(ES_CFG_RULE_BOARD_WDOG);
}

/* ------------------------------------------------------------ further cases */

/* LLR-CFG-013, LLR-CFG-015: no byte at or after region_bytes is read, and none after byte 63
 * before rule group 1 passed: each check on a heap block of exactly region bytes (exact_copy();
 * AddressSanitizer in test_es_config aborts on a read beyond it). Region 63 and 64 with a table
 * of more bytes, region = total_size - 1 and = total_size, and target NULL with a table of 0
 * readable bytes (nothing read). */
static void test_read_bound(void)
{
    uint32_t total;
    const uint8_t *none;

    tbl_ports();
    total = get32(H_TOTAL_SIZE);
    expect_reject_at(63u, ES_CFG_RULE_REGION_SIZE, 0u, 0u, __LINE__);
    expect_reject_at(64u, ES_CFG_RULE_TOTAL_SIZE, 0u, 0u, __LINE__);
    expect_reject_at(total - 1u, ES_CFG_RULE_TOTAL_SIZE, 0u, 0u, __LINE__);
    expect_ok_at(total, __LINE__);
    none = exact_copy(NULL, 0u);
    TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_BAD_ARG, es_config_check(none, total, NULL, &res));
    TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_BAD_ARG, es_config_check(none, total, &tgt, NULL));
    fake_area_size = total;                     /* start-up glue on an area of total bytes */
    EXPECT_INIT_OK();
}

/* LLR-CFG-017: order inside rule group 3: a table with a bad speed value, a speed outside the ES
 * set, a bad reserved field and no VL, mended one at a time: the rule reported at each step. */
static void test_order_group3(void)
{
    tbl_empty();
    put32(H_RESERVED32, HZ + 500u);
    set32(H_SPEED, 50u);
    EXPECT_REJECT(ES_CFG_RULE_SPEED, 0u, 0u);
    set32(H_SPEED, 100u);
    tgt.speeds = NETIF_SPEED_10;
    EXPECT_REJECT(ES_CFG_RULE_SPEED, 0u, 0u);
    tgt.speeds = SPEEDS_ALL;
    EXPECT_REJECT(ES_CFG_RULE_HDR_RESERVED, 0u, 0u);
    set32(H_RESERVED32, 0u);
    EXPECT_REJECT(ES_CFG_RULE_VL_COUNT_ZERO, 0u, 0u);
}

/* LLR-CFG-014, LLR-CFG-017: the speed rule (group 3) comes before the group 5 and 9 rules: speed
 * 0 in a table that also fails late_reaction (group 5) or the TX spacing (group 9: T(1518) = 1518
 * ns at 1 ns per byte, over the wrap 1 us) is rejected by the speed rule. */
static void test_order_speed_first(void)
{
    speed_table(TPM, 10u);
    set8(H_LATE_REACTION, 0u);
    EXPECT_REJECT(ES_CFG_RULE_LATE_REACTION, 0u, 0u);
    set32(H_SPEED, 0u);
    EXPECT_REJECT(ES_CFG_RULE_SPEED, 0u, 0u);
    set_t(0u, 0u, 1u);
    tbl_tx_at(100u, 1518u, PERIOD - 1u);        /* within T(1518) over the wrap */
    EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 0u, 1u);
    set32(H_SPEED, 0u);
    EXPECT_REJECT(ES_CFG_RULE_SPEED, 0u, 0u);
}

/* LLR-CFG-018: order inside rule group 4: tables with a count above its capacity together with a
 * bad later count or layout: the rule reported for each. */
static void test_order_group4(void)
{
    tbl_one_tx();
    set16(H_VL_COUNT, TEST_VL_CAP + 1u);
    EXPECT_REJECT(ES_CFG_RULE_VL_COUNT, 0u, 0u);
#if TEST_PORT_CAP < 65535u
    tbl_one_tx();
    put16(H_PORT_COUNT, TEST_PORT_CAP + 1u);    /* 16-bit field: not built at 65535 */
    set32(H_SCHED_COUNT, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_COUNT, 0u, 0u);
#endif
    tbl_one_tx();
    set32(H_SCHED_COUNT, TEST_ENTRY_CAP + 1u);
    EXPECT_REJECT(ES_CFG_RULE_SCHED_COUNT, 0u, 0u);
}

/* LLR-CFG-019: order inside rule group 5: every field of the group wrong, mended one at a time:
 * the rule reported at each step, then the table passes. */
static void test_order_group5(void)
{
    tbl_one_tx();
    put32(H_MAC_CONST, 0u);
    put8(H_IP_TTL, 0u);
    put8(H_LATE_REACTION, 0u);
    put8(H_LATE_M, 0u);
    set8(H_ACCIDENT_LIMIT, 0u);
    EXPECT_REJECT(ES_CFG_RULE_MAC_CONST, 0u, 0u);
    set32(H_MAC_CONST, 0x03000000u);
    EXPECT_REJECT(ES_CFG_RULE_IP_TTL, 0u, 0u);
    set8(H_IP_TTL, 1u);
    EXPECT_REJECT(ES_CFG_RULE_LATE_REACTION, 0u, 0u);
    set8(H_LATE_REACTION, LATE_ACCIDENT);
    EXPECT_REJECT(ES_CFG_RULE_LATE_M, 0u, 0u);
    set8(H_LATE_M, 1u);
    EXPECT_REJECT(ES_CFG_RULE_ACCIDENT_LIMIT, 0u, 0u);
    set8(H_ACCIDENT_LIMIT, 1u);
    EXPECT_OK();
}

/* LLR-CFG-020: order of the field rules of a VL record: neighbouring fields wrong in pairs, the
 * rule reported for each pair. */
static void test_order_group6(void)
{
    tbl_one_tx();
    put16(vl_at(0u) + V_LMAX, 63u);
    set8(vl_at(0u) + V_BAG, 3u);
    EXPECT_REJECT(ES_CFG_RULE_VL_LMAX, 0u, 0u);
    put16(vl_at(0u) + V_LMAX, 64u);
    set8(vl_at(0u) + V_NETWORKS, 0u);
    EXPECT_REJECT(ES_CFG_RULE_VL_BAG, 0u, 0u);
    put8(vl_at(0u) + V_BAG, 128u);
    set8(vl_at(0u) + V_SUB_VL_COUNT, 0u);
    EXPECT_REJECT(ES_CFG_RULE_VL_NETWORKS, 0u, 0u);
    put8(vl_at(0u) + V_NETWORKS, NET_A);
    set8(vl_at(0u) + V_SRC_PART, 32u);
    EXPECT_REJECT(ES_CFG_RULE_VL_SUB_VL, 0u, 0u);
    put8(vl_at(0u) + V_SUB_VL_COUNT, 1u);
    set8(vl_at(0u) + V_RX_SLOTS, 1u);
    EXPECT_REJECT(ES_CFG_RULE_VL_PARTITION, 0u, 0u);
    put8(vl_at(0u) + V_SRC_PART, 1u);
    set8(vl_at(0u) + V_RESERVED, 1u);
    EXPECT_REJECT(ES_CFG_RULE_VL_RX_SLOTS, 0u, 0u);
    set8(vl_at(0u) + V_RX_SLOTS, 0u);
    EXPECT_REJECT(ES_CFG_RULE_VL_RESERVED, 0u, 0u);
}

/* LLR-CFG-021: the duplicate rules in port order: every rule for port i before port i + 1 (port 1
 * a transmit duplicate of port 0 before the name duplicate of port 2). */
static void test_port_dup_port_order(void)
{
    tbl_ports();
    set_tx_port(1u, 0u, 1000u, "TX_SAME_ADDRESS");  /* the addresses of port 0 */
    set_port_name(2u, "TX_SAMPLING");               /* the name of port 0 */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_PORT_TX_DUP, 1u, 0u);
}

/* LLR-CFG-021: transmit ports equal in every compared field but vl_index are no duplicate (second
 * transmit VL 2 with one TX entry). */
static void test_port_tx_dup_vl(void)
{
    tbl_ports();
    hdr.vl_count = 3u;
    set_vl(2u, 12u, TX, 200u, 128u, NET_A);
    vls[2].sub_vl_count = 2u;
    vls[2].src_partition = 3u;
    ents[1].vl_index = 2u;                      /* TX of VL 2 at the start of row 1 */
    ents[1].actions = ACT_TX | ACT_RX;
    set_tx_port(2u, 2u, 1000u, "TX_OTHER_VL");  /* port 0 but for vl_index */
    (void)build();
    EXPECT_OK();
    set16(port_at(2u) + P_VL_INDEX, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_TX_DUP, 2u, 0u);
}

/* LLR-CFG-021: a transmit SAP port with and without src_udp: reported by the temporary rule 0x199
 * (LLR-CFG-044) and by the UDP rule. */
static void test_port_sap_src_udp(void)
{
    tbl_ports();
    ports[2].mode = SAP;
    ports[2].dst_udp = 0u;
    ports[2].dst_kind = 0u;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_TX_SAP, 2u, 0u);
    set16(port_at(2u) + P_SRC_UDP, 0u);
    EXPECT_REJECT(ES_CFG_RULE_PORT_UDP, 2u, 0u);
}

/* ------------------------------------- group 9 spacing (LLR-CFG-024) and J (LLR-CFG-032) */

/* HLR-CFG-021, LLR-CFG-024.1: the TX spacing at equality on the converted times (rounded down)
 * against T in ticks rounded up, detail (i, ptx(i)); tbl_tx_at() (VL 1 at 0, VL 0 d us later,
 * 100 Mb/s), T(x) the same for every x. tpm 3000: T 30000 ns = 90 ticks: d 30 us passes, 29 us
 * fails with (1, 0); T 30001 ns (90.003 -> 91 ticks) fails at 30 us. tpm 19200 (not a whole
 * number of ticks per us): T 10000 ns = 192 ticks passes at 10 us (192 ticks), T 10001 ns
 * (192.02 -> 193 ticks) fails; C rounded down: 3 us = 57.6 -> 57 ticks: T 2968 ns (56.99 -> 57
 * ticks) passes, T 2969 ns (57.005 -> 58 ticks) fails. */
static void test_tx_spacing_edge(void)
{
    set_t(0u, 30000u, 0u);
    tbl_tx_at(100u, 64u, 30u);
    EXPECT_OK();
    tbl_tx_at(100u, 64u, 29u);
    EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 1u, 0u);
    set_t(0u, 30001u, 0u);
    tbl_tx_at(100u, 64u, 30u);
    EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 1u, 0u);
    tgt.ticks_per_ms = 19200u;
    set_t(0u, 10000u, 0u);
    tbl_tx_at(100u, 64u, 10u);
    EXPECT_OK();
    set_t(0u, 10001u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 1u, 0u);
    tbl_tx_at(100u, 64u, 3u);
    set_t(0u, 2968u, 0u);
    EXPECT_OK();
    set_t(0u, 2969u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 1u, 0u);
}

/* HLR-CFG-021, LLR-CFG-024.1: the x passed to T for two VLs of different Lmax; T(x) = 1000 ns
 * per byte (x us at tpm 3000): VL 1 (Lmax 105) at 0, VL 0 (Lmax 1518) at
 * 105 us passes, at 104 us fails with (1, 0), T called with x 105 at speed index 1 (100 Mb/s); the
 * wrap pair (0, 1) takes Lmax 1518 of VL 0: VL 0 at 128000 - 1518 us passes, at 128000 - 1517 us
 * fails with (0, 1), x 1518. One timeline for networks A and B: VL 0 on B, VL 1 on A (A and B
 * configured) fails the same (1, 0) at 104 us. */
static void test_tx_spacing_lmax(void)
{
    set_t(0u, 0u, 1000u);
    tbl_tx_at(100u, 1518u, 105u);
    vls[1].lmax = 105u;
    (void)build();
    EXPECT_OK();
    ents[1].time = 104u;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 1u, 0u);
    TEST_ASSERT_EQUAL_UINT32(105u, t_last_x);
    TEST_ASSERT_EQUAL_UINT32(1u, t_last_s);
    ents[1].time = PERIOD - 1518u;
    (void)build();
    EXPECT_OK();
    ents[1].time = PERIOD - 1517u;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(1518u, t_last_x);
    tgt.networks = NET_A | NET_B;
    vls[0].networks = NET_B;
    ents[1].time = 104u;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 1u, 0u);
}

/* HLR-CFG-021, LLR-CFG-024.1: TX entries across the period end with RX-only entries between them
 * (tbl_wrap_inner(), 100 Mb/s; T(x) = 100 ns per byte: T(1518) = 151800 ns = 455.4 -> 456 ticks
 * = 152 us): the first TX entry (entry 1, VL 0 at 5 us after an RX-only entry 0) against the last
 * TX entry (entry 129, VL 1) one period earlier: VL 1 at 128005 - 152 us passes, 1 us later fails
 * with (1, 129); a TX + RX entry 0 against the last TX entry 128 with an RX-only entry after it:
 * VL 1 at 128000 - 152 us passes, 1 us later fails with (0, 128). */
static void test_tx_spacing_wrap(void)
{
    set_t(0u, 0u, 100u);
    tbl_wrap_inner(false, (PERIOD + 5u) - 152u);
    EXPECT_OK();
    tbl_wrap_inner(false, (PERIOD + 5u) - 151u);
    EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 1u, ROWS + 1u);
    tbl_wrap_inner(true, PERIOD - 152u);
    EXPECT_OK();
    tbl_wrap_inner(true, PERIOD - 151u);
    EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 0u, ROWS);
}

/* HLR-CFG-021, LLR-CFG-024: the smallest table at 10, 100 and 1000 Mb/s with T 0 ns at one speed
 * index and BOARD_NS_NONE at the other two: passes, and the index T was called with. */
static void test_spacing_speed_index(void)
{
    static const uint32_t speed[] = { 10u, 100u, 1000u };
    uint32_t x;
    uint32_t s;

    for (x = 0u; x < SPEED_IDX_COUNT; x++) {
        speed_table(TPM, speed[x]);
        for (s = 0u; s < SPEED_IDX_COUNT; s++) {
            t_zero[s] = (s == x) ? 0u : BOARD_NS_NONE;
            t_fix[s] = (s == x) ? 0u : BOARD_NS_NONE;
            t_byte[s] = 0u;
        }
        EXPECT_OK();
        TEST_ASSERT_EQUAL_UINT32(x, t_last_s);
    }
}

/* HLR-CFG-021, LLR-CFG-024.1, LLR-CFG-024.2 with N = 1 and the bounds: the only entry (TX + RX,
 * Lmax 64) against itself one period earlier, D = P (tpm 3000: 384000 ticks): T(64) 128000000 ns
 * passes, 128000001 ns fails 0x192 with (0, 0); T(0) the same with 0x193 (0, 0), where T(0) =
 * 128000000 ns passes 0x193 and leaves a room of 0, so the table fails the next rule, 0x194
 * (0, 0). tpm 4294967 (P = 549755776 ticks; th x tpm above 2^32 for T above 1 s): T 128000000 ns
 * passes each spacing rule (0x194 next), 128000001 ns fails it. T 0xFFFFFFFE ns and BOARD_NS_NONE
 * fail each rule (no overflow) at tpm 1 and 4294967. */
static void test_spacing_single(void)
{
    static const uint32_t tpm[] = { 1u, TPM_MAX };
    static const uint32_t big[] = { 0xFFFFFFFEu, BOARD_NS_NONE };
    uint32_t i;
    uint32_t j;

    tbl_one_tx();
    set_t(0u, 128000000u, 0u);
    EXPECT_OK();
    set_t(0u, 128000001u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 0u, 0u);
    set_t(128000000u, 0u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0u, 0u);
    set_t(128000001u, 0u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_SPACING, 0u, 0u);
    tgt.ticks_per_ms = TPM_MAX;
    set_t(128000000u, 128000000u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0u, 0u);
    set_t(0u, 128000000u, 0u);
    EXPECT_OK();
    set_t(0u, 128000001u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 0u, 0u);
    set_t(128000001u, 0u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_SPACING, 0u, 0u);
    for (i = 0u; i < 2u; i++) {
        tgt.ticks_per_ms = tpm[i];
        for (j = 0u; j < 2u; j++) {
            set_t(0u, big[j], 0u);
            EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 0u, 0u);
            set_t(big[j], 0u, 0u);
            EXPECT_REJECT(ES_CFG_RULE_ENTRY_SPACING, 0u, 0u);
        }
    }
}

/* HLR-CFG-021, LLR-CFG-024.1 (up(t)): T in ticks rounded up exactly: for tpm 1, 999, 1000, 3000,
 * 19200, 33333, 999999 and 4294967 and d 1, 7, 333, 1000 and 50000 us (tbl_tx_at() at 1000 Mb/s: D
 * = floor(d x tpm / 1000) ticks), the largest T with ceil(T x tpm / 10^6) not above D (64-bit
 * reference) passes and 1 ns more fails with (1, 0), wherever T + 1 is below 2^32 - 1. */
static void test_spacing_up_exact(void)
{
    static const uint32_t tpm[] = { 1u, 999u, 1000u, TPM, 19200u, 33333u, 999999u, TPM_MAX };
    static const uint32_t d[] = { 1u, 7u, 333u, 1000u, 50000u };
    uint32_t i;
    uint32_t j;

    for (i = 0u; i < (uint32_t)(sizeof(tpm) / sizeof(tpm[0])); i++) {
        for (j = 0u; j < (uint32_t)(sizeof(d) / sizeof(d[0])); j++) {
            const uint64_t ticks = ((uint64_t)d[j] * tpm[i]) / 1000u;
            const uint64_t t_max = (ticks * 1000000u) / tpm[i];
            if ((t_max + 1u) < BOARD_NS_NONE) {
                tgt.ticks_per_ms = tpm[i];
                tbl_tx_at(1000u, 64u, d[j]);
                set_t(0u, (uint32_t)t_max, 0u);
                EXPECT_OK();
                set_t(0u, (uint32_t)t_max + 1u, 0u);
                EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 1u, 0u);
            }
        }
    }
}

/* HLR-CFG-021, LLR-CFG-024.1, LLR-CFG-024.2 (up(t)): the carry u exactly 10^6 (one tick, not two):
 * tpm 2500, T 800 ns = exactly 2 ticks (tl 800, A1 1600, A2 400000, u = 600000 + 400000).
 * tbl_starts(2500, 2, 3): D(2, 1) = 7 - 5 = 2 ticks, the smallest distance (D(1, 0) 5); T(64) 800
 * ns passes and 801 ns (3 ticks) fails 0x192 with (2, 1); T(0) 800 ns passes and 801 ns fails 0x193
 * with (2, 1). */
static void test_spacing_up_carry(void)
{
    tbl_starts(2500u, 2u, 3u);
    set_t(0u, 800u, 0u);
    EXPECT_OK();
    set_t(0u, 801u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 2u, 1u);
    set_t(800u, 0u, 0u);
    EXPECT_OK();
    set_t(801u, 0u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_SPACING, 2u, 1u);
}

/* HLR-CFG-021, LLR-CFG-024.2: entry distances at and one tick below up(T(0)), TX and RX-only
 * entries, also across the period end (detail (i, pe(i))), and the x of the T call. tbl_starts()
 * (TX entries at 0, s1, s2), tpm 3000, T(0) 18000 ns = 54 ticks: s1 18 us passes, 17 us fails with
 * (1, 0); s2 - s1 17 us fails with (2, 1); the wrap 128000 - s2 17 us fails at entry 0 with (0, 2);
 * T(0) 18001 ns (55 ticks) fails at 18 us. tpm 19200: T(0) 18000 ns = 345.6 -> 346 ticks fails at
 * 18 us (345.6 -> 345 ticks), T(0) 17968 ns (344.99 -> 345 ticks) passes. RX-only entries
 * (tbl_rx_only(), 1000 us apart): T(0) 1000000 ns passes (and leaves rooms of 0: 0x194 (0, 0)
 * next), 1000001 ns fails at entry 0 with (0, 127). */
static void test_entry_spacing(void)
{
    set_t(18000u, 0u, 0u);
    tbl_starts(TPM, 18u, 36u);
    EXPECT_OK();
    TEST_ASSERT_EQUAL_UINT32(0u, t_last_x);
    tbl_starts(TPM, 17u, 36u);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_SPACING, 1u, 0u);
    tbl_starts(TPM, 18u, 35u);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_SPACING, 2u, 1u);
    tbl_starts(TPM, 18u, PERIOD - 18u);
    EXPECT_OK();
    tbl_starts(TPM, 18u, PERIOD - 17u);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_SPACING, 0u, 2u);
    tbl_starts(TPM, 18u, 36u);
    set_t(18001u, 0u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_SPACING, 1u, 0u);
    set_t(18000u, 0u, 0u);
    tbl_starts(19200u, 18u, 37u);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_SPACING, 1u, 0u);
    set_t(17968u, 0u, 0u);
    EXPECT_OK();
    tgt.ticks_per_ms = TPM;
    tbl_rx_only();
    set_t(1000000u, 0u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0u, 0u);
    set_t(1000001u, 0u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_SPACING, 0u, ROWS - 1u);
}

/* HLR-CFG-021, LLR-CFG-024, LLR-CFG-014: order 0x188 (group 8), then 0x192, then 0x193 (0x190 and
 * 0x191 retired): tbl_tx_bag(4) breaking all three reports the spacing of VL 1 (entry 2 3999 us
 * after entry 1), then 0x192 at entry 0 (its previous TX entry the last one, 32, one period
 * earlier), then 0x193 at entry 0 (pe(0) = 32), then passes. */
static void test_order_group9(void)
{
    tbl_tx_bag(4u);
    ents[2].time -= 1u;
    (void)build();
    set_t(BOARD_NS_NONE, BOARD_NS_NONE, 0u);
    EXPECT_REJECT(ES_CFG_RULE_SPACING, 2u, 1u);
    ents[2].time += 1u;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_TX_SPACING, 0u, 32u);
    set_t(BOARD_NS_NONE, 0u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_SPACING, 0u, 32u);
    set_t(0u, 0u, 0u);
    EXPECT_OK();
}

/* Expect j_ns of the decoded header after a passed check. */
static void expect_j_at(uint32_t j_a, uint32_t j_b, int line)
{
    UNITY_TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_OK, run_check(BUF_BYTES), line, "status");
    UNITY_TEST_ASSERT_EQUAL_UINT32(j_a, es_config_global()->j_ns[0], line, "j_ns[0]");
    UNITY_TEST_ASSERT_EQUAL_UINT32(j_b, es_config_global()->j_ns[1], line, "j_ns[1]");
}

#define EXPECT_J(a, b) expect_j_at((a), (b), __LINE__)

/* HLR-CFG-027, LLR-CFG-032: j_ns of both networks against hand values (A and B configured), for
 * transmit VLs on A, on B and on both, receive VLs only, and Lmax values around the cap: one
 * transmit VL of Lmax 64 at 100 Mb/s on A: {46720, 40000}, on B {40000, 46720},
 * on A and B both 46720; receive VLs are not counted (tbl_rx_only(): both 40000); two transmit VLs
 * at 1000 Mb/s on A (tbl_tx_at(), Lmax 64 and 1518): 40000 + (84 + 1538) x 8 = 52976; at 10 Mb/s
 * Lmax 554: 499200, 555: 500000 exactly, 556 (500800) and 1518 capped to 500000. */
static void test_j_ns(void)
{
    static const uint16_t lmax[] = { 554u, 555u, 556u, 1518u };
    static const uint32_t j[] = { 499200u, 500000u, 500000u, 500000u };
    uint32_t i;

    tgt.networks = NET_A | NET_B;
    tbl_one_tx();
    EXPECT_J(46720u, 40000u);
    vls[0].networks = NET_B;
    (void)build();
    EXPECT_J(40000u, 46720u);
    vls[0].networks = NET_A | NET_B;
    (void)build();
    EXPECT_J(46720u, 46720u);
    tbl_rx_only();
    EXPECT_J(40000u, 40000u);
    tbl_tx_at(1000u, 1518u, 10u);
    EXPECT_J(52976u, 40000u);
    for (i = 0u; i < 4u; i++) {
        speed_table(TPM, 10u);
        vls[0].lmax = lmax[i];
        (void)build();
        EXPECT_J(j[i], 40000u);
    }
}

/* ------------------------------ group 9 RX room and K (LLR-CFG-037, LLR-CFG-033), RX load
 * (LLR-CFG-038), receive buffers (LLR-CFG-039) */

/* tbl_rx_only() without entry drop: the entries after it move down one index, so the RX gap over
 * it is 2000 us. */
static void tbl_rx_drop(uint32_t drop)
{
    uint32_t i;

    tbl_rx_only();
    for (i = drop; (i + 1u) < hdr.sched_count; i++) {
        ents[i] = ents[i + 1u];
    }
    hdr.sched_count--;
    (void)build();
}

/* Expect a passed check with the decoded K. */
static void expect_k_at(uint32_t k, int line)
{
    UNITY_TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_OK, run_check(BUF_BYTES), line, "status");
    UNITY_TEST_ASSERT_EQUAL_UINT32(k, es_config_global()->k, line, "k");
}

#define EXPECT_K(k) expect_k_at((k), __LINE__)

/* HLR-CFG-035, LLR-CFG-037: no RX entry rejects with (0xFFFF, 0) after the spacing rules, R not
 * called: one TX entry (tbl_one_tx() without the RX action) and two (tbl_tx_at()); with T(0) of
 * BOARD_NS_NONE the entry spacing rule 0x193 is reported first. */
static void test_rx_room_none(void)
{
    tbl_tx_at(100u, 64u, 30u);
    ents[0].actions = ACT_TX;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0xFFFFu, 0u);
    TEST_ASSERT_EQUAL_UINT32(0u, r_calls);
    set_t(BOARD_NS_NONE, 0u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_ENTRY_SPACING, 0u, 1u);
}

/* HLR-CFG-035, LLR-CFG-037 with a receive VL: up(R(1)) at the room boundary, the room in ticks:
 * tbl_rx_only() (tpm 3000, RX entries 1000 us apart, T(0) 0): rooms 3000 ticks, R(1) 999666 ns
 * (2998.998 -> 2999 ticks) passes, 999667 ns (3000 ticks) fails at the lowest index of the equal
 * rooms, (0, 0); R called at the speed index of the table (1, 100 Mb/s). With T(0) 18000 ns (54
 * ticks: rooms 2946) and entries 5 and 11 1 us early (rooms of entries 4 and 10: 2997 - 54 = 2943,
 * equal): R(1) 980666 ns (2942 ticks) passes, 980667 ns (2943) fails with (4, 0), the lower of
 * the two indices. */
static void test_rx_room_r1(void)
{
    tbl_rx_only();
    set_r(999666u, 0u);
    EXPECT_OK();
    TEST_ASSERT_EQUAL_UINT32(1u, r_last_s);
    set_r(999667u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0u, 0u);
    set_t(18000u, 0u, 0u);
    ents[5].time -= 1u;
    ents[11].time -= 1u;
    (void)build();
    set_r(980666u, 0u);
    EXPECT_OK();
    set_r(980667u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 4u, 0u);
}

/* HLR-CFG-035, LLR-CFG-037: rooms of RX entries with TX entries in them, also across the period
 * end. tbl_wrap_inner(false, 127500) (RX at 0, TX at 5 us, RX at 1000 to 127000 us, TX at
 * 127500 us), T(0) 5000 ns (15 ticks), entry 2 at 1001 us: room(0) = 3003 - 2 x 15 = 2973,
 * room(128) = 3000 - 2 x 15 = 2970 (entries 128 and 129 up to entry 0 at 128000 us), the others
 * 2985 or more: R(1) 989666 ns (2969 ticks) passes, 989667 ns (2970) fails with (128, 0).
 * tbl_wrap_inner(true, 127500) (an RX entry 129 at 127990 us after the last TX entry): room(129) =
 * 10 us = 30 ticks - 1 x 3 (T(0) 1000 ns) = 27: R(1) 8666 ns (26 ticks) passes, 8667 ns (27)
 * fails with (129, 0). */
static void test_rx_room_count(void)
{
    set_t(5000u, 0u, 0u);
    tbl_wrap_inner(false, 127500u);
    ents[2].time = 1001u;
    (void)build();
    set_r(989666u, 0u);
    EXPECT_OK();
    set_r(989667u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, ROWS, 0u);
    set_t(1000u, 0u, 0u);
    tbl_wrap_inner(true, 127500u);
    set_r(8666u, 0u);
    EXPECT_OK();
    set_r(8667u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, ROWS + 1u, 0u);
}

/* HLR-CFG-035, LLR-CFG-037, LLR-CFG-033 without a receive VL: the room check, K and the calls of
 * R (also with N_ring 0). tbl_one_tx() (one TX + RX entry:
 * room P = 384000 ticks less up(T(0))): R(0) 127999666 ns (383999 ticks) passes, 127999667 ns
 * (384000) fails with (0, 0); T(0) 18000 ns (room 383946): R(0) 127981666 ns passes, 127981667
 * ns fails; R(0) 0xFFFFFFFE ns and BOARD_NS_NONE fail; at 10 Mb/s R is called with speed index
 * 0. */
static void test_rx_room_no_rx_vl(void)
{
    tbl_one_tx();
    set_r(127999666u, 0u);
    EXPECT_K(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, r_calls);
    TEST_ASSERT_EQUAL_UINT32(0u, r_last_k);
    set_r(127999667u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0u, 0u);
    set_t(18000u, 0u, 0u);
    set_r(127981666u, 0u);
    EXPECT_OK();
    set_r(127981667u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0u, 0u);
    set_r(0xFFFFFFFEu, 0u);
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0u, 0u);
    set_r(BOARD_NS_NONE, 0u);
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0u, 0u);
    set_t(0u, 0u, 0u);
    set_r(0u, 0u);
    tgt.platform.rx_ring_total = 0u;
    r_calls = 0u;
    speed_table(TPM, 10u);
    EXPECT_K(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, r_calls);
    TEST_ASSERT_EQUAL_UINT32(0u, r_last_s);
}

/* HLR-CFG-035, LLR-CFG-037 bounds: one RX entry with a receive VL (tbl_rx_only() with entry 0
 * only: room = P = 128 x tpm, D = P, n = 1, T(0) 0): for tpm 1, 3000, 19200 and 4294967 the
 * largest R(1) with ceil(R x tpm / 10^6) below P (64-bit reference) passes and 1 ns more fails
 * with (0, 0); R 0xFFFFFFFE ns and BOARD_NS_NONE fail (no overflow). The load of the BAG 2 VL in
 * G = 128000 us is 64 frames = K (N_ring 64): passes at equality. */
static void test_rx_room_bounds(void)
{
    static const uint32_t tpm[] = { 1u, TPM, 19200u, TPM_MAX };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(tpm) / sizeof(tpm[0])); i++) {
        const uint64_t p = 128u * (uint64_t)tpm[i];
        const uint64_t r_max = ((p - 1u) * 1000000u) / tpm[i];
        tgt.ticks_per_ms = tpm[i];
        tbl_rx_only();
        hdr.sched_count = 1u;
        (void)build();
        if (r_max < BOARD_NS_NONE) {
            set_r((uint32_t)r_max, 0u);
            EXPECT_K(64u);
            set_r((uint32_t)r_max + 1u, 0u);
            EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0u, 0u);
        }
        set_r(0xFFFFFFFEu, 0u);
        EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0u, 0u);
        set_r(BOARD_NS_NONE, 0u);
        EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0u, 0u);
    }
}

/* HLR-CFG-028, LLR-CFG-033, LLR-CFG-037: K, the number of R calls and their largest k for several
 * shapes of R and values of N_ring (tbl_rx_only(): rooms 3000 ticks): R(k) = 100000 x k ns (300 x k
 * ticks): R(10) = 3000 ticks does not fit, K = 9, 64 calls, largest k 64; R 0 ns: K = N_ring = 64;
 * R not non-decreasing (fits at k 1, 3 and 7 only): K = 7 (the largest, not the end of the run from
 * 1); R(1) not fitting while R(3) fits: rejected (0, 0); N_ring 1: K 1, one call; N_ring 0 with a
 * receive VL: rejected (0, 0) without a call of R. */
static void test_k(void)
{
    static const uint32_t r_mixed[R_TAB_MAX] = {
        0u, 0u, BOARD_NS_NONE, 0u, BOARD_NS_NONE, BOARD_NS_NONE, BOARD_NS_NONE, 0u
    };

    tbl_rx_only();
    set_r(0u, 100000u);
    EXPECT_K(9u);
    TEST_ASSERT_EQUAL_UINT32(64u, r_calls);
    TEST_ASSERT_EQUAL_UINT32(64u, r_max_k);
    set_r(0u, 0u);
    EXPECT_K(64u);
    memcpy(r_tab, r_mixed, sizeof(r_tab));
    r_tab_len = R_TAB_MAX;
    r_zero = BOARD_NS_NONE;
    EXPECT_K(7u);
    r_tab[1] = BOARD_NS_NONE;
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0u, 0u);
    set_r(0u, 0u);
    tgt.platform.rx_ring_total = 1u;
    r_calls = 0u;
    EXPECT_K(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, r_calls);
    tgt.platform.rx_ring_total = 0u;
    r_calls = 0u;
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(0u, r_calls);
}

/* HLR-CFG-036, LLR-CFG-038: the RX load of several tables against K (R 0 ns: K = N_ring) at
 * equality and one below it (rejected with (0, 0)). tbl_rx_only() (BAG 2,
 * G 1000 us: 1 frame) on A and B (A and B configured): 2 frames, N_ring 1 fails, 2 passes. G over
 * a dropped RX entry (tbl_rx_drop(5): 2000 us), BAG 1 on A: 2 frames (N_ring 1 fails, 2 passes);
 * G 2001 us (the entry after the gap 1 us later): ceil(2001 / 1000) = 3 frames (N_ring 2 fails, 3
 * passes), BAG 2: 2, BAG 4: 1. One RX entry (G = 128000 us): BAG 128 1 frame, BAG 64 2 (N_ring 1
 * fails), BAG 1 128 (N_ring 127 fails, 128 passes). A second receive VL (BAG 4, A and B, no port):
 * 1 + 2 = 3 frames (N_ring 2 fails, 3 passes); on network B only: 1 + 1 = 2 frames (N_ring 1
 * fails, 2 passes). Transmit VLs not counted (tbl_ports(), receive VL
 * BAG 128: 1 frame, N_ring 1 passes); no receive VL: sum 0 = K (tbl_one_tx()). */
static void test_rx_load(void)
{
    tgt.networks = NET_A | NET_B;
    tbl_rx_only();
    vls[0].networks = NET_A | NET_B;
    (void)build();
    tgt.platform.rx_ring_total = 1u;
    EXPECT_REJECT(ES_CFG_RULE_RX_LOAD, 0u, 0u);
    tgt.platform.rx_ring_total = 2u;
    EXPECT_K(2u);
    tbl_rx_drop(5u);
    vls[0].bag_ms = 1u;
    (void)build();
    tgt.platform.rx_ring_total = 1u;
    EXPECT_REJECT(ES_CFG_RULE_RX_LOAD, 0u, 0u);
    tgt.platform.rx_ring_total = 2u;
    EXPECT_OK();
    ents[5].time += 1u;                         /* G 2001 us */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_RX_LOAD, 0u, 0u);
    tgt.platform.rx_ring_total = 3u;
    EXPECT_OK();
    vls[0].bag_ms = 2u;
    (void)build();
    tgt.platform.rx_ring_total = 1u;
    EXPECT_REJECT(ES_CFG_RULE_RX_LOAD, 0u, 0u);
    tgt.platform.rx_ring_total = 2u;
    EXPECT_OK();
    vls[0].bag_ms = 4u;
    (void)build();
    tgt.platform.rx_ring_total = 1u;
    EXPECT_OK();
    tbl_rx_only();
    hdr.sched_count = 1u;
    vls[0].bag_ms = 128u;
    (void)build();
    EXPECT_OK();
    vls[0].bag_ms = 64u;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_RX_LOAD, 0u, 0u);
    vls[0].bag_ms = 1u;
    (void)build();
    tgt.platform.rx_ring_total = 127u;
    EXPECT_REJECT(ES_CFG_RULE_RX_LOAD, 0u, 0u);
    tgt.platform.rx_ring_total = 128u;
    EXPECT_K(128u);
    tbl_rx_only();
    hdr.vl_count = 2u;
    set_vl(1u, 21u, RX, 1518u, 4u, NET_A | NET_B);
    (void)build();
    tgt.platform.rx_ring_total = 2u;
    EXPECT_REJECT(ES_CFG_RULE_RX_LOAD, 0u, 0u);
    tgt.platform.rx_ring_total = 3u;
    EXPECT_OK();
    vls[1].networks = NET_B;
    (void)build();
    tgt.platform.rx_ring_total = 1u;
    EXPECT_REJECT(ES_CFG_RULE_RX_LOAD, 0u, 0u);
    tgt.platform.rx_ring_total = 2u;
    EXPECT_OK();
    tbl_ports();
    tgt.platform.rx_ring_total = 1u;
    EXPECT_K(1u);
    tbl_one_tx();
    EXPECT_K(0u);
}

/* Expect the receive buffer rule at its edge for b buffers: rx_dma_bytes 1536 x b passes,
 * 1536 x b - 64 (the next smaller multiple of 64) fails with (0, 0). */
static void expect_buffers_at(uint32_t b, int line)
{
    tgt.platform.rx_dma_bytes = RX_BUF * b;
    UNITY_TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_OK, run_check(BUF_BYTES), line, "status at B");
    tgt.platform.rx_dma_bytes = (RX_BUF * b) - 64u;
    expect_reject_at(BUF_BYTES, ES_CFG_RULE_RX_BUFFERS, 0u, 0u, line);
}

#define EXPECT_BUFFERS(b) expect_buffers_at((b), __LINE__)

/* HLR-CFG-037, LLR-CFG-039: the receive buffer count B against hand values for receive ports of
 * each mode, messages of one and of several frames, slots, several ports on a VL and transmit ports
 * beside them, and its sum in 64 bits. tbl_rx_only() (Lmax 1518, queuing depth 4, max_msg 100, 1
 * slot): 64 + 4 + 1 = 69; max_msg 1471 (one frame) 69, 1472 (F 1472: 2 frames) 64 + 8 + 2 = 74,
 * 8192 (6 frames) 94; Lmax 64 (F 24): max_msg 17 69, 18 74, 8192 (342 frames) 64 + 1368 + 342 =
 * 1774; SAP depth 4 as queuing (69); sampling (2 chains, max_msg 100 on Lmax 1518) 64 + 2 + 1 = 67;
 * 4 slots: 72, with max_msg 1472 80; a second receive port on the VL (queuing depth 1, max_msg
 * 1472): 64 + 4 + 2 + 1 x 2 (slot chain of the largest max_msg) = 72; a receive VL without a port:
 * no slot chain (tbl_three_vl(): 64); no receive VL: N_ring only, B summed in 64 bits (N_ring
 * 2796202: 1536 x B = 4294966272 passes with rx_dma_bytes 0xFFFFFFC0, 2796203: 2^32 + 512, 512 in
 * 32 bits, fails); N_ring 0 and rx_dma_bytes 0 pass. Transmit ports are left out: tbl_ports() with
 * the receive port as port 0 on VL 1 (Lmax 1518) and the transmit sampling and queuing ports on VL
 * 0 (Lmax 200) as ports 1 and 2: 64 + 1 + 1 = 66; receive max_msg 1472 (2 frames on VL 1, 10 on VL
 * 0): 64 + 2 + 2 = 68. */
static void test_rx_buffers(void)
{
    tbl_rx_only();
    EXPECT_BUFFERS(69u);
    ports[0].max_msg = 1471u;
    (void)build();
    EXPECT_BUFFERS(69u);
    ports[0].max_msg = 1472u;
    (void)build();
    EXPECT_BUFFERS(74u);
    ports[0].max_msg = 8192u;
    (void)build();
    EXPECT_BUFFERS(94u);
    vls[0].lmax = 64u;
    ports[0].max_msg = 17u;
    (void)build();
    EXPECT_BUFFERS(69u);
    ports[0].max_msg = 18u;
    (void)build();
    EXPECT_BUFFERS(74u);
    ports[0].max_msg = 8192u;
    (void)build();
    EXPECT_BUFFERS(1774u);
    tbl_rx_only();
    ports[0].mode = SAP;
    (void)build();
    EXPECT_BUFFERS(69u);
    ports[0].mode = SAMPLING;
    ports[0].queue_depth = 0u;
    (void)build();
    EXPECT_BUFFERS(67u);
    tbl_rx_only();
    vls[0].rx_slots = 4u;
    (void)build();
    EXPECT_BUFFERS(72u);
    ports[0].max_msg = 1472u;
    (void)build();
    EXPECT_BUFFERS(80u);
    tbl_rx_only();
    hdr.port_count = 2u;
    set_rx_port(1u, 0u, 3001u, "RX_TWO");
    ports[1].max_msg = 1472u;
    (void)build();
    EXPECT_BUFFERS(72u);
    tbl_three_vl(1u, 2u, 3u);
    EXPECT_BUFFERS(64u);
    tbl_one_tx();
    tgt.platform.rx_dma_bytes = RX_DMA_LARGE;
    tgt.platform.rx_ring_total = 2796202u;
    EXPECT_OK();
    tgt.platform.rx_ring_total = 2796203u;
    EXPECT_REJECT(ES_CFG_RULE_RX_BUFFERS, 0u, 0u);
    tgt.platform.rx_ring_total = 0u;
    tgt.platform.rx_dma_bytes = 0u;
    EXPECT_OK();
    tgt.platform.rx_ring_total = 64u;
    tbl_ports();
    set_rx_port(0u, 1u, 3000u, "RX_QUEUING");
    set_tx_port(1u, 0u, 1000u, "TX_SAMPLING");
    set_tx_port(2u, 0u, 1001u, "TX_QUEUING");
    ports[2].mode = QUEUING;
    ports[2].queue_depth = 1u;
    ports[2].max_msg = 100u;
    (void)build();
    EXPECT_BUFFERS(66u);
    ports[0].max_msg = 1472u;
    (void)build();
    EXPECT_BUFFERS(68u);
}

/* HLR-CFG-021, LLR-CFG-014, LLR-CFG-037 to LLR-CFG-039: rule group 9 order 0x194, 0x195, 0x196
 * (after 0x192 and 0x193, test_order_group9(), test_rx_room_none()): tbl_rx_only() on A and B
 * breaking all three (R BOARD_NS_NONE, N_ring 1 for a load of 2, rx_dma_bytes 0) reports the room
 * (0, 0), then the load, then the buffers, then passes. */
static void test_order_group9_rx(void)
{
    tgt.networks = NET_A | NET_B;
    tbl_rx_only();
    vls[0].networks = NET_A | NET_B;
    (void)build();
    set_r(BOARD_NS_NONE, 0u);
    tgt.platform.rx_ring_total = 1u;
    tgt.platform.rx_dma_bytes = 0u;
    EXPECT_REJECT(ES_CFG_RULE_RX_ROOM, 0u, 0u);
    set_r(0u, 0u);
    EXPECT_REJECT(ES_CFG_RULE_RX_LOAD, 0u, 0u);
    tgt.platform.rx_ring_total = 2u;
    EXPECT_REJECT(ES_CFG_RULE_RX_BUFFERS, 0u, 0u);
    tgt.platform.rx_dma_bytes = RX_DMA_LARGE;
    EXPECT_OK();
}

#ifdef ES_CONFIG_TEST_REFUSED
/* LLR-CFG-039, LLR-LIB-003 (refusing-fake build): frames(m, v) calls udiv_u32() only for a
 * fragmented message (tbl_rx_only(), max_msg 1472: one call for the port, one for the slot chain;
 * max_msg 1471: none, passes with every division refused); a refused division rejects the table
 * with the receive buffer rule (0, 0) whichever call is refused (the port's, call 1, or the slot
 * chain's, call 2: one refusal each, every division refused: two). */
static void test_refused_frames(void)
{
    tbl_rx_only();
    ports[0].max_msg = 1471u;
    (void)build();
    udiv_mode = UDIV_FAKE_REFUSE_ALL;
    EXPECT_OK();
    TEST_ASSERT_EQUAL_UINT32(0u, udiv_calls);
    ports[0].max_msg = 1472u;
    (void)build();
    udiv_mode = UDIV_FAKE_REAL;
    EXPECT_BUFFERS(74u);
    TEST_ASSERT_EQUAL_UINT32(4u, udiv_calls);   /* two per check, two checks */
    tgt.platform.rx_dma_bytes = RX_DMA_LARGE;
    udiv_mode = UDIV_FAKE_REFUSE_ALL;
    udiv_calls = 0u;
    EXPECT_REJECT(ES_CFG_RULE_RX_BUFFERS, 0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(2u, udiv_refusals);
    udiv_mode = UDIV_FAKE_REFUSE_CALL;
    udiv_refuse_call = 1u;
    udiv_calls = 0u;
    udiv_refusals = 0u;
    EXPECT_REJECT(ES_CFG_RULE_RX_BUFFERS, 0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(1u, udiv_refusals);
    udiv_refuse_call = 2u;
    udiv_calls = 0u;
    udiv_refusals = 0u;
    EXPECT_REJECT(ES_CFG_RULE_RX_BUFFERS, 0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(1u, udiv_refusals);
    TEST_ASSERT_EQUAL_UINT32(2u, udiv_calls);
}
#endif

/* ------------------------------------------------- conversion into ticks (LLR-CFG-013, 025) */

/* After a passed check: ticks_per_ms = tpm and every decoded time_ticks = floor(time x tpm / 1000)
 * of the written table (64-bit reference), below the period 128 x tpm. */
static void expect_times_at(uint32_t tpm, int line)
{
    uint32_t i;

    UNITY_TEST_ASSERT_EQUAL_UINT32(tpm, es_config_global()->ticks_per_ms, line, "ticks_per_ms");
    for (i = 0u; i < hdr.sched_count; i++) {
        uint64_t ref = ((uint64_t)ents[i].time * tpm) / 1000u;
        UNITY_TEST_ASSERT_EQUAL_UINT32((uint32_t)ref, es_config_entry(i)->time_ticks, line,
                                       "time_ticks");
        UNITY_TEST_ASSERT(ref < (128u * (uint64_t)tpm), line, "time_ticks not below the period");
    }
}

#define EXPECT_TIMES(tpm) expect_times_at((tpm), __LINE__)

/* HLR-CFG-024, LLR-CFG-025: tpm 3000 and 100000 (integer ticks per us): each converted time
 * against its exact product with tpm (1000 us -> tpm), and ticks_per_ms. */
static void test_convert_exact(void)
{
    static const uint32_t tpm[] = { TPM, 100000u };
    uint32_t k;

    for (k = 0u; k < 2u; k++) {
        tgt.ticks_per_ms = tpm[k];
        tbl_three_vl(1u, 2u, 3u);
        EXPECT_OK();
        EXPECT_TIMES(tpm[k]);
        TEST_ASSERT_EQUAL_UINT32(tpm[k], es_config_entry(2u)->time_ticks);
        TEST_ASSERT_EQUAL_UINT32(127u * tpm[k], es_config_entry(ROWS)->time_ticks);
    }
}

/* Three transmit VLs (Lmax 64, 1000 Mb/s), TX entries at 0 (with the RX action), s1 and s2 us
 * (0 < s1 < s2 < 128000), checked with tpm. */
static void tbl_starts(uint32_t tpm, uint32_t s1, uint32_t s2)
{
    uint32_t i;

    tgt.ticks_per_ms = tpm;
    base_header();
    hdr.speed = 1000u;
    hdr.vl_count = 3u;
    for (i = 0u; i < 3u; i++) {
        set_vl(i, (uint16_t)(i + 1u), TX, 64u, 128u, NET_A);
        ents[i].vl_index = (uint16_t)i;
        ents[i].actions = ACT_TX;
    }
    tx_ports_all();
    hdr.sched_count = 3u;
    ents[0].actions = ACT_TX | ACT_RX;
    ents[0].time = 0u;
    ents[1].time = s1;
    ents[2].time = s2;
    (void)build();
}

/* HLR-CFG-024, LLR-CFG-025: tpm 19200 (19.2 MHz), rounding down: 10 us -> 192 ticks, 3 us -> 57.6
 * -> 57 ticks, 1000 us -> 19200 ticks (the LLR-CFG-025 example). */
static void test_convert_round(void)
{
    tbl_starts(19200u, 10u, 1000u);
    EXPECT_OK();
    TEST_ASSERT_EQUAL_UINT32(192u, es_config_entry(1u)->time_ticks);
    tbl_starts(19200u, 3u, 1000u);
    EXPECT_OK();
    TEST_ASSERT_EQUAL_UINT32(0u, es_config_entry(0u)->time_ticks);
    TEST_ASSERT_EQUAL_UINT32(57u, es_config_entry(1u)->time_ticks);
    TEST_ASSERT_EQUAL_UINT32(19200u, es_config_entry(2u)->time_ticks);
    EXPECT_TIMES(19200u);
}

/* HLR-CFG-024, LLR-CFG-025: a half tick rounds down too (needs (time % 1000) x tpm % 1000 = 500:
 * never with tpm 19200, a multiple of 200): tpm 33333: 499 us -> 16633.167 -> 16633,
 * 500 us -> 16666.5 -> 16666 (not 16667). */
static void test_convert_half(void)
{
    tbl_starts(33333u, 499u, 500u);
    EXPECT_OK();
    TEST_ASSERT_EQUAL_UINT32(16633u, es_config_entry(1u)->time_ticks);
    TEST_ASSERT_EQUAL_UINT32(16666u, es_config_entry(2u)->time_ticks);
    EXPECT_TIMES(33333u);
}

/* HLR-CFG-024, LLR-CFG-025: tpm 4294967 (the largest): 1000 us -> 4294967 ticks and the
 * largest time 127999 us -> 127 x 4294967 + floor(999 x 4294967 / 1000) = 549751481 ticks, the
 * 64-bit reference floor(127999 x 4294967 / 1000), below 128 x 4294967, no 32-bit overflow. */
static void test_convert_max_tpm(void)
{
    const uint64_t ref = ((uint64_t)TIME_MAX * TPM_MAX) / 1000u;

    tbl_starts(TPM_MAX, 1000u, TIME_MAX);
    EXPECT_OK();
    TEST_ASSERT_EQUAL_UINT64(549751481u, ref);
    TEST_ASSERT_EQUAL_UINT32(TPM_MAX, es_config_entry(1u)->time_ticks);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ref, es_config_entry(2u)->time_ticks);
    EXPECT_TIMES(TPM_MAX);
}

/* HLR-CFG-008, HLR-CFG-024, LLR-CFG-022, LLR-CFG-025: the shortest distance, 1 us: tpm 33333,
 * a run of RX entries 1 us apart from 0 (up to 1000, as the capacity allows),
 * then one RX entry every 1000 us; every converted time is the floor of its own time (no
 * accumulation), so two entries 1 us apart are 33 or 34 ticks apart (33.333 ticks exactly). */
static void test_convert_min_delay(void)
{
    const uint32_t run = ((TEST_ENTRY_CAP - 127u) < 1000u) ? (TEST_ENTRY_CAP - 127u) : 1000u;
    uint32_t i;

    tgt.ticks_per_ms = 33333u;
    tbl_rx_only();
    hdr.speed = 1000u;
    hdr.sched_count = run + 127u;
    for (i = 0u; i < hdr.sched_count; i++) {
        ents[i].time = (i < run) ? i : (((i - run) + 1u) * ROW);
        ents[i].vl_index = NO_VL;
        ents[i].actions = ACT_RX;
    }
    (void)build();
    EXPECT_OK();
    EXPECT_TIMES(33333u);
    for (i = 0u; (i + 1u) < run; i++) {
        uint32_t d = es_config_entry(i + 1u)->time_ticks - es_config_entry(i)->time_ticks;
        TEST_ASSERT_TRUE((d == 33u) || (d == 34u));
    }
}

/* LLR-CFG-013: target ticks_per_ms 0 or above 4294967: ES_CFG_RC_BAD_ARG, nothing read (table of 0
 * readable bytes), result not written, tables invalid; 1 and 4294967 are checked. */
static void test_bad_arg_tpm(void)
{
    const uint8_t *none;

    tbl_one_tx();
    EXPECT_OK();
    none = exact_copy(NULL, 0u);
    res.rule = RESULT_UNTOUCHED_RULE;
    tgt.ticks_per_ms = 0u;
    TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_BAD_ARG, es_config_check(none, BUF_BYTES, &tgt, &res));
    TEST_ASSERT_EQUAL_INT32(RESULT_UNTOUCHED_RULE, res.rule);
    TEST_ASSERT_NULL(es_config_global());
    tgt.ticks_per_ms = TPM_MAX + 1u;
    TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_BAD_ARG, es_config_check(none, BUF_BYTES, &tgt, &res));
    tgt.ticks_per_ms = 0xFFFFFFFFu;
    TEST_ASSERT_EQUAL_INT32(ES_CFG_RC_BAD_ARG, es_config_check(none, BUF_BYTES, &tgt, &res));
    TEST_ASSERT_EQUAL_INT32(RESULT_UNTOUCHED_RULE, res.rule);
    tgt.ticks_per_ms = 1u;                      /* checked */
    EXPECT_OK();
    tgt.ticks_per_ms = TPM_MAX;
    EXPECT_OK();
}

/* ----------------------------------- storage (LLR-CFG-006, 013, 018, 025, 026, 027) */

/* Every byte of bytes at first still holds the fill of fake_storage_init(). */
static void expect_fill_at(const volatile uint8_t *first, size_t bytes, const char *name, int line)
{
    size_t i;

    for (i = 0u; i < bytes; i++) {
        if (first[i] != FAKE_STORAGE_FILL) {
            UNITY_TEST_FAIL(line, name);
        }
    }
}

#define FILL_FROM(p, from, to) \
    expect_fill_at((const volatile uint8_t *)&(p)[from], ((size_t)(to) - (from)) * sizeof *(p), \
                   #p, line)

/* Since new_storage(): nothing written into vl and vl_work from element nv on, port from np on,
 * entry from ne on, vl_sort from 2 x nv and port_sort from 2 x np on, and nothing into the arrays
 * of the transmit modules. */
static void expect_unwritten_at(uint32_t nv, uint32_t np, uint32_t ne, int line)
{
    const es_storage_t *s = &fake_storage;

    FILL_FROM(s->vl, nv, s->vl_cap);
    FILL_FROM(s->vl_work, nv, s->vl_cap);
    FILL_FROM(s->port, np, s->port_cap);
    FILL_FROM(s->entry, ne, s->entry_cap);
    FILL_FROM(s->vl_sort, 2u * nv, 2u * s->vl_cap);
    FILL_FROM(s->port_sort, 2u * np, 2u * s->port_cap);
    FILL_FROM(s->span, 0u, s->vl_cap);
    FILL_FROM(s->tx_vl, 0u, s->vl_cap);
    FILL_FROM(s->tx_vl_counts, 0u, s->vl_cap);
    FILL_FROM(s->layout_vl, 0u, s->vl_cap);
    FILL_FROM(s->needs, 0u, s->vl_cap);
    FILL_FROM(s->body_id0, 0u, s->vl_cap);
    FILL_FROM(s->tx_sub, 0u, 4u * s->vl_cap);
    FILL_FROM(s->tx_port, 0u, s->port_cap);
    FILL_FROM(s->order_ring, 0u, s->msg_cap);
    FILL_FROM(s->place_ring, 0u, s->port_cap);
    FILL_FROM(s->use_ring, 0u, s->body_cap);
}

/* Every accessor gives NULL. */
static void expect_none_at(int line)
{
    UNITY_TEST_ASSERT_NULL(es_config_global(), line, "global");
    UNITY_TEST_ASSERT_NULL(es_config_vl(0u), line, "vl");
    UNITY_TEST_ASSERT_NULL(es_config_port(0u), line, "port");
    UNITY_TEST_ASSERT_NULL(es_config_entry(0u), line, "entry");
}

/* The accessors give every record of the written table (hdr, vls, ports, ents) from the arrays of
 * the storage, and NULL from the counts on. */
static void expect_decoded_at(int line)
{
    uint32_t i;

    UNITY_TEST_ASSERT_NOT_NULL(es_config_global(), line, "global");
    for (i = 0u; i < hdr.vl_count; i++) {
        const es_cfg_vl_t *v = es_config_vl(i);
        UNITY_TEST_ASSERT_EQUAL_PTR(&fake_storage.vl[i], v, line, "vl not in the storage");
        UNITY_TEST_ASSERT((v->vl_id == vls[i].vl_id) && (v->lmax == vls[i].lmax) &&
                          (v->dir == vls[i].dir) && (v->bag_ms == vls[i].bag_ms) &&
                          (v->networks == vls[i].networks) &&
                          (v->sub_vl_count == vls[i].sub_vl_count) &&
                          (v->src_partition == vls[i].src_partition) &&
                          (v->rx_slots == vls[i].rx_slots), line, "vl");
    }
    for (i = 0u; i < hdr.port_count; i++) {
        const es_cfg_port_t *p = es_config_port(i);
        UNITY_TEST_ASSERT_EQUAL_PTR(&fake_storage.port[i], p, line, "port not in the storage");
        UNITY_TEST_ASSERT((p->max_msg == ports[i].max_msg) &&
                          (p->queue_depth == ports[i].queue_depth) &&
                          (p->vl_index == ports[i].vl_index) && (p->src_udp == ports[i].src_udp) &&
                          (p->dst_udp == ports[i].dst_udp) &&
                          (p->dst_user_id == ports[i].dst_user_id) &&
                          (p->mode == ports[i].mode) && (p->dir == ports[i].dir) &&
                          (p->partition == ports[i].partition) &&
                          (p->sub_vl == ports[i].sub_vl) && (p->dst_kind == ports[i].dst_kind) &&
                          (p->dst_partition == ports[i].dst_partition) &&
                          (memcmp(p->name, ports[i].name, NAME_BYTES) == 0), line, "port");
    }
    for (i = 0u; i < hdr.sched_count; i++) {
        const es_cfg_entry_t *e = es_config_entry(i);
        UNITY_TEST_ASSERT_EQUAL_PTR(&fake_storage.entry[i], e, line, "entry not in the storage");
        UNITY_TEST_ASSERT((e->vl_index == ents[i].vl_index) && (e->actions == ents[i].actions),
                          line, "entry");
    }
    expect_times_at(tgt.ticks_per_ms, line);
    UNITY_TEST_ASSERT_NULL(es_config_vl(hdr.vl_count), line, "vl above the count");
    UNITY_TEST_ASSERT_NULL(es_config_port(hdr.port_count), line, "port above the count");
    UNITY_TEST_ASSERT_NULL(es_config_entry(hdr.sched_count), line, "entry above the count");
}

#define EXPECT_UNWRITTEN(v, p, e) expect_unwritten_at((v), (p), (e), __LINE__)
#define EXPECT_NONE()             expect_none_at(__LINE__)
#define EXPECT_DECODED()          expect_decoded_at(__LINE__)

/* LLR-CFG-025, LLR-CFG-026: each table passes in a storage of exactly its counts (every element
 * 0xA5 before; AddressSanitizer in test_es_config stops at an access past an array) and in a larger
 * one, where no element at or above the counts is written. */
static void test_storage_lengths(void)
{
    static void (*const table[])(void) = { tbl_one_tx, tbl_rx_only, tbl_ports };
    uint32_t i;

    for (i = 0u; i <= (uint32_t)(sizeof(table) / sizeof(table[0])); i++) {
        if (i < (uint32_t)(sizeof(table) / sizeof(table[0]))) {
            table[i]();
        } else {
            tbl_max(3u, 3u, 130u);
        }
        new_storage(hdr.vl_count, hdr.port_count, hdr.sched_count);
        EXPECT_OK();
        EXPECT_DECODED();
        EXPECT_UNWRITTEN(hdr.vl_count, hdr.port_count, hdr.sched_count);
        new_storage(hdr.vl_count + 2u, hdr.port_count + 2u, hdr.sched_count + 2u);
        EXPECT_OK();
        EXPECT_DECODED();
        EXPECT_UNWRITTEN(hdr.vl_count, hdr.port_count, hdr.sched_count);
    }
    tbl_rx_only();                              /* no port: no port element written */
    hdr.port_count = 0u;
    (void)build();
    new_storage(1u, 1u, ROWS);
    EXPECT_OK();
    EXPECT_DECODED();
    EXPECT_UNWRITTEN(1u, 0u, ROWS);
}

/* LLR-CFG-013, LLR-CFG-025, LLR-CFG-026: checks one after the other in one storage, a larger table
 * then smaller ones and back, pass then fail then pass: the accessors always give the last table
 * alone, and no working value of an earlier check decides a later one (transmit port flag, entry
 * count, largest receive message); a check with another storage object uses that one. */
static void test_storage_two_tables(void)
{
    static es_cfg_vl_t vl2[1];
    es_storage_t other;

    new_storage(3u, 3u, 130u);
    tbl_max(3u, 3u, 130u);
    EXPECT_OK();
    EXPECT_DECODED();
    tbl_one_tx();
    EXPECT_OK();
    EXPECT_DECODED();
    tbl_ports();
    EXPECT_OK();
    EXPECT_DECODED();
    set8(entry_at(127u) + E_ACTIONS, 0u);
    EXPECT_REJECT(ES_CFG_RULE_ACTIONS, 127u, 0u);
    EXPECT_NONE();
    tbl_max(3u, 3u, 130u);
    EXPECT_OK();
    EXPECT_DECODED();
    ports[1].vl_index = 0u;                     /* VL 1 had a port in the check before */
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_VL_NO_PORT, 1u, 0u);
    EXPECT_NONE();
    tbl_max(3u, 3u, 130u);
    EXPECT_OK();
    ents[1].vl_index = NO_VL;                   /* VL 1 had its entry in the check before */
    ents[1].actions = ACT_RX;
    (void)build();
    EXPECT_REJECT(ES_CFG_RULE_VL_ENTRIES, 1u, 0u);
    EXPECT_NONE();
    tbl_rx_only();
    ports[0].max_msg = 1472u;                   /* two frames per message */
    (void)build();
    EXPECT_OK();
    tbl_rx_only();                              /* one frame: 64 + 4 x 1 + 1 x 1 buffers */
    EXPECT_BUFFERS(69u);
    tgt.platform.rx_dma_bytes = RX_DMA_LARGE;
    tbl_one_tx();                               /* another storage object with another VL array */
    EXPECT_OK();
    other = fake_storage;
    other.vl = vl2;
    other.vl_cap = 1u;
    tgt.storage = &other;
    EXPECT_OK();
    TEST_ASSERT_EQUAL_PTR(vl2, es_config_vl(0u));
    TEST_ASSERT_EQUAL_UINT16(vls[0].vl_id, vl2[0].vl_id);
}

/* Makes tbl_ports() fail in rule group g (1 to 9; 10: the last rule of group 9); its rule code,
 * with the detail (*index, 0). */
static int32_t fail_group(uint32_t g, uint32_t *index)
{
    int32_t rule = 0;

    *index = 0u;
    tbl_ports();
    switch (g) {
    case 1u:
        set32(H_TOTAL_SIZE, 0u);
        rule = ES_CFG_RULE_TOTAL_SIZE;
        break;
    case 2u:
        set32(H_MAGIC, 0u);
        rule = ES_CFG_RULE_MAGIC;
        break;
    case 3u:
        set32(H_RESERVED28, 1u);
        rule = ES_CFG_RULE_HDR_RESERVED;
        break;
    case 4u:
        set32(H_PORT_OFF, 0u);
        rule = ES_CFG_RULE_LAYOUT;
        break;
    case 5u:
        set8(H_LATE_M, 0u);
        rule = ES_CFG_RULE_LATE_M;
        break;
    case 6u:
        set8(vl_at(1u) + V_DIR, 0u);
        *index = 1u;
        rule = ES_CFG_RULE_VL_DIR;
        break;
    case 7u:
        set8(port_at(2u) + P_MODE, 0u);
        *index = 2u;
        rule = ES_CFG_RULE_PORT_MODE;
        break;
    case 8u:
        set8(entry_at(127u) + E_ACTIONS, 0u);
        *index = 127u;
        rule = ES_CFG_RULE_ACTIONS;
        break;
    case 9u:
        set_t(0u, BOARD_NS_NONE, 0u);
        rule = ES_CFG_RULE_TX_SPACING;
        break;
    default:
        tgt.platform.rx_dma_bytes = 0u;
        rule = ES_CFG_RULE_RX_BUFFERS;
        break;
    }
    return rule;
}

/* LLR-CFG-013, LLR-CFG-014, LLR-CFG-026: a failure in each rule group after a passed check leaves
 * every accessor at NULL; in a storage never used before, a failure in group 1 to 5 writes nothing
 * into it, a later one nothing at or above the counts. The next check passes. */
static void test_storage_failure(void)
{
    uint32_t g;

    for (g = 1u; g <= 10u; g++) {
        uint32_t index;
        int32_t rule;

        tbl_ports();
        new_storage(hdr.vl_count + 1u, hdr.port_count + 1u, hdr.sched_count + 1u);
        EXPECT_OK();
        EXPECT_DECODED();
        rule = fail_group(g, &index);
        EXPECT_REJECT(rule, index, 0u);
        EXPECT_NONE();
        new_storage(hdr.vl_count + 1u, hdr.port_count + 1u, hdr.sched_count + 1u);
        EXPECT_REJECT(rule, index, 0u);
        EXPECT_NONE();
        if (g <= 5u) {
            EXPECT_UNWRITTEN(0u, 0u, 0u);
        } else {
            EXPECT_UNWRITTEN(hdr.vl_count, hdr.port_count, hdr.sched_count);
        }
        set_t(0u, 0u, 0u);
        tgt.platform.rx_dma_bytes = RX_DMA_LARGE;
        tbl_ports();
        EXPECT_OK();
        EXPECT_DECODED();
    }
}

/* tbl_max() at the capacities, with a message element for each of its sampling ports. */
static void tbl_full(void)
{
    tbl_max(TEST_VL_CAP, TEST_PORT_CAP, TEST_ENTRY_CAP);
    set_elements((TEST_PORT_CAP > ELEMENTS) ? TEST_PORT_CAP : ELEMENTS, ELEMENTS);
}

/* LLR-CFG-018, LLR-CFG-025, LLR-CFG-054: a table that fills the storage passes and is decoded up
 * to the last record. */
static void test_storage_full(void)
{
    tbl_full();
    EXPECT_OK();
    EXPECT_DECODED();
}

/* Port i a receive sampling port on the receive VL of tbl_max() (its last) with this dst_udp. */
static void make_rx_sampling(uint32_t i, uint16_t dst_udp)
{
    ports[i].vl_index = (uint16_t)(hdr.vl_count - 1u);
    ports[i].dir = RX;
    ports[i].src_udp = 0u;
    ports[i].dst_udp = dst_udp;
}

/* Record i made equal to record j for a duplicate rule (the table of test_dups_at_capacity()). */
static void plant_dup(int32_t rule, uint32_t i, uint32_t j)
{
    if (rule == ES_CFG_RULE_VL_ID_DUP) {
        vls[i].vl_id = vls[j].vl_id;
    } else if (rule == ES_CFG_RULE_PORT_NAME_DUP) {
        memcpy(ports[i].name, ports[j].name, NAME_BYTES);
    } else if (rule == ES_CFG_RULE_PORT_TX_DUP) {
        ports[i].vl_index = ports[j].vl_index;
        ports[i].src_udp = ports[j].src_udp;
    } else {
        make_rx_sampling(i, 7u);
        make_rx_sampling(j, 7u);
    }
}

/* LLR-CFG-020.9, LLR-CFG-021.12 to LLR-CFG-021.14, LLR-CFG-054: as many VLs and ports as the
 * storage has elements, in no order of their IDs, names (equal up to the last characters) and
 * source ports: passes without a duplicate, and one duplicate is found at the first and the last
 * record, at the last two and at the first two. */
static void test_dups_at_capacity(void)
{
    static const int32_t rules[] = {
        ES_CFG_RULE_VL_ID_DUP, ES_CFG_RULE_PORT_NAME_DUP, ES_CFG_RULE_PORT_TX_DUP,
        ES_CFG_RULE_PORT_RX_DUP
    };
    uint32_t i;
    uint32_t r;

    tbl_full();
    for (i = 0u; i < TEST_VL_CAP; i++) {
        vls[i].vl_id = (uint16_t)((i + 1u) * 40503u);   /* odd factor: all different */
    }
    for (i = 0u; i < TEST_PORT_CAP; i++) {
        const uint16_t key = (uint16_t)((i + 1u) * 40503u);
        char name[NAME_BYTES];
        ports[i].src_udp = key;
        (void)snprintf(name, sizeof(name), "SAME_BEGIN_OF_ALL_NAMES___%05u", (unsigned)key);
        set_port_name(i, name);
    }
    (void)build();
    EXPECT_OK();
    for (r = 0u; r < (uint32_t)(sizeof(rules) / sizeof(rules[0])); r++) {
        const uint32_t n = (r == 0u) ? TEST_VL_CAP : TEST_PORT_CAP;
        const uint32_t high[] = { n - 1u, n - 1u, 1u };
        const uint32_t low[] = { 0u, n - 2u, 0u };
        uint32_t k;
        for (k = 0u; k < 3u; k++) {
            const t_vl_t vl = vls[high[k]];
            const t_port_t port_i = ports[high[k]];
            const t_port_t port_j = ports[low[k]];
            plant_dup(rules[r], high[k], low[k]);
            (void)build();
            EXPECT_REJECT(rules[r], high[k], low[k]);
            vls[high[k]] = vl;
            ports[high[k]] = port_i;
            ports[low[k]] = port_j;
        }
    }
}

/* Since new_storage(): of the sort array at first (2 x cap elements) for n records, elements 0 to
 * 2 x n - 1 hold a record index, those above the fill; with one record only element 0. */
static void expect_sorted_in(const uint16_t *first, uint32_t n, uint32_t cap, int line)
{
    const uint32_t used = (n < 2u) ? n : (2u * n);
    uint32_t i;

    for (i = 0u; i < used; i++) {
        UNITY_TEST_ASSERT(first[i] < n, line, "no record index in the sort array");
    }
    expect_fill_at((const volatile uint8_t *)&first[used],
                   ((2u * (size_t)cap) - used) * sizeof *first, "sort array", line);
}

/* LLR-CFG-054: the sort of 1 to 3 VLs and 0 to 3 ports uses twice as many elements as there are
 * records and no other; in a storage of exactly the counts and in a larger one. */
static void test_sort_elements(void)
{
    uint32_t n_vl;
    uint32_t n_port;
    uint32_t more;

    for (n_vl = 1u; n_vl <= 3u; n_vl++) {
        for (n_port = 0u; n_port <= 3u; n_port++) {
            for (more = 0u; more <= 2u; more++) {
                uint32_t i;
                tbl_max(3u, 3u, 130u);
                for (i = 0u; i < 3u; i++) {     /* receive only: no VL needs a port */
                    set_vl(i, (uint16_t)(9u - i), RX, 64u, 128u, NET_A);
                    ports[i].dir = RX;
                    ports[i].vl_index = 0u;
                    ports[i].src_udp = 0u;
                    ports[i].dst_udp = (uint16_t)(9u - i);
                    ents[i].vl_index = NO_VL;
                    ents[i].actions = ACT_RX;
                }
                hdr.vl_count = n_vl;
                hdr.port_count = n_port;
                (void)build();
                new_storage(n_vl + more, ((n_port + more) == 0u) ? 1u : (n_port + more), 130u);
                EXPECT_OK();
                expect_sorted_in(fake_storage.vl_sort, n_vl, fake_storage.vl_cap, __LINE__);
                expect_sorted_in(fake_storage.port_sort, n_port, fake_storage.port_cap, __LINE__);
            }
        }
    }
}

/* A table of tbl_max() in a new storage of the capacities v, p, e: passes (rule 0), or fails with
 * rule before anything is written. */
static void expect_capacity_at(uint32_t v, uint32_t p, uint32_t e, int32_t rule, int line)
{
    new_storage(v, p, e);
    if (rule == 0) {
        expect_ok_at(BUF_BYTES, line);
        expect_decoded_at(line);
    } else {
        expect_reject_at(BUF_BYTES, rule, 0u, 0u, line);
        expect_none_at(line);
        expect_unwritten_at(0u, 0u, 0u, line);
    }
}

#define EXPECT_CAPACITY(v, p, e, rule) expect_capacity_at((v), (p), (e), (rule), __LINE__)

/* LLR-CFG-018: the capacity of the target storage decides: the count at the capacity passes, one
 * above it fails with its code, in the order VL, port, schedule, before anything is written. */
static void test_storage_capacity(void)
{
    tbl_max(2u, 3u, 130u);
    EXPECT_CAPACITY(2u, 3u, 130u, 0);
    tbl_max(3u, 2u, 130u);
    EXPECT_CAPACITY(3u, 2u, 130u, 0);
    tbl_max(3u, 3u, 129u);
    EXPECT_CAPACITY(3u, 3u, 129u, 0);
    tbl_max(3u, 3u, 130u);
    EXPECT_CAPACITY(3u, 3u, 130u, 0);
    EXPECT_CAPACITY(2u, 3u, 130u, ES_CFG_RULE_VL_COUNT);
    EXPECT_CAPACITY(3u, 2u, 130u, ES_CFG_RULE_PORT_COUNT);
    EXPECT_CAPACITY(3u, 3u, 129u, ES_CFG_RULE_SCHED_COUNT);
    EXPECT_CAPACITY(2u, 2u, 129u, ES_CFG_RULE_VL_COUNT);
    EXPECT_CAPACITY(3u, 2u, 129u, ES_CFG_RULE_PORT_COUNT);
}

/* LLR-CFG-018: capacities 0 and 2^32 - 1 (no board gives them: es_storage.h) overflow nothing: 0
 * rejects every count above it, 2^32 - 1 none. */
static void test_storage_capacity_values(void)
{
    tbl_one_tx();
    fake_storage.vl_cap = 0xFFFFFFFFu;
    fake_storage.port_cap = 0xFFFFFFFFu;
    fake_storage.entry_cap = 0xFFFFFFFFu;
    EXPECT_OK();
    EXPECT_DECODED();
    fake_storage.entry_cap = 0u;
    EXPECT_REJECT(ES_CFG_RULE_SCHED_COUNT, 0u, 0u);
    fake_storage.port_cap = 0u;
    EXPECT_REJECT(ES_CFG_RULE_PORT_COUNT, 0u, 0u);
    fake_storage.vl_cap = 0u;
    EXPECT_REJECT(ES_CFG_RULE_VL_COUNT, 0u, 0u);
    EXPECT_NONE();
}

#if TEST_PORT_CAP >= 192u
/* n transmit queuing ports of depth depth and max_msg msg on the one transmit VL (Lmax 64, network
 * A), the last one of depth last. */
static void tbl_queuing_ports(uint32_t n, uint16_t msg, uint16_t depth, uint16_t last)
{
    uint32_t i;

    tbl_one_tx();
    hdr.port_count = n;
    for (i = 0u; i < n; i++) {
        char name[NAME_BYTES];
        (void)snprintf(name, sizeof(name), "TXQ_%u", (unsigned)i);
        set_tx_port(i, 0u, (uint16_t)(1000u + i), name);
        ports[i].mode = QUEUING;
        ports[i].max_msg = msg;
        ports[i].queue_depth = (i < (n - 1u)) ? depth : last;
    }
    (void)build();
}

/* HLR-CFG-048, LLR-CFG-053 with the 16384 message and 16384 body elements of the SABRE Lite: 64
 * queuing ports of depth 255 (one frame a message) need 64 x 256 = 16384 messages, exactly the
 * capacity, but 64 x (256 + 1) = 16448 bodies: rejected with detail 1. With the last port of depth
 * 191 the bodies are 63 x 257 + 193 = 16384: passes; depth 192 one more: detail 1. A 65th port
 * makes the messages 16640: detail 0. The storage has exactly the counts of the table; a rejected
 * table writes no entry, and no check writes an element of the transmit state. */
static void test_tx_storage_board(void)
{
    tbl_queuing_ports(64u, 16u, 255u, 255u);
    new_storage(1u, 64u, 1u);
    EXPECT_REJECT(ES_CFG_RULE_TX_STORAGE, 0u, 1u);
    EXPECT_NONE();
    EXPECT_UNWRITTEN(1u, 64u, 0u);
    tbl_queuing_ports(64u, 16u, 255u, 192u);
    EXPECT_REJECT(ES_CFG_RULE_TX_STORAGE, 0u, 1u);
    tbl_queuing_ports(64u, 16u, 255u, 191u);
    EXPECT_OK();
    EXPECT_DECODED();
    EXPECT_UNWRITTEN(1u, 64u, 1u);
    tbl_queuing_ports(65u, 1u, 255u, 255u);
    new_storage(1u, 65u, 1u);
    EXPECT_REJECT(ES_CFG_RULE_TX_STORAGE, 0u, 0u);
    EXPECT_NONE();
    EXPECT_UNWRITTEN(1u, 65u, 0u);
}

/* LLR-CFG-053: the bodies are summed in 64 bits: 192 queuing ports of depth 65535 and 8192 bytes on
 * Lmax 64 (342 frames) need 192 x (65536 x 342 + 1) bodies, above 2^32 and 8388800 in 32 bits: no
 * capacity holds them; one port less is below 2^32 and exact. The messages cannot reach 2^32
 * (at most 65535 ports x 65536). */
static void test_tx_storage_sum(void)
{
    const uint32_t port = (65536u * 342u) + 1u;

    TEST_ASSERT_EQUAL_HEX32(8388800u, 192u * port);
    tbl_queuing_ports(192u, 8192u, 65535u, 65535u);
    set_elements(0xFFFFFFFFu, 0xFFFFFFFFu);
    EXPECT_REJECT(ES_CFG_RULE_TX_STORAGE, 0u, 1u);
    set_elements(192u * 65536u, 8388800u);
    EXPECT_REJECT(ES_CFG_RULE_TX_STORAGE, 0u, 1u);
    set_elements((192u * 65536u) - 1u, 0xFFFFFFFFu);
    EXPECT_REJECT(ES_CFG_RULE_TX_STORAGE, 0u, 0u);
    tbl_queuing_ports(191u, 8192u, 65535u, 65535u);
    EXPECT_ELEMENTS(191u * 65536u, 191u * port);
}
#endif

/* Pointer members of es_storage_t. */
#define EACH_ARRAY(X) \
    X(vl) X(vl_work) X(span) X(tx_vl) X(tx_vl_counts) X(layout_vl) X(needs) X(body_id0) X(tx_sub) \
    X(port) X(tx_port) X(entry) X(vl_sort) X(port_sort) X(order_ring) X(place_ring) X(use_ring)

/* Target storage st after a passed check: ES_CFG_RC_BAD_ARG, nothing read (a table of 0 readable
 * bytes), result and storage not written, tables invalid. */
static void expect_storage_bad(const es_storage_t *st, const char *what)
{
    res.rule = RESULT_UNTOUCHED_RULE;
    res.detail = RESULT_UNTOUCHED_DETAIL;
    tgt.storage = st;
    TEST_ASSERT_EQUAL_INT32_MESSAGE(ES_CFG_RC_BAD_ARG, es_config_check(exact_copy(NULL, 0u),
                                    BUF_BYTES, &tgt, &res), what);
    TEST_ASSERT_EQUAL_INT32_MESSAGE(RESULT_UNTOUCHED_RULE, res.rule, what);
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(RESULT_UNTOUCHED_DETAIL, res.detail, what);
    EXPECT_NONE();
    EXPECT_UNWRITTEN(0u, 0u, 0u);
    tgt.storage = &fake_storage;
}

/* LLR-CFG-013: target storage NULL, or any pointer in it NULL (the arrays of the transmit modules
 * too). */
static void test_bad_arg_storage(void)
{
    uint32_t members = 0u;

    tbl_one_tx();
    EXPECT_OK();
    new_storage(1u, 1u, 1u);
    expect_storage_bad(NULL, "storage");
#define CHECK_NULL(m) \
    { \
        es_storage_t st; \
        EXPECT_OK(); \
        new_storage(1u, 1u, 1u); \
        st = fake_storage; \
        st.m = NULL; \
        expect_storage_bad(&st, #m); \
        members++; \
    }
    EACH_ARRAY(CHECK_NULL)
#undef CHECK_NULL
    TEST_ASSERT_EQUAL_UINT32(offsetof(es_storage_t, vl_cap) / sizeof(void *), members);
    EXPECT_OK();
}

/* LLR-CFG-027, LLR-CFG-028: es_config_init() checks with the storage of board_storage(): tables
 * decoded into it, its capacity decides; a NULL pointer in it (no board gives one, LLR-BOARD-064)
 * never leads to a start: board_idle() once, as the last call, with code and detail 0, then
 * ES_CFG_RC_REJECTED, tables invalid. */
static void test_init_storage(void)
{
    init_after_pass();
    EXPECT_INIT_OK();
    EXPECT_DECODED();
    fakes_reset();
    fake_storage.vl_cap = 1u;
    EXPECT_INIT_IDLE(ES_CFG_RULE_VL_COUNT, 0u, 0u);
    fake_storage.vl_cap = TEST_VL_CAP;
    init_after_pass();
    fake_storage.use_ring = NULL;
    EXPECT_INIT_IDLE(0, 0u, 0u);
    EXPECT_NONE();
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_accessors_before_check);
    RUN_TEST(test_base_tables_pass);
    RUN_TEST(test_bad_arg);
    RUN_TEST(test_null_table);
    RUN_TEST(test_group_order);
    RUN_TEST(test_region_size);
    RUN_TEST(test_total_size);
    RUN_TEST(test_all_zero);
    RUN_TEST(test_identity);
    RUN_TEST(test_crc);
    RUN_TEST(test_hdr_reserved);
    RUN_TEST(test_speed);
    RUN_TEST(test_counts_at_capacity);
    RUN_TEST(test_counts_above_capacity);
    RUN_TEST(test_sched_count_wrap);
    RUN_TEST(test_sched_count_zero);
    RUN_TEST(test_no_vl);
    RUN_TEST(test_layout);
    RUN_TEST(test_late_fields);
    RUN_TEST(test_mac_ttl);
    RUN_TEST(test_no_slot_rules);
    RUN_TEST(test_retired_codes);
    RUN_TEST(test_vl_dir_lmax);
    RUN_TEST(test_vl_bag);
    RUN_TEST(test_vl_networks);
    RUN_TEST(test_vl_sub_vl_partition);
    RUN_TEST(test_vl_rx_slots);
    RUN_TEST(test_vl_reserved);
    RUN_TEST(test_vl_index_and_order);
    RUN_TEST(test_vl_id_dup);
    RUN_TEST(test_ports_pass);
    RUN_TEST(test_port_mode);
    RUN_TEST(test_port_name);
    RUN_TEST(test_port_dir_vl);
    RUN_TEST(test_port_max_msg);
    RUN_TEST(test_port_depth);
    RUN_TEST(test_port_udp);
    RUN_TEST(test_port_partition);
    RUN_TEST(test_port_sub_vl);
    RUN_TEST(test_port_dst);
    RUN_TEST(test_port_rx_unicast);
    RUN_TEST(test_port_sap);
    RUN_TEST(test_port_reserved);
    RUN_TEST(test_port_order);
    RUN_TEST(test_port_name_dup);
    RUN_TEST(test_port_tx_dup);
    RUN_TEST(test_port_rx_dup);
    RUN_TEST(test_no_queue_bytes_rule);
    RUN_TEST(test_vl_no_port);
    RUN_TEST(test_vl_no_port_lowest);
    RUN_TEST(test_vl_no_port_order);
    RUN_TEST(test_tx_sap);
    RUN_TEST(test_tx_sap_lowest);
    RUN_TEST(test_tx_sap_order);
    RUN_TEST(test_tx_storage);
    RUN_TEST(test_tx_storage_vl);
    RUN_TEST(test_tx_storage_order);
    RUN_TEST(test_tx_storage_wide);
    RUN_TEST(test_tx_storage_frames);
#ifdef ES_CONFIG_TEST_REFUSED
    RUN_TEST(test_refused_tx_storage);
#endif
    RUN_TEST(test_entry_time);
    RUN_TEST(test_actions);
    RUN_TEST(test_entry_vl);
    RUN_TEST(test_entry_order);
    RUN_TEST(test_spacing);
    RUN_TEST(test_vl_entries);
    RUN_TEST(test_frame_across_row);
    RUN_TEST(test_property_order);
    RUN_TEST(test_tx_only);
    RUN_TEST(test_decoded_tables);
    RUN_TEST(test_accessor_bounds);
    RUN_TEST(test_validity);
    RUN_TEST(test_init_good);
    RUN_TEST(test_init_area);
    RUN_TEST(test_init_board_time);
    RUN_TEST(test_init_board_wdog);
    RUN_TEST(test_init_order);
    RUN_TEST(test_init_speeds);
    RUN_TEST(test_init_platform);
    RUN_TEST(test_init_failure);
    RUN_TEST(test_init_bsp_id);
    RUN_TEST(test_read_bound);
    RUN_TEST(test_order_group3);
    RUN_TEST(test_order_speed_first);
    RUN_TEST(test_order_group4);
    RUN_TEST(test_order_group5);
    RUN_TEST(test_order_group6);
    RUN_TEST(test_port_dup_port_order);
    RUN_TEST(test_port_tx_dup_vl);
    RUN_TEST(test_port_sap_src_udp);
    RUN_TEST(test_tx_spacing_edge);
    RUN_TEST(test_tx_spacing_lmax);
    RUN_TEST(test_tx_spacing_wrap);
    RUN_TEST(test_spacing_speed_index);
    RUN_TEST(test_spacing_single);
    RUN_TEST(test_spacing_up_exact);
    RUN_TEST(test_spacing_up_carry);
    RUN_TEST(test_entry_spacing);
    RUN_TEST(test_order_group9);
    RUN_TEST(test_j_ns);
    RUN_TEST(test_rx_room_none);
    RUN_TEST(test_rx_room_r1);
    RUN_TEST(test_rx_room_count);
    RUN_TEST(test_rx_room_no_rx_vl);
    RUN_TEST(test_rx_room_bounds);
    RUN_TEST(test_k);
    RUN_TEST(test_rx_load);
    RUN_TEST(test_rx_buffers);
    RUN_TEST(test_order_group9_rx);
#ifdef ES_CONFIG_TEST_REFUSED
    RUN_TEST(test_refused_frames);
#endif
    RUN_TEST(test_convert_exact);
    RUN_TEST(test_convert_round);
    RUN_TEST(test_convert_half);
    RUN_TEST(test_convert_max_tpm);
    RUN_TEST(test_convert_min_delay);
    RUN_TEST(test_bad_arg_tpm);
    RUN_TEST(test_storage_lengths);
    RUN_TEST(test_storage_two_tables);
    RUN_TEST(test_storage_failure);
    RUN_TEST(test_storage_full);
    RUN_TEST(test_dups_at_capacity);
    RUN_TEST(test_sort_elements);
    RUN_TEST(test_storage_capacity);
    RUN_TEST(test_storage_capacity_values);
#if TEST_PORT_CAP >= 192u
    RUN_TEST(test_tx_storage_board);
    RUN_TEST(test_tx_storage_sum);
#endif
    RUN_TEST(test_bad_arg_storage);
    RUN_TEST(test_init_storage);
    return UNITY_END();
}
