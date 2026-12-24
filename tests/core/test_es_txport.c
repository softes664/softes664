/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: transmit port write and frame memory (module es_txport), with the fake decoded
 * tables (tests/core/fake/fake_config.c), the fake body pieces of the TX layout
 * (tests/core/fake/fake_netif.c) and the fake publication barrier (tests/core/fake/fake_board.c). A
 * schedule-level run that preempts a port write is played at three places: by the barrier hook
 * (fake_barrier_hook) between its body writes and its publication store; by fake_netif_body_hook
 * after fake_netif_body_skip other netif_tx_body() calls, at its start or between its choice of the
 * free body and its body writes; by single_step (tests/core/fake/single_step.c, Linux x86-64) after
 * any machine instruction: of a sampling write from the barrier to its end (in the second build
 * from its call), of a queuing write from its call to its end. Built under AddressSanitizer (the
 * read bound of es_txport_find(), the arrays of exact size); a
 * second build (TXPORT_STEPS_BUILD, as optimised as the image and without AddressSanitizer) runs
 * the stepped tests only: the queuing one, as a whole write takes too long stepped in the first,
 * and the sampling one again, on purpose, as it depends on the instruction sequence the compiler
 * makes. Every start-up gets a fake storage of exactly the size the table needs (storage_fit.h);
 * the counts of es_txport are set near their wrap and read in its arrays. Reference frames: IPv4
 * headers with checksums computed independently (RFC 791), written out byte by byte below.
 *
 * A frame that "left" stands here for every result that marks it sent, sent or possibly sent
 * (HLR-TX-043); "not taken" for a flight that ends as not taken by every network that started it.
 * After a result that is not certain the frame is marked sent and its body stays taken.
 *
 * Fake table: VL0 transmit (A and B, lmax 100, 2 sub-VLs, vl_id 0x1234, partition 3), VL1 receive,
 * VL2 transmit (A, lmax 64, vl_id 0x0042), VL3 transmit (B, lmax 1518); user_id 0x0102, ip_tos
 * 0x10, ip_ttl 7. Ports: 0 sampling (VL0 sub 0, max 53), 1 queuing (VL0 sub 0, depth 3, max 200: 4
 * frames of F 56), 2 sampling unicast (VL0 sub 1, max 10, to 10.10.11.5), 3 receive, 4 queuing
 * (VL2, depth 2, max 3000: 126 frames of F 24), 5 sampling (VL0 sub 1), 6 sampling (VL0 sub 1, a
 * name of 31 bytes), 7 transmit SAP, 8 sampling (VL3 sub 0, max 10; every transmit VL of a checked
 * table has a transmit port of any mode, rule 0x198; port 7 is not possible in a checked table
 * until transmission through SAP ports is implemented, rule 0x199).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "unity.h"
#include "es_byteorder.h"
#include "es_config.h"
#include "es_txport.h"
#include "netif.h"
#include "fake_board.h"
#include "fake_config.h"
#include "fake_netif.h"
#include "fake_storage.h"
#include "frames_ref.h"
#include "single_step.h"
#include "storage_fit.h"

#if (FAKE_CFG_VLS < 4u) || (FAKE_CFG_PORTS < 9u)
#error "test_es_txport needs FAKE_CFG_VLS 4 and FAKE_CFG_PORTS 9 at least"
#endif

#define LONG_NAME  "S_LONG_ABCDEFGHIJKLMNOPQRSTUVWX"   /* 31 bytes */

#ifndef TXPORT_STEPS_BUILD               /* 1: the second build, the stepped tests only */
#define TXPORT_STEPS_BUILD  0
#endif

static uint8_t msg[8192];

static void set_name(uint32_t i, const char *name)
{
    memset(fake_cfg_port[i].name, 0, sizeof fake_cfg_port[i].name);
    memcpy(fake_cfg_port[i].name, name, strlen(name));
}

static void set_vl(uint32_t i, uint16_t vl_id, uint8_t dir, uint8_t nets, uint16_t lmax,
                   uint8_t subs)
{
    fake_cfg_vl[i].vl_id = vl_id;
    fake_cfg_vl[i].dir = dir;
    fake_cfg_vl[i].networks = nets;
    fake_cfg_vl[i].lmax = lmax;
    fake_cfg_vl[i].sub_vl_count = subs;
    fake_cfg_vl[i].bag_ms = 1u;
    fake_cfg_vl[i].src_partition = 3u;
    fake_cfg_vl[i].rx_slots = (dir == (uint8_t)ES_CFG_DIR_RX) ? 1u : 0u;
}

static void set_tx_port(uint32_t i, const char *name, uint8_t mode, uint16_t vl,
                        uint8_t sub, uint16_t max_msg, uint16_t depth)
{
    es_cfg_port_t *p = &fake_cfg_port[i];

    set_name(i, name);
    p->mode = mode;
    p->dir = (uint8_t)ES_CFG_DIR_TX;
    p->vl_index = vl;
    p->sub_vl = sub;
    p->max_msg = max_msg;
    p->queue_depth = depth;
    p->partition = 3u;
    p->src_udp = (uint16_t)(1000u + i);
    p->dst_udp = (uint16_t)(2000u + i);
    p->dst_kind = (uint8_t)ES_CFG_DST_MULTICAST;
}

static void table(void)
{
    fake_config_reset();
    fake_cfg_global.user_id = 0x0102u;
    fake_cfg_global.ip_tos = 0x10u;
    fake_cfg_global.ip_ttl = 7u;
    fake_cfg_global.vl_count = 4u;
    fake_cfg_global.port_count = 9u;
    set_vl(0u, 0x1234u, (uint8_t)ES_CFG_DIR_TX, 3u, 100u, 2u);
    set_vl(1u, 0x0005u, (uint8_t)ES_CFG_DIR_RX, 1u, 200u, 1u);
    set_vl(2u, 0x0042u, (uint8_t)ES_CFG_DIR_TX, 1u, 64u, 1u);
    set_vl(3u, 0x0043u, (uint8_t)ES_CFG_DIR_TX, 2u, 1518u, 1u);
    set_tx_port(0u, "S_FIRST", (uint8_t)ES_CFG_MODE_SAMPLING, 0u, 0u, 53u, 0u);
    set_tx_port(1u, "Q_FRAG", (uint8_t)ES_CFG_MODE_QUEUING, 0u, 0u, 200u, 3u);
    set_tx_port(2u, "S_UNICAST", (uint8_t)ES_CFG_MODE_SAMPLING, 0u, 1u, 10u, 0u);
    fake_cfg_port[2].dst_kind = (uint8_t)ES_CFG_DST_UNICAST;
    fake_cfg_port[2].dst_user_id = 0x0A0Bu;
    fake_cfg_port[2].dst_partition = 5u;
    set_name(3u, "R_PORT");
    fake_cfg_port[3].mode = (uint8_t)ES_CFG_MODE_SAMPLING;
    fake_cfg_port[3].dir = (uint8_t)ES_CFG_DIR_RX;
    fake_cfg_port[3].vl_index = 1u;
    fake_cfg_port[3].max_msg = 100u;
    set_tx_port(4u, "Q_BIG", (uint8_t)ES_CFG_MODE_QUEUING, 2u, 0u, 3000u, 2u);
    set_tx_port(5u, "S_THIRD", (uint8_t)ES_CFG_MODE_SAMPLING, 0u, 1u, 10u, 0u);
    set_tx_port(6u, LONG_NAME, (uint8_t)ES_CFG_MODE_SAMPLING, 0u, 1u, 20u, 0u);
    set_tx_port(7u, "SAP_TX", (uint8_t)ES_CFG_MODE_SAP, 2u, 0u, 100u, 1u);
    set_tx_port(8u, "S_VL3", (uint8_t)ES_CFG_MODE_SAMPLING, 3u, 0u, 10u, 0u);
}

/* Start-up of the module with the present table and a storage of exactly its size. */
static void start_up(void)
{
    storage_fit();
    es_txport_init();
}

static bool first_test = true;           /* test_before_start_up() runs, no start-up yet */

void setUp(void)
{
    uint32_t i;

    fake_board_reset();
    fake_netif_reset();
    table();
    for (i = 0u; i < sizeof msg; i++) {
        msg[i] = (uint8_t)((i * 7u) + 1u);
    }
    if (!first_test) {
        start_up();
    }
}

void tearDown(void)
{
}

/* ------------------------------------------------------------------ helpers */

static uint8_t *body_of(const es_txport_frame_t *f)
{
    return fake_pool[f->frame.vl][f->frame.body];
}

/* The ready frame of (vl, sub), which must exist. */
static es_txport_frame_t ready(uint32_t vl, uint32_t sub)
{
    es_txport_frame_t f;

    memset(&f, 0, sizeof f);
    TEST_ASSERT_TRUE(es_txport_ready(vl, sub, &f));
    return f;
}

/* The ready frame of (vl, sub), started and left: reported in flight, marked sent. */
static es_txport_frame_t consume(uint32_t vl, uint32_t sub)
{
    es_txport_frame_t f = ready(vl, sub);

    es_txport_flight(vl, sub, true);
    es_txport_sent(vl, sub, f.body_id);
    return f;
}

static bool none(uint32_t vl, uint32_t sub)
{
    es_txport_frame_t f;

    return !es_txport_ready(vl, sub, &f);
}

static uint32_t ip_id_of(const es_txport_frame_t *f)
{
    return es_be_u16(&body_of(f)[4]);
}

/* Port of a frame of VL0: its body range (ports 0, 1, 2, 5, 6: 4, 18, 4, 4, 4 bodies). */
static uint32_t port_of_vl0_body(uint32_t body)
{
    static const uint32_t first[5] = { 0u, 4u, 22u, 26u, 30u };
    static const uint32_t port[5] = { 0u, 1u, 2u, 5u, 6u };
    uint32_t i = 4u;

    while (body < first[i]) {
        i--;
    }
    return port[i];
}

static void write_ok(uint32_t port, uint32_t len)
{
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(port, msg, len));
}

/* ------------------------------------------------------------------ no table */

/* Without a passed table every function has no port, no VL and no effect. */
static void check_no_table(void)
{
    es_txport_frame_t f;
    uint32_t count = 99u;
    uint32_t i;

    (void)es_txport_needs(&count);
    TEST_ASSERT_EQUAL_UINT32(0u, count);
    for (i = 0u; i < 5u; i++) {
        TEST_ASSERT_EQUAL_UINT32(ES_TXPORT_NONE, es_txport_layout_vl(i));
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_PORT, es_txport_write(i, msg, 1u));
        TEST_ASSERT_FALSE(es_txport_ready(i, 0u, &f));
        es_txport_flight(i, 0u, true);
        es_txport_sent(i, 0u, 0u);
    }
    es_txport_take(NETIF_A, 0u);
    es_txport_release(NETIF_A);
}

/* LLR-TX-030, LLR-TX-031, LLR-TX-040: calls before the first start-up (the arrays not yet taken)
 * and after a start-up without a passed table, also one that follows a start-up with a table: the
 * storage is not asked for and not used. First test: no es_txport_init() before it. */
static uint32_t storage_calls;

static void count_storage(void)
{
    storage_calls++;
}

static void test_before_start_up(void)
{
    uint32_t port = 77u;

    check_no_table();
    fake_cfg_valid = false;
    fake_storage_called = count_storage;
    es_txport_init();
    TEST_ASSERT_EQUAL_UINT32(0u, storage_calls);
    check_no_table();
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_NOT_FOUND, es_txport_find("Q_FRAG", &port));
    fake_cfg_valid = true;
    start_up();
    TEST_ASSERT_EQUAL_UINT32(1u, storage_calls);
    write_ok(0u, 1u);
    write_ok(1u, 100u);
    fake_cfg_valid = false;
    start_up();
    TEST_ASSERT_EQUAL_UINT32(1u, storage_calls);
    check_no_table();
    fake_storage_called = NULL;
    first_test = false;
}

/* ------------------------------------------------------------------ layout needs */

/* LLR-TX-030: the needs of the three transmit VLs of the fake table (networks, bodies, body
 * bytes) against hand-computed values, with sampling, queuing and SAP ports (port 7 on VL2).
 * LLR-TX-048: messages of 200 bytes on lmax 100 and 3000 bytes on lmax 64 in those counts. */
static void test_needs(void)
{
    uint32_t count = 0u;
    const netif_tx_vl_need_t *n = es_txport_needs(&count);

    TEST_ASSERT_EQUAL_UINT32(3u, count);
    TEST_ASSERT_EQUAL_UINT32(3u, n[0].networks);
    TEST_ASSERT_EQUAL_UINT32(4u + ((4u * 4u) + 2u) + 4u + 4u + 4u, n[0].bodies);
    TEST_ASSERT_EQUAL_UINT32(81u, n[0].body_bytes);
    TEST_ASSERT_EQUAL_UINT32(1u, n[1].networks);
    TEST_ASSERT_EQUAL_UINT32((3u * 126u) + 1u, n[1].bodies);
    TEST_ASSERT_EQUAL_UINT32(45u, n[1].body_bytes);
    TEST_ASSERT_EQUAL_UINT32(2u, n[2].networks);
    TEST_ASSERT_EQUAL_UINT32(3u, n[2].bodies);
    TEST_ASSERT_EQUAL_UINT32(1499u, n[2].body_bytes);
    TEST_ASSERT_TRUE(es_txport_needs(NULL) == n);
}

/* LLR-TX-030, LLR-TX-048: frames(m, v) equal to the reference of frames_ref.h at both sides of
 * every step for every Lmax, seen through the bodies of one queuing port of depth 1 on network A
 * (2 x frames + 1). test_es_config compares the check of the table (rule 0x19A) with the same
 * reference. */
static void test_needs_frames(void)
{
    static uint32_t m[FRAMES_REF_POINTS];
    uint32_t lmax;

    set_vl(0u, 0x1234u, (uint8_t)ES_CFG_DIR_TX, 1u, 64u, 1u);
    set_tx_port(0u, "Q_FRAMES", (uint8_t)ES_CFG_MODE_QUEUING, 0u, 0u, 1u, 1u);
    fake_cfg_global.vl_count = 1u;
    fake_cfg_global.port_count = 1u;
    for (lmax = FRAMES_REF_LMAX_MIN; lmax <= FRAMES_REF_LMAX_MAX; lmax++) {
        const uint32_t n = frames_ref_points(lmax, m);
        uint32_t i;

        fake_cfg_vl[0].lmax = (uint16_t)lmax;
        for (i = 0u; i < n; i++) {
            fake_cfg_port[0].max_msg = (uint16_t)m[i];
            start_up();
            TEST_ASSERT_EQUAL_UINT32((2u * frames_ref(m[i], lmax)) + 1u,
                                     es_txport_needs(NULL)[0].bodies);
        }
    }
}

