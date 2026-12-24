/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: netif binding of the hardware configuration sabrelite-1port (module
 * netif_1port_enet: bsp/imx6q-sabrelite/enet/netif_1port_enet.c and its part file
 * netif_1port_enet_tx_start.c). Fake enet_* functions record each call and its arguments and
 * return a chosen status code; like the driver (enet.h), they write their outputs only for the
 * codes that define them. The binding uses no build speed (the link speed of a start
 * is the netif_start() argument; the ES set of link speeds and the configured networks are
 * constants of the binding). The TX layout of the binding is placed once per run (one layout per
 * board reset): main() runs the tests that need no layout first. Two builds: the default one with
 * the layout of the tests, NETIF_TEST_FULL_TABLE 1 with as many VLs as the place table holds.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "unity.h"
#include "netif.h"
#include "enet.h"
#include "mmu.h"

#ifndef NETIF_TEST_FULL_TABLE
#define NETIF_TEST_FULL_TABLE   0
#endif

/* Test object at the place of the linker-defined TX pool of the image (link.ld, mmu.h). */
uint8_t mmu_tx_pool[TX_POOL_BYTES];

/* ------------------------------------------------------------------ fake driver */

typedef struct {
    uint32_t init, submit, poll, link, start, stop, fatal_stop;     /* call counts */
    uint32_t tx_start, tx_left;
} calls_t;

static calls_t calls;
static int32_t fake_rc;                 /* returned by every fake function */
static uint32_t arg_speed;              /* speed of the last enet_start() call */
static const uint8_t *arg_frame;
static uint32_t arg_len;
static enet_tx_status_t *arg_status;
static bool *arg_up;
static uint32_t *arg_aborted;
static enet_tx_status_t fake_status;    /* written by enet_tx_poll() for OK and BUS_ERROR */
static bool fake_up;                    /* written by enet_link() for OK (false for MDIO_TIMEOUT) */
static uint32_t fake_aborted;           /* written by enet_stop() for OK and STOP_ABORTED */
static uint32_t arg_hdr_off;            /* arguments of the last enet_tx_start() call */
static uint32_t arg_body_off;
static uint32_t arg_body_len;
static uint32_t arg_sn_off;
static uint32_t arg_deadline;
static uint32_t *arg_t_ref;
static uint32_t *arg_dropped;
static uint32_t fake_t_ref;             /* written by enet_tx_start() for OK */
static uint32_t fake_dropped;           /* written by enet_tx_start() for every code but BAD_ARG */

/* Two levels (LLR-NETIF-047, 118): when set, the fake enet_stop() calls netif_tx_start() and
 * netif_tx_left() on NETIF_A inside, as a schedule-level call preempting netif_stop() after the
 * stop mark, and records their codes and the driver start calls made by them. */
static bool stop_preempted;
static int32_t preempt_start_rc;
static int32_t preempt_left_rc;
static uint32_t preempt_driver_calls;

/* Optional transmit path model of the driver (enet.h, LLR-ENET-077), for the path tests: when
 * enabled, enet_start() clears the path, the first enet_tx_submit() or enet_tx_start() latches
 * its path, and the four transmit functions of the other path return ENET_RC_NOT_READY. */
typedef enum { PATH_NONE, PATH_QUEUE, PATH_START } path_t;
static bool path_model;
static path_t path;

/* Code of a transmit function of path p under the path model, else fake_rc. */
static int32_t path_rc(path_t p)
{
    int32_t rc = fake_rc;
    if (path_model) {
        if (path == PATH_NONE) {
            path = p;
        }
        if (path != p) {
            rc = ENET_RC_NOT_READY;
        }
    }
    return rc;
}

int32_t enet_init(void)
{
    calls.init++;
    return fake_rc;
}

int32_t enet_tx_submit(const uint8_t *frame, uint32_t len)
{
    calls.submit++;
    arg_frame = frame;
    arg_len = len;
    return path_rc(PATH_QUEUE);
}

int32_t enet_tx_poll(enet_tx_status_t *status)
{
    int32_t rc = fake_rc;
    calls.poll++;
    arg_status = status;
    if (path_model && (path == PATH_START)) {
        rc = ENET_RC_NOT_READY;
    }
    if ((status != NULL) && ((rc == ENET_RC_OK) || (rc == ENET_RC_BUS_ERROR))) {
        *status = fake_status;
    }
    return rc;
}

int32_t enet_link(bool *up)
{
    calls.link++;
    arg_up = up;
    if ((up != NULL) && (fake_rc == ENET_RC_OK)) {
        *up = fake_up;
    } else if ((up != NULL) && (fake_rc == ENET_RC_MDIO_TIMEOUT)) {
        *up = false;
    } else {
        /* *up not written */
    }
    return fake_rc;
}

int32_t enet_start(uint32_t speed_mbps)
{
    calls.start++;
    arg_speed = speed_mbps;
    path = PATH_NONE;
    return fake_rc;
}

int32_t enet_tx_start(const enet_tx_pieces_t *pieces, uint32_t deadline, uint32_t *t_ref,
                      uint32_t *dropped)
{
    const int32_t rc = path_rc(PATH_START);
    calls.tx_start++;
    TEST_ASSERT_NOT_NULL(pieces);   /* the binding always passes its pieces */
    arg_hdr_off = pieces->hdr_off;
    arg_body_off = pieces->body_off;
    arg_body_len = pieces->body_len;
    arg_sn_off = pieces->sn_off;
    arg_deadline = deadline;
    arg_t_ref = t_ref;
    arg_dropped = dropped;
    if ((rc == ENET_RC_OK) && (t_ref != NULL)) {
        *t_ref = fake_t_ref;
    }
    if ((rc != ENET_RC_BAD_ARG) && (dropped != NULL)) {
        *dropped = fake_dropped;
    }
    return rc;
}

int32_t enet_tx_left(void)
{
    calls.tx_left++;
    return (path_model && (path == PATH_QUEUE)) ? ENET_RC_NOT_READY : fake_rc;
}

static void stop_preempt(void);

int32_t enet_stop(uint32_t *aborted)
{
    calls.stop++;
    if (stop_preempted) {
        stop_preempt();
    }
    arg_aborted = aborted;
    if ((aborted != NULL) && ((fake_rc == ENET_RC_OK) || (fake_rc == ENET_RC_STOP_ABORTED))) {
        *aborted = fake_aborted;
    }
    return fake_rc;
}

void enet_fatal_stop(void)
{
    calls.fatal_stop++;
}

static uint32_t total_calls(void)
{
    return calls.init + calls.submit + calls.poll + calls.link + calls.start + calls.stop
           + calls.fatal_stop + calls.tx_start + calls.tx_left;
}

