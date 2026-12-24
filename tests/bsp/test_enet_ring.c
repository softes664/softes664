/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: ENET transmit descriptor ring (prepare, cancel, reclaim, release, EIR,
 * re-kick).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "unity.h"
#include "enet_ring.h"

#define RING_N      4u
#define GUARD       0xA5A5u     /* marks descriptor fields the ring must not touch */

/* One guard descriptor after the ring catches writes past the end. */
static volatile enet_ring_bd_t desc[RING_N + 1u];
static const uint32_t bus[RING_N] = { 0x00000000u, 0x4FF00010u, 0x4FF00620u, 0xFFFFFFF0u };
static enet_ring_t ring;

static void fill_guard(void)
{
    uint32_t i;
    for (i = 0u; i < (RING_N + 1u); i++) {
        desc[i].len = GUARD;
        desc[i].status = GUARD;
        desc[i].buf = 0xDEADBEEFu;
        desc[i].err = GUARD;
        desc[i].ctrl = GUARD;
        desc[i].res_0c = 0xDEADBEEFu;
        desc[i].res_10 = GUARD;
        desc[i].bdu = GUARD;
        desc[i].ts = 0xDEADBEEFu;
        desc[i].res_18 = 0xDEADBEEFu;
        desc[i].res_1c = 0xDEADBEEFu;
    }
}

/* Every field of descriptor i other than length, status and buffer address reads 0. */
static void assert_other_fields_zero(uint32_t i)
{
    TEST_ASSERT_EQUAL_HEX16(0u, desc[i].err);
    TEST_ASSERT_EQUAL_HEX16(0u, desc[i].ctrl);
    TEST_ASSERT_EQUAL_HEX32(0u, desc[i].res_0c);
    TEST_ASSERT_EQUAL_HEX16(0u, desc[i].res_10);
    TEST_ASSERT_EQUAL_HEX16(0u, desc[i].bdu);
    TEST_ASSERT_EQUAL_HEX32(0u, desc[i].ts);
    TEST_ASSERT_EQUAL_HEX32(0u, desc[i].res_18);
    TEST_ASSERT_EQUAL_HEX32(0u, desc[i].res_1c);
}

/* What enet.c does after a prepare: set R (MAC owns the descriptor). */
static void publish(uint32_t i)
{
    desc[i].status = (uint16_t)(desc[i].status | ENET_RING_BD_R);
}

static void clear_r(uint32_t i)
{
    desc[i].status = (uint16_t)(desc[i].status & (uint16_t)~ENET_RING_BD_R);
}

/* What the MAC does after transmission: clear R, set BDU. */
static void mac_done(uint32_t i)
{
    clear_r(i);
    desc[i].bdu = ENET_RING_BD_BDU;
}

/* Prepare and publish one frame, return its index. */
static uint32_t submit(uint32_t len)
{
    uint32_t idx = 0xFFFFu;
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, len, &idx));
    publish(idx);
    return idx;
}

void setUp(void)
{
    fill_guard();
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_init(&ring, desc, bus, RING_N));
}

void tearDown(void)
{
}

/* LLR-ENET-030, LLR-ENET-031: enhanced TxBD layout of RM Table 23-37 in the little-endian
 * descriptor format (DBSWP = 1): 32 bytes, length 0, status 2, buffer 4, error field 8, control
 * field 0xA, BDU 0x12, time stamp 0x14, reserved 0xC, 0x10, 0x18, 0x1C; the status bits. */