/* LLR-TX-030: es_txport_layout_vl() for each VL of the fake table, a receive VL and indices out
 * of the table. */
static void test_layout_vl(void)
{
    TEST_ASSERT_EQUAL_UINT32(0u, es_txport_layout_vl(0u));
    TEST_ASSERT_EQUAL_UINT32(ES_TXPORT_NONE, es_txport_layout_vl(1u));
    TEST_ASSERT_EQUAL_UINT32(1u, es_txport_layout_vl(2u));
    TEST_ASSERT_EQUAL_UINT32(2u, es_txport_layout_vl(3u));
    TEST_ASSERT_EQUAL_UINT32(ES_TXPORT_NONE, es_txport_layout_vl(4u));
    TEST_ASSERT_EQUAL_UINT32(ES_TXPORT_NONE, es_txport_layout_vl(0xFFFFFFFFu));
}

/* LLR-TX-030: a table with receive VLs only: no transmit VL, no need; invalid tables likewise. */
static void test_needs_no_tx(void)
{
    uint32_t count = 99u;

    fake_cfg_global.vl_count = 2u;
    fake_cfg_global.port_count = 4u;
    fake_cfg_vl[0].dir = (uint8_t)ES_CFG_DIR_RX;
    fake_cfg_port[0].dir = (uint8_t)ES_CFG_DIR_RX;
    fake_cfg_port[1].dir = (uint8_t)ES_CFG_DIR_RX;
    fake_cfg_port[2].dir = (uint8_t)ES_CFG_DIR_RX;
    start_up();
    (void)es_txport_needs(&count);
    TEST_ASSERT_EQUAL_UINT32(0u, count);
    TEST_ASSERT_EQUAL_UINT32(ES_TXPORT_NONE, es_txport_layout_vl(0u));
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_PORT, es_txport_write(0u, msg, 1u));
    fake_cfg_valid = false;
    count = 99u;
    start_up();
    (void)es_txport_needs(&count);
    TEST_ASSERT_EQUAL_UINT32(0u, count);
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_PORT, es_txport_write(0u, msg, 1u));
}

/* ------------------------------------------------------------------ port API */

/* LLR-TX-038: result codes: OK 0, the others distinct and negative. */
static void test_result_codes(void)
{
    const int32_t rc[5] = { ES_TXPORT_RC_BAD_PORT, ES_TXPORT_RC_BAD_ARG, ES_TXPORT_RC_BAD_LEN,
                            ES_TXPORT_RC_OVERFLOW, ES_TXPORT_RC_NOT_FOUND };
    uint32_t i;
    uint32_t j;

    TEST_ASSERT_EQUAL_INT32(0, ES_TXPORT_RC_OK);
    for (i = 0u; i < 5u; i++) {
        TEST_ASSERT_TRUE(rc[i] < 0);
        for (j = i + 1u; j < 5u; j++) {
            TEST_ASSERT_TRUE(rc[i] != rc[j]);
        }
    }
}

/* LLR-TX-039: a port of either direction found by name; NULL arguments; names that differ in the
 * last byte or by one byte more or less; nothing written on failure. */
static void test_find(void)
{
    uint32_t port = 77u;

    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_find("Q_FRAG", &port));
    TEST_ASSERT_EQUAL_UINT32(1u, port);
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_find("R_PORT", &port));
    TEST_ASSERT_EQUAL_UINT32(3u, port);
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_find(LONG_NAME, &port));
    TEST_ASSERT_EQUAL_UINT32(6u, port);
    port = 77u;
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_NOT_FOUND, es_txport_find("Q_FRA", &port));
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_NOT_FOUND, es_txport_find("Q_FRAH", &port));
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_NOT_FOUND, es_txport_find("Q_FRAGG", &port));
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_NOT_FOUND, es_txport_find("", &port));
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_ARG, es_txport_find(NULL, &port));
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_ARG, es_txport_find("Q_FRAG", NULL));
    TEST_ASSERT_EQUAL_UINT32(77u, port);
    fake_cfg_valid = false;
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_NOT_FOUND, es_txport_find("Q_FRAG", &port));
}

/* LLR-TX-039: es_txport_find() on heap buffers that end at the first differing byte and at the
 * 32nd byte (no NUL; AddressSanitizer stops a read beyond them), at last with the 32 bytes of the
 * port name equal and no NUL in them (not in a checked table): no string of 32 bytes to be equal
 * to, so not found, the index not written, no 33rd byte read. */
static void test_find_read_bound(void)
{
    char *diff = malloc(6u);
    char *full = malloc(32u);
    uint32_t port = 0u;

    TEST_ASSERT_NOT_NULL(diff);
    TEST_ASSERT_NOT_NULL(full);
    memcpy(diff, "Q_FRAX", 6u);                 /* differs from Q_FRAG in its 6th byte */
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_NOT_FOUND, es_txport_find(diff, &port));
    memcpy(full, LONG_NAME, 31u);
    full[31] = 'Z';                             /* 32nd byte differs from the NUL of the name */
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_NOT_FOUND, es_txport_find(full, &port));
    full[31] = '\0';
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_find(full, &port));
    TEST_ASSERT_EQUAL_UINT32(6u, port);
    memset(fake_cfg_port[6].name, 'A', 32u);
    memset(full, 'A', 32u);
    port = 77u;
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_NOT_FOUND, es_txport_find(full, &port));
    TEST_ASSERT_EQUAL_UINT32(77u, port);
    free(diff);
    free(full);
}

/* LLR-TX-040: check order and no effect of a refused write (no barrier, no body written). */
static void test_write_check_order(void)
{
    uint8_t before[4][81];
    uint32_t i;

    for (i = 0u; i < 4u; i++) {
        memcpy(before[i], fake_pool[0][i], 81u);
    }
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_PORT, es_txport_write(9u, NULL, 0u));
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_PORT, es_txport_write(0xFFFFFFFFu, msg, 1u));
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_PORT, es_txport_write(3u, msg, 1u));      /* receive */
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_PORT, es_txport_write(7u, msg, 1u));      /* SAP */
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_ARG, es_txport_write(0u, NULL, 0u));
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_LEN, es_txport_write(0u, msg, 0u));
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_LEN, es_txport_write(0u, msg, 54u));
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_LEN, es_txport_write(4u, msg, 3001u));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_barrier_calls);
    for (i = 0u; i < 4u; i++) {
        TEST_ASSERT_EQUAL_MEMORY(before[i], fake_pool[0][i], 81u);
    }
    TEST_ASSERT_TRUE(none(0u, 0u));
    write_ok(0u, 53u);
    write_ok(4u, 3000u);
    write_ok(4u, 1u);
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, es_txport_write(4u, msg, 1u));
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_LEN, es_txport_write(4u, msg, 0u));
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_ARG, es_txport_write(4u, NULL, 0u));
    TEST_ASSERT_EQUAL_UINT32(3u, fake_barrier_calls);
}

/* ------------------------------------------------------------------ frame bytes */

/* LLR-TX-041 to LLR-TX-046: a one-frame message of 10 bytes: IPv4 header (reference with
 * checksum), UDP header, data, zero padding to 45 bytes; body_len 45; nothing written beyond. */