void setUp(void)
{
    calls = (calls_t){ 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
    fake_rc = ENET_RC_OK;
    arg_speed = 0u;
    arg_frame = NULL;
    arg_len = 0u;
    arg_status = NULL;
    arg_up = NULL;
    arg_aborted = NULL;
    fake_status = (enet_tx_status_t){ 0u, 0u, 0u };
    fake_up = false;
    fake_aborted = 0u;
    arg_hdr_off = 0u;
    arg_body_off = 0u;
    arg_body_len = 0u;
    arg_sn_off = 0u;
    arg_deadline = 0u;
    arg_t_ref = NULL;
    arg_dropped = NULL;
    fake_t_ref = 0u;
    fake_dropped = 0u;
    path_model = false;
    path = PATH_NONE;
    stop_preempted = false;
    preempt_start_rc = 0;
    preempt_left_rc = 0;
    preempt_driver_calls = 0u;
    (void)netif_init();         /* clears the stop mark of an earlier test (LLR-NETIF-118) */
    calls = (calls_t){ 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
}

void tearDown(void)
{
}

/* Every ENET status code, for the "any other code" rows of the mapping. */
static const int32_t all_enet_rc[] = {
    ENET_RC_OK, ENET_RC_RING_FULL, ENET_RC_BAD_LEN, ENET_RC_PHY_ID, ENET_RC_MDIO_TIMEOUT,
    (int32_t)-5 /* no driver code has this value */, ENET_RC_BUS_ERROR, ENET_RC_SYNC_TIMEOUT,
    ENET_RC_STOP_ABORTED,
    ENET_RC_BAD_ARG, ENET_RC_NOT_READY, ENET_RC_RESET_TIMEOUT, ENET_RC_DATA_SYNC_TIMEOUT,
    ENET_RC_TX_HELD, ENET_RC_TX_FAILED, ENET_RC_TX_NOT_TAKEN, ENET_RC_TX_LATE, ENET_RC_TX_BUSY,
    (int32_t)-99, (int32_t)1,
    INT32_MIN
};
#define ALL_ENET_RC_COUNT ((uint32_t)(sizeof(all_enet_rc) / sizeof(all_enet_rc[0])))

/* LLR-NETIF-103 table for submit, poll, start and stop; other codes give 'other'. */
static int32_t expected_map(int32_t enet_rc, int32_t other)
{
    int32_t rc = other;
    if (enet_rc == ENET_RC_OK) { rc = NETIF_RC_OK; }
    if (enet_rc == ENET_RC_RING_FULL) { rc = NETIF_RC_QUEUE_FULL; }
    if (enet_rc == ENET_RC_DATA_SYNC_TIMEOUT) { rc = NETIF_RC_QUEUE_FULL; }
    if (enet_rc == ENET_RC_BAD_LEN) { rc = NETIF_RC_BAD_LEN; }
    if (enet_rc == ENET_RC_BAD_ARG) { rc = NETIF_RC_BAD_ARG; }
    if (enet_rc == ENET_RC_NOT_READY) { rc = NETIF_RC_NOT_READY; }
    if (enet_rc == ENET_RC_SYNC_TIMEOUT) { rc = NETIF_RC_DELAYED; }
    if (enet_rc == ENET_RC_BUS_ERROR) { rc = NETIF_RC_HW_ERROR; }
    if (enet_rc == ENET_RC_STOP_ABORTED) { rc = NETIF_RC_STOP_ABORTED; }
    return rc;
}

/* LLR-NETIF-114 table for tx_start and tx_left; every other code gives HW_ERROR. */
static int32_t expected_start_map(int32_t enet_rc)
{
    int32_t rc = NETIF_RC_HW_ERROR;
    if (enet_rc == ENET_RC_OK) { rc = NETIF_RC_OK; }
    if (enet_rc == ENET_RC_BAD_ARG) { rc = NETIF_RC_BAD_ARG; }
    if (enet_rc == ENET_RC_BAD_LEN) { rc = NETIF_RC_BAD_LEN; }
    if (enet_rc == ENET_RC_NOT_READY) { rc = NETIF_RC_NOT_READY; }
    if (enet_rc == ENET_RC_TX_HELD) { rc = NETIF_RC_TX_HELD; }
    if (enet_rc == ENET_RC_TX_FAILED) { rc = NETIF_RC_TX_FAILED; }
    if (enet_rc == ENET_RC_TX_NOT_TAKEN) { rc = NETIF_RC_TX_NOT_TAKEN; }
    if (enet_rc == ENET_RC_TX_LATE) { rc = NETIF_RC_TX_LATE; }
    if (enet_rc == ENET_RC_DATA_SYNC_TIMEOUT) { rc = NETIF_RC_QUEUE_FULL; }
    if (enet_rc == ENET_RC_TX_BUSY) { rc = NETIF_RC_QUEUE_FULL; }
    if (enet_rc == ENET_RC_BUS_ERROR) { rc = NETIF_RC_HW_ERROR; }
    return rc;
}

/* ------------------------------------------------------------------ init */

/* LLR-NETIF-005, LLR-NETIF-101: one enet_init() call (no link speed), no start. */
static void test_init_ok(void)
{
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_init());
    TEST_ASSERT_EQUAL_UINT32(1u, calls.init);
    TEST_ASSERT_EQUAL_UINT32(0u, calls.start);
    TEST_ASSERT_EQUAL_UINT32(1u, total_calls());
}

/* LLR-NETIF-005, LLR-NETIF-103: every enet_init() code other than OK (also BAD_ARG and other
 * codes of the table) gives NETIF_RC_INIT_FAILED. */
static void test_init_failure(void)
{
    uint32_t i;
    for (i = 0u; i < ALL_ENET_RC_COUNT; i++) {
        if (all_enet_rc[i] != ENET_RC_OK) {
            setUp();
            fake_rc = all_enet_rc[i];
            TEST_ASSERT_EQUAL_INT32(NETIF_RC_INIT_FAILED, netif_init());
            TEST_ASSERT_EQUAL_UINT32(1u, calls.init);
        }
    }
}

/* ------------------------------------------------------------------ network checks */

/* LLR-NETIF-006: net >= NETIF_COUNT gives BAD_NET for all five per-network functions, driver
 * not called. */
static void test_bad_net(void)
{
    static const netif_id_t bad[] = { 2u, 3u, 0xFFFFFFFFu };
    const uint32_t bad_count = (uint32_t)(sizeof(bad) / sizeof(bad[0]));
    const uint8_t frame[60] = { 0u };
    netif_tx_status_t st = { 7u, 7u, 7u };
    bool up = true;
    uint32_t i;

    for (i = 0u; i < bad_count; i++) {
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_NET, netif_tx_submit(bad[i], frame, 60u));
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_NET, netif_tx_poll(bad[i], &st));
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_NET, netif_link(bad[i], &up));
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_NET, netif_start(bad[i], 100u));
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_NET, netif_stop(bad[i]));
    }
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
    TEST_ASSERT_EQUAL_UINT32(7u, st.completed);
    TEST_ASSERT_TRUE(up);
}

/* LLR-NETIF-007, LLR-NETIF-102: NETIF_B not configured for all five per-network functions, no
 * driver call. */
static void test_net_b_not_configured(void)
{
    const uint8_t frame[60] = { 0u };
    netif_tx_status_t st = { 7u, 7u, 7u };
    bool up = true;

    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_CONFIGURED, netif_tx_submit(NETIF_B, frame, 60u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_CONFIGURED, netif_tx_poll(NETIF_B, &st));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_CONFIGURED, netif_link(NETIF_B, &up));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_CONFIGURED, netif_start(NETIF_B, 100u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_CONFIGURED, netif_stop(NETIF_B));
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
    TEST_ASSERT_EQUAL_UINT32(7u, st.completed);
    TEST_ASSERT_TRUE(up);
}

/* ------------------------------------------------------------------ submit */

/* LLR-NETIF-008, LLR-NETIF-101: one call, same frame pointer (NULL too) and length. */
static void test_submit_arguments(void)
{
    const uint8_t frame[1514] = { 0u };
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_submit(NETIF_A, frame, 1514u));
    TEST_ASSERT_EQUAL_UINT32(1u, calls.submit);
    TEST_ASSERT_EQUAL_UINT32(1u, total_calls());
    TEST_ASSERT_EQUAL_PTR(frame, arg_frame);
    TEST_ASSERT_EQUAL_UINT32(1514u, arg_len);

    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_submit(NETIF_A, NULL, 61u));
    TEST_ASSERT_NULL(arg_frame);
    TEST_ASSERT_EQUAL_UINT32(61u, arg_len);
}

/*
 * LLR-NETIF-107, LLR-NETIF-009, LLR-NETIF-022: lengths outside
 * NETIF_FRAME_MIN_BYTES..NETIF_FRAME_MAX_BYTES give BAD_LEN from the binding, enet_tx_submit() not
 * called, whatever the frame pointer and the code the driver would return.
 */
static void test_submit_len_out_of_range_rejected(void)
{
    static const uint32_t bad_len[] = {
        NETIF_FRAME_MIN_BYTES - 1u, NETIF_FRAME_MAX_BYTES + 1u, 0u, 0xFFFFFFFFu
    };
    static const int32_t driver_rc[] = { ENET_RC_OK, ENET_RC_NOT_READY, ENET_RC_BAD_ARG };
    const uint32_t len_count = (uint32_t)(sizeof(bad_len) / sizeof(bad_len[0]));
    const uint32_t rc_count = (uint32_t)(sizeof(driver_rc) / sizeof(driver_rc[0]));
    const uint8_t frame[NETIF_FRAME_MAX_BYTES + 1u] = { 0u };
    uint32_t i;
    uint32_t k;

    for (i = 0u; i < len_count; i++) {
        for (k = 0u; k < rc_count; k++) {
            fake_rc = driver_rc[k];
            TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_LEN, netif_tx_submit(NETIF_A, frame, bad_len[i]));
            TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_LEN, netif_tx_submit(NETIF_A, NULL, bad_len[i]));
        }
    }
    TEST_ASSERT_EQUAL_UINT32(0u, calls.submit);
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
}

/* LLR-NETIF-107, LLR-NETIF-101: the bounds themselves reach enet_tx_submit() unchanged. */
static void test_submit_len_bounds_accepted(void)
{
    const uint8_t frame[NETIF_FRAME_MAX_BYTES] = { 0u };

    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_submit(NETIF_A, frame, NETIF_FRAME_MIN_BYTES));
    TEST_ASSERT_EQUAL_UINT32(1u, calls.submit);
    TEST_ASSERT_EQUAL_PTR(frame, arg_frame);
    TEST_ASSERT_EQUAL_UINT32(NETIF_FRAME_MIN_BYTES, arg_len);

    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_submit(NETIF_A, frame, NETIF_FRAME_MAX_BYTES));
    TEST_ASSERT_EQUAL_UINT32(2u, calls.submit);
    TEST_ASSERT_EQUAL_PTR(frame, arg_frame);
    TEST_ASSERT_EQUAL_UINT32(NETIF_FRAME_MAX_BYTES, arg_len);

    fake_rc = ENET_RC_RING_FULL;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_QUEUE_FULL,
                            netif_tx_submit(NETIF_A, frame, NETIF_FRAME_MAX_BYTES));
    TEST_ASSERT_EQUAL_UINT32(3u, calls.submit);
    TEST_ASSERT_EQUAL_UINT32(3u, total_calls());
}

/*
 * LLR-NETIF-102, LLR-NETIF-007: NETIF_B is NOT_CONFIGURED before any length check, driver not
 * called (valid and invalid lengths).
 */
static void test_submit_net_b_before_len_check(void)
{
    const uint8_t frame[NETIF_FRAME_MAX_BYTES + 1u] = { 0u };

    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_CONFIGURED,
                            netif_tx_submit(NETIF_B, frame, NETIF_FRAME_MIN_BYTES));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_CONFIGURED,
                            netif_tx_submit(NETIF_B, frame, NETIF_FRAME_MIN_BYTES - 1u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_CONFIGURED,
                            netif_tx_submit(NETIF_B, frame, NETIF_FRAME_MAX_BYTES + 1u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_CONFIGURED, netif_tx_submit(NETIF_B, NULL, 0u));
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
}

/*
 * LLR-NETIF-022: submits with several faults at once (bad or unconfigured network, bad length,
 * NULL frame, driver answering NOT_READY or BAD_ARG): the code returned for each combination, no
 * driver call for the network and length faults, then the driver called with the frame pointer
 * unchanged and its code returned (NULL frame against not ready: the driver's case, LLR-ENET-046).
 */
static void test_submit_check_order(void)
{
    const uint8_t frame[NETIF_FRAME_MAX_BYTES + 1u] = { 0u };

    fake_rc = ENET_RC_NOT_READY;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_NET, netif_tx_submit(NETIF_COUNT, NULL, 0u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_NET,
                            netif_tx_submit(NETIF_COUNT, frame, NETIF_FRAME_MAX_BYTES + 1u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_CONFIGURED, netif_tx_submit(NETIF_B, NULL, 0u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_LEN, netif_tx_submit(NETIF_A, NULL, 0u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_LEN,
                            netif_tx_submit(NETIF_A, NULL, NETIF_FRAME_MAX_BYTES + 1u));
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());

    fake_rc = ENET_RC_BAD_ARG;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG,
                            netif_tx_submit(NETIF_A, NULL, NETIF_FRAME_MIN_BYTES));
    TEST_ASSERT_EQUAL_UINT32(1u, calls.submit);
    TEST_ASSERT_NULL(arg_frame);
    fake_rc = ENET_RC_NOT_READY;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY,
                            netif_tx_submit(NETIF_A, frame, NETIF_FRAME_MIN_BYTES));
    TEST_ASSERT_EQUAL_UINT32(2u, calls.submit);
    TEST_ASSERT_EQUAL_UINT32(2u, total_calls());
}