static void test_enhanced_descriptor_layout(void)
{
    TEST_ASSERT_EQUAL_UINT32(32u, (uint32_t)sizeof(enet_ring_bd_t));
    TEST_ASSERT_EQUAL_UINT32(0x00u, (uint32_t)offsetof(enet_ring_bd_t, len));
    TEST_ASSERT_EQUAL_UINT32(0x02u, (uint32_t)offsetof(enet_ring_bd_t, status));
    TEST_ASSERT_EQUAL_UINT32(0x04u, (uint32_t)offsetof(enet_ring_bd_t, buf));
    TEST_ASSERT_EQUAL_UINT32(0x08u, (uint32_t)offsetof(enet_ring_bd_t, err));
    TEST_ASSERT_EQUAL_UINT32(0x0Au, (uint32_t)offsetof(enet_ring_bd_t, ctrl));
    TEST_ASSERT_EQUAL_UINT32(0x0Cu, (uint32_t)offsetof(enet_ring_bd_t, res_0c));
    TEST_ASSERT_EQUAL_UINT32(0x10u, (uint32_t)offsetof(enet_ring_bd_t, res_10));
    TEST_ASSERT_EQUAL_UINT32(0x12u, (uint32_t)offsetof(enet_ring_bd_t, bdu));
    TEST_ASSERT_EQUAL_UINT32(0x14u, (uint32_t)offsetof(enet_ring_bd_t, ts));
    TEST_ASSERT_EQUAL_UINT32(0x18u, (uint32_t)offsetof(enet_ring_bd_t, res_18));
    TEST_ASSERT_EQUAL_UINT32(0x1Cu, (uint32_t)offsetof(enet_ring_bd_t, res_1c));
    TEST_ASSERT_EQUAL_HEX16(0x8000u, ENET_RING_BD_R);
    TEST_ASSERT_EQUAL_HEX16(0x2000u, ENET_RING_BD_W);
    TEST_ASSERT_EQUAL_HEX16(0x0800u, ENET_RING_BD_L);
    TEST_ASSERT_EQUAL_HEX16(0x0400u, ENET_RING_BD_TC);
    TEST_ASSERT_EQUAL_HEX16(0x8000u, ENET_RING_BD_TXE);     /* error field bit 15 */
    TEST_ASSERT_EQUAL_HEX16(0x8000u, ENET_RING_BD_BDU);     /* BDU halfword bit 15 */
}

/* LLR-ENET-031: length 0, status 0 with W only on the last, own buffer address, every other field
 * and reserved word 0, ring empty; the descriptor after the ring untouched. */
static void test_init_descriptors_and_empty_ring(void)
{
    uint32_t i;
    for (i = 0u; i < RING_N; i++) {
        TEST_ASSERT_EQUAL_HEX16(0u, desc[i].len);
        TEST_ASSERT_EQUAL_HEX16((i == (RING_N - 1u)) ? ENET_RING_BD_W : 0u, desc[i].status);
        TEST_ASSERT_EQUAL_HEX32(bus[i], desc[i].buf);
        assert_other_fields_zero(i);
    }
    TEST_ASSERT_EQUAL_HEX16(GUARD, desc[RING_N].len);
    TEST_ASSERT_EQUAL_HEX16(GUARD, desc[RING_N].status);
    TEST_ASSERT_EQUAL_HEX16(GUARD, desc[RING_N].err);
    TEST_ASSERT_EQUAL_HEX16(GUARD, desc[RING_N].bdu);
    TEST_ASSERT_EQUAL_HEX32(0xDEADBEEFu, desc[RING_N].res_1c);
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_pending(&ring));
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_reclaim(&ring));
}

/* LLR-ENET-031, LLR-ENET-072: enet_ring_bd_clear() writes 0 to every field but length, status and
 * buffer address of the one descriptor, the others untouched. */
static void test_bd_clear_one_descriptor(void)
{
    fill_guard();
    enet_ring_bd_clear(&desc[1]);
    assert_other_fields_zero(1u);
    TEST_ASSERT_EQUAL_HEX16(GUARD, desc[1].len);
    TEST_ASSERT_EQUAL_HEX16(GUARD, desc[1].status);
    TEST_ASSERT_EQUAL_HEX32(0xDEADBEEFu, desc[1].buf);
    TEST_ASSERT_EQUAL_HEX16(GUARD, desc[0].err);
    TEST_ASSERT_EQUAL_HEX32(0xDEADBEEFu, desc[0].res_1c);
    TEST_ASSERT_EQUAL_HEX16(GUARD, desc[2].err);
    TEST_ASSERT_EQUAL_HEX32(0xDEADBEEFu, desc[2].res_0c);
}

/* LLR-ENET-031: a ring of one descriptor has W on it. */
static void test_init_single_descriptor_ring_has_wrap(void)
{
    fill_guard();
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_init(&ring, desc, bus, 1u));
    TEST_ASSERT_EQUAL_HEX16(ENET_RING_BD_W, desc[0].status);
    TEST_ASSERT_EQUAL_HEX16(GUARD, desc[1].status);
}