static void test_one_frame_bytes(void)
{
    static const uint8_t ref[45] = {
        0x45u, 0x10u, 0x00u, 0x26u, 0x00u, 0x00u, 0x00u, 0x00u, 0x07u, 0x11u, 0xB4u, 0x9Fu,
        0x0Au, 0x01u, 0x02u, 0x03u, 0xE0u, 0xE0u, 0x12u, 0x34u,
        0x03u, 0xE8u, 0x07u, 0xD0u, 0x00u, 0x12u, 0x00u, 0x00u,
        0x01u, 0x08u, 0x0Fu, 0x16u, 0x1Du, 0x24u, 0x2Bu, 0x32u, 0x39u, 0x40u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u };
    es_txport_frame_t f;

    write_ok(0u, 10u);
    f = ready(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(0u, f.frame.vl);
    TEST_ASSERT_TRUE(f.frame.body < 4u);
    TEST_ASSERT_EQUAL_UINT32(45u, f.frame.body_len);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(ref, body_of(&f), 45u);
    TEST_ASSERT_EQUAL_HEX8(FAKE_NETIF_FILL, body_of(&f)[45]);
}

/* LLR-TX-041: the largest one-frame message (lmax - 47 = 53): total length 81, body_len 81, no
 * padding. */
static void test_one_frame_largest(void)
{
    es_txport_frame_t f;

    write_ok(0u, 53u);
    f = ready(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(81u, f.frame.body_len);
    TEST_ASSERT_EQUAL_HEX16(81u, es_be_u16(&body_of(&f)[2]));
    TEST_ASSERT_EQUAL_HEX16(0u, es_be_u16(&body_of(&f)[6]));
    TEST_ASSERT_EQUAL_HEX16(61u, es_be_u16(&body_of(&f)[24]));
    TEST_ASSERT_EQUAL_MEMORY(msg, &body_of(&f)[28], 53u);
}

/* LLR-TX-044, LLR-TX-046: unicast destination 10.dst_user_id.dst_partition; UDP ports and length;
 * padding. */
static void test_unicast_bytes(void)
{
    static const uint8_t ref[45] = {
        0x45u, 0x10u, 0x00u, 0x21u, 0x00u, 0x00u, 0x00u, 0x00u, 0x07u, 0x11u, 0x92u, 0xAAu,
        0x0Au, 0x01u, 0x02u, 0x03u, 0x0Au, 0x0Au, 0x0Bu, 0x05u,
        0x03u, 0xEAu, 0x07u, 0xD2u, 0x00u, 0x0Du, 0x00u, 0x00u,
        0x01u, 0x08u, 0x0Fu, 0x16u, 0x1Du,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u };
    es_txport_frame_t f;

    write_ok(2u, 5u);
    f = ready(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(45u, f.frame.body_len);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(ref, body_of(&f), 45u);
}

/* LLR-TX-042, LLR-TX-043, LLR-TX-046, LLR-TX-047: a message of 200 bytes on lmax 100 (F 56):
 * 4 frames of 56, 56, 56 and 40 bytes of UDP header and data; reference headers (MF on all but the
 * last, offset k x 7); identification 1 (second message) in all of them. */
static void test_fragment_bytes(void)
{
    static const uint8_t hdr[4][20] = {
        { 0x45u, 0x10u, 0x00u, 0x4Cu, 0x00u, 0x01u, 0x20u, 0x00u, 0x07u, 0x11u, 0x94u, 0x78u,
          0x0Au, 0x01u, 0x02u, 0x03u, 0xE0u, 0xE0u, 0x12u, 0x34u },
        { 0x45u, 0x10u, 0x00u, 0x4Cu, 0x00u, 0x01u, 0x20u, 0x07u, 0x07u, 0x11u, 0x94u, 0x71u,
          0x0Au, 0x01u, 0x02u, 0x03u, 0xE0u, 0xE0u, 0x12u, 0x34u },
        { 0x45u, 0x10u, 0x00u, 0x4Cu, 0x00u, 0x01u, 0x20u, 0x0Eu, 0x07u, 0x11u, 0x94u, 0x6Au,
          0x0Au, 0x01u, 0x02u, 0x03u, 0xE0u, 0xE0u, 0x12u, 0x34u },
        { 0x45u, 0x10u, 0x00u, 0x3Cu, 0x00u, 0x01u, 0x00u, 0x15u, 0x07u, 0x11u, 0xB4u, 0x73u,
          0x0Au, 0x01u, 0x02u, 0x03u, 0xE0u, 0xE0u, 0x12u, 0x34u } };
    static const uint8_t udp[8] = { 0x03u, 0xE9u, 0x07u, 0xD1u, 0x00u, 0xD0u, 0x00u, 0x00u };
    static const uint32_t len[4] = { 76u, 76u, 76u, 60u };
    es_txport_frame_t f;
    uint32_t k;

    write_ok(0u, 1u);                            /* identification 0 */
    write_ok(1u, 200u);                          /* identification 1 */
    (void)consume(0u, 0u);
    for (k = 0u; k < 4u; k++) {
        f = consume(0u, 0u);
        TEST_ASSERT_TRUE((f.frame.body >= 4u) && (f.frame.body < 22u));
        TEST_ASSERT_EQUAL_UINT32(len[k], f.frame.body_len);
        TEST_ASSERT_EQUAL_HEX8_ARRAY(hdr[k], body_of(&f), 20u);
        if (k == 0u) {
            TEST_ASSERT_EQUAL_HEX8_ARRAY(udp, &body_of(&f)[20], 8u);
            TEST_ASSERT_EQUAL_MEMORY(msg, &body_of(&f)[28], 48u);
        } else {
            TEST_ASSERT_EQUAL_MEMORY(&msg[(k * 56u) - 8u], &body_of(&f)[20], len[k] - 20u);
        }
        TEST_ASSERT_EQUAL_HEX8(FAKE_NETIF_FILL, body_of(&f)[len[k]]);
    }
    TEST_ASSERT_TRUE(none(0u, 0u));
}

/* LLR-TX-047, LLR-TX-048: at the one-frame bound of a queuing port: 53 bytes one frame, 54 bytes
 * two frames (56 bytes, then 6 bytes padded to a body of 45). */
static void test_fragment_bound(void)
{
    es_txport_frame_t f;

    write_ok(1u, 53u);
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(81u, f.frame.body_len);
    TEST_ASSERT_EQUAL_HEX16(0u, es_be_u16(&body_of(&f)[6]));
    TEST_ASSERT_TRUE(none(0u, 0u));
    write_ok(1u, 54u);
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(76u, f.frame.body_len);
    TEST_ASSERT_EQUAL_HEX16(76u, es_be_u16(&body_of(&f)[2]));
    TEST_ASSERT_EQUAL_HEX16(0x2000u, es_be_u16(&body_of(&f)[6]));
    TEST_ASSERT_EQUAL_HEX16(62u, es_be_u16(&body_of(&f)[24]));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(45u, f.frame.body_len);
    TEST_ASSERT_EQUAL_HEX16(26u, es_be_u16(&body_of(&f)[2]));
    TEST_ASSERT_EQUAL_HEX16(7u, es_be_u16(&body_of(&f)[6]));
    TEST_ASSERT_EQUAL_MEMORY(&msg[48], &body_of(&f)[20], 6u);
    for (uint32_t i = 26u; i < 45u; i++) {
        TEST_ASSERT_EQUAL_HEX8(0u, body_of(&f)[i]);
    }
    TEST_ASSERT_TRUE(none(0u, 0u));
}

/* LLR-TX-047, LLR-TX-048: 3000 bytes on lmax 64 (F 24): 126 frames, the first and the last against
 * reference headers, each frame 24 bytes at offset k x 3, the last 8 bytes padded to 45. */
static void test_fragment_lmax64(void)
{
    static const uint8_t first[20] = {
        0x45u, 0x10u, 0x00u, 0x2Cu, 0x00u, 0x00u, 0x20u, 0x00u, 0x07u, 0x11u, 0xA6u, 0x8Bu,
        0x0Au, 0x01u, 0x02u, 0x03u, 0xE0u, 0xE0u, 0x00u, 0x42u };
    static const uint8_t last[20] = {
        0x45u, 0x10u, 0x00u, 0x1Cu, 0x00u, 0x00u, 0x01u, 0x77u, 0x07u, 0x11u, 0xC5u, 0x24u,
        0x0Au, 0x01u, 0x02u, 0x03u, 0xE0u, 0xE0u, 0x00u, 0x42u };
    es_txport_frame_t f;
    uint32_t k;

    write_ok(4u, 3000u);
    for (k = 0u; k < 126u; k++) {
        f = consume(2u, 0u);
        TEST_ASSERT_EQUAL_UINT32(1u, f.frame.vl);
        TEST_ASSERT_EQUAL_UINT32(45u, f.frame.body_len);
        if (k == 0u) {
            TEST_ASSERT_EQUAL_HEX8_ARRAY(first, body_of(&f), 20u);
            TEST_ASSERT_EQUAL_HEX16(3008u, es_be_u16(&body_of(&f)[24]));
            TEST_ASSERT_EQUAL_MEMORY(msg, &body_of(&f)[28], 16u);
        } else if (k == 125u) {
            TEST_ASSERT_EQUAL_HEX8_ARRAY(last, body_of(&f), 20u);
            TEST_ASSERT_EQUAL_MEMORY(&msg[2992], &body_of(&f)[20], 8u);
            for (uint32_t i = 28u; i < 45u; i++) {
                TEST_ASSERT_EQUAL_HEX8(0u, body_of(&f)[i]);
            }
        } else {
            TEST_ASSERT_EQUAL_HEX16(44u, es_be_u16(&body_of(&f)[2]));
            TEST_ASSERT_EQUAL_HEX16(0x2000u | (k * 3u), es_be_u16(&body_of(&f)[6]));
            TEST_ASSERT_EQUAL_MEMORY(&msg[(k * 24u) - 8u], &body_of(&f)[20], 24u);
        }
    }
    TEST_ASSERT_TRUE(none(2u, 0u));
}

/* LLR-TX-045: the IPv4 identification of the frames of successive writes after start-up, of the
 * fragments of one message, around a refused write and across 2^16 writes. */
static void test_ip_identification(void)
{
    es_txport_frame_t f;
    uint32_t i;

    write_ok(0u, 1u);
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_LEN, es_txport_write(0u, msg, 54u));
    write_ok(1u, 100u);                          /* 2 frames */
    write_ok(2u, 1u);
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(0u, ip_id_of(&f));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ip_id_of(&f));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ip_id_of(&f));
    f = consume(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(2u, ip_id_of(&f));
    for (i = 3u; i < 0x10000u; i++) {
        write_ok(0u, 1u);
    }
    f = ready(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(0xFFFFu, ip_id_of(&f));
    write_ok(0u, 1u);
    f = ready(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(0u, ip_id_of(&f));
    start_up();
    write_ok(6u, 1u);
    f = ready(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(0u, ip_id_of(&f));
}

/* ------------------------------------------------------------------ ready frame order */

/* LLR-TX-031, LLR-TX-034: publication order over the ports of a sub-VL, fragments one frame each,
 * a sampling message replaced before it is sent keeping its place, each sampling message once. */
static void test_order_sub_vl(void)
{
    es_txport_frame_t f;

    write_ok(1u, 60u);                           /* A: 2 frames, id 0 */
    write_ok(0u, 10u);                           /* S1, id 1 */
    write_ok(1u, 10u);                           /* B: 1 frame, id 2 */
    write_ok(0u, 11u);                           /* S2 replaces S1, id 3 */
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(1u, port_of_vl0_body(f.frame.body));
    TEST_ASSERT_EQUAL_UINT32(0u, ip_id_of(&f));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(0u, ip_id_of(&f));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(0u, port_of_vl0_body(f.frame.body));
    TEST_ASSERT_EQUAL_UINT32(3u, ip_id_of(&f));
    TEST_ASSERT_EQUAL_UINT32(11u + 8u, es_be_u16(&body_of(&f)[24]));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(1u, port_of_vl0_body(f.frame.body));
    TEST_ASSERT_EQUAL_UINT32(2u, ip_id_of(&f));
    TEST_ASSERT_TRUE(none(0u, 0u));
    write_ok(1u, 5u);                            /* C, id 4 */
    write_ok(0u, 5u);                            /* S3 after C, id 5 */
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(4u, ip_id_of(&f));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(5u, ip_id_of(&f));
    TEST_ASSERT_TRUE(none(0u, 0u));
    TEST_ASSERT_TRUE(none(0u, 1u));
}

/* HLR-TX-047, LLR-TX-035, LLR-TX-031: three sampling ports (2, 5, 6) of one sub-VL: nothing before
 * the first write; one frame per write in write order, also for the same bytes written again, and
 * no frame at any later turn without a write; a newer write replaces the message in its place. */
static void test_order_sampling_ports(void)
{
    es_txport_frame_t f;
    uint32_t i;

    TEST_ASSERT_TRUE(none(0u, 1u));
    write_ok(2u, 1u);                            /* id 0 */
    f = consume(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(2u, port_of_vl0_body(f.frame.body));
    TEST_ASSERT_EQUAL_UINT32(0u, ip_id_of(&f));
    for (i = 0u; i < 3u; i++) {                  /* later turns: not sent again */
        TEST_ASSERT_TRUE(none(0u, 1u));
        es_txport_sent(0u, 1u, f.body_id);       /* nothing ready: no effect */
    }
    write_ok(2u, 1u);                            /* the same message again: a new write, id 1 */
    f = consume(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ip_id_of(&f));
    TEST_ASSERT_TRUE(none(0u, 1u));
    write_ok(5u, 1u);                            /* id 2 */
    write_ok(2u, 1u);                            /* id 3 */
    write_ok(6u, 1u);                            /* id 4 */
    write_ok(5u, 2u);                            /* replaces id 2 in its place, id 5 */
    f = consume(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(5u, port_of_vl0_body(f.frame.body));
    TEST_ASSERT_EQUAL_UINT32(5u, ip_id_of(&f));
    f = consume(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(2u, port_of_vl0_body(f.frame.body));
    TEST_ASSERT_EQUAL_UINT32(3u, ip_id_of(&f));
    f = consume(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(6u, port_of_vl0_body(f.frame.body));
    TEST_ASSERT_EQUAL_UINT32(4u, ip_id_of(&f));
    TEST_ASSERT_TRUE(none(0u, 1u));
}

/* LLR-TX-031: arguments of the schedule-level functions out of range: no frame, no effect. */
static void test_ready_args(void)
{
    es_txport_frame_t f;

    write_ok(0u, 1u);
    TEST_ASSERT_FALSE(es_txport_ready(0u, 0u, NULL));
    TEST_ASSERT_FALSE(es_txport_ready(FAKE_CFG_VLS, 0u, &f));
    TEST_ASSERT_FALSE(es_txport_ready(0u, 4u, &f));
    TEST_ASSERT_FALSE(es_txport_ready(1u, 0u, &f));      /* receive VL */
    es_txport_sent(FAKE_CFG_VLS, 0u, 0u);
    es_txport_sent(0u, 4u, 0u);
    es_txport_sent(0u, 1u, 0u);                          /* nothing ready there */
    (void)consume(0u, 0u);
    TEST_ASSERT_TRUE(none(0u, 0u));
}

/* LLR-TX-040: a port whose last body piece the layout does not give (netif_tx_body() NULL):
 * BAD_PORT, nothing written, no barrier, no identification value used. */
static void test_write_no_body_piece(void)
{
    es_txport_frame_t f;
    uint32_t i;

    fake_netif_body_limit = 3u;                          /* port 0: bodies 0..3 of VL0 */
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_PORT, es_txport_write(0u, msg, 1u));
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_PORT, es_txport_write(1u, msg, 100u));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_barrier_calls);
    for (i = 0u; i < 4u; i++) {
        TEST_ASSERT_EQUAL_HEX8(FAKE_NETIF_FILL, fake_pool[0][i][0]);
    }
    TEST_ASSERT_TRUE(none(0u, 0u));
    fake_netif_body_limit = FAKE_NETIF_BODIES;
    write_ok(0u, 1u);
    f = ready(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(0u, ip_id_of(&f));
}

/* LLR-TX-031: a ready message whose body piece is no longer given (netif_tx_body() NULL): no
 * frame. LLR-TX-037: a queuing frame marked sent without its piece ends the message (defensive
 * end, the fragment flag cannot be read). */
static void test_ready_no_body_piece(void)
{
    es_txport_frame_t f;

    write_ok(0u, 1u);
    fake_netif_body_limit = 0u;
    TEST_ASSERT_FALSE(es_txport_ready(0u, 0u, &f));
    fake_netif_body_limit = FAKE_NETIF_BODIES;
    (void)consume(0u, 0u);
    write_ok(1u, 100u);                                  /* 2 frames */
    f = ready(0u, 0u);
    fake_netif_body_limit = 0u;
    es_txport_sent(0u, 0u, f.body_id);                   /* first fragment, piece missing */
    fake_netif_body_limit = FAKE_NETIF_BODIES;
    TEST_ASSERT_TRUE(none(0u, 0u));
}

/* ------------------------------------------------------------------ message in flight */

/* The same frame: layout VL, body, body length, body id. */
static void same_frame(const es_txport_frame_t *a, const es_txport_frame_t *b)
{
    TEST_ASSERT_EQUAL_UINT32(a->frame.vl, b->frame.vl);
    TEST_ASSERT_EQUAL_UINT32(a->frame.body, b->frame.body);
    TEST_ASSERT_EQUAL_UINT32(a->frame.body_len, b->frame.body_len);
    TEST_ASSERT_EQUAL_UINT32(a->body_id, b->body_id);
}

/* Payload length of the message of frame f (its UDP length - 8): tells the messages apart. */
static uint32_t len_of(const es_txport_frame_t *f)
{
    return (uint32_t)es_be_u16(&body_of(f)[24]) - 8u;
}

/* LLR-TX-031: the ready frame of a sub-VL stays the same until its sent mark while later messages
 * are written to the other ports of the sub-VL: queuing, sampling (first place, and the place given
 * by a sent mark to a message written in flight). */
static void test_ready_until_sent(void)
{
    es_txport_frame_t f;
    es_txport_frame_t g;

    write_ok(1u, 60u);                           /* queuing, 2 frames */
    f = ready(0u, 0u);
    write_ok(0u, 11u);
    write_ok(1u, 12u);
    g = ready(0u, 0u);
    same_frame(&f, &g);
    (void)consume(0u, 0u);
    g = ready(0u, 0u);                           /* its second fragment, then sampling */
    TEST_ASSERT_EQUAL_UINT32(ip_id_of(&f), ip_id_of(&g));
    (void)consume(0u, 0u);
    f = ready(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(11u, len_of(&f));
    write_ok(1u, 13u);
    g = ready(0u, 0u);
    same_frame(&f, &g);

    write_ok(2u, 1u);                            /* three sampling ports, first place */
    f = ready(0u, 1u);
    write_ok(5u, 2u);
    write_ok(6u, 3u);
    g = ready(0u, 1u);
    same_frame(&f, &g);
    write_ok(2u, 6u);                            /* f in flight: placed again by its sent mark */
    es_txport_sent(0u, 1u, f.body_id);
    (void)consume(0u, 1u);
    (void)consume(0u, 1u);
    f = ready(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(6u, len_of(&f));
    write_ok(5u, 4u);
    write_ok(6u, 5u);
    g = ready(0u, 1u);
    same_frame(&f, &g);
}

/* LLR-TX-035, LLR-TX-031, LLR-TX-032, LLR-TX-034: a sampling message written while the older one
 * is in flight, the older frame left: its body is unchanged meanwhile; the newer message goes
 * once, at the end of the sub-VL (behind the messages published before the sent mark). */
static void test_onwrite_overwritten_left(void)
{
    uint8_t snap[81];
    es_txport_frame_t s1;
    es_txport_frame_t f;

    write_ok(0u, 1u);
    s1 = ready(0u, 0u);
    es_txport_take(NETIF_A, s1.body_id);
    es_txport_take(NETIF_B, s1.body_id);
    memcpy(snap, body_of(&s1), sizeof snap);
    write_ok(0u, 2u);                            /* replaced in the port, twice */
    write_ok(1u, 20u);
    write_ok(0u, 3u);
    TEST_ASSERT_EQUAL_MEMORY(snap, body_of(&s1), sizeof snap);
    es_txport_sent(0u, 0u, s1.body_id);
    es_txport_release(NETIF_A);
    es_txport_release(NETIF_B);
    write_ok(1u, 21u);                           /* behind the new place */
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(20u, len_of(&f));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(3u, len_of(&f));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(21u, len_of(&f));
    TEST_ASSERT_TRUE(none(0u, 0u));
    write_ok(0u, 4u);                            /* the next write is ready as usual */
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(4u, len_of(&f));
    TEST_ASSERT_TRUE(none(0u, 0u));
}

/* LLR-TX-035, LLR-TX-034: the older frame not taken (no sent mark): the newer message at the
 * old place, once; the older one never again. */
static void test_onwrite_overwritten_not_taken(void)
{
    es_txport_frame_t f;

    write_ok(0u, 1u);
    f = ready(0u, 0u);
    es_txport_take(NETIF_A, f.body_id);
    write_ok(1u, 20u);
    write_ok(0u, 2u);
    es_txport_release(NETIF_A);
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(2u, len_of(&f));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(20u, len_of(&f));
    TEST_ASSERT_TRUE(none(0u, 0u));
}

/* LLR-TX-035: a write while the port waits at a place given by a sent mark replaces the message
 * there, no second place; overwritten in flight from that place: a new one; after the sent mark of
 * the last message a write gives a first place again. */
static void test_onwrite_write_when_placed(void)
{
    es_txport_frame_t f;

    write_ok(0u, 1u);
    f = ready(0u, 0u);
    es_txport_take(NETIF_A, f.body_id);
    write_ok(0u, 2u);
    es_txport_sent(0u, 0u, f.body_id);
    es_txport_release(NETIF_A);                  /* placed again */
    write_ok(1u, 20u);
    write_ok(0u, 3u);
    write_ok(0u, 4u);
    f = ready(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(4u, len_of(&f));
    es_txport_take(NETIF_A, f.body_id);          /* in flight from that place */
    write_ok(0u, 5u);
    es_txport_sent(0u, 0u, f.body_id);
    es_txport_release(NETIF_A);
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(20u, len_of(&f));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(5u, len_of(&f));
    TEST_ASSERT_TRUE(none(0u, 0u));
    write_ok(0u, 6u);
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(6u, len_of(&f));
    TEST_ASSERT_TRUE(none(0u, 0u));
}

/* LLR-TX-035, LLR-TX-034: the write at which the 29-bit generation of the port wraps to 0 (set near
 * its end, as after that many writes) publishes its message as any other: ready, sent once, then
 * nothing ready. */
static void test_onwrite_generation_wrap(void)
{
    es_txport_frame_t f;

    fake_storage.tx_port[0].gen = 0x1FFFFFFEu;
    write_ok(0u, 1u);
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(1u, len_of(&f));
    TEST_ASSERT_TRUE(none(0u, 0u));
    write_ok(0u, 2u);
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(2u, len_of(&f));
    TEST_ASSERT_TRUE(none(0u, 0u));
}

/* LLR-TX-035, LLR-TX-034, LLR-TX-031: a message written while the older one is in flight, from the
 * first place and from a place given by a sent mark: the older frame not taken: the newer message
 * at the same place; left: the newer message behind the other port; each at most once. */
static void test_onwrite_placed_not_taken(void)
{
    es_txport_frame_t f;

    write_ok(2u, 1u);
    write_ok(5u, 9u);
    f = ready(0u, 1u);
    es_txport_take(NETIF_A, f.body_id);
    write_ok(2u, 2u);
    es_txport_release(NETIF_A);                  /* not taken: same place */
    f = ready(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(2u, len_of(&f));
    es_txport_take(NETIF_A, f.body_id);
    write_ok(2u, 3u);
    es_txport_sent(0u, 1u, f.body_id);           /* left: placed again */
    es_txport_release(NETIF_A);
    f = consume(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(9u, len_of(&f));
    write_ok(5u, 8u);
    f = ready(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(3u, len_of(&f));
    es_txport_take(NETIF_A, f.body_id);          /* the same from that place */
    write_ok(2u, 4u);
    es_txport_release(NETIF_A);
    f = ready(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(4u, len_of(&f));
    es_txport_take(NETIF_A, f.body_id);
    write_ok(2u, 5u);
    es_txport_sent(0u, 1u, f.body_id);
    es_txport_release(NETIF_A);
    f = consume(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(8u, len_of(&f));
    f = consume(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(5u, len_of(&f));
    TEST_ASSERT_TRUE(none(0u, 1u));
}

/* The ready frame of VL0 sub-VL 1 in flight, its port written again with len bytes, then left. */
static void overwrite_and_left(uint32_t port, uint32_t len)
{
    es_txport_frame_t f = ready(0u, 1u);

    TEST_ASSERT_EQUAL_UINT32(port, port_of_vl0_body(f.frame.body));
    es_txport_take(NETIF_A, f.body_id);
    write_ok(port, len);
    es_txport_sent(0u, 1u, f.body_id);
    es_txport_release(NETIF_A);
}

/* LLR-TX-031, LLR-TX-035: every sampling port of a sub-VL (ports 2, 5, 6) placed
 * again by a sent mark at the same time: the places in the order of the marks, against queuing
 * messages published before and after a mark; a second round of places (the ring wraps). */
static void test_order_placed_ports(void)
{
    static const uint32_t want[5] = { 4u, 20u, 5u, 6u, 21u };
    es_txport_frame_t f;
    uint32_t i;

    fake_cfg_port[1].sub_vl = 1u;
    start_up();
    write_ok(2u, 1u);
    write_ok(5u, 2u);
    write_ok(6u, 3u);
    overwrite_and_left(2u, 4u);
    write_ok(1u, 20u);                           /* after the mark of port 2 */
    overwrite_and_left(5u, 5u);
    overwrite_and_left(6u, 6u);
    write_ok(1u, 21u);                           /* after all marks */
    for (i = 0u; i < 5u; i++) {
        f = ready(0u, 1u);
        TEST_ASSERT_EQUAL_UINT32(want[i], len_of(&f));
        if (want[i] == 4u) {
            overwrite_and_left(2u, 7u);          /* placed again behind message 21 */
        } else {
            (void)consume(0u, 1u);
        }
    }
    f = consume(0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(7u, len_of(&f));
    TEST_ASSERT_TRUE(none(0u, 1u));
}

/* A write of len bytes to port 1 (VL0 sub-VL 0), refused. */
static void write_refused(uint32_t len)
{
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, es_txport_write(1u, msg, len));
}

/* LLR-TX-037, LLR-TX-040, HLR-TX-030: queue_depth (3) messages not yet started and the one in
 * flight; the next write is refused. The first frame not taken: 4 messages not started are held,
 * refused until the message is started again and the next one, too; its sent mark gives no further
 * room; nothing lost, write order kept. */
static void test_queuing_in_flight_counts(void)
{
    es_txport_frame_t f;
    uint32_t i;

    write_ok(1u, 1u);
    write_ok(1u, 2u);
    write_ok(1u, 3u);
    write_refused(4u);
    f = ready(0u, 0u);
    es_txport_take(NETIF_A, f.body_id);
    es_txport_flight(0u, 0u, true);              /* 1 in flight */
    write_ok(1u, 4u);
    write_refused(5u);
    es_txport_flight(0u, 0u, false);             /* not taken: 4 not started */
    write_refused(5u);
    es_txport_release(NETIF_A);
    f = ready(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(1u, len_of(&f));
    es_txport_take(NETIF_A, f.body_id);
    es_txport_flight(0u, 0u, true);              /* started again: 3 not started */
    write_refused(5u);
    es_txport_sent(0u, 0u, f.body_id);
    write_refused(5u);
    f = ready(0u, 0u);
    es_txport_flight(0u, 0u, true);              /* 2 in flight */
    write_ok(1u, 5u);                            /* the body of 1 still taken by A */
    write_refused(6u);
    es_txport_sent(0u, 0u, f.body_id);
    for (i = 3u; i <= 5u; i++) {
        f = consume(0u, 0u);
        TEST_ASSERT_EQUAL_UINT32(i, len_of(&f));
    }
    TEST_ASSERT_TRUE(none(0u, 0u));
}

/* LLR-TX-037: a fragmented message: its first fragment not taken: not started again; once a
 * fragment left it stays started, also while the next one waits, is in flight and after it was not
 * taken (each time room for one message, told from 3 not started by an accepted write); every
 * fragment once, in order. */
static void test_queuing_fragments_started(void)
{
    es_txport_frame_t f;
    uint32_t stop;
    uint32_t i;

    for (stop = 0u; stop < 4u; stop++) {
        start_up();
        write_ok(1u, 60u);                       /* 2 frames */
        write_ok(1u, 2u);
        write_ok(1u, 3u);
        es_txport_flight(0u, 0u, true);
        es_txport_flight(0u, 0u, false);         /* fragment 0 not taken */
        write_refused(4u);
        f = consume(0u, 0u);                     /* fragment 0 left */
        TEST_ASSERT_EQUAL_HEX16(0x2000u, es_be_u16(&body_of(&f)[6]));
        if (stop >= 1u) {
            es_txport_flight(0u, 0u, true);      /* fragment 1 in flight */
        }
        if (stop >= 2u) {
            es_txport_flight(0u, 0u, false);     /* not taken */
        }
        if (stop >= 3u) {
            es_txport_flight(0u, 0u, true);      /* in flight again */
        }
        write_ok(1u, 4u);
        write_refused(5u);
        f = consume(0u, 0u);
        TEST_ASSERT_EQUAL_HEX16(7u, es_be_u16(&body_of(&f)[6]));
        write_refused(5u);
        for (i = 2u; i <= 4u; i++) {
            f = consume(0u, 0u);
            TEST_ASSERT_EQUAL_UINT32(i, len_of(&f));
        }
        TEST_ASSERT_TRUE(none(0u, 0u));
    }
}

/* LLR-TX-037: a flight report without effect: out of range, nothing ready, a sampling port at the
 * head (its place and its next write unchanged). */
static void test_flight_no_effect(void)
{
    es_txport_frame_t f;

    write_ok(1u, 1u);
    write_ok(1u, 2u);
    write_ok(1u, 3u);
    es_txport_flight(FAKE_CFG_VLS, 0u, true);
    es_txport_flight(0u, 4u, true);
    es_txport_flight(0u, 1u, true);              /* nothing ready there */
    write_refused(4u);
    start_up();
    write_ok(0u, 11u);                           /* sampling at the head */
    write_ok(1u, 1u);
    write_ok(1u, 2u);
    write_ok(1u, 3u);
    es_txport_flight(0u, 0u, true);
    write_refused(4u);
    es_txport_flight(0u, 0u, false);
    write_ok(0u, 12u);
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(12u, len_of(&f));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(1u, len_of(&f));
}

/* LLR-TX-030, LLR-TX-031: the order ring of a sub-VL full: queue_depth + 1 (4) queuing messages and
 * a sampling message, from every position of the ring (5 elements), so each fill but the first
 * crosses its wrap; write order kept. */
static void test_order_ring_full(void)
{
    static const uint32_t want[5] = { 1u, 2u, 3u, 4u, 11u };
    uint32_t start;
    uint32_t i;

    for (start = 0u; start <= 6u; start++) {
        start_up();
        for (i = 0u; i < start; i++) {
            write_ok(1u, 9u);
            (void)consume(0u, 0u);
        }
        write_ok(1u, 1u);
        write_ok(1u, 2u);
        write_ok(1u, 3u);
        es_txport_flight(0u, 0u, true);
        write_ok(1u, 4u);
        write_ok(0u, 11u);                       /* another port: a ring too short shows */
        for (i = 0u; i < 5u; i++) {
            es_txport_frame_t f = consume(0u, 0u);

            TEST_ASSERT_EQUAL_UINT32(want[i], len_of(&f));
        }
        TEST_ASSERT_TRUE(none(0u, 0u));
    }
}

/* A table of 9 queuing ports on VLs of lmax 64 (F 24), each port the only one of its sub-VL: ports
 * 0, 4, 8 on VL0, the others two per VL; port i of queue_depth depth[i], max_msg max_msg[i] and
 * frames[i] = frames(max_msg). Init and fill of every port with queue_depth + 1 messages of max_msg
 * bytes, then every frame read back in order. bodies: the bodies of the table. */
static void fill_table(const uint16_t *depth, const uint16_t *max_msg, const uint32_t *frames,
                       uint32_t bodies)
{
    const netif_tx_vl_need_t *n;
    uint32_t count = 0u;
    uint32_t need = 0u;
    uint32_t elements = 0u;
    uint32_t id = 0u;
    uint32_t i;

    fake_config_reset();
    fake_cfg_global.vl_count = 4u;
    fake_cfg_global.port_count = 9u;
    for (i = 0u; i < 4u; i++) {
        set_vl(i, (uint16_t)(0x50u + i), (uint8_t)ES_CFG_DIR_TX, 3u, 64u, 4u);
    }
    for (i = 0u; i < 9u; i++) {
        set_tx_port(i, "Q", (uint8_t)ES_CFG_MODE_QUEUING, (uint16_t)(i % 4u), (uint8_t)(i / 4u),
                    max_msg[i], depth[i]);
        elements += depth[i] + 1u;
    }
    start_up();
    n = es_txport_needs(&count);
    TEST_ASSERT_EQUAL_UINT32(4u, count);
    for (i = 0u; i < count; i++) {
        need += n[i].bodies;
    }
    TEST_ASSERT_EQUAL_UINT32(bodies, need);
    TEST_ASSERT_EQUAL_UINT32(bodies, fake_storage.body_cap);
    TEST_ASSERT_EQUAL_UINT32(elements, fake_storage.msg_cap);
    for (i = 0u; i < 9u; i++) {
        uint32_t k;

        for (k = 0u; k < depth[i]; k++) {
            write_ok(i, max_msg[i]);
        }
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, es_txport_write(i, msg, 1u));
        es_txport_flight(i % 4u, i / 4u, true);
        write_ok(i, max_msg[i]);
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, es_txport_write(i, msg, 1u));
    }
    for (i = 0u; i < 9u; i++) {
        uint32_t k;

        for (k = 0u; k < ((depth[i] + 1u) * frames[i]); k++) {
            es_txport_frame_t f = consume(i % 4u, i / 4u);

            TEST_ASSERT_EQUAL_UINT32(id + (k / frames[i]), ip_id_of(&f));
            TEST_ASSERT_EQUAL_UINT32((k % frames[i]) * 3u, es_be_u16(&body_of(&f)[6]) & 0x1FFFu);
        }
        id += depth[i] + 1u;
        TEST_ASSERT_TRUE(none(i % 4u, i / 4u));
    }
}

/* LLR-TX-030: two tables of 9 full queuing ports in a storage of exactly the elements the table
 * check counts (one per message held and one per body; AddressSanitizer stops an access beyond):
 * one whose three ports of queue_depth 1 have messages of 342 and 151 frames, the extra message
 * doubling the port, beside six ports of depth 8 with messages of one byte, and one with every port
 * of depth 8 and 12 frames. */
static void test_storage_exact(void)
{
    static const uint16_t depth_b[9] = { 1u, 1u, 1u, 8u, 8u, 8u, 8u, 8u, 8u };
    static const uint16_t msg_b[9] = { 8177u, 8177u, 3593u, 1u, 1u, 1u, 1u, 1u, 1u };
    static const uint32_t frames_b[9] = { 342u, 342u, 151u, 1u, 1u, 1u, 1u, 1u, 1u };
    static const uint16_t depth_o[9] = { 8u, 8u, 8u, 8u, 8u, 8u, 8u, 8u, 8u };
    static const uint16_t msg_o[9] = { 277u, 277u, 277u, 277u, 277u, 277u, 277u, 277u, 277u };
    static const uint32_t frames_o[9] = { 12u, 12u, 12u, 12u, 12u, 12u, 12u, 12u, 12u };

    fill_table(depth_b, msg_b, frames_b, 1742u);
    fill_table(depth_o, msg_o, frames_o, 9u * ((9u * 12u) + 2u));
}

/* The first n bytes at p have the value v. */
static bool all_bytes(const volatile void *p, size_t n, uint8_t v)
{
    const volatile uint8_t *b = p;
    size_t i;

    for (i = 0u; i < n; i++) {
        if (b[i] != v) {
            return false;
        }
    }
    return true;
}

#define UNTOUCHED(a, first, cap) \
    all_bytes(&(a)[first], ((size_t)(cap) - (first)) * sizeof (a)[0], (uint8_t)FAKE_STORAGE_FILL)

/* Messages of 1 to 3 bytes through port 1 (VL0 sub-VL 0), in order, and one through port 0. */
static void use_ports_0_1(void)
{
    es_txport_frame_t f;
    uint32_t i;

    TEST_ASSERT_TRUE(none(0u, 0u));
    for (i = 1u; i <= 3u; i++) {
        write_ok(1u, i);
    }
    write_ok(0u, 10u);
    for (i = 1u; i <= 3u; i++) {
        f = consume(0u, 0u);
        TEST_ASSERT_EQUAL_UINT32(1u, port_of_vl0_body(f.frame.body));
        TEST_ASSERT_EQUAL_UINT32(i - 1u, ip_id_of(&f));
    }
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(0u, port_of_vl0_body(f.frame.body));
    TEST_ASSERT_TRUE(none(0u, 0u));
    for (i = 1u; i <= 3u; i++) {
        write_ok(1u, i);                         /* left over for the next start-up */
    }
    es_txport_flight(0u, 0u, true);
    write_ok(0u, 10u);
    es_txport_take(NETIF_A, ready(0u, 0u).body_id);
}

/* LLR-TX-031, LLR-TX-032, LLR-TX-037: start-ups with different tables in one storage, its arrays as
 * the start-up before left them: a small table (VL0, ports 0 and 1) writes only the elements below
 * its counts; the whole table after it; the small one again; the whole one again. Nothing of an
 * earlier run shows. */
static void test_start_up_again(void)
{
    const es_storage_t *s = &fake_storage;
    uint32_t run;

    for (run = 0u; run < 4u; run++) {
        const bool small = ((run % 2u) == 0u);

        if (run == 0u) {
            storage_fit();                       /* the size of the whole table, never written */
        }
        fake_cfg_global.vl_count = small ? 1u : 4u;
        fake_cfg_global.port_count = small ? 2u : 9u;
        es_txport_init();
        TEST_ASSERT_EQUAL_UINT32(small ? ES_TXPORT_NONE : 1u, es_txport_layout_vl(2u));
        TEST_ASSERT_EQUAL_UINT32(small ? 22u : 34u, es_txport_needs(NULL)[0].bodies);
        TEST_ASSERT_TRUE(none(0u, 1u));
        TEST_ASSERT_TRUE(none(2u, 0u));
        use_ports_0_1();
        if (run == 0u) {
            TEST_ASSERT_TRUE(UNTOUCHED(s->layout_vl, 1u, s->vl_cap));
            TEST_ASSERT_TRUE(UNTOUCHED(s->needs, 1u, s->vl_cap));
            TEST_ASSERT_TRUE(UNTOUCHED(s->body_id0, 1u, s->vl_cap));
            TEST_ASSERT_TRUE(UNTOUCHED(s->tx_sub, 4u, 4u * s->vl_cap));
            TEST_ASSERT_TRUE(UNTOUCHED(s->tx_port, 2u, s->port_cap));
            TEST_ASSERT_TRUE(UNTOUCHED(s->order_ring, 5u, s->msg_cap));
            TEST_ASSERT_TRUE(UNTOUCHED(s->place_ring, 1u, s->port_cap));
            TEST_ASSERT_TRUE(UNTOUCHED(s->use_ring, 18u, s->body_cap));
        }
        if (small) {
            TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_BAD_PORT, es_txport_write(2u, msg, 1u));
        } else {
            write_ok(2u, 10u);
            write_ok(4u, 3000u);
            TEST_ASSERT_EQUAL_UINT32(45u, ready(2u, 0u).frame.body_len);
        }
    }
}

/* ------------------------------------------------------------------ body reuse */

/* LLR-TX-032, LLR-TX-034: the body each sampling write picks, compared with the published body
 * and the bodies networks A and B hold; with the published one and two taken, the fourth body. */
static void test_reuse_sampling(void)
{
    es_txport_frame_t s1;
    es_txport_frame_t s2;
    es_txport_frame_t s3;
    es_txport_frame_t s4;
    es_txport_frame_t s5;

    write_ok(0u, 1u);
    s1 = ready(0u, 0u);
    es_txport_take(NETIF_A, s1.body_id);
    es_txport_take(NETIF_B, s1.body_id);
    es_txport_sent(0u, 0u, s1.body_id);
    write_ok(0u, 2u);
    s2 = ready(0u, 0u);
    TEST_ASSERT_TRUE(s2.frame.body != s1.frame.body);
    es_txport_take(NETIF_A, s2.body_id);         /* B still holds S1 */
    es_txport_sent(0u, 0u, s2.body_id);
    write_ok(0u, 3u);
    s3 = ready(0u, 0u);
    TEST_ASSERT_TRUE((s3.frame.body != s1.frame.body) && (s3.frame.body != s2.frame.body));
    write_ok(0u, 4u);                            /* replaces S3, not sent */
    s4 = ready(0u, 0u);
    TEST_ASSERT_TRUE((s4.frame.body != s1.frame.body) && (s4.frame.body != s2.frame.body)
                     && (s4.frame.body != s3.frame.body));
    write_ok(0u, 5u);                            /* replaces S4: S3's body is free again */
    s5 = ready(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(s3.frame.body, s5.frame.body);
    TEST_ASSERT_EQUAL_UINT32(5u + 8u, es_be_u16(&body_of(&s5)[24]));
    es_txport_release(NETIF_B);
    es_txport_sent(0u, 0u, s5.body_id);
    write_ok(0u, 6u);
    TEST_ASSERT_EQUAL_UINT32(s1.frame.body, ready(0u, 0u).frame.body);
}

/* Expected data of message number n (1-based) of the queuing test: its length and first byte. */
static uint32_t qlen(uint32_t n)
{
    static const uint32_t lens[5] = { 200u, 53u, 120u, 1u, 160u };   /* 4, 1, 3, 1, 3 frames */

    return lens[n % 5u];
}

/* LLR-TX-032, LLR-TX-037: queuing port 1 (18 bodies, depth 3, up to 4 frames): writes and frames
 * sent interleaved while network A holds one body for a long time and B another; every write finds
 * its bodies, never writes a queued or taken body (every frame read back as written, the taken
 * bodies unchanged while taken). */
static void test_reuse_queuing(void)
{
    uint8_t held_a[81];
    uint8_t held_b[81];
    es_txport_frame_t ha;
    es_txport_frame_t hb;
    uint32_t written = 0u;
    uint32_t sent_msgs = 0u;
    uint32_t frame_k = 0u;
    uint32_t round;
    uint32_t overflows = 0u;
    bool a_held = false;
    bool b_held = false;

    for (round = 0u; round < 150u; round++) {
        uint32_t n = written + 1u;
        uint32_t m = qlen(n);
        int32_t rc;

        msg[0] = (uint8_t)n;
        rc = es_txport_write(1u, msg, m);
        if (rc == ES_TXPORT_RC_OK) {
            written++;
        } else {
            TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, rc);
            TEST_ASSERT_EQUAL_UINT32(3u, written - sent_msgs - ((frame_k != 0u) ? 1u : 0u));
            overflows++;
        }
        if (a_held) {
            TEST_ASSERT_EQUAL_MEMORY(held_a, fake_pool[0][ha.frame.body], 81u);
        }
        if (b_held) {
            TEST_ASSERT_EQUAL_MEMORY(held_b, fake_pool[0][hb.frame.body], 81u);
        }
        if ((round % 3u) != 1u) {
            es_txport_frame_t f = ready(0u, 0u);
            uint32_t n_sent = sent_msgs + 1u;
            uint8_t *b = body_of(&f);

            TEST_ASSERT_EQUAL_UINT32(n_sent - 1u, ip_id_of(&f));
            if (frame_k == 0u) {
                TEST_ASSERT_EQUAL_HEX8((uint8_t)n_sent, b[28]);
            }
            if ((round == 2u) || (round == 40u) || (round == 120u)) {
                es_txport_take(NETIF_A, f.body_id);   /* A holds it for long */
                ha = f;
                memcpy(held_a, b, 81u);
                a_held = true;
            }
            if ((round % 7u) == 0u) {
                es_txport_take(NETIF_B, f.body_id);   /* B holds it until the next take */
                hb = f;
                memcpy(held_b, b, 81u);
                b_held = true;
            }
            frame_k++;
            if ((es_be_u16(&b[6]) & 0x2000u) == 0u) {
                sent_msgs++;
                frame_k = 0u;
            }
            es_txport_flight(0u, 0u, true);
            es_txport_sent(0u, 0u, f.body_id);
        }
        if ((round == 30u) || (round == 100u)) {
            es_txport_release(NETIF_A);
            a_held = false;
        }
    }
    TEST_ASSERT_TRUE(written > 40u);
    TEST_ASSERT_TRUE(overflows > 0u);
}

/* A frame marked sent whose body a network keeps: no certain result. */
typedef struct {
    es_txport_frame_t f;
    uint8_t bytes[81];                   /* the body piece at the start */
} kept_t;

/* The ready frame of VL0 sub-VL 0 started on net, no certain result: marked sent, its body not
 * released. */
static void finish_kept(netif_id_t net, kept_t *k)
{
    k->f = ready(0u, 0u);
    memcpy(k->bytes, body_of(&k->f), sizeof k->bytes);
    es_txport_take(net, k->f.body_id);
    es_txport_flight(0u, 0u, true);
    es_txport_sent(0u, 0u, k->f.body_id);
}

static void kept_same(const kept_t *k)
{
    TEST_ASSERT_EQUAL_MEMORY(k->bytes, body_of(&k->f), sizeof k->bytes);
}

/* A write of len bytes to sampling port 0, its first data byte pl; the new message is the ready
 * frame. Returns its body. */
static uint32_t write_pl(uint32_t len, uint8_t pl)
{
    es_txport_frame_t f;

    msg[0] = pl;
    write_ok(0u, len);
    f = ready(0u, 0u);
    TEST_ASSERT_EQUAL_HEX8(pl, body_of(&f)[28]);
    return f.frame.body;
}

/* LLR-TX-032, LLR-TX-034, LLR-TX-035, HLR-TX-043: sampling port; the body of a frame marked sent
 * without a certain result stays taken by A, or the bodies of two such frames by A and B: 40
 * writes, every third one sent, are all accepted and change no byte of them; after its release each
 * body is used again, the other one still not. */
static void test_uncertain_bodies_sampling(void)
{
    uint32_t c;

    for (c = 0u; c < 2u; c++) {
        const bool both = (c != 0u);
        kept_t a;
        kept_t b;
        bool used_a = false;
        bool used_b = false;
        uint32_t i;

        start_up();
        (void)write_pl(10u, 0x41u);
        finish_kept(NETIF_A, &a);
        TEST_ASSERT_TRUE(none(0u, 0u));
        (void)write_pl(10u, 0x42u);
        b = a;
        if (both) {
            finish_kept(NETIF_B, &b);
            TEST_ASSERT_TRUE(b.f.body_id != a.f.body_id);
        }
        for (i = 0u; i < 40u; i++) {
            const uint32_t body = write_pl(1u + (i % 10u), (uint8_t)(0x80u + i));

            TEST_ASSERT_TRUE((body != a.f.frame.body) && (body != b.f.frame.body));
            kept_same(&a);
            kept_same(&b);
            if ((i % 3u) == 1u) {
                (void)consume(0u, 0u);
            }
        }
        es_txport_release(NETIF_A);
        for (i = 0u; i < 4u; i++) {
            const uint32_t body = write_pl(10u, (uint8_t)(0xC0u + i));

            used_a = used_a || (body == a.f.frame.body);
            if (both) {
                kept_same(&b);
            }
        }
        TEST_ASSERT_TRUE(used_a);
        es_txport_release(NETIF_B);
        for (i = 0u; i < 4u; i++) {
            used_b = used_b || (write_pl(10u, (uint8_t)(0xD0u + i)) == b.f.frame.body);
        }
        TEST_ASSERT_TRUE(used_b);
    }
}

/* Byte j of message n of test_uncertain_bodies_queuing(). */
static uint8_t full_byte(uint32_t n, uint32_t j)
{
    return (uint8_t)((n * 31u) + (j * 3u) + 5u);
}

/* Message n of 200 bytes (4 frames of F 56) to port 1, accepted. */
static void full_write(uint32_t n)
{
    uint32_t j;

    for (j = 0u; j < 200u; j++) {
        msg[j] = full_byte(n, j);
    }
    write_ok(1u, 200u);
}

/* f is fragment k of message n with all its bytes. */
static void full_frame(const es_txport_frame_t *f, uint32_t n, uint32_t k)
{
    const uint8_t *b = body_of(f);
    const uint32_t pos = (k == 0u) ? 28u : 20u;
    const uint32_t off = (k == 0u) ? 0u : ((k * 56u) - 8u);
    const uint32_t count = (k == 0u) ? 48u : ((k == 3u) ? 40u : 56u);
    uint32_t j;

    TEST_ASSERT_EQUAL_UINT32(n, ip_id_of(f));
    TEST_ASSERT_EQUAL_HEX16((k * 7u) | ((k < 3u) ? 0x2000u : 0u), es_be_u16(&b[6]));
    for (j = 0u; j < count; j++) {
        TEST_ASSERT_EQUAL_HEX8(full_byte(n, off + j), b[pos + j]);
    }
}

/* Round of the port at its limit: message n started, message n + 3 written behind it (with the two
 * bodies kept all 18 bodies are in use), the next write refused; message n sent. Returns whether
 * one of its frames had the body body. */
static bool full_round(uint32_t n, uint32_t body)
{
    bool used = false;
    uint32_t k;

    es_txport_flight(0u, 0u, true);
    full_write(n + 3u);
    write_refused(1u);
    for (k = 0u; k < 4u; k++) {
        es_txport_frame_t f = ready(0u, 0u);

        full_frame(&f, n, k);
        used = used || (f.frame.body == body);
        (void)consume(0u, 0u);
    }
    return used;
}

/* LLR-TX-032, LLR-TX-030, LLR-TX-037, HLR-TX-043: queuing port 1 (depth 3, 18 bodies): A keeps the
 * body of fragment fa of message 0, B that of fragment fb of message 1, both messages finished; 12
 * rounds with queue_depth + 1 messages of the largest size, so no body is free and the use ring
 * goes round twice: every write accepted as without them, no byte of the two bodies changed, every
 * frame read back as written; after its release each body is used again within a turn of the ring,
 * the other one still not. */
static void test_uncertain_bodies_queuing(void)
{
    uint32_t c;

    for (c = 0u; c < 16u; c++) {
        const uint32_t fa = c % 4u;
        const uint32_t fb = c / 4u;
        bool used = false;
        kept_t a;
        kept_t b;
        uint32_t n;

        start_up();
        full_write(0u);
        full_write(1u);
        full_write(2u);
        for (n = 0u; n < 8u; n++) {
            es_txport_frame_t f = ready(0u, 0u);

            full_frame(&f, n / 4u, n % 4u);
            if (n == fa) {
                finish_kept(NETIF_A, &a);
            } else if (n == (4u + fb)) {
                finish_kept(NETIF_B, &b);
            } else {
                (void)consume(0u, 0u);
            }
        }
        full_write(3u);
        full_write(4u);
        for (n = 2u; n < 14u; n++) {
            TEST_ASSERT_FALSE(full_round(n, a.f.frame.body));
            kept_same(&a);
            kept_same(&b);
        }
        es_txport_release(NETIF_A);
        for (n = 14u; n < 22u; n++) {
            used = full_round(n, a.f.frame.body) || used;
            kept_same(&b);
        }
        TEST_ASSERT_TRUE(used);
        es_txport_release(NETIF_B);
        used = false;
        for (n = 22u; n < 30u; n++) {
            used = full_round(n, b.f.frame.body) || used;
        }
        TEST_ASSERT_TRUE(used);
    }
}

/* LLR-TX-032: take and release of a network not below NETIF_COUNT have no effect. */
static void test_take_bad_net(void)
{
    es_txport_frame_t f;

    write_ok(0u, 1u);
    f = consume(0u, 0u);
    es_txport_take(NETIF_COUNT, f.body_id);
    es_txport_release(NETIF_COUNT);
    write_ok(0u, 2u);
    write_ok(0u, 3u);
    write_ok(0u, 4u);
    TEST_ASSERT_TRUE(ready(0u, 0u).frame.body < 4u);
}

/* LLR-TX-037, LLR-TX-030: overflow at queue_depth (3) messages not started, beside a message partly
 * sent: nothing written, no identification used; its last frame sent gives no room, the start of
 * the next message does. Both networks holding a body of the port at the same time do not refuse a
 * write, with queue_depth + 1 messages of the largest size held (18 bodies: 4 free). */
static void test_queuing_overflow(void)
{
    uint8_t snap[18][81];
    es_txport_frame_t f;
    uint32_t i;

    write_ok(1u, 200u);                          /* id 0, 4 frames */
    f = consume(0u, 0u);
    es_txport_take(NETIF_A, f.body_id);
    f = consume(0u, 0u);
    es_txport_take(NETIF_B, f.body_id);
    write_ok(1u, 200u);                          /* id 1 */
    write_ok(1u, 200u);                          /* id 2 */
    write_ok(1u, 200u);                          /* id 3: 2 + 12 bodies used, 2 taken */
    for (i = 0u; i < 18u; i++) {
        memcpy(snap[i], fake_pool[0][4u + i], 81u);
    }
    write_refused(1u);
    for (i = 0u; i < 18u; i++) {
        TEST_ASSERT_EQUAL_MEMORY(snap[i], fake_pool[0][4u + i], 81u);
    }
    (void)consume(0u, 0u);
    (void)consume(0u, 0u);                       /* last frame of message 0 */
    write_refused(1u);
    es_txport_flight(0u, 0u, true);              /* message 1 started */
    write_ok(1u, 200u);                          /* id 4: 4 free bodies (18 - 12 - 2) */
    write_refused(1u);
    for (i = 0u; i < 16u; i++) {
        f = consume(0u, 0u);
        TEST_ASSERT_EQUAL_UINT32(1u + (i / 4u), ip_id_of(&f));
    }
    TEST_ASSERT_TRUE(none(0u, 0u));
}

/* ------------------------------------------------------------------ publication and handoff */

static bool hook_saw_frame;
static es_txport_frame_t hook_frame;

static void hook_ready_vl0_sub0(void)
{
    hook_saw_frame = es_txport_ready(0u, 0u, &hook_frame);
}

static void hook_consume_vl0_sub0(void)
{
    hook_saw_frame = es_txport_ready(0u, 0u, &hook_frame);
    es_txport_flight(0u, 0u, true);
    es_txport_sent(0u, 0u, hook_frame.body_id);
}

/* LLR-TX-033: a hook in the fake barrier looks for the new message (sampling, and a queuing
 * message of several frames): the barrier call count per write, not ready at the barrier, ready
 * right after the write. */
static void test_publication(void)
{
    es_txport_frame_t f;

    fake_barrier_hook = hook_ready_vl0_sub0;
    write_ok(0u, 10u);
    TEST_ASSERT_FALSE(hook_saw_frame);
    TEST_ASSERT_EQUAL_UINT32(1u, fake_barrier_calls);
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(18u, es_be_u16(&body_of(&f)[24]));
    fake_barrier_hook = hook_ready_vl0_sub0;
    write_ok(1u, 200u);
    TEST_ASSERT_FALSE(hook_saw_frame);
    TEST_ASSERT_EQUAL_UINT32(2u, fake_barrier_calls);
    f = ready(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(208u, es_be_u16(&body_of(&f)[24]));
}

/* Handoff of a sampling port, L1 between the body write and the publication store:
 * (a) L1 sends the older message there; the new one is ready once afterwards. */
static void test_handoff_onwrite_consumes_old(void)
{
    es_txport_frame_t f;

    write_ok(0u, 1u);                            /* S1, id 0 */
    fake_barrier_hook = hook_consume_vl0_sub0;
    write_ok(0u, 2u);                            /* S2, id 1 */
    TEST_ASSERT_TRUE(hook_saw_frame);
    TEST_ASSERT_EQUAL_UINT32(0u, ip_id_of(&hook_frame));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ip_id_of(&f));
    TEST_ASSERT_TRUE(none(0u, 0u));
}

/* (b) Nothing ready in L1 (previous message already sent): the new message is ready once. */
static void test_handoff_onwrite_nothing_ready(void)
{
    es_txport_frame_t f;

    write_ok(0u, 1u);
    (void)consume(0u, 0u);
    fake_barrier_hook = hook_consume_vl0_sub0;
    write_ok(0u, 2u);
    TEST_ASSERT_FALSE(hook_saw_frame);
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ip_id_of(&f));
    TEST_ASSERT_TRUE(none(0u, 0u));
}

/* The schedule level of the handoff tests on VL0 sub-VL 0, as es_tx does it: at most one frame
 * in flight, on network l1_net, reported by es_txport_flight(); the frames that left, by
 * identification and all their bytes, the number of messages and the fragments of the next one that
 * left. l1_kept[n]: the body network n holds of a frame marked sent: one that left on the other
 * network with its result on n open, or one without a certain result on n (l1_uncertain()). A start
 * goes on a network that keeps no body, A first, and on none when both keep one. No Unity assertion
 * here: the steps also run in the signal handler of single_step. */
#define L1_WIRE_MAX  32u
#define L1_BODIES    26u                 /* bodies of ports 0, 1 and 2 in VL0, from body 0 */

typedef struct {
    bool holds;
    kept_t body;
} l1_kept_t;

static bool l1_flight;
static netif_id_t l1_net;                /* the network of the frame in flight */
static kept_t l1_frame;                  /* the frame in flight */
static l1_kept_t l1_kept[NETIF_COUNT];
static bool l1_bad;                      /* a body changed while taken, or l1_wire full */
static uint32_t l1_wire[L1_WIRE_MAX];
static uint8_t l1_data[L1_WIRE_MAX][81];         /* bytes of the frame, as at its start */
static uint32_t l1_len[L1_WIRE_MAX];             /* its body length */
static uint32_t l1_wire_n;
static uint32_t l1_done;
static uint32_t l1_frag;
static uint32_t l1_run;                  /* runs of l1_reset() */

/* Byte j of message n (below 16) of a run: at each j it differs from message to message, from run
 * to run and from the fill of l1_reset() (bit 7), and in a message from byte to byte. */
static uint8_t l1_byte(uint32_t n, uint32_t j)
{
    return (uint8_t)(((((l1_run & 7u) << 4) | n) + j) & 0x7Fu);
}

/* The bytes of message n of len bytes at msg. */
static void l1_message(uint32_t n, uint32_t len)
{
    uint32_t j;

    for (j = 0u; j < len; j++) {
        msg[j] = l1_byte(n, j);
    }
}

/* Frame w that left carries count bytes from byte off of message n, all of them, at fragment offset
 * frag bytes: IPv4 total length, fragment offset, message bytes, padding 0 up to its end. */
static void l1_expect(uint32_t w, uint32_t n, uint32_t off, uint32_t count, uint32_t frag)
{
    const uint8_t *b = l1_data[w];
    const uint32_t pos = (frag == 0u) ? 28u : 20u;
    uint32_t j;

    TEST_ASSERT_EQUAL_UINT32(pos + count, es_be_u16(&b[2]));
    TEST_ASSERT_EQUAL_UINT32(frag, (es_be_u16(&b[6]) & 0x1FFFu) * 8u);
    TEST_ASSERT_EQUAL_UINT32(((pos + count) < 45u) ? 45u : (pos + count), l1_len[w]);
    for (j = 0u; j < count; j++) {
        TEST_ASSERT_EQUAL_HEX8(l1_byte(n, off + j), b[pos + j]);
    }
    for (j = pos + count; j < l1_len[w]; j++) {
        TEST_ASSERT_EQUAL_HEX8(0u, b[j]);
    }
}

/* The body k unchanged since its start, else l1_bad. */
static void l1_check(const kept_t *k)
{
    if (memcmp(k->bytes, body_of(&k->f), sizeof k->bytes) != 0) {
        l1_bad = true;
    }
}

/* Network net keeps the body of the frame in flight, which it has taken. */
static void l1_keep(netif_id_t net)
{
    l1_kept[net].body = l1_frame;
    l1_kept[net].holds = true;
}

/* Network B has taken the frame in flight on A too, its result there stays open. */
static void l1_b_take(void)
{
    es_txport_take(NETIF_B, l1_frame.f.body_id);
    l1_keep(NETIF_B);
}

/* The late result of net: the body it keeps, unchanged until now, is released. */
static void l1_release(netif_id_t net)
{
    if (l1_kept[net].holds) {
        l1_check(&l1_kept[net].body);
        es_txport_release(net);
        l1_kept[net].holds = false;
    }
}

static void l1_start(void)
{
    const netif_id_t net = l1_kept[NETIF_A].holds ? NETIF_B : NETIF_A;

    if ((!l1_flight) && (!l1_kept[net].holds) && es_txport_ready(0u, 0u, &l1_frame.f)) {
        es_txport_take(net, l1_frame.f.body_id);
        memcpy(l1_frame.bytes, body_of(&l1_frame.f), sizeof l1_frame.bytes);
        es_txport_flight(0u, 0u, true);
        l1_net = net;
        l1_flight = true;
    }
}

/* The frame in flight is sent: recorded, marked sent in its port. */
static void l1_sent(void)
{
    l1_check(&l1_frame);
    if (l1_wire_n >= L1_WIRE_MAX) {
        l1_bad = true;
    } else {
        l1_wire[l1_wire_n] = ip_id_of(&l1_frame.f);
        memcpy(l1_data[l1_wire_n], l1_frame.bytes, sizeof l1_frame.bytes);
        l1_len[l1_wire_n] = l1_frame.f.frame.body_len;
        l1_wire_n++;
    }
    if ((es_be_u16(&l1_frame.bytes[6]) & 0x2000u) == 0u) {
        l1_done++;
        l1_frag = 0u;
    } else {
        l1_frag++;
    }
    es_txport_sent(0u, 0u, l1_frame.f.body_id);
    l1_flight = false;
}

/* The result left or not taken: the body released. */
static void l1_result(bool left)
{
    if (l1_flight) {
        if (left) {
            l1_sent();
        } else {
            l1_check(&l1_frame);
            es_txport_flight(0u, 0u, false);
            l1_flight = false;
        }
        es_txport_release(l1_net);
    }
}

/* No certain result: marked sent, its body stays taken by the network. */
static void l1_uncertain(void)
{
    if (l1_flight) {
        l1_sent();
        l1_keep(l1_net);
    }
}

/* With a body kept by each network that of A is released, so that starts go on. */
static void l1_make_room(void)
{
    if (l1_kept[NETIF_B].holds) {
        l1_release(NETIF_A);
    }
}

/* Every late result still open. */
static void l1_release_all(void)
{
    l1_release(NETIF_A);
    l1_release(NETIF_B);
}

/* What a schedule-level step does with the frame in flight. */
typedef enum {
    L1_OPEN = 0,                         /* nothing */
    L1_LEFT,
    L1_NOT_TAKEN,
    L1_UNCERTAIN                         /* no certain result */
} l1_outcome_t;

typedef struct {
    l1_outcome_t outcome;
    bool starts;                         /* then an entry of VL0: the next start, when allowed */
    bool again;                          /* a second entry: the frame of the first left, a start */
} l1_step_t;

#define L1_STEPS  8u

static const l1_step_t l1_steps[L1_STEPS] = {
    { L1_OPEN, false, false },           /* nothing at all */
    { L1_LEFT, false, false },
    { L1_NOT_TAKEN, false, false },
    { L1_LEFT, true, false },
    { L1_NOT_TAKEN, true, false },
    { L1_LEFT, true, true },
    { L1_UNCERTAIN, false, false },
    { L1_UNCERTAIN, true, false }
};

/* Schedule-level step k of l1_steps[]. */
static void l1_step(uint32_t k)
{
    const l1_step_t *s = &l1_steps[k];

    if (s->outcome == L1_UNCERTAIN) {
        l1_uncertain();
    } else if (s->outcome != L1_OPEN) {
        l1_result(s->outcome == L1_LEFT);
    } else {
        /* none */
    }
    if (s->starts) {
        l1_start();
    }
    if (s->again) {
        l1_result(true);
        l1_start();
    }
}

/* The schedule level before anything was sent; the bodies of ports 0 to 2 filled with a value that
 * differs from run to run: a frame taken before its bytes are written shows no byte of an earlier
 * run that would look right. */
static void l1_reset(void)
{
    uint32_t i;

    l1_run++;
    for (i = 0u; i < L1_BODIES; i++) {
        memset(fake_pool[0][i], (int)(0x80u | (l1_run & 0x7Fu)), sizeof l1_frame.bytes);
    }
    l1_kept[NETIF_A].holds = false;
    l1_kept[NETIF_B].holds = false;
    l1_flight = false;
    l1_bad = false;
    l1_wire_n = 0u;
    l1_done = 0u;
    l1_frag = 0u;
}

static uint32_t l1_at_body;
static uint32_t l1_at_barrier;

static void hook_l1_body(void)
{
    l1_step(l1_at_body);
}

static void hook_l1_barrier(void)
{
    l1_step(l1_at_barrier);
}

#define OW_LEN  53u                      /* message length of port 0 in these tests: its max_msg */

static uint32_t ow_written;              /* messages of port 0 written in the run */

/* The bytes of the next message of port 0, of identification ow_written. */
static void ow_message(void)
{
    l1_message(ow_written, OW_LEN);
    ow_written++;
}

static void ow_write(void)
{
    ow_message();
    write_ok(0u, OW_LEN);
}

/* A sampling write (write) preempted by schedule-level steps: b after the choice of the free body
 * (before its bytes), p between the bytes and the publication store. */
static void write_preempted(void (*write)(void), uint32_t b, uint32_t p)
{
    l1_at_body = b;
    l1_at_barrier = p;
    fake_netif_body_hook = hook_l1_body;
    fake_netif_body_skip = 1u;                   /* the first call is the check of the layout */
    fake_barrier_hook = hook_l1_barrier;
    write();
    TEST_ASSERT_NULL(fake_netif_body_hook);
    TEST_ASSERT_NULL(fake_barrier_hook);
}

#define PORT_STATES  6u

/* Port 0 in start state state, as left by earlier writes: 0 never written, 1 a message waits, 2 its
 * frame in flight, 3 placed again (written while in flight), 4 in flight from there, 5 a first
 * frame finished without a certain result, its body still taken, and the next message in flight.
 * Returns the number of writes. */
static uint32_t l1_state(uint32_t state)
{
    start_up();
    l1_reset();
    ow_written = 0u;
    if (state >= 1u) {
        ow_write();
    }
    if (state >= 2u) {
        l1_start();
    }
    if (state == 5u) {
        l1_uncertain();
        ow_write();
    } else if (state >= 3u) {
        ow_write();
        l1_result(true);
    } else {
        /* none */
    }
    if (state >= 4u) {
        l1_start();
    }
    return ow_written;
}

/* Let the schedule level send what is ready. Then: no body changed while taken, the messages left
 * in write order, none twice, each with all its bytes, the last one (identification last) once,
 * nothing ready after it. */
static void l1_drain(uint32_t last)
{
    uint32_t i;

    l1_make_room();
    for (i = 0u; i < 4u; i++) {
        l1_result(true);
        l1_start();
    }
    l1_release_all();
    TEST_ASSERT_FALSE(l1_bad);
    TEST_ASSERT_FALSE(l1_flight);
    TEST_ASSERT_TRUE(none(0u, 0u));
    TEST_ASSERT_TRUE(l1_wire_n >= 1u);
    for (i = 1u; i < l1_wire_n; i++) {
        TEST_ASSERT_TRUE(l1_wire[i] > l1_wire[i - 1u]);
    }
    TEST_ASSERT_EQUAL_UINT32(last, l1_wire[l1_wire_n - 1u]);
    for (i = 0u; i < l1_wire_n; i++) {
        l1_expect(i, l1_wire[i], 0u, OW_LEN, 0u);
    }
}

/* LLR-TX-031, LLR-TX-035, LLR-TX-032: sampling port, each interleaving of two writes with the
 * schedule level, from each state of the port: every step (start, left, not taken, no certain
 * result, combined) before, in the middle of (two points) and after each write; the result
 * checked by l1_drain(). */
static void test_handoff_onwrite_result(void)
{
    uint32_t c;

    for (c = 0u; c < (PORT_STATES * L1_STEPS * L1_STEPS * L1_STEPS * L1_STEPS * L1_STEPS); c++) {
        uint32_t d = c / PORT_STATES;
        uint32_t writes;
        uint32_t k[5];
        uint32_t i;

        for (i = 0u; i < 5u; i++) {
            k[i] = d % L1_STEPS;
            d = d / L1_STEPS;
        }
        writes = l1_state(c % PORT_STATES) + 2u;
        write_preempted(ow_write, k[0], k[1]);
        l1_step(k[2]);
        write_preempted(ow_write, k[3], k[4]);
        l1_drain(writes - 1u);
    }
}

#define STEP_POINTS_MAX  20000u          /* bound of the instructions stepped: a whole write */

static uint32_t step_point;
static uint32_t step_k;
static bool step_saw_old;                /* at the preemption the newest message was not ready */
static bool step_saw_new;                /* it was ready */
static uint32_t step_newest;

/* The schedule-level run of test_handoff_onwrite_steps(). */
static void hook_step_l1(void)
{
    es_txport_frame_t f;

    if (es_txport_ready(0u, 0u, &f) && (ip_id_of(&f) == step_newest)) {
        step_saw_new = true;
    } else {
        step_saw_old = true;
    }
    l1_step(step_k);
}

static void hook_step_begin(void)
{
    single_step_begin(step_point, hook_step_l1);
}

/* LLR-TX-031, LLR-TX-033, LLR-TX-035: sampling port, one schedule-level run after each machine
 * instruction of a write from the publication barrier to its end (the windows before and after the
 * publication store, between the reads of the handoff and up to the order element), in the second
 * build of the whole write (also inside the choice of the free body and its bytes), from each
 * state of the port, with each step; checked by l1_drain(), then by a further write that must go
 * once (no element or place left over or missing). */
static void test_handoff_onwrite_steps(void)
{
    uint32_t state;

    for (state = 0u; state < PORT_STATES; state++) {
        for (step_k = 1u; step_k < L1_STEPS; step_k++) {
            bool fired = true;

            step_saw_old = false;
            step_saw_new = false;
            for (step_point = 1u; fired && (step_point < STEP_POINTS_MAX); step_point++) {
                int32_t rc;

                step_newest = l1_state(state);
                ow_message();
                if (TXPORT_STEPS_BUILD != 0) {
                    hook_step_begin();
                } else {
                    fake_barrier_hook = hook_step_begin;
                }
                rc = es_txport_write(0u, msg, OW_LEN);
                fired = single_step_end();
                TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, rc);
                l1_drain(step_newest);
                ow_write();
                l1_drain(step_newest + 1u);
            }
            TEST_ASSERT_FALSE(fired);            /* the whole write was covered */
            TEST_ASSERT_TRUE(step_saw_old);      /* points on both sides of the publication */
            TEST_ASSERT_TRUE(step_saw_new);
        }
    }
}

/* (c) Queuing port: L1 sends a frame of an older message during the write of a newer one; the
 * newer message's frames follow the older ones. */
static void test_handoff_queuing(void)
{
    es_txport_frame_t f;

    write_ok(1u, 100u);                          /* 2 frames, id 0 */
    fake_barrier_hook = hook_consume_vl0_sub0;
    write_ok(1u, 100u);                          /* id 1 */
    TEST_ASSERT_TRUE(hook_saw_frame);
    TEST_ASSERT_EQUAL_UINT32(0u, ip_id_of(&hook_frame));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(0u, ip_id_of(&f));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ip_id_of(&f));
    f = consume(0u, 0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ip_id_of(&f));
    TEST_ASSERT_TRUE(none(0u, 0u));
}

/* ---- queuing port: the schedule level inside a write ---- */

#define Q_STATES    8u
#define Q_B_HOLDS   7u                   /* the state with a body held by network B */
#define Q_B_SENT    4u                   /* messages sent before in that state */
#define Q_MSGS_MAX  16u
#define Q_MAX_MSG   54u                  /* max_msg of port 1 in these tests: 2 frames of F 56 */
#define Q_FRAG0     48u                  /* its bytes in frame 0: F less the UDP header */
#define Q_STEPS     (2u * L1_STEPS)      /* steps of q_l1_step() */

static uint32_t q_depth;                 /* queue_depth of port 1, the only port written */
static uint32_t q_base;                  /* start value of the counts */
static uint32_t q_written;               /* messages accepted */
static uint32_t q_frames[Q_MSGS_MAX];    /* their frames */

/* Port 1 empty with queue_depth depth, every count of it and of its sub-VL at base. */
static void q_begin(uint32_t depth, uint32_t base)
{
    q_depth = depth;
    q_base = base;
    q_written = 0u;
    fake_cfg_port[1].queue_depth = (uint16_t)depth;
    fake_cfg_port[1].max_msg = (uint16_t)Q_MAX_MSG;
    start_up();
    fake_storage.tx_port[1].appended = base;
    fake_storage.tx_port[1].consumed = base;
    fake_storage.tx_port[1].begun = base;
    fake_storage.tx_port[1].wframes = base;
    fake_storage.tx_port[1].rframes = base;
    fake_storage.tx_sub[0].twc = base;
    fake_storage.tx_sub[0].trc = base;
    l1_reset();
}

/* The bytes of the next message (of one byte, or of Q_MAX_MSG in two frames). */
static void q_message(void)
{
    l1_message(q_written, Q_MAX_MSG);
}

/* The message at the head is started: its frame in flight, or a fragment of it left. */
static bool q_started(void)
{
    return l1_flight || (l1_frag != 0u);
}

/* Messages of q_written not yet started (below 0: the message being written was started). */
static int32_t q_waiting(void)
{
    return (int32_t)(q_written - l1_done) - (q_started() ? 1 : 0);
}

/* The invariant of the counts against the model, at a point where the schedule level may run:
 * begun - consumed 1 exactly while the head is started, else 0; at most queue_depth + 1 messages
 * published and not sent. */
static bool q_counts_ok(void)
{
    const es_txport_port_t *p = &fake_storage.tx_port[1];
    const es_txport_sub_t *s = &fake_storage.tx_sub[0];
    const uint32_t begun = p->begun - p->consumed;

    return (begun == (q_started() ? 1u : 0u)) && ((p->consumed - q_base) == l1_done) &&
           ((s->twc - s->trc) <= (q_depth + 1u));
}

/* A write of len bytes (frames frames) outside a schedule-level run: accepted exactly when fewer
 * than queue_depth messages are not started. */
static void q_write(uint32_t len, uint32_t frames)
{
    const bool room = q_waiting() < (int32_t)q_depth;

    q_message();
    TEST_ASSERT_EQUAL_INT32(room ? ES_TXPORT_RC_OK : ES_TXPORT_RC_OVERFLOW,
                            es_txport_write(1u, msg, len));
    if (room) {
        TEST_ASSERT_TRUE(q_written < Q_MSGS_MAX);
        q_frames[q_written] = frames;
        q_written++;
    }
    TEST_ASSERT_TRUE(q_counts_ok());
}

/* Let the schedule level send what is ready: every frame of every accepted message left once, in
 * write order and with all bytes of its message, no body changed while taken (the one B still holds
 * included), nothing left over. */
static void q_drain(void)
{
    uint32_t w = 0u;
    uint32_t i;

    l1_make_room();
    for (i = 0u; i < L1_WIRE_MAX; i++) {
        l1_result(true);
        l1_start();
    }
    l1_release_all();
    TEST_ASSERT_FALSE(l1_bad);
    TEST_ASSERT_FALSE(l1_flight);
    TEST_ASSERT_TRUE(none(0u, 0u));
    TEST_ASSERT_EQUAL_UINT32(q_written, l1_done);
    for (i = 0u; i < q_written; i++) {
        uint32_t k;

        for (k = 0u; k < q_frames[i]; k++) {
            TEST_ASSERT_TRUE(w < l1_wire_n);
            TEST_ASSERT_EQUAL_UINT32(i, l1_wire[w]);
            if (q_frames[i] == 1u) {
                l1_expect(w, i, 0u, 1u, 0u);
            } else if (k == 0u) {
                l1_expect(w, i, 0u, Q_FRAG0, 0u);
            } else {
                l1_expect(w, i, Q_FRAG0, Q_MAX_MSG - Q_FRAG0, Q_FRAG0 + 8u);
            }
            w++;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(l1_wire_n, w);
    TEST_ASSERT_TRUE(q_counts_ok());
}

/* Q_B_SENT messages of one frame written and left on A, B still holding the body of the first one:
 * with queue_depth messages of two frames more the use ring (2 x queue_depth + Q_B_SENT bodies) is
 * once around, and the next frame comes to that body. */
static void q_b_holds(void)
{
    uint32_t i;

    for (i = 0u; i < Q_B_SENT; i++) {
        q_write(1u, 1u);
        l1_start();
        if (i == 0u) {
            l1_b_take();
        }
        l1_result(true);
    }
}

/* LLR-TX-037, LLR-TX-031, LLR-TX-032: every sequence of 6 actions (a write of one frame, a write of
 * two, a start, the result left, the result not taken) on a port of queue_depth 1, 2 and 3, the
 * counts starting at 0 and up to 4 below their wrap, from an empty port and after q_b_holds() (the
 * writes go round the body B holds): each write accepted or refused by the messages not started,
 * the invariant after each action, every accepted message sent once in write order. */
static void test_queuing_sequences(void)
{
    uint32_t c;

    for (c = 0u; c < (2u * 3u * 5u * 15625u); c++) {
        const bool b_holds = ((c % 2u) != 0u);
        uint32_t d = c / 30u;
        uint32_t i;

        q_begin(1u + ((c / 2u) % 3u), 0u - ((c / 6u) % 5u) - (b_holds ? Q_B_SENT : 0u));
        if (b_holds) {
            q_b_holds();
        }
        for (i = 0u; i < 6u; i++) {
            switch (d % 5u) {
            case 0u:
                q_write(1u, 1u);
                break;
            case 1u:
                q_write(Q_MAX_MSG, 2u);
                break;
            case 2u:
                l1_start();
                break;
            case 3u:
                l1_result(true);
                break;
            default:
                l1_result(false);
                break;
            }
            TEST_ASSERT_TRUE(q_counts_ok());
            d = d / 5u;
        }
        q_drain();
    }
}

/* Port 1 in start state state: 0 empty; queue_depth messages 1 none started, 2 the first in flight,
 * 4 the first of two fragments, the second one in flight, 6 its first one in flight; queue_depth
 * + 1 messages 3 the first in flight, 5 the first of two fragments, the first one left and the
 * second one waiting; 7 (Q_B_HOLDS) after q_b_holds() queue_depth messages of two fragments, the
 * first one in flight: both networks hold a body, that of B at the write position, and the fewest
 * bodies are free that an accepted write can find. */
static void q_state(uint32_t state, uint32_t depth, uint32_t base)
{
    uint32_t two = 0u;                   /* the messages of two fragments, from the first */
    uint32_t i;

    if (state == Q_B_HOLDS) {
        two = depth;
    } else if (state >= 4u) {
        two = 1u;
    } else {
        /* none */
    }
    q_begin(depth, (state == Q_B_HOLDS) ? (base - Q_B_SENT) : base);
    if (state == Q_B_HOLDS) {
        q_b_holds();
    }
    for (i = 0u; (state != 0u) && (i < depth); i++) {
        q_write((i < two) ? Q_MAX_MSG : 1u, (i < two) ? 2u : 1u);
    }
    if (state >= 2u) {
        l1_start();
    }
    if ((state == 4u) || (state == 5u)) {
        l1_result(true);
    }
    if (state == 4u) {
        l1_start();
    }
    if ((state == 3u) || (state == 5u)) {
        q_write(1u, 1u);
    }
}

/* Schedule-level step k: below L1_STEPS that of l1_step(), from L1_STEPS on the same after the late
 * result of network B. */
static void q_l1_step(uint32_t k)
{
    if (k >= L1_STEPS) {
        l1_release(NETIF_B);
    }
    l1_step(k % L1_STEPS);
}

/* The steps that differ in state state: those with the result of B only where it holds a body. */
static uint32_t q_step_count(uint32_t state)
{
    return (state == Q_B_HOLDS) ? Q_STEPS : L1_STEPS;
}

static bool q_hook_bad;                  /* the invariant failed at a preemption point */
static int32_t q_hook_waiting;           /* messages not started after the schedule-level run */
static bool q_saw_old;                   /* at a preemption the message written was not published */
static bool q_saw_new;                   /* it was published */

/* A schedule-level run inside a write: step k, with the checks of the stepped tests. An empty port
 * presents the message written exactly when it is published. No Unity assertion here (signal
 * handler). */
static void q_preempt(uint32_t k)
{
    const bool published = ((fake_storage.tx_sub[0].twc - q_base) != q_written);

    q_hook_bad = q_hook_bad || (!q_counts_ok());
    if ((l1_done == q_written) && (!l1_flight) && (none(0u, 0u) == published)) {
        q_hook_bad = true;
    }
    q_saw_old = q_saw_old || (!published);
    q_saw_new = q_saw_new || published;
    q_l1_step(k);
    q_hook_bad = q_hook_bad || (!q_counts_ok());
    q_hook_waiting = q_waiting();
}

/* After a preempted write of a message of frames frames with result rc: the message counted when
 * accepted, the bound of the messages held, the next write by the same rule, everything sent. */
static void q_after(int32_t rc, uint32_t frames)
{
    TEST_ASSERT_FALSE(q_hook_bad);
    if (rc == ES_TXPORT_RC_OK) {
        q_frames[q_written] = frames;
        q_written++;
    }
    TEST_ASSERT_TRUE(q_counts_ok());
    TEST_ASSERT_TRUE((q_written - l1_done) <= (q_depth + 1u));
    q_write(1u, 1u);
    q_drain();
}

static uint32_t q_at[3];                 /* steps of the points of q_points() */

static void hook_q_body(void)
{
    q_preempt(q_at[1]);
}

static void hook_q_begin(void)
{
    q_preempt(q_at[0]);
    fake_netif_body_skip = 0u;           /* the next call: the body of the first frame */
    fake_netif_body_hook = hook_q_body;
}

static void hook_q_barrier(void)
{
    q_preempt(q_at[2]);
}

/* One write of len bytes (frames frames) from state, with the steps q_at at three points: before
 * the refusal check, between it and the bytes of the first frame, at the barrier. The result
 * follows the messages not started after the first one. Returns whether the write was accepted. */
static bool q_points(uint32_t state, uint32_t depth, uint32_t len, uint32_t frames)
{
    int32_t rc;
    bool room;

    q_state(state, depth, 0u - depth);
    q_message();
    q_hook_bad = false;
    fake_netif_body_hook = hook_q_begin;
    fake_netif_body_skip = 0u;           /* the first call: the check of the layout */
    fake_barrier_hook = hook_q_barrier;
    q_hook_waiting = 0;
    rc = es_txport_write(1u, msg, len);
    room = (rc == ES_TXPORT_RC_OK);
    TEST_ASSERT_TRUE(room || (rc == ES_TXPORT_RC_OVERFLOW));
    TEST_ASSERT_TRUE(room == (fake_barrier_hook == NULL));
    TEST_ASSERT_TRUE(room == (fake_netif_body_hook == NULL));
    fake_barrier_hook = NULL;            /* refused: these points were not reached */
    fake_netif_body_hook = NULL;
    if (!room) {
        TEST_ASSERT_TRUE(q_hook_waiting >= (int32_t)depth);
    }
    q_after(rc, frames);
    return room;
}

/* LLR-TX-037, LLR-TX-032, LLR-TX-033: queuing port of queue_depth 1 and 2, from each state,
 * schedule-level steps at three points of one write (q_points()), in every combination, messages of
 * one and two frames: a frame started before the refusal check may be not taken or have no certain
 * result after it, B release its body between two frames. A write is refused only with queue_depth
 * messages not started at its first point; from state 1 the start there gives the room. */
static void test_handoff_queuing_points(void)
{
    uint32_t c;

    for (c = 0u; c < (4u * Q_STATES * Q_STEPS * Q_STEPS * Q_STEPS); c++) {
        const uint32_t depth = 1u + (c % 2u);
        const bool two = (((c / 2u) % 2u) != 0u);
        const uint32_t state = (c / 4u) % Q_STATES;
        const uint32_t steps = q_step_count(state);
        uint32_t d = c / (4u * Q_STATES);
        uint32_t i;

        for (i = 0u; i < 3u; i++) {
            q_at[i] = d % Q_STEPS;
            d = d / Q_STEPS;
        }
        if ((q_at[0] < steps) && (q_at[1] < steps) && (q_at[2] < steps)) {
            const bool room = q_points(state, depth, two ? Q_MAX_MSG : 1u, two ? 2u : 1u);

            if (state == 1u) {
                TEST_ASSERT_TRUE(room == l1_steps[q_at[0]].starts);
            }
        }
    }
}

/* The schedule-level run of q_steps(). */
static void hook_step_queue(void)
{
    q_preempt(step_k);
}

/* One write of len bytes (frames frames) from state, with the step step_k of the schedule level
 * after each machine instruction of the call in turn, from before the refusal check to the
 * return. The result follows the messages not started before or after that step, with one change
 * over the points when the two differ: the one point of admission. Returns the largest number of
 * messages not started seen after a write. */
static int32_t q_steps(uint32_t state, uint32_t depth, uint32_t len, uint32_t frames)
{
    bool fired = true;
    bool admitted_before = false;        /* a point after the admission was seen */
    bool room_before = false;
    int32_t most = 0;

    q_saw_old = false;
    q_saw_new = false;
    for (step_point = 1u; fired && (step_point < STEP_POINTS_MAX); step_point++) {
        int32_t rc;
        bool room_after;
        bool room;

        q_state(state, depth, 0u - (1u + (step_point % (depth + 2u))));
        room_before = q_waiting() < (int32_t)depth;
        q_message();
        q_hook_bad = false;
        single_step_begin(step_point, hook_step_queue);
        rc = es_txport_write(1u, msg, len);
        fired = single_step_end();
        room_after = fired ? (q_hook_waiting < (int32_t)depth) : room_before;
        room = (rc == ES_TXPORT_RC_OK);
        TEST_ASSERT_TRUE(room || (rc == ES_TXPORT_RC_OVERFLOW));
        if (room_before == room_after) {
            TEST_ASSERT_TRUE(room == room_before);
        } else if (room == room_before) {
            admitted_before = true;
        } else {
            TEST_ASSERT_FALSE(admitted_before);
        }
        if (step_point == 1u) {
            TEST_ASSERT_TRUE(room == room_after);        /* before the refusal check */
        }
        if (room && ((q_waiting() + 1) > most)) {
            most = q_waiting() + 1;
        }
        q_after(rc, frames);
    }
    TEST_ASSERT_FALSE(fired);                            /* the whole write was covered */
    TEST_ASSERT_TRUE(q_saw_old);
    TEST_ASSERT_TRUE(q_saw_new == room_before);          /* accepted: also after the publication */
    return most;
}

/* LLR-TX-037, LLR-TX-033, LLR-TX-032, LLR-TX-030: queuing port of queue_depth 1 and 2, from each
 * state, the start, the result left, the result not taken and no certain result after every machine
 * instruction of a write (q_steps()), from state Q_B_HOLDS also the release of the body B holds. In
 * flight at the admission and not taken before the publication: the write is accepted and
 * queue_depth + 1 messages not started are held. With a message of two fragments from states 2 and
 * Q_B_HOLDS, queue_depth 1. */
static void test_handoff_queuing_steps(void)
{
    uint32_t depth;
    uint32_t state;

    for (depth = 1u; depth <= 2u; depth++) {
        for (state = 0u; state < Q_STATES; state++) {
            for (step_k = 1u; step_k < q_step_count(state); step_k++) {
                const int32_t most = q_steps(state, depth, 1u, 1u);

                if ((state == 2u) && (l1_steps[step_k].outcome == L1_NOT_TAKEN) &&
                    (!l1_steps[step_k].starts)) {
                    TEST_ASSERT_EQUAL_INT32((int32_t)depth + 1, most);
                }
            }
        }
    }
    for (step_k = 1u; step_k < L1_STEPS; step_k++) {
        (void)q_steps(2u, 1u, Q_MAX_MSG, 2u);
    }
    for (step_k = 1u; step_k < Q_STEPS; step_k++) {
        (void)q_steps(Q_B_HOLDS, 1u, Q_MAX_MSG, 2u);
    }
}

/* The tests of the first build. */
static void run_all(void)
{
    RUN_TEST(test_before_start_up);              /* first: no start-up before it */
    RUN_TEST(test_needs);
    RUN_TEST(test_needs_frames);
    RUN_TEST(test_layout_vl);
    RUN_TEST(test_needs_no_tx);
    RUN_TEST(test_result_codes);
    RUN_TEST(test_find);
    RUN_TEST(test_find_read_bound);
    RUN_TEST(test_write_check_order);
    RUN_TEST(test_one_frame_bytes);
    RUN_TEST(test_one_frame_largest);
    RUN_TEST(test_unicast_bytes);
    RUN_TEST(test_fragment_bytes);
    RUN_TEST(test_fragment_bound);
    RUN_TEST(test_fragment_lmax64);
    RUN_TEST(test_ip_identification);
    RUN_TEST(test_order_sub_vl);
    RUN_TEST(test_order_sampling_ports);
    RUN_TEST(test_ready_args);
    RUN_TEST(test_write_no_body_piece);
    RUN_TEST(test_ready_no_body_piece);
    RUN_TEST(test_ready_until_sent);
    RUN_TEST(test_onwrite_overwritten_left);
    RUN_TEST(test_onwrite_overwritten_not_taken);
    RUN_TEST(test_onwrite_write_when_placed);
    RUN_TEST(test_onwrite_generation_wrap);
    RUN_TEST(test_onwrite_placed_not_taken);
    RUN_TEST(test_order_placed_ports);
    RUN_TEST(test_queuing_in_flight_counts);
    RUN_TEST(test_queuing_fragments_started);
    RUN_TEST(test_flight_no_effect);
    RUN_TEST(test_order_ring_full);
    RUN_TEST(test_storage_exact);
    RUN_TEST(test_start_up_again);
    RUN_TEST(test_reuse_sampling);
    RUN_TEST(test_reuse_queuing);
    RUN_TEST(test_uncertain_bodies_sampling);
    RUN_TEST(test_uncertain_bodies_queuing);
    RUN_TEST(test_take_bad_net);
    RUN_TEST(test_queuing_overflow);
    RUN_TEST(test_publication);
    RUN_TEST(test_handoff_onwrite_consumes_old);
    RUN_TEST(test_handoff_onwrite_nothing_ready);
    RUN_TEST(test_handoff_onwrite_result);
    RUN_TEST(test_handoff_onwrite_steps);
    RUN_TEST(test_handoff_queuing);
    RUN_TEST(test_queuing_sequences);
    RUN_TEST(test_handoff_queuing_points);
}

int main(void)
{
    UNITY_BEGIN();
    if (TXPORT_STEPS_BUILD != 0) {
        first_test = false;
        RUN_TEST(test_handoff_onwrite_steps);
        RUN_TEST(test_handoff_queuing_steps);
    } else {
        run_all();
    }
    return UNITY_END();
}