/*
 * LLR-NETIF-022 (poll, link, stop), LLR-NETIF-006, LLR-NETIF-007, LLR-NETIF-019: poll, link and
 * stop on bad and unconfigured networks, with NULL and valid pointers and each driver code
 * (NOT_READY, BUS_ERROR, MDIO_TIMEOUT, STOP_ABORTED): the network code, no driver call, outputs
 * untouched. Then on NETIF_A: a NULL pointer passed to the driver and its BAD_ARG returned; a valid
 * pointer with the driver at NOT_READY gives NOT_READY, outputs untouched (the pointer case is the
 * driver's, LLR-ENET-035); netif_stop() reaches the driver.
 */
static void test_poll_link_stop_check_order(void)
{
    static const int32_t driver_rc[] = {
        ENET_RC_NOT_READY, ENET_RC_BUS_ERROR, ENET_RC_MDIO_TIMEOUT, ENET_RC_STOP_ABORTED
    };
    static const netif_id_t net[] = { NETIF_COUNT, 0xFFFFFFFFu, NETIF_B };
    const uint32_t rc_count = (uint32_t)(sizeof(driver_rc) / sizeof(driver_rc[0]));
    const uint32_t net_count = (uint32_t)(sizeof(net) / sizeof(net[0]));
    netif_tx_status_t st = { 7u, 7u, 7u };
    bool up = true;
    uint32_t i;
    uint32_t k;

    fake_status = (enet_tx_status_t){ 1u, 1u, ENET_TXERR_BUS_ERROR };
    fake_up = false;
    for (i = 0u; i < net_count; i++) {
        const int32_t expected = (net[i] == NETIF_B) ? NETIF_RC_NOT_CONFIGURED : NETIF_RC_BAD_NET;
        for (k = 0u; k < rc_count; k++) {
            fake_rc = driver_rc[k];
            TEST_ASSERT_EQUAL_INT32(expected, netif_tx_poll(net[i], NULL));
            TEST_ASSERT_EQUAL_INT32(expected, netif_tx_poll(net[i], &st));
            TEST_ASSERT_EQUAL_INT32(expected, netif_link(net[i], NULL));
            TEST_ASSERT_EQUAL_INT32(expected, netif_link(net[i], &up));
            TEST_ASSERT_EQUAL_INT32(expected, netif_stop(net[i]));
        }
    }
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
    TEST_ASSERT_EQUAL_UINT32(7u, st.completed);
    TEST_ASSERT_EQUAL_UINT32(7u, st.pending);
    TEST_ASSERT_EQUAL_UINT32(7u, st.errors);
    TEST_ASSERT_TRUE(up);

    fake_rc = ENET_RC_BAD_ARG;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_poll(NETIF_A, NULL));
    TEST_ASSERT_EQUAL_UINT32(1u, calls.poll);
    TEST_ASSERT_NULL(arg_status);
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_link(NETIF_A, NULL));
    TEST_ASSERT_EQUAL_UINT32(1u, calls.link);
    TEST_ASSERT_NULL(arg_up);

    fake_rc = ENET_RC_NOT_READY;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_tx_poll(NETIF_A, &st));
    TEST_ASSERT_NOT_NULL(arg_status);           /* the binding's own driver status */
    TEST_ASSERT_EQUAL_UINT32(7u, st.completed);
    TEST_ASSERT_EQUAL_UINT32(7u, st.errors);
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_link(NETIF_A, &up));
    TEST_ASSERT_EQUAL_PTR(&up, arg_up);
    TEST_ASSERT_TRUE(up);

    fake_rc = ENET_RC_OK;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_stop(NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, calls.stop);
    TEST_ASSERT_EQUAL_UINT32(5u, total_calls());
}

/*
 * LLR-NETIF-103 (submit), LLR-NETIF-009 (BAD_LEN), LLR-NETIF-011 (QUEUE_FULL
 * for RING_FULL and DATA_SYNC_TIMEOUT), LLR-NETIF-012 (DELAYED), LLR-NETIF-018
 * (NOT_READY), LLR-NETIF-019 (BAD_ARG).
 */
static void test_submit_status_mapping(void)
{
    const uint8_t frame[60] = { 0u };
    uint32_t i;
    for (i = 0u; i < ALL_ENET_RC_COUNT; i++) {
        fake_rc = all_enet_rc[i];
        TEST_ASSERT_EQUAL_INT32(expected_map(fake_rc, NETIF_RC_HW_ERROR),
                                netif_tx_submit(NETIF_A, frame, 60u));
    }
    TEST_ASSERT_EQUAL_UINT32(ALL_ENET_RC_COUNT, calls.submit);
}

/* ------------------------------------------------------------------ poll */

/* LLR-NETIF-013, LLR-NETIF-104: counts copied unchanged. */
static void test_poll_counts(void)
{
    netif_tx_status_t st = { 99u, 99u, 99u };
    fake_status = (enet_tx_status_t){ 5u, 27u, 0u };
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_poll(NETIF_A, &st));
    TEST_ASSERT_EQUAL_UINT32(1u, calls.poll);
    TEST_ASSERT_EQUAL_UINT32(1u, total_calls());
    TEST_ASSERT_NOT_NULL(arg_status);
    TEST_ASSERT_EQUAL_UINT32(5u, st.completed);
    TEST_ASSERT_EQUAL_UINT32(27u, st.pending);
    TEST_ASSERT_EQUAL_HEX32(0u, st.errors);

    fake_status = (enet_tx_status_t){ 0xFFFFFFFFu, 0u, 0u };
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_poll(NETIF_A, &st));
    TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFFu, st.completed);
    TEST_ASSERT_EQUAL_UINT32(0u, st.pending);
}

/* LLR-NETIF-104: each ENET error flag alone and all together; unknown bits dropped. */
static void test_poll_error_flags(void)
{
    static const uint32_t enet_flag[4] = {
        ENET_TXERR_UNDERRUN, ENET_TXERR_LATE_COLLISION, ENET_TXERR_RETRY_LIMIT,
        ENET_TXERR_BUS_ERROR
    };
    static const uint32_t netif_flag[4] = {
        NETIF_TXERR_UNDERRUN, NETIF_TXERR_LATE_COLLISION, NETIF_TXERR_RETRY_LIMIT,
        NETIF_TXERR_BUS_ERROR
    };
    netif_tx_status_t st = { 0u, 0u, 0u };
    uint32_t i;

    for (i = 0u; i < 4u; i++) {
        fake_status = (enet_tx_status_t){ 0u, 0u, enet_flag[i] };
        (void)netif_tx_poll(NETIF_A, &st);
        TEST_ASSERT_EQUAL_HEX32(netif_flag[i], st.errors);
    }
    fake_status = (enet_tx_status_t){ 0u, 0u, 0xFu };
    (void)netif_tx_poll(NETIF_A, &st);
    TEST_ASSERT_EQUAL_HEX32(NETIF_TXERR_UNDERRUN | NETIF_TXERR_LATE_COLLISION
                            | NETIF_TXERR_RETRY_LIMIT | NETIF_TXERR_BUS_ERROR, st.errors);
    fake_status = (enet_tx_status_t){ 0u, 0u, 0xFFFFFFF0u };
    (void)netif_tx_poll(NETIF_A, &st);
    TEST_ASSERT_EQUAL_HEX32(0u, st.errors);
}

/* LLR-NETIF-014, LLR-NETIF-103: bus error gives HW_ERROR with the bus error flag. */
static void test_poll_bus_error(void)
{
    netif_tx_status_t st = { 0u, 0u, 0u };
    fake_rc = ENET_RC_BUS_ERROR;
    fake_status = (enet_tx_status_t){ 1u, 3u, ENET_TXERR_BUS_ERROR };
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_HW_ERROR, netif_tx_poll(NETIF_A, &st));
    TEST_ASSERT_EQUAL_HEX32(NETIF_TXERR_BUS_ERROR, st.errors);
    TEST_ASSERT_EQUAL_UINT32(1u, st.completed);
    TEST_ASSERT_EQUAL_UINT32(3u, st.pending);
}

/* LLR-NETIF-103 (poll), LLR-NETIF-018: every code mapped; status written only for OK and
 * BUS_ERROR, untouched for every other code (NOT_READY: no other effect). */
static void test_poll_status_mapping(void)
{
    uint32_t i;
    fake_status = (enet_tx_status_t){ 1u, 1u, 1u };
    for (i = 0u; i < ALL_ENET_RC_COUNT; i++) {
        netif_tx_status_t st = { 7u, 7u, 7u };
        const bool written = (all_enet_rc[i] == ENET_RC_OK)
                             || (all_enet_rc[i] == ENET_RC_BUS_ERROR);
        fake_rc = all_enet_rc[i];
        TEST_ASSERT_EQUAL_INT32(expected_map(fake_rc, NETIF_RC_HW_ERROR),
                                netif_tx_poll(NETIF_A, &st));
        TEST_ASSERT_EQUAL_UINT32(written ? 1u : 7u, st.completed);
        TEST_ASSERT_EQUAL_UINT32(written ? 1u : 7u, st.pending);
        TEST_ASSERT_EQUAL_UINT32(written ? NETIF_TXERR_UNDERRUN : 7u, st.errors);
    }
}