/* LLR-ENET-047: invalid arguments rejected, nothing written. */
static void test_init_bad_arguments(void)
{
    fill_guard();
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_BAD_ARG, enet_ring_init(NULL, desc, bus, RING_N));
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_BAD_ARG, enet_ring_init(&ring, NULL, bus, RING_N));
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_BAD_ARG, enet_ring_init(&ring, desc, NULL, RING_N));
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_BAD_ARG, enet_ring_init(&ring, desc, bus, 0u));
    TEST_ASSERT_EQUAL_HEX16(GUARD, desc[0].status);
    TEST_ASSERT_EQUAL_HEX32(0xDEADBEEFu, desc[0].buf);
}

/* LLR-ENET-032: bus addresses 0x00000000, 0x4FF00010, 0xFFFFFFF0 stored unchanged, also after
 * prepare and release. */
static void test_bus_addresses_unchanged(void)
{
    uint32_t i;
    for (i = 0u; i < RING_N; i++) {
        (void)submit(60u);
    }
    for (i = 0u; i < RING_N; i++) {
        TEST_ASSERT_EQUAL_HEX32(bus[i], desc[i].buf);
    }
    (void)enet_ring_release(&ring);
    for (i = 0u; i < RING_N; i++) {
        TEST_ASSERT_EQUAL_HEX32(bus[i], desc[i].buf);
    }
}

/* LLR-ENET-039: prepare into an empty ring: index 0, length, L and TC set, R and W clear. */
static void test_prepare_into_empty_ring(void)
{
    uint32_t idx = 0xFFFFu;
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 100u, &idx));
    TEST_ASSERT_EQUAL_UINT32(0u, idx);
    TEST_ASSERT_EQUAL_HEX16(100u, desc[0].len);
    TEST_ASSERT_EQUAL_HEX16(ENET_RING_BD_L | ENET_RING_BD_TC, desc[0].status);
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_pending(&ring));
}

/* LLR-ENET-039: prepares follow ring order; W only on the last; R never set by the ring. */
static void test_prepare_order_wrap_bit_and_no_ready(void)
{
    uint32_t i;
    uint32_t idx;
    for (i = 0u; i < RING_N; i++) {
        idx = 0xFFFFu;
        TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 60u + i, &idx));
        TEST_ASSERT_EQUAL_UINT32(i, idx);
        TEST_ASSERT_EQUAL_HEX16(60u + i, desc[i].len);
        TEST_ASSERT_EQUAL_HEX16((uint16_t)(ENET_RING_BD_L | ENET_RING_BD_TC
                                | ((i == (RING_N - 1u)) ? ENET_RING_BD_W : 0u)),
                                desc[i].status);
        TEST_ASSERT_EQUAL_HEX16(0u, (uint16_t)(desc[i].status & ENET_RING_BD_R));
    }
    TEST_ASSERT_EQUAL_HEX16(GUARD, desc[RING_N].status);
}

/* LLR-ENET-039: the length is stored as given, also at the frame limits 60 and 1514 (the length
 * check is enet_tx_submit()'s, LLR-ENET-034). */
static void test_prepare_stores_length(void)
{
    uint32_t idx = 0xFFFFu;
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 60u, &idx));
    TEST_ASSERT_EQUAL_UINT32(0u, idx);
    TEST_ASSERT_EQUAL_HEX16(60u, desc[0].len);
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 1514u, &idx));
    TEST_ASSERT_EQUAL_UINT32(1u, idx);
    TEST_ASSERT_EQUAL_HEX16(1514u, desc[1].len);
}

/* LLR-ENET-039, LLR-ENET-049: a ring of one descriptor: W, L and TC on index 0, then full, then
 * index 0 again after the reclaim. */
static void test_prepare_single_descriptor_ring(void)
{
    uint32_t idx = 0xFFFFu;
    fill_guard();
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_init(&ring, desc, bus, 1u));
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 60u, &idx));
    TEST_ASSERT_EQUAL_UINT32(0u, idx);
    TEST_ASSERT_EQUAL_HEX16(ENET_RING_BD_W | ENET_RING_BD_L | ENET_RING_BD_TC, desc[0].status);
    publish(0u);
    idx = 0xFFFFu;
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_FULL, enet_ring_prepare(&ring, 60u, &idx));
    TEST_ASSERT_EQUAL_UINT32(0xFFFFu, idx);
    mac_done(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_reclaim(&ring));
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 61u, &idx));
    TEST_ASSERT_EQUAL_UINT32(0u, idx);
    TEST_ASSERT_EQUAL_HEX16(61u, desc[0].len);
    TEST_ASSERT_EQUAL_HEX16(GUARD, desc[1].status);
}

/* LLR-ENET-045: cancel of the last prepare: descriptor free again (length 0, status 0), pending
 * count restored, the next prepare takes the same index; earlier descriptors untouched. */
static void test_cancel_last_prepare(void)
{
    uint32_t idx = 0xFFFFu;
    (void)submit(60u);
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 1514u, &idx));
    TEST_ASSERT_EQUAL_UINT32(1u, idx);
    enet_ring_cancel(&ring);
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_pending(&ring));
    TEST_ASSERT_EQUAL_HEX16(0u, desc[1].len);
    TEST_ASSERT_EQUAL_HEX16(0u, desc[1].status);
    TEST_ASSERT_EQUAL_HEX32(bus[1], desc[1].buf);
    TEST_ASSERT_EQUAL_HEX16(60u, desc[0].len);
    TEST_ASSERT_EQUAL_HEX16(ENET_RING_BD_R | ENET_RING_BD_L | ENET_RING_BD_TC, desc[0].status);
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_reclaim(&ring));    /* descriptor 0 still R = 1 */
    idx = 0xFFFFu;
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 61u, &idx));
    TEST_ASSERT_EQUAL_UINT32(1u, idx);
}

/* LLR-ENET-045: cancel of a prepare on the last descriptor (head wrapped to 0) keeps W and moves
 * the head back to the last index; cancel of the only prepare leaves an empty ring. */
static void test_cancel_at_wrap_and_to_empty(void)
{
    uint32_t i;
    uint32_t idx = 0xFFFFu;
    for (i = 0u; i < (RING_N - 1u); i++) {
        (void)submit(60u);
        mac_done(i);
    }
    TEST_ASSERT_EQUAL_UINT32(RING_N - 1u, enet_ring_reclaim(&ring));
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 70u, &idx));
    TEST_ASSERT_EQUAL_UINT32(RING_N - 1u, idx);
    enet_ring_cancel(&ring);
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_pending(&ring));
    TEST_ASSERT_EQUAL_HEX16(0u, desc[RING_N - 1u].len);
    TEST_ASSERT_EQUAL_HEX16(ENET_RING_BD_W, desc[RING_N - 1u].status);
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_reclaim(&ring));
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 71u, &idx));
    TEST_ASSERT_EQUAL_UINT32(RING_N - 1u, idx);

    /* prepare at index 0 (after the wrap), then cancel: index 0 free again */
    publish(idx);
    mac_done(idx);
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_reclaim(&ring));
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 72u, &idx));
    TEST_ASSERT_EQUAL_UINT32(0u, idx);
    enet_ring_cancel(&ring);
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_pending(&ring));
    TEST_ASSERT_EQUAL_HEX16(0u, desc[0].status);
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 73u, &idx));
    TEST_ASSERT_EQUAL_UINT32(0u, idx);
}

/* LLR-ENET-045: cancel on a full ring makes one descriptor free again. */
static void test_cancel_on_full_ring(void)
{
    uint32_t i;
    uint32_t idx = 0xFFFFu;
    for (i = 0u; i < (RING_N - 1u); i++) {
        (void)submit(60u);
    }
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 60u, &idx));
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_FULL, enet_ring_prepare(&ring, 60u, &idx));
    enet_ring_cancel(&ring);
    TEST_ASSERT_EQUAL_UINT32(RING_N - 1u, enet_ring_pending(&ring));
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 60u, &idx));
    TEST_ASSERT_EQUAL_UINT32(RING_N - 1u, idx);
}