/* LLR-NETIF-019, LLR-NETIF-101: NULL status passed to the driver, BAD_ARG mapped. */
static void test_poll_null_status(void)
{
    fake_rc = ENET_RC_BAD_ARG;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_poll(NETIF_A, NULL));
    TEST_ASSERT_EQUAL_UINT32(1u, calls.poll);
    TEST_ASSERT_NULL(arg_status);
}

/* ------------------------------------------------------------------ link */

/* LLR-NETIF-015, LLR-NETIF-101: same flag pointer, state passed through. */
static void test_link_state(void)
{
    bool up = false;
    fake_up = true;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_link(NETIF_A, &up));
    TEST_ASSERT_EQUAL_PTR(&up, arg_up);
    TEST_ASSERT_TRUE(up);
    fake_up = false;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_link(NETIF_A, &up));
    TEST_ASSERT_FALSE(up);
    TEST_ASSERT_EQUAL_UINT32(2u, calls.link);
    TEST_ASSERT_EQUAL_UINT32(2u, total_calls());
}

/* LLR-NETIF-016, LLR-NETIF-103, LLR-NETIF-018: codes outside the table give LINK_READ_FAILED
 * with the flag false (also when the driver did not write it); the flag is written for OK and
 * untouched for the other codes of the table. */
static void test_link_read_failed(void)
{
    uint32_t i;
    for (i = 0u; i < ALL_ENET_RC_COUNT; i++) {
        bool up = true;
        const int32_t expected = expected_map(all_enet_rc[i], NETIF_RC_LINK_READ_FAILED);
        fake_rc = all_enet_rc[i];
        fake_up = false;
        TEST_ASSERT_EQUAL_INT32(expected, netif_link(NETIF_A, &up));
        if ((expected == NETIF_RC_LINK_READ_FAILED) || (expected == NETIF_RC_OK)) {
            TEST_ASSERT_FALSE(up);
        } else {
            TEST_ASSERT_TRUE(up);
        }
    }
    fake_rc = ENET_RC_MDIO_TIMEOUT;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_LINK_READ_FAILED, netif_link(NETIF_A, NULL));
}

/* LLR-NETIF-018, LLR-NETIF-019: NOT_READY and BAD_ARG (NULL flag passed through). */
static void test_link_not_ready_and_null(void)
{
    bool up = true;
    fake_rc = ENET_RC_NOT_READY;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_link(NETIF_A, &up));
    TEST_ASSERT_TRUE(up);                       /* no other effect */
    fake_rc = ENET_RC_BAD_ARG;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_link(NETIF_A, NULL));
    TEST_ASSERT_NULL(arg_up);
}

/* ------------------------------------------------------------------ start */

/* The link speeds of the ES set of sabrelite-1port (10 and 100 Mb/s). */
static const uint32_t es_speeds[] = { 10u, 100u };
#define ES_SPEED_COUNT ((uint32_t)(sizeof(es_speeds) / sizeof(es_speeds[0])))

/* Values that are not a link speed of the ES set (also 1000 and the NETIF_SPEED_* bit values). */
static const uint32_t bad_speeds[] = {
    0u, 1u, 2u, 4u, 9u, 11u, 99u, 101u, 999u, 1000u, 1001u, 10000u, 0x80000064u, 0xFFFFFFFFu
};
#define BAD_SPEED_COUNT ((uint32_t)(sizeof(bad_speeds) / sizeof(bad_speeds[0])))

/* LLR-NETIF-024, LLR-NETIF-101, LLR-NETIF-105: NETIF_A at each speed of the ES set is one
 * enet_start() call with that speed unchanged, its OK returned. */
static void test_start_ok(void)
{
    uint32_t i;
    for (i = 0u; i < ES_SPEED_COUNT; i++) {
        setUp();
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_start(NETIF_A, es_speeds[i]));
        TEST_ASSERT_EQUAL_UINT32(1u, calls.start);
        TEST_ASSERT_EQUAL_UINT32(1u, total_calls());
        TEST_ASSERT_EQUAL_UINT32(es_speeds[i], arg_speed);
    }
}

/* LLR-NETIF-024, LLR-NETIF-018: the driver's NOT_READY (not startable: never initialised,
 * started, stopped, halted, failed start) gives NOT_READY. */
static void test_start_not_ready(void)
{
    fake_rc = ENET_RC_NOT_READY;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_start(NETIF_A, 100u));
    TEST_ASSERT_EQUAL_UINT32(1u, calls.start);
    TEST_ASSERT_EQUAL_UINT32(1u, total_calls());
}

/* LLR-NETIF-024, LLR-NETIF-022, LLR-NETIF-111: a speed not in the ES set (also 1000) gives BAD_ARG
 * without a driver call (no hardware access, network state unchanged), whatever the driver would
 * return (BAD_ARG before NOT_READY); a start with a valid speed afterwards reaches the driver
 * (still startable). */
static void test_start_bad_speed(void)
{
    static const int32_t driver_rc[] = { ENET_RC_OK, ENET_RC_NOT_READY, ENET_RC_MDIO_TIMEOUT };
    const uint32_t rc_count = (uint32_t)(sizeof(driver_rc) / sizeof(driver_rc[0]));
    uint32_t i;
    uint32_t k;

    for (k = 0u; k < rc_count; k++) {
        fake_rc = driver_rc[k];
        for (i = 0u; i < BAD_SPEED_COUNT; i++) {
            TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_start(NETIF_A, bad_speeds[i]));
        }
    }
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
    fake_rc = ENET_RC_OK;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_start(NETIF_A, 100u));
    TEST_ASSERT_EQUAL_UINT32(1u, calls.start);
    TEST_ASSERT_EQUAL_UINT32(100u, arg_speed);
}

/* LLR-NETIF-103 (start), LLR-NETIF-024: table codes as the table, any other code from
 * enet_start() gives HW_ERROR (the driver's MDIO time-out: speed not applied). */
static void test_start_status_mapping(void)
{
    uint32_t i;
    for (i = 0u; i < ALL_ENET_RC_COUNT; i++) {
        fake_rc = all_enet_rc[i];
        TEST_ASSERT_EQUAL_INT32(expected_map(fake_rc, NETIF_RC_HW_ERROR),
                                netif_start(NETIF_A, 10u));
    }
    TEST_ASSERT_EQUAL_UINT32(ALL_ENET_RC_COUNT, calls.start);
    TEST_ASSERT_EQUAL_UINT32(ALL_ENET_RC_COUNT, total_calls());
    fake_rc = ENET_RC_MDIO_TIMEOUT;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_HW_ERROR, netif_start(NETIF_A, 100u));
}

/* LLR-NETIF-022 (start), LLR-NETIF-006, LLR-NETIF-007, LLR-NETIF-102: starts on bad and
 * unconfigured networks with valid and invalid speeds and each driver answer: the network code,
 * no driver call. */
static void test_start_check_order(void)
{
    static const int32_t driver_rc[] = { ENET_RC_OK, ENET_RC_NOT_READY };
    static const uint32_t speeds[] = { 100u, 0u, 0xFFFFFFFFu };
    const uint32_t rc_count = (uint32_t)(sizeof(driver_rc) / sizeof(driver_rc[0]));
    const uint32_t speed_count = (uint32_t)(sizeof(speeds) / sizeof(speeds[0]));
    uint32_t k;
    uint32_t s;

    for (k = 0u; k < rc_count; k++) {
        fake_rc = driver_rc[k];
        for (s = 0u; s < speed_count; s++) {
            TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_NET, netif_start(NETIF_COUNT, speeds[s]));
            TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_NET, netif_start(0xFFFFFFFFu, speeds[s]));
            TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_CONFIGURED, netif_start(NETIF_B, speeds[s]));
        }
    }
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
}

/*
 * LLR-NETIF-017, LLR-NETIF-023, LLR-NETIF-024: stop of an initialised, not started network is
 * passed to enet_stop() and returns OK (nothing discarded); a start after it reaches the driver,
 * whose NOT_READY (not startable after the stop) is returned. The binding keeps no state.
 */
static void test_stop_before_start(void)
{
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_init());
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_stop(NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, calls.init);
    TEST_ASSERT_EQUAL_UINT32(1u, calls.stop);
    TEST_ASSERT_EQUAL_UINT32(0u, calls.start);
    fake_rc = ENET_RC_NOT_READY;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_start(NETIF_A, 100u));
    TEST_ASSERT_EQUAL_UINT32(1u, calls.start);
    TEST_ASSERT_EQUAL_UINT32(3u, total_calls());
}

/* ------------------------------------------------------------------ stop */

/* LLR-NETIF-017, LLR-NETIF-101, LLR-NETIF-103: OK, STOP_ABORTED and other codes. */
static void test_stop_mapping(void)
{
    uint32_t i;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_stop(NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, calls.stop);
    TEST_ASSERT_EQUAL_UINT32(1u, total_calls());
    fake_rc = ENET_RC_STOP_ABORTED;
    fake_aborted = 3u;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_STOP_ABORTED, netif_stop(NETIF_A));
    for (i = 0u; i < ALL_ENET_RC_COUNT; i++) {
        fake_rc = all_enet_rc[i];
        TEST_ASSERT_EQUAL_INT32(expected_map(fake_rc, NETIF_RC_HW_ERROR), netif_stop(NETIF_A));
    }
}

/* ------------------------------------------------------------------ fatal stop */

/* LLR-NETIF-027, LLR-NETIF-109: one enet_fatal_stop() call (network A), no other driver call;
 * each call is passed on (no state in the binding). */
static void test_fatal_stop(void)
{
    netif_fatal_stop();
    TEST_ASSERT_EQUAL_UINT32(1u, calls.fatal_stop);
    TEST_ASSERT_EQUAL_UINT32(1u, total_calls());
    netif_fatal_stop();
    TEST_ASSERT_EQUAL_UINT32(2u, calls.fatal_stop);
    TEST_ASSERT_EQUAL_UINT32(2u, total_calls());
}


/* ------------------------------------------------------------------ start path */

/* ------------------------------------------------------------------ TX layout and start path */