/* LLR-ENET-049: N prepares accepted, N+1 refused (nothing changed), accepted after one reclaim. */
static void test_ring_full(void)
{
    uint32_t i;
    uint32_t idx = 0xFFFFu;
    for (i = 0u; i < RING_N; i++) {
        (void)submit(60u);
    }
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_FULL, enet_ring_prepare(&ring, 61u, &idx));
    TEST_ASSERT_EQUAL_UINT32(0xFFFFu, idx);
    TEST_ASSERT_EQUAL_UINT32(RING_N, enet_ring_pending(&ring));
    TEST_ASSERT_EQUAL_HEX16(60u, desc[0].len);

    mac_done(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_reclaim(&ring));
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 61u, &idx));
    TEST_ASSERT_EQUAL_UINT32(0u, idx);
    TEST_ASSERT_EQUAL_HEX16(61u, desc[0].len);
    TEST_ASSERT_EQUAL_HEX16(ENET_RING_BD_L | ENET_RING_BD_TC, desc[0].status);
}

/* LLR-ENET-050: reclaim stops at the first R = 1, even when later descriptors
 * have R = 0; each call returns the number it reclaimed, pending count updated. */
static void test_reclaim_stops_at_ready(void)
{
    (void)submit(60u);
    (void)submit(60u);
    (void)submit(60u);
    mac_done(0u);
    mac_done(2u);                       /* out of order: must wait for descriptor 1 */
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_reclaim(&ring));
    TEST_ASSERT_EQUAL_UINT32(2u, enet_ring_pending(&ring));
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_reclaim(&ring));
    mac_done(1u);
    TEST_ASSERT_EQUAL_UINT32(2u, enet_ring_reclaim(&ring));
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_pending(&ring));
}

/* LLR-ENET-050: a descriptor with R clear and BDU not yet set is not reclaimed, nor one with BDU
 * set and R = 1. */
static void test_reclaim_needs_both_marks(void)
{
    (void)submit(60u);
    clear_r(0u);
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_reclaim(&ring));
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_pending(&ring));
    publish(0u);
    desc[0].bdu = ENET_RING_BD_BDU;
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_reclaim(&ring));
    clear_r(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_reclaim(&ring));
}

/* LLR-ENET-050: free descriptors (never submitted, R = 0) are not reclaimed. */
static void test_reclaim_only_submitted(void)
{
    (void)submit(60u);
    mac_done(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_reclaim(&ring));
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_reclaim(&ring));
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_pending(&ring));
}

/* LLR-ENET-050, LLR-ENET-051, LLR-ENET-039: in order across the wrap, pending count tracked. */
static void test_reclaim_and_pending_across_wrap(void)
{
    uint32_t i;
    uint32_t idx;
    for (i = 0u; i < 3u; i++) {
        (void)submit(60u);
    }
    TEST_ASSERT_EQUAL_UINT32(3u, enet_ring_pending(&ring));
    mac_done(0u);
    mac_done(1u);
    TEST_ASSERT_EQUAL_UINT32(2u, enet_ring_reclaim(&ring));
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_pending(&ring));

    /* indices 3, 0, 1: the ring wraps */
    idx = submit(70u);
    TEST_ASSERT_EQUAL_UINT32(3u, idx);
    TEST_ASSERT_TRUE((desc[3].status & ENET_RING_BD_W) != 0u);
    idx = submit(71u);
    TEST_ASSERT_EQUAL_UINT32(0u, idx);
    TEST_ASSERT_EQUAL_HEX16(ENET_RING_BD_R | ENET_RING_BD_L | ENET_RING_BD_TC, desc[0].status);
    idx = submit(72u);
    TEST_ASSERT_EQUAL_UINT32(1u, idx);
    TEST_ASSERT_EQUAL_UINT32(4u, enet_ring_pending(&ring));

    mac_done(2u);
    mac_done(3u);
    mac_done(0u);
    TEST_ASSERT_EQUAL_UINT32(3u, enet_ring_reclaim(&ring));
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_pending(&ring));
    mac_done(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_reclaim(&ring));
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_pending(&ring));
}

/* LLR-ENET-051: many wraps keep the count consistent (ring of 4, 10 rounds). */
static void test_pending_over_many_wraps(void)
{
    uint32_t n;
    uint32_t idx;
    for (n = 0u; n < (10u * RING_N); n++) {
        idx = submit(60u);
        TEST_ASSERT_EQUAL_UINT32(n % RING_N, idx);
        TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_pending(&ring));
        mac_done(idx);
        TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_reclaim(&ring));
        TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_pending(&ring));
    }
}