/* TX layout of the tests (LLR-NETIF-116), network A only, slots of 16 bytes:
 * VL 0: 2 bodies of 100 bytes (stride 112): hdr 0, sn 16, bodies 32, 144; end 256.
 * VL 1: 1 body of 49 bytes (stride 64): hdr 256, sn 272, body 288; end 352.
 * VL 2: 3 bodies of 1499 bytes (stride 1504): hdr 352, sn 368, bodies 384, 1888, 3392; end 4896.
 * VL 3: bodies of 64 bytes up to the pool end: hdr 4896, sn 4912, bodies from 4928 (stride 64); its
 *       last slot ends at TX_POOL_BYTES exactly.
 * One layout per board reset (LLR-NETIF-044): the binding's layout is static and has no reset, so
 * the tests that need no layout run first (see main(); they check that none is placed). Every test
 * that needs the layout calls layout_use(), which places it on its first use, so such a test does
 * not depend on another one having run before it. */
#define T_VLS           4u
#define T_VL3_BODY0     4928u
static netif_tx_vl_need_t t_need[T_VLS];
static bool layout_placed;

/* Place table of the binding (LLR-NETIF-044, LLR-NETIF-116): T_PLACES smallest needs of one body of
 * 45 bytes, T_MIN_BYTES each (16 + 16 + 48), fit the pool and no more; the 32 bytes left over are
 * used up by two bodies of one slot unit more (49 bytes, stride 64). */
#define T_MIN_BYTES     80u
#define T_PLACES        (TX_POOL_BYTES / T_MIN_BYTES)
static netif_tx_vl_need_t many[T_PLACES + 1u];

/* T_PLACES + 1 smallest needs. */
static void many_init(void)
{
    uint32_t i;

    TEST_ASSERT_EQUAL_UINT32(9830u, T_PLACES);
    for (i = 0u; i <= T_PLACES; i++) {
        many[i] = (netif_tx_vl_need_t){ 0x1u, 1u, 45u };
    }
}

static void need_init(void)
{
    t_need[0] = (netif_tx_vl_need_t){ 0x1u, 2u, 100u };
    t_need[1] = (netif_tx_vl_need_t){ 0x1u, 1u, 49u };
    t_need[2] = (netif_tx_vl_need_t){ 0x1u, 3u, 1499u };
    t_need[3] = (netif_tx_vl_need_t){ 0x1u, (TX_POOL_BYTES - T_VL3_BODY0) / 64u, 64u };
}

/* The layout of the tests, placed on the first use (OK), then kept; t_need holds its needs. */
static void layout_use(void)
{
    need_init();
    if (!layout_placed) {
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_layout(t_need, T_VLS));
        layout_placed = true;
    }
}

/* Every piece pointer function returns NULL for every index (no layout, or nothing placed). */
static void check_no_pieces(void)
{
    uint32_t v;

    for (v = 0u; v < T_VLS; v++) {
        TEST_ASSERT_NULL(netif_tx_hdr(v, NETIF_A));
        TEST_ASSERT_NULL(netif_tx_sn(v, NETIF_A));
        TEST_ASSERT_NULL(netif_tx_body(v, 0u));
    }
}

/* LLR-NETIF-002: the start path codes are negative and distinct from every other code; the value -6
 * is not used. */
static void test_start_path_codes(void)
{
    static const int32_t codes[] = {
        NETIF_RC_OK, NETIF_RC_NOT_CONFIGURED, NETIF_RC_BAD_NET, NETIF_RC_BAD_ARG,
        NETIF_RC_BAD_LEN, NETIF_RC_QUEUE_FULL, NETIF_RC_NOT_READY,
        NETIF_RC_DELAYED, NETIF_RC_INIT_FAILED, NETIF_RC_HW_ERROR, NETIF_RC_LINK_READ_FAILED,
        NETIF_RC_STOP_ABORTED, NETIF_RC_TX_HELD, NETIF_RC_TX_FAILED, NETIF_RC_TX_LATE,
        NETIF_RC_TX_NOT_TAKEN, NETIF_RC_NO_MEMORY
    };
    const uint32_t count = (uint32_t)(sizeof(codes) / sizeof(codes[0]));
    uint32_t i;
    uint32_t j;

    TEST_ASSERT_EQUAL_INT32(0, NETIF_RC_OK);
    for (i = 1u; i < count; i++) {
        TEST_ASSERT_TRUE(codes[i] < 0);
        TEST_ASSERT_NOT_EQUAL(-6, codes[i]);
        for (j = 0u; j < i; j++) {
            TEST_ASSERT_NOT_EQUAL(codes[j], codes[i]);
        }
    }
}

/* LLR-NETIF-032, LLR-NETIF-042: NETIF_HDR_BYTES 14, NETIF_BODY_MIN/MAX_BYTES 45 and 1499, the
 * uint32_t members vl, body, body_len of netif_tx_frame_t and networks, bodies, body_bytes of
 * netif_tx_vl_need_t (the pointer types check the member types). */
static void test_frame_types(void)
{
    netif_tx_frame_t f;
    netif_tx_vl_need_t n;
    const uint32_t *p[6] = { &f.vl, &f.body, &f.body_len, &n.networks, &n.bodies,
                             &n.body_bytes };

    TEST_ASSERT_EQUAL_UINT32(14u, NETIF_HDR_BYTES);
    TEST_ASSERT_EQUAL_UINT32(45u, NETIF_BODY_MIN_BYTES);
    TEST_ASSERT_EQUAL_UINT32(1499u, NETIF_BODY_MAX_BYTES);
    f = (netif_tx_frame_t){ 1u, 2u, 3u };
    n = (netif_tx_vl_need_t){ 4u, 5u, 6u };
    TEST_ASSERT_EQUAL_UINT32(1u, *p[0]);
    TEST_ASSERT_EQUAL_UINT32(2u, *p[1]);
    TEST_ASSERT_EQUAL_UINT32(3u, *p[2]);
    TEST_ASSERT_EQUAL_UINT32(4u, *p[3]);
    TEST_ASSERT_EQUAL_UINT32(5u, *p[4]);
    TEST_ASSERT_EQUAL_UINT32(6u, *p[5]);
}

/* LLR-NETIF-045, LLR-NETIF-036: before any layout the piece pointers are NULL and a start on A is
 * BAD_ARG (no TX layout) without a driver call, *t_ref and *dropped unchanged. */
static void test_tx_no_layout(void)
{
    netif_tx_frame_t f = { 0u, 0u, 45u };
    uint32_t t_ref = 0xA5A5A5A5u;
    uint32_t dropped = 0xA5u;

    TEST_ASSERT_FALSE(layout_placed);
    check_no_pieces();
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
    TEST_ASSERT_EQUAL_HEX32(0xA5A5A5A5u, t_ref);
    TEST_ASSERT_EQUAL_HEX32(0xA5u, dropped);
}

/* LLR-NETIF-044, LLR-NETIF-116: BAD_ARG for vls NULL, vl_count 0, networks 0, with network B (not
 * configured) or a bit above the networks, bodies 0 (with any body_bytes: a transmit VL has a
 * transmit port), body_bytes outside 45..1499; BAD_ARG before NO_MEMORY. No effect: nothing placed,
 * no driver call. */
static void test_layout_bad_arg(void)
{
    static const netif_tx_vl_need_t bad[] = {
        { 0x0u, 1u, 100u }, { 0x2u, 1u, 100u }, { 0x3u, 1u, 100u }, { 0x5u, 1u, 100u },
        { 0x80000001u, 1u, 100u }, { 0x1u, 1u, 44u }, { 0x1u, 1u, 1500u }, { 0x1u, 1u, 0u },
        { 0x1u, 0xFFFFFFFFu, 0xFFFFFFFFu }, { 0x1u, 0u, 100u }, { 0x1u, 0u, 0u },
        { 0x1u, 0u, 0xFFFFFFFFu }
    };
    netif_tx_vl_need_t two[2];
    uint32_t i;

    need_init();
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_layout(NULL, 1u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_layout(t_need, 0u));
    for (i = 0u; i < (uint32_t)(sizeof(bad) / sizeof(bad[0])); i++) {
        two[0] = (netif_tx_vl_need_t){ 0x1u, 0xFFFFFFFFu, 1499u };     /* would not fit */
        two[1] = bad[i];
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_layout(two, 2u));
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_layout(&bad[i], 1u));
    }
    two[0] = (netif_tx_vl_need_t){ 0x1u, 1u, 45u };                   /* valid needs only */
    two[1] = (netif_tx_vl_need_t){ 0x1u, 0xFFFFFFFFu, 1499u };
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NO_MEMORY, netif_tx_layout(two, 2u));
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
    check_no_pieces();
}

/* LLR-NETIF-043, LLR-NETIF-116: NO_MEMORY, nothing placed, when the last slot ends above
 * TX_POOL_BYTES: the layout of the tests with one more body (16 x 4 bytes past the end), sums that
 * wrap in 32 bits (2^28 bodies of stride 48: 3 x 2^32), the largest bodies, T_PLACES VLs of the
 * largest bodies (vl_count T_PLACES passes the count check). */
static void test_layout_no_memory(void)
{
    netif_tx_vl_need_t big;
    uint32_t i;

    need_init();
    t_need[3].bodies++;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NO_MEMORY, netif_tx_layout(t_need, T_VLS));
    big = (netif_tx_vl_need_t){ 0x1u, 0x10000000u, 48u };
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NO_MEMORY, netif_tx_layout(&big, 1u));
    big = (netif_tx_vl_need_t){ 0x1u, 0xFFFFFFFFu, 1499u };
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NO_MEMORY, netif_tx_layout(&big, 1u));
    for (i = 0u; i < T_PLACES; i++) {
        many[i] = big;
    }
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NO_MEMORY, netif_tx_layout(many, T_PLACES));
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
    check_no_pieces();
}

/* LLR-NETIF-044, LLR-NETIF-116: vl_count above the place table, no layout placed: NO_MEMORY when
 * every need below the table size is valid (also vl_count 2^32 - 1, and with an invalid need right
 * above the table: not read), BAD_ARG first when one below it is not (the first, the last);
 * vl_count at the table size: BAD_ARG for the last need, NO_MEMORY by the sum when the last slot
 * ends 16 bytes past the pool. Nothing placed, no driver call. */
static void test_layout_count(void)
{
    static const uint32_t counts[] = { T_PLACES + 1u, T_PLACES + 2u, 0x80000000u, 0xFFFFFFFFu };
    const netif_tx_vl_need_t bad = { 0x0u, 1u, 45u };
    const netif_tx_vl_need_t good = { 0x1u, 1u, 45u };
    uint32_t i;

    TEST_ASSERT_FALSE(layout_placed);
    many_init();
    for (i = 0u; i < (uint32_t)(sizeof(counts) / sizeof(counts[0])); i++) {
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_NO_MEMORY, netif_tx_layout(many, counts[i]));
        many[T_PLACES] = bad;
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_NO_MEMORY, netif_tx_layout(many, counts[i]));
        many[T_PLACES] = good;
        many[T_PLACES - 1u] = bad;
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_layout(many, counts[i]));
        many[T_PLACES - 1u] = good;
        many[0] = bad;
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_layout(many, counts[i]));
        many[0] = good;
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_layout(NULL, counts[i]));
    }
    many[T_PLACES - 1u] = bad;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_layout(many, T_PLACES));
    many[T_PLACES - 1u].networks = 0x1u;
    many[T_PLACES - 1u].bodies = 2u;                /* 48 bytes more, 32 left */
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NO_MEMORY, netif_tx_layout(many, T_PLACES));
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
    check_no_pieces();
}

/* LLR-NETIF-043 to 045, LLR-NETIF-116, LLR-NETIF-117 (build NETIF_TEST_FULL_TABLE): as many VLs as
 * the place table holds, the last slot ending at TX_POOL_BYTES exactly, are placed: VL v at 80 x v,
 * the two last bodies of stride 64; NULL from vl_count on; a start of the last VL passes its
 * offsets to the driver. Then the order of the refusals with a layout placed: BAD_ARG for an
 * invalid need below the table size, else NOT_READY, also for a vl_count above the table. */
static void test_layout_full_table(void)
{
    const uint32_t last = T_PLACES - 1u;
    const uint32_t last_base = (T_PLACES * T_MIN_BYTES) - T_MIN_BYTES + 16u;
    netif_tx_frame_t f = { last, 0u, 49u };
    uint32_t t_ref = 0u;
    uint32_t dropped = 0u;
    uint32_t v;

    TEST_ASSERT_FALSE(layout_placed);
    many_init();
    many[last - 1u].body_bytes = 49u;
    many[last].body_bytes = 49u;
    TEST_ASSERT_EQUAL_UINT32(TX_POOL_BYTES, last_base + 32u + 64u);
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_layout(many, T_PLACES));
    layout_placed = true;
    for (v = 0u; v < last; v++) {
        TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[v * T_MIN_BYTES], netif_tx_hdr(v, NETIF_A));
        TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[(v * T_MIN_BYTES) + 16u], netif_tx_sn(v, NETIF_A));
        TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[(v * T_MIN_BYTES) + 32u], netif_tx_body(v, 0u));
        TEST_ASSERT_NULL(netif_tx_body(v, 1u));
    }
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[last_base], netif_tx_hdr(last, NETIF_A));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[last_base + 16u], netif_tx_sn(last, NETIF_A));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[TX_POOL_BYTES - 64u], netif_tx_body(last, 0u));
    TEST_ASSERT_NULL(netif_tx_hdr(T_PLACES, NETIF_A));
    TEST_ASSERT_NULL(netif_tx_sn(T_PLACES, NETIF_A));
    TEST_ASSERT_NULL(netif_tx_body(T_PLACES, 0u));
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    TEST_ASSERT_EQUAL_UINT32(last_base, arg_hdr_off);
    TEST_ASSERT_EQUAL_UINT32(last_base + 16u, arg_sn_off);
    TEST_ASSERT_EQUAL_UINT32(TX_POOL_BYTES - 64u, arg_body_off);
    f.vl = T_PLACES;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));

    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_tx_layout(many, T_PLACES));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_tx_layout(many, T_PLACES + 1u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_tx_layout(many, 0xFFFFFFFFu));
    many[T_PLACES].networks = 0u;                   /* above the table: not read */
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_tx_layout(many, T_PLACES + 1u));
    many[last].networks = 0u;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_layout(many, T_PLACES));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_layout(many, T_PLACES + 1u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_layout(many, 0u));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[last_base], netif_tx_hdr(last, NETIF_A));
}

/* LLR-NETIF-043, LLR-NETIF-044, LLR-NETIF-116, LLR-NETIF-117, LLR-NETIF-045: the layout of the
 * tests (last slot ending at TX_POOL_BYTES) is placed: OK, the pieces at the pool offsets of the
 * comment above as addresses of mmu_tx_pool (slots of 16, VL after VL, no overlap); a second call
 * returns NOT_READY (also with a need that would not fit), its BAD_ARG still first; the layout
 * unchanged. */
static void test_layout_place(void)
{
    netif_tx_vl_need_t big = { 0x1u, 0xFFFFFFFFu, 1499u };
    uint32_t last;

    TEST_ASSERT_EQUAL_HEX32(0u, (TX_POOL_BYTES - T_VL3_BODY0) % 64u);
    layout_use();
    last = t_need[3].bodies - 1u;
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[0], netif_tx_hdr(0u, NETIF_A));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[16], netif_tx_sn(0u, NETIF_A));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[32], netif_tx_body(0u, 0u));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[144], netif_tx_body(0u, 1u));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[256], netif_tx_hdr(1u, NETIF_A));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[272], netif_tx_sn(1u, NETIF_A));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[288], netif_tx_body(1u, 0u));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[352], netif_tx_hdr(2u, NETIF_A));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[368], netif_tx_sn(2u, NETIF_A));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[384], netif_tx_body(2u, 0u));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[1888], netif_tx_body(2u, 1u));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[3392], netif_tx_body(2u, 2u));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[4896], netif_tx_hdr(3u, NETIF_A));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[4912], netif_tx_sn(3u, NETIF_A));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[T_VL3_BODY0], netif_tx_body(3u, 0u));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[TX_POOL_BYTES - 64u], netif_tx_body(3u, last));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_tx_layout(t_need, T_VLS));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_tx_layout(&big, 1u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_layout(NULL, 1u));
    TEST_ASSERT_EQUAL_PTR(&mmu_tx_pool[4896], netif_tx_hdr(3u, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
}

/* LLR-NETIF-045, LLR-NETIF-117: NULL for vl not below vl_count, net not a network of vl (B, and
 * values from NETIF_COUNT), body not below the bodies of vl (also VL 1 of one body); no driver
 * call. */
static void test_piece_pointers_null(void)
{
    layout_use();
    TEST_ASSERT_NULL(netif_tx_hdr(T_VLS, NETIF_A));
    TEST_ASSERT_NULL(netif_tx_sn(T_VLS, NETIF_A));
    TEST_ASSERT_NULL(netif_tx_body(T_VLS, 0u));
    TEST_ASSERT_NULL(netif_tx_hdr(0xFFFFFFFFu, NETIF_A));
    TEST_ASSERT_NULL(netif_tx_hdr(0u, NETIF_B));
    TEST_ASSERT_NULL(netif_tx_sn(0u, NETIF_B));
    TEST_ASSERT_NULL(netif_tx_hdr(0u, NETIF_COUNT));
    TEST_ASSERT_NULL(netif_tx_sn(0u, 0xFFFFFFFFu));
    TEST_ASSERT_NULL(netif_tx_body(0u, 2u));
    TEST_ASSERT_NULL(netif_tx_body(1u, 1u));
    TEST_ASSERT_NULL(netif_tx_body(2u, 3u));
    TEST_ASSERT_NULL(netif_tx_body(3u, t_need[3].bodies));
    TEST_ASSERT_NULL(netif_tx_body(3u, 0xFFFFFFFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
}

/* LLR-NETIF-113, LLR-NETIF-033, LLR-NETIF-049: one enet_tx_start() call with the pool offsets of
 * the pieces of (vl, body), body_len, deadline, t_ref and dropped unchanged; the driver's start
 * reference and dropped report returned. */
static void test_tx_start_arguments(void)
{
    netif_tx_frame_t f = { 2u, 1u, 1499u };
    uint32_t t_ref = 0u;
    uint32_t dropped = 0xA5u;

    layout_use();
    fake_t_ref = 0x12345678u;
    fake_dropped = 1u;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK,
                            netif_tx_start(NETIF_A, &f, 0xCAFE0001u, &t_ref, &dropped));
    TEST_ASSERT_EQUAL_UINT32(1u, calls.tx_start);
    TEST_ASSERT_EQUAL_UINT32(1u, total_calls());
    TEST_ASSERT_EQUAL_UINT32(352u, arg_hdr_off);
    TEST_ASSERT_EQUAL_UINT32(1888u, arg_body_off);
    TEST_ASSERT_EQUAL_UINT32(1499u, arg_body_len);
    TEST_ASSERT_EQUAL_UINT32(368u, arg_sn_off);
    TEST_ASSERT_EQUAL_HEX32(0xCAFE0001u, arg_deadline);
    TEST_ASSERT_EQUAL_PTR(&t_ref, arg_t_ref);
    TEST_ASSERT_EQUAL_PTR(&dropped, arg_dropped);
    TEST_ASSERT_EQUAL_HEX32(0x12345678u, t_ref);
    TEST_ASSERT_EQUAL_UINT32(1u, dropped);

    f = (netif_tx_frame_t){ 3u, t_need[3].bodies - 1u, 45u };      /* last slot of the pool */
    fake_dropped = 0u;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_start(NETIF_A, &f, 7u, &t_ref, &dropped));
    TEST_ASSERT_EQUAL_UINT32(4896u, arg_hdr_off);
    TEST_ASSERT_EQUAL_UINT32(TX_POOL_BYTES - 64u, arg_body_off);
    TEST_ASSERT_EQUAL_UINT32(45u, arg_body_len);
    TEST_ASSERT_EQUAL_UINT32(4912u, arg_sn_off);
    TEST_ASSERT_EQUAL_UINT32(0u, dropped);
    f = (netif_tx_frame_t){ 1u, 1u, 45u };          /* body outside VL 1: BAD_ARG, see below */
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_start(NETIF_A, &f, 7u, &t_ref, &dropped));
    TEST_ASSERT_EQUAL_UINT32(2u, calls.tx_start);
}