/* LLR-ENET-094: the submitted descriptors without the end mark (R clear and BDU set), each looked
 * at whatever the others hold, across the wrap; free and reclaimed ones never counted; ring
 * unchanged. */
static void test_unreleased(void)
{
    uint32_t i;

    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_unreleased(&ring));
    for (i = 0u; i < 3u; i++) {
        (void)submit(60u);
    }
    TEST_ASSERT_EQUAL_UINT32(3u, enet_ring_unreleased(&ring));
    clear_r(1u);
    TEST_ASSERT_EQUAL_UINT32(3u, enet_ring_unreleased(&ring));      /* R alone */
    desc[1].bdu = ENET_RING_BD_BDU;
    TEST_ASSERT_EQUAL_UINT32(2u, enet_ring_unreleased(&ring));      /* before descriptor 0 */
    desc[0].bdu = ENET_RING_BD_BDU;
    TEST_ASSERT_EQUAL_UINT32(2u, enet_ring_unreleased(&ring));      /* BDU alone */
    mac_done(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_unreleased(&ring));
    TEST_ASSERT_EQUAL_UINT32(3u, enet_ring_pending(&ring));
    TEST_ASSERT_EQUAL_UINT32(2u, enet_ring_reclaim(&ring));
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_unreleased(&ring));
    for (i = 0u; i < 3u; i++) {
        (void)submit(60u);              /* descriptors 3, 0, 1: 0 and 1 used again, BDU was 1 */
    }
    TEST_ASSERT_EQUAL_HEX16(0u, desc[0].bdu);
    clear_r(0u);
    clear_r(1u);
    TEST_ASSERT_EQUAL_UINT32(4u, enet_ring_unreleased(&ring));
    desc[1].bdu = ENET_RING_BD_BDU;
    TEST_ASSERT_EQUAL_UINT32(3u, enet_ring_unreleased(&ring));
}

/* LLR-ENET-072: release returns the submitted count, empties the ring, resets descriptors (also
 * the fields the MAC wrote back) and restarts at index 0 (the MAC restarts at TDSR). */
static void test_release(void)
{
    uint32_t i;
    uint32_t idx = 0xFFFFu;
    (void)submit(60u);
    (void)submit(60u);
    (void)submit(60u);
    mac_done(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_reclaim(&ring));

    /* MAC write-back of the completed descriptor 0: error field and BDU */
    desc[0].err = 0x8000u;     /* TXE */
    desc[0].bdu = 0x8000u;     /* BDU */
    TEST_ASSERT_EQUAL_UINT32(2u, enet_ring_release(&ring));
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_pending(&ring));
    for (i = 0u; i < RING_N; i++) {
        TEST_ASSERT_EQUAL_HEX16(0u, desc[i].len);
        TEST_ASSERT_EQUAL_HEX16((i == (RING_N - 1u)) ? ENET_RING_BD_W : 0u, desc[i].status);
        TEST_ASSERT_EQUAL_HEX32(bus[i], desc[i].buf);
        assert_other_fields_zero(i);
    }
    TEST_ASSERT_EQUAL_INT32(ENET_RING_RC_OK, enet_ring_prepare(&ring, 60u, &idx));
    TEST_ASSERT_EQUAL_UINT32(0u, idx);
}

/* LLR-ENET-072: release of an empty ring reports 0; of a full ring reports N. */
static void test_release_empty_and_full(void)
{
    uint32_t i;
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_release(&ring));
    for (i = 0u; i < RING_N; i++) {
        (void)submit(60u);
    }
    TEST_ASSERT_EQUAL_UINT32(RING_N, enet_ring_release(&ring));
    TEST_ASSERT_EQUAL_UINT32(0u, enet_ring_pending(&ring));
}