/* LLR-NETIF-036, LLR-NETIF-049, LLR-NETIF-034, LLR-NETIF-113: BAD_ARG without a driver call, *t_ref
 * and *dropped unchanged, for frame, t_ref or dropped NULL, vl or body not in the layout and
 * body_len above body_bytes (also above 1499: BAD_ARG before BAD_LEN), whatever code the driver
 * would return; then BAD_LEN (body_len below 45) without a driver call, *dropped 0. */
static void test_tx_start_bad_arg_len(void)
{
    static const netif_tx_frame_t bad[] = {
        { T_VLS, 0u, 45u }, { 0xFFFFFFFFu, 0u, 45u }, { 0u, 2u, 45u }, { 1u, 1u, 45u },
        { 2u, 3u, 45u }, { 0u, 0u, 101u }, { 0u, 0u, 0xFFFFFFFFu }, { 2u, 0u, 1500u },
        { 0u, 0xFFFFFFFFu, 44u }, { 1u, 0u, 50u }
    };
    netif_tx_frame_t f = { 0u, 0u, 45u };
    uint32_t t_ref = 0xA5A5A5A5u;
    uint32_t dropped = 0xA5u;
    uint32_t i;
    uint32_t k;

    layout_use();
    for (k = 0u; k < ALL_ENET_RC_COUNT; k++) {
        fake_rc = all_enet_rc[k];
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG,
                                netif_tx_start(NETIF_A, NULL, 0u, &t_ref, &dropped));
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_start(NETIF_A, &f, 0u, NULL, &dropped));
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_start(NETIF_A, &f, 0u, &t_ref, NULL));
        for (i = 0u; i < (uint32_t)(sizeof(bad) / sizeof(bad[0])); i++) {
            TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG,
                                    netif_tx_start(NETIF_A, &bad[i], 0u, &t_ref, &dropped));
        }
    }
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
    TEST_ASSERT_EQUAL_HEX32(0xA5A5A5A5u, t_ref);
    TEST_ASSERT_EQUAL_HEX32(0xA5u, dropped);
    f = (netif_tx_frame_t){ 0u, 1u, 44u };
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_LEN, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    TEST_ASSERT_EQUAL_UINT32(0u, dropped);
    dropped = 0xA5u;
    f.body_len = 0u;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_LEN, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    TEST_ASSERT_EQUAL_UINT32(0u, dropped);
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
    TEST_ASSERT_EQUAL_HEX32(0xA5A5A5A5u, t_ref);
}

/* LLR-NETIF-036, LLR-NETIF-038, LLR-NETIF-006, LLR-NETIF-007, LLR-NETIF-102: start and left on
 * bad and unconfigured networks, also with NULL arguments, for every driver code: BAD_NET or
 * NOT_CONFIGURED, no driver call, *t_ref and *dropped unchanged. */
static void test_tx_start_left_check_order(void)
{
    netif_tx_frame_t f = { 0u, 0u, 45u };
    static const netif_id_t bad[] = { NETIF_COUNT, 3u, 0xFFFFFFFFu };
    const uint32_t bad_count = (uint32_t)(sizeof(bad) / sizeof(bad[0]));
    uint32_t t_ref = 0xA5A5A5A5u;
    uint32_t dropped = 0xA5u;
    uint32_t i;
    uint32_t k;

    for (k = 0u; k < ALL_ENET_RC_COUNT; k++) {
        fake_rc = all_enet_rc[k];
        for (i = 0u; i < bad_count; i++) {
            TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_NET,
                                    netif_tx_start(bad[i], &f, 0u, &t_ref, &dropped));
            TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_NET, netif_tx_start(bad[i], NULL, 0u, NULL, NULL));
            TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_NET, netif_tx_left(bad[i]));
        }
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_CONFIGURED,
                                netif_tx_start(NETIF_B, &f, 0u, &t_ref, &dropped));
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_CONFIGURED,
                                netif_tx_start(NETIF_B, NULL, 0u, NULL, NULL));
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_CONFIGURED, netif_tx_left(NETIF_B));
    }
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
    TEST_ASSERT_EQUAL_HEX32(0xA5A5A5A5u, t_ref);
    TEST_ASSERT_EQUAL_HEX32(0xA5u, dropped);
}

/* LLR-NETIF-114, LLR-NETIF-034, LLR-NETIF-036, LLR-NETIF-049: every enet_tx_start() code mapped as
 * the table (TX_NOT_TAKEN, TX_LATE; TX_BUSY QUEUE_FULL; ENET_RC_BUS_ERROR, the halt, HW_ERROR), any
 * other code HW_ERROR; *t_ref written only for OK, *dropped 0 before the driver call and the
 * driver's report for every code but its BAD_ARG, one call each. */
static void test_tx_start_status_mapping(void)
{
    netif_tx_frame_t f = { 0u, 0u, 45u };
    uint32_t t_ref;
    uint32_t dropped;
    uint32_t i;

    layout_use();
    fake_t_ref = 77u;
    fake_dropped = 1u;
    for (i = 0u; i < ALL_ENET_RC_COUNT; i++) {
        t_ref = 0xA5A5A5A5u;
        dropped = 0xA5u;
        fake_rc = all_enet_rc[i];
        TEST_ASSERT_EQUAL_INT32(expected_start_map(fake_rc),
                                netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
        TEST_ASSERT_EQUAL_HEX32((fake_rc == ENET_RC_OK) ? 77u : 0xA5A5A5A5u, t_ref);
        /* the binding's argument checks passed: 0 before the driver call (LLR-NETIF-049) */
        TEST_ASSERT_EQUAL_HEX32((fake_rc == ENET_RC_BAD_ARG) ? 0u : 1u, dropped);
    }
    TEST_ASSERT_EQUAL_UINT32(ALL_ENET_RC_COUNT, calls.tx_start);
    TEST_ASSERT_EQUAL_UINT32(ALL_ENET_RC_COUNT, total_calls());
    /* the named rows once more, explicitly */
    fake_rc = ENET_RC_DATA_SYNC_TIMEOUT;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_QUEUE_FULL, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    fake_rc = ENET_RC_TX_BUSY;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_QUEUE_FULL, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    fake_rc = ENET_RC_TX_HELD;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_TX_HELD, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    fake_rc = ENET_RC_TX_LATE;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_TX_LATE, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    fake_rc = ENET_RC_TX_NOT_TAKEN;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_TX_NOT_TAKEN,
                            netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    fake_rc = ENET_RC_BUS_ERROR;        /* halt (LLR-ENET-088): HW_ERROR, LLR-NETIF-036 */
    t_ref = 0xA5A5A5A5u;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_HW_ERROR, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    TEST_ASSERT_EQUAL_HEX32(0xA5A5A5A5u, t_ref);
    fake_rc = ENET_RC_RING_FULL;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_HW_ERROR, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    fake_rc = (int32_t)-99;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_HW_ERROR, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
}

/* LLR-NETIF-015, LLR-NETIF-016, LLR-NETIF-036, LLR-NETIF-047, HLR-TX-016: after a link read down, a
 * failed one or one up, a submit and a start reach the driver alike, without a further link read:
 * the binding keeps no link state. */
static void test_transmit_after_link_read(void)
{
    static const int32_t link_rc[3] = { ENET_RC_OK, ENET_RC_MDIO_TIMEOUT, ENET_RC_OK };
    const uint8_t frame[60] = { 0u };
    netif_tx_frame_t f = { 0u, 0u, 45u };
    uint32_t i;

    layout_use();
    for (i = 0u; i < 3u; i++) {
        uint32_t t_ref = 0u;
        uint32_t dropped = 0xA5u;
        bool up = (i != 2u);

        fake_rc = link_rc[i];
        fake_up = (i == 2u);
        TEST_ASSERT_EQUAL_INT32((i == 1u) ? NETIF_RC_LINK_READ_FAILED : NETIF_RC_OK,
                                netif_link(NETIF_A, &up));
        TEST_ASSERT_EQUAL(i == 2u, up);
        fake_rc = ENET_RC_OK;
        fake_t_ref = 10u + i;
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_submit(NETIF_A, frame, 60u));
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
        TEST_ASSERT_EQUAL_UINT32(10u + i, t_ref);
        TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_left(NETIF_A));
        TEST_ASSERT_EQUAL_UINT32(i + 1u, calls.submit);
        TEST_ASSERT_EQUAL_UINT32(i + 1u, calls.tx_start);
        TEST_ASSERT_EQUAL_UINT32(i + 1u, calls.link);
    }
}

/* LLR-NETIF-113, LLR-NETIF-114, LLR-NETIF-037, LLR-NETIF-038: one enet_tx_left() call per call,
 * its code mapped as the table (OK, TX_NOT_TAKEN, TX_HELD, TX_FAILED, NOT_READY, BUS_ERROR
 * HW_ERROR and the others). */