/* LLR-ENET-053: each of UN, LC, RL, EBERR alone, all together, other bits only. */
static void test_eir_decode(void)
{
    TEST_ASSERT_EQUAL_HEX32(0u, enet_ring_eir_decode(0u));
    TEST_ASSERT_EQUAL_HEX32(ENET_RING_TXERR_UNDERRUN, enet_ring_eir_decode(1u << 19));
    TEST_ASSERT_EQUAL_HEX32(ENET_RING_TXERR_RETRY_LIMIT, enet_ring_eir_decode(1u << 20));
    TEST_ASSERT_EQUAL_HEX32(ENET_RING_TXERR_LATE_COLLISION, enet_ring_eir_decode(1u << 21));
    TEST_ASSERT_EQUAL_HEX32(ENET_RING_TXERR_BUS_ERROR, enet_ring_eir_decode(1u << 22));
    TEST_ASSERT_EQUAL_HEX32(ENET_RING_TXERR_UNDERRUN | ENET_RING_TXERR_LATE_COLLISION
                            | ENET_RING_TXERR_RETRY_LIMIT | ENET_RING_TXERR_BUS_ERROR,
                            enet_ring_eir_decode(0x00780000u));
    /* every other bit (TXF, TXB, MII, RX, timer ...) ignored */
    TEST_ASSERT_EQUAL_HEX32(0u, enet_ring_eir_decode(~0x00780000u));
    TEST_ASSERT_EQUAL_HEX32(ENET_RING_TXERR_BUS_ERROR, enet_ring_eir_decode(~0x00380000u));
}

/* LLR-ENET-058: clear mask = UN, LC, RL, EBERR, TXF, TXB as read; MII and others kept. */
static void test_eir_clear_mask(void)
{
    TEST_ASSERT_EQUAL_HEX32(0u, enet_ring_eir_clear_mask(0u));
    TEST_ASSERT_EQUAL_HEX32(0x0C780000u, enet_ring_eir_clear_mask(0xFFFFFFFFu));
    TEST_ASSERT_EQUAL_HEX32(1u << 27, enet_ring_eir_clear_mask((1u << 27) | (1u << 23)));
    TEST_ASSERT_EQUAL_HEX32(0u, enet_ring_eir_clear_mask(1u << 23));     /* MII: MDIO event */
    TEST_ASSERT_EQUAL_HEX32((1u << 26) | (1u << 19),
                            enet_ring_eir_clear_mask((1u << 26) | (1u << 19) | (1u << 30)));
}

/* LLR-ENET-059: re-kick only with pending descriptors and the TDAR bit read as 0. */
static void test_rekick_decision(void)
{
    TEST_ASSERT_FALSE(enet_ring_rekick_needed(&ring, 0u));
    TEST_ASSERT_FALSE(enet_ring_rekick_needed(&ring, 1u << 24));
    (void)submit(60u);
    TEST_ASSERT_TRUE(enet_ring_rekick_needed(&ring, 0u));
    TEST_ASSERT_FALSE(enet_ring_rekick_needed(&ring, 1u << 24));
    TEST_ASSERT_TRUE(enet_ring_rekick_needed(&ring, ~(1u << 24)));  /* reserved bits ignored */
    mac_done(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, enet_ring_reclaim(&ring));
    TEST_ASSERT_FALSE(enet_ring_rekick_needed(&ring, 0u));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_enhanced_descriptor_layout);
    RUN_TEST(test_init_descriptors_and_empty_ring);
    RUN_TEST(test_init_single_descriptor_ring_has_wrap);
    RUN_TEST(test_bd_clear_one_descriptor);
    RUN_TEST(test_init_bad_arguments);
    RUN_TEST(test_bus_addresses_unchanged);
    RUN_TEST(test_prepare_into_empty_ring);
    RUN_TEST(test_prepare_order_wrap_bit_and_no_ready);
    RUN_TEST(test_prepare_stores_length);
    RUN_TEST(test_prepare_single_descriptor_ring);
    RUN_TEST(test_cancel_last_prepare);
    RUN_TEST(test_cancel_at_wrap_and_to_empty);
    RUN_TEST(test_cancel_on_full_ring);
    RUN_TEST(test_ring_full);
    RUN_TEST(test_reclaim_stops_at_ready);
    RUN_TEST(test_reclaim_needs_both_marks);
    RUN_TEST(test_reclaim_only_submitted);
    RUN_TEST(test_reclaim_and_pending_across_wrap);
    RUN_TEST(test_pending_over_many_wraps);
    RUN_TEST(test_unreleased);
    RUN_TEST(test_release);
    RUN_TEST(test_release_empty_and_full);
    RUN_TEST(test_eir_decode);
    RUN_TEST(test_eir_clear_mask);
    RUN_TEST(test_rekick_decision);
    return UNITY_END();
}