static void test_tx_left_pass_through(void)
{
    uint32_t i;

    for (i = 0u; i < ALL_ENET_RC_COUNT; i++) {
        fake_rc = all_enet_rc[i];
        TEST_ASSERT_EQUAL_INT32(expected_start_map(fake_rc), netif_tx_left(NETIF_A));
        TEST_ASSERT_EQUAL_UINT32(i + 1u, calls.tx_left);
    }
    TEST_ASSERT_EQUAL_UINT32(ALL_ENET_RC_COUNT, total_calls());
    fake_rc = ENET_RC_OK;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_left(NETIF_A));
    fake_rc = ENET_RC_TX_NOT_TAKEN;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_TX_NOT_TAKEN, netif_tx_left(NETIF_A));
    fake_rc = ENET_RC_TX_HELD;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_TX_HELD, netif_tx_left(NETIF_A));
    fake_rc = ENET_RC_TX_FAILED;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_TX_FAILED, netif_tx_left(NETIF_A));
    fake_rc = ENET_RC_NOT_READY;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_tx_left(NETIF_A));
    fake_rc = ENET_RC_BUS_ERROR;        /* halt (LLR-ENET-088): HW_ERROR, LLR-NETIF-038 */
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_HW_ERROR, netif_tx_left(NETIF_A));
}

/* Schedule-level calls of the fake enet_stop() (stop_preempted): a start and a left on A. */
static void stop_preempt(void)
{
    netif_tx_frame_t f = { 0u, 0u, 45u };
    uint32_t t_ref = 0u;
    uint32_t dropped = 0xA5u;
    const uint32_t before = calls.tx_start + calls.tx_left;

    preempt_start_rc = netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped);
    preempt_left_rc = netif_tx_left(NETIF_A);
    preempt_driver_calls = calls.tx_start + calls.tx_left - before;
    TEST_ASSERT_EQUAL_UINT32(0u, dropped);
}

/* LLR-NETIF-118, LLR-NETIF-047: netif_stop(A) sets the stop mark before enet_stop(): a start and a
 * left preempting it inside enet_stop() answer NOT_READY without a driver call (*dropped 0); after
 * the stop too, the argument and length checks still first (BAD_ARG, BAD_LEN); netif_start() does
 * not clear it; netif_init() does: the driver is called again. */
static void test_stop_mark(void)
{
    netif_tx_frame_t f = { 0u, 0u, 45u };
    uint32_t t_ref = 0u;
    uint32_t dropped = 0xA5u;

    layout_use();
    stop_preempted = true;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_stop(NETIF_A));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, preempt_start_rc);
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, preempt_left_rc);
    TEST_ASSERT_EQUAL_UINT32(0u, preempt_driver_calls);
    stop_preempted = false;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    TEST_ASSERT_EQUAL_UINT32(0u, dropped);
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_tx_left(NETIF_A));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_ARG, netif_tx_start(NETIF_A, NULL, 0u, &t_ref, &dropped));
    f.body_len = 44u;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_BAD_LEN, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    f.body_len = 45u;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_start(NETIF_A, 100u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    TEST_ASSERT_EQUAL_UINT32(0u, calls.tx_start + calls.tx_left);
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_init());
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_left(NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(2u, calls.tx_start + calls.tx_left);
}

/* LLR-NETIF-040, LLR-NETIF-113: the binding keeps no path state; it passes the driver's
 * NOT_READY of the other path through unchanged in every path function (mapping and pass-through
 * only: the latch itself is a path model of the fake here and is tested on the real driver by
 * test_enet, LLR-ENET-077): start path first, then submit and poll NOT_READY, start and left go
 * on; a new netif_start() sets the path again; queue path first, then start and left NOT_READY. */
static void test_tx_path_latch(void)
{
    netif_tx_frame_t f = { 0u, 0u, 45u };
    const uint8_t frame[60] = { 0u };
    netif_tx_status_t st = { 7u, 7u, 7u };
    uint32_t t_ref = 0u;
    uint32_t dropped = 0u;

    layout_use();
    path_model = true;
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_start(NETIF_A, 100u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_tx_submit(NETIF_A, frame, 60u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_tx_poll(NETIF_A, &st));
    TEST_ASSERT_EQUAL_UINT32(7u, st.completed);
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_left(NETIF_A));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));

    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_start(NETIF_A, 10u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_submit(NETIF_A, frame, 60u));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_tx_start(NETIF_A, &f, 0u, &t_ref, &dropped));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_NOT_READY, netif_tx_left(NETIF_A));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_poll(NETIF_A, &st));
    TEST_ASSERT_EQUAL_INT32(NETIF_RC_OK, netif_tx_submit(NETIF_A, frame, 60u));
}

/* ------------------------------------------------------------------ queries */

/* The constant queries: ES set and configured networks. */
static void check_queries(uint32_t speeds, uint32_t networks)
{
    TEST_ASSERT_EQUAL_HEX32(speeds, netif_supported_speeds());
    TEST_ASSERT_EQUAL_HEX32(networks, netif_configured());
}

/* Calls the constant queries in every network state reached by the driver calls below and
 * checks the same values each time (sabrelite-1port: ES set 10, 100; network A only); returns the
 * number of driver calls made by the state changes (the queries make none). */
static uint32_t queries_in_every_state(uint32_t speeds, uint32_t networks)
{
    check_queries(speeds, networks);            /* before netif_init() */
    fake_rc = ENET_RC_PHY_ID;                   /* failed init: network not ready */
    (void)netif_init();
    check_queries(speeds, networks);
    fake_rc = ENET_RC_OK;
    (void)netif_init();                         /* initialised, startable */
    check_queries(speeds, networks);
    (void)netif_start(NETIF_A, 100u);           /* started */
    check_queries(speeds, networks);
    fake_rc = ENET_RC_MDIO_TIMEOUT;             /* failed start: not startable */
    (void)netif_start(NETIF_A, 10u);
    check_queries(speeds, networks);
    fake_rc = ENET_RC_OK;
    (void)netif_stop(NETIF_A);                  /* stopped */
    netif_fatal_stop();                         /* halted */
    check_queries(speeds, networks);
    return 6u;                                  /* init, init, start, start, stop, fatal stop */
}

/* LLR-NETIF-030, LLR-NETIF-111: netif_supported_speeds() compared with NETIF_SPEED_10 |
 * NETIF_SPEED_100 (non-zero, no other bit, NETIF_SPEED_1000 clear), no driver call, and asked
 * again in each network state. */
static void test_supported_speeds(void)
{
    const uint32_t all = NETIF_SPEED_10 | NETIF_SPEED_100;
    uint32_t driver_calls;

    TEST_ASSERT_EQUAL_HEX32(all, netif_supported_speeds());
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
    TEST_ASSERT_NOT_EQUAL(0u, netif_supported_speeds());
    TEST_ASSERT_EQUAL_HEX32(0u, netif_supported_speeds() & ~all);
    TEST_ASSERT_EQUAL_HEX32(0u, netif_supported_speeds() & NETIF_SPEED_1000);
    driver_calls = queries_in_every_state(all, 0x1u);
    TEST_ASSERT_EQUAL_UINT32(driver_calls, total_calls());     /* the state changes only */
}

/* LLR-NETIF-031, LLR-NETIF-112: netif_configured() compared with 0x1 (the NETIF_A bit, the
 * NETIF_B bit clear, LLR-NETIF-102), no driver call, and asked again in each network state. */
static void test_configured_networks(void)
{
    uint32_t driver_calls;

    TEST_ASSERT_EQUAL_HEX32(0x1u, netif_configured());
    TEST_ASSERT_EQUAL_HEX32(1u << NETIF_A, netif_configured());
    TEST_ASSERT_EQUAL_HEX32(0u, netif_configured() & (1u << NETIF_B));
    TEST_ASSERT_EQUAL_UINT32(0u, total_calls());
    driver_calls = queries_in_every_state(NETIF_SPEED_10 | NETIF_SPEED_100, 0x1u);
    TEST_ASSERT_EQUAL_UINT32(driver_calls, total_calls());     /* the state changes only */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_init_ok);
    RUN_TEST(test_init_failure);
    RUN_TEST(test_bad_net);
    RUN_TEST(test_net_b_not_configured);
    RUN_TEST(test_submit_arguments);
    RUN_TEST(test_submit_status_mapping);
    RUN_TEST(test_submit_len_out_of_range_rejected);
    RUN_TEST(test_submit_len_bounds_accepted);
    RUN_TEST(test_submit_net_b_before_len_check);
    RUN_TEST(test_submit_check_order);
    RUN_TEST(test_poll_link_stop_check_order);
    RUN_TEST(test_poll_counts);
    RUN_TEST(test_poll_error_flags);
    RUN_TEST(test_poll_bus_error);
    RUN_TEST(test_poll_status_mapping);
    RUN_TEST(test_poll_null_status);
    RUN_TEST(test_link_state);
    RUN_TEST(test_link_read_failed);
    RUN_TEST(test_link_not_ready_and_null);
    RUN_TEST(test_start_ok);
    RUN_TEST(test_start_not_ready);
    RUN_TEST(test_start_bad_speed);
    RUN_TEST(test_start_status_mapping);
    RUN_TEST(test_start_check_order);
    RUN_TEST(test_stop_before_start);
    RUN_TEST(test_stop_mapping);
    RUN_TEST(test_fatal_stop);
    RUN_TEST(test_start_path_codes);
    RUN_TEST(test_frame_types);
    RUN_TEST(test_supported_speeds);
    RUN_TEST(test_configured_networks);
    RUN_TEST(test_tx_start_left_check_order);
    RUN_TEST(test_tx_left_pass_through);
    /* before any layout (one per run, LLR-NETIF-044) */
    RUN_TEST(test_tx_no_layout);
    RUN_TEST(test_layout_bad_arg);
    RUN_TEST(test_layout_no_memory);
    RUN_TEST(test_layout_count);
    if (NETIF_TEST_FULL_TABLE != 0) {
        RUN_TEST(test_layout_full_table);
    } else {
        /* places the layout of the tests; the tests below use it */
        RUN_TEST(test_layout_place);
        RUN_TEST(test_piece_pointers_null);
        RUN_TEST(test_tx_start_arguments);
        RUN_TEST(test_tx_start_bad_arg_len);
        RUN_TEST(test_tx_start_status_mapping);
        RUN_TEST(test_transmit_after_link_read);
        RUN_TEST(test_stop_mark);
        RUN_TEST(test_tx_path_latch);
    }
    return UNITY_END();
}
