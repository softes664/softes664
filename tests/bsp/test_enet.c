/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: ENET driver start (LLR-ENET-021, 073, 075), start path (LLR-ENET-077..093), the
 * stop with its wait in enet_stop() and enet_init() (LLR-ENET-022, 070, 095) and the fatal stop
 * (LLR-ENET-074), failing steps of the init (LLR-ENET-020, 023, 025), MDIO access (LLR-ENET-010,
 * 024), copy, refusals, time-outs and events of the submit path (LLR-ENET-034, 035, 037, 038, 041
 * to 044, 046, 052, 054 to 056) (bsp/imx6q-sabrelite/enet/enet.c and its part files).
 *
 * enet.c is compiled with the fake register file (tests/bsp/fake/regs.h, pre-included: register
 * model and access log) and linked with the real ring module (enet_ring.c) and MDIO helper
 * (mdio_frame.c) and with link-time fakes of its other collaborators defined here: barriers
 * (barrier_dsb(), barrier_dmb()), l2c_sync(), timer_*, clock_get(), ksz9021_* and enet_dma_* (the
 * descriptor ring is an array of this file). Barriers, syncs and counter reads are added to the
 * access log, so the log is the order of every access of a start; each barrier and sync entry
 * carries the R bits of the three descriptors of the frame at that moment.
 *
 * The pieces of a frame are offsets in the TX pool (mmu.h TX_POOL_BYTES); the driver writes
 * MMU_TX_POOL_BASE + offset into a descriptor and reads no piece memory, so the test needs no
 * memory at the pool address: the descriptors are an array of this file.
 */
/* The fake register file (regs.h of tests/bsp/fake/, its model and log API) comes by the -include
 * of the test build, like for enet.c. */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "unity.h"
#include "barrier.h"
#include "clock.h"
#include "enet.h"
#include "enet_dma.h"
#include "enet_ring.h"
#include "ksz9021.h"
#include "l2c.h"
#include "mmu.h"
#include "timer.h"

/* ENET registers used by the checks (RM 23.5). */
#define T_ENET_TDAR     0x02188014u
#define T_ENET_ECR      0x02188024u
#define T_ENET_EIR      0x02188004u
#define T_ENET_RCR      0x02188084u
#define T_ENET_TCR      0x021880C4u
#define T_ENET_TFWR     0x02188144u
#define T_ENET_MMFR     0x02188040u
#define T_ENET_MSCR     0x02188044u
#define T_ENET_FIRST    0x02188000u     /* ENET register block (RM 23.5) */
#define T_ENET_LAST     0x021887FCu
#define T_GPIO3_DR      0x020A4000u     /* PHY reset line: GPIO3_IO23 (RM ch. 28) */
#define T_PHY_RESET     ((uint32_t)1u << 23)
#define T_TDAR_ACTIVE   ((uint32_t)1u << 24)
#define T_ECR_ETHEREN   ((uint32_t)1u << 1)
#define T_ECR_RESET     ((uint32_t)1u << 0)
#define T_EIR_GRA       ((uint32_t)1u << 28)    /* graceful stop complete (W1C) */
#define T_EIR_TXF       ((uint32_t)1u << 27)    /* frame, buffer transmitted (W1C) */
#define T_EIR_TXB       ((uint32_t)1u << 26)
#define T_EIR_MII       ((uint32_t)1u << 23)    /* MDIO frame done (W1C) */
#define T_EIR_EBERR     ((uint32_t)1u << 22)    /* ethernet bus error (W1C) */
#define T_EIR_LC        ((uint32_t)1u << 21)    /* late collision, retry limit, underrun (W1C) */
#define T_EIR_RL        ((uint32_t)1u << 20)
#define T_EIR_UN        ((uint32_t)1u << 19)
/* ECR of enet_start() (RM 23.5.5): reserved bits 31..28, DBSWP (8), EN1588 (4), ETHEREN (1);
 * SPEED (5), RXC_DLY, TXC_DLY and the other bits 0. */
#define T_ECR_STARTED   0xF0000112u

#define T_RING          ENET_TX_RING_SIZE
#define T_POOL          TX_POOL_BYTES

/* ------------------------------------------------------------------ fakes */

static enet_ring_bd_t ring[T_RING];
static uint32_t watch_p;        /* first position of the frame whose R bits the log records */
static int32_t sync_rc[8];      /* l2c_sync() result per call of a test step (index = call no.) */
static uint32_t sync_calls;
static uint32_t dsb_calls;
static uint32_t dsb_clear_r_at; /* DSB call (1-based) that clears R of desc[watch_p]; 0 none */
static uint32_t fake_ticks;
static bool fake_link;          /* ksz9021_link() result */
static int32_t fake_link_rc;    /* ksz9021_link() code; *up written only for KSZ9021_RC_OK */
static uint32_t link_reads;     /* ksz9021_link() calls */
static uint32_t link_speed;     /* speed of the last one */
static int32_t fake_power_up_rc;    /* ksz9021_power_up() code */
static int32_t fake_set_speed_rc;   /* ksz9021_set_speed() code */
static int32_t fake_check_id_rc;    /* ksz9021_check_id() code */
static int32_t fake_set_skew_rc;    /* ksz9021_set_skew() code */
static int32_t fake_power_down_rc;  /* ksz9021_power_down() code */
static uint32_t fake_ipg_hz;        /* clock_get() IPG clock */
static int32_t mii_rc;              /* result of the wait for EIR MII */
static ksz9021_skew_t skew_set;     /* values of the last ksz9021_set_skew() */

/* The MAC sending: frames whose end comes with the counter. A frame ends mac_t ticks after the
 * arming: the MAC clears R in its descriptors, bdu_after ticks later it sets BDU (last update, RM
 * Table 23-37). Nothing is written once ETHEREN is clear: a frame not ended then is cut (RM
 * 23.5.5). */
typedef struct {
    uint32_t p;             /* first descriptor */
    uint32_t descs;
    uint32_t mac_t;
    uint32_t bdu_after;
} mac_frame_t;

#define T_NEVER         0x40000000u

static mac_frame_t mac_frame[ENET_TX_RING_SIZE];
static uint32_t mac_frames;     /* 0: no frame ends by the counter */
static uint32_t mac_t0;         /* counter at the arming */
static uint32_t tick_step;      /* the counter advances by it after each read */
static uint32_t tick_calls;
static int32_t reset_rc;        /* result of the wait for the end of ECR RESET */
static uint32_t reset_waits;    /* these waits */
static uint16_t reset_len;      /* length in descriptor 0 at the last of them: 0 once set up anew */
static bool try_in_wait;        /* each counter read first tries a start and a submit */
static uint32_t dmb_calls;
static uint32_t dmb_set_r_at;   /* DMB call (1-based) that sets R of desc[watch_p]; 0 none */
static uint32_t dmb_clear_r_at; /* DMB call (1-based) that clears R of desc[watch_p]; 0 none */
static uint32_t dmb_release_at; /* DMB call (1-based) at which the MAC has released the frame at
                                 * watch_p while TDAR still reads 1; 0 none */
static enet_ring_bd_t ring_at_dsb1[T_RING];     /* ring at the first DSB of a test step */

/* addr of the FAKE_EV_CALL log entries (value: argument; of the wait for EIR MII: its bound). */
#define T_CALL_POWER_UP     1u
#define T_CALL_DELAY_US     2u
#define T_CALL_SET_SPEED    3u
#define T_CALL_CHECK_ID     4u
#define T_CALL_SET_SKEW     5u
#define T_CALL_POWER_DOWN   6u
#define T_CALL_MII_WAIT     7u

static void mac_done(uint32_t p);

static uint32_t r_bits(void)
{
    uint32_t v = 0u;
    uint32_t k;

    for (k = 0u; k < 3u; k++) {
        if ((ring[(watch_p + k) % T_RING].status & ENET_RING_BD_R) != 0u) {
            v |= (uint32_t)1u << k;
        }
    }
    return v;
}

void barrier_dsb(void)
{
    dsb_calls++;
    if (dsb_calls == 1u) {
        memcpy(ring_at_dsb1, ring, sizeof(ring));
    }
    if (dsb_calls == dsb_clear_r_at) {
        ring[watch_p].status = (uint16_t)(ring[watch_p].status & ~ENET_RING_BD_R);
    }
    fake_log_add(FAKE_EV_DSB, 0u, r_bits());
}

void barrier_dmb(void)
{
    dmb_calls++;
    if (dmb_calls == dmb_set_r_at) {
        ring[watch_p].status = (uint16_t)(ring[watch_p].status | ENET_RING_BD_R);
    }
    if (dmb_calls == dmb_clear_r_at) {
        ring[watch_p].status = (uint16_t)(ring[watch_p].status & ~ENET_RING_BD_R);
    }
    if (dmb_calls == dmb_release_at) {
        mac_done(watch_p);
        fake_reg_set(T_ENET_TDAR, T_TDAR_ACTIVE);
    }
    fake_log_add(FAKE_EV_DMB, 0u, r_bits());
}

int32_t l2c_sync(uint32_t timeout_us)
{
    int32_t rc = (sync_calls < 8u) ? sync_rc[sync_calls] : L2C_RC_OK;

    sync_calls++;
    fake_log_add(FAKE_EV_SYNC, timeout_us, r_bits());
    return rc;
}

/* Write-backs of the MAC up to the time now, while ETHEREN is set. */
static void mac_run(uint32_t now)
{
    uint32_t i;
    uint32_t k;

    if ((fake_reg_get(T_ENET_ECR) & T_ECR_ETHEREN) == 0u) {
        return;
    }
    for (i = 0u; i < mac_frames; i++) {
        const mac_frame_t *f = &mac_frame[i];

        for (k = 0u; k < f->descs; k++) {
            enet_ring_bd_t *bd = &ring[(f->p + k) % T_RING];

            if ((now - mac_t0) >= f->mac_t) {
                bd->status = (uint16_t)(bd->status & ~ENET_RING_BD_R);
            }
            if ((now - mac_t0) >= (f->mac_t + f->bdu_after)) {
                bd->bdu = ENET_RING_BD_BDU;
            }
        }
    }
}

static void try_frames(void);

uint32_t timer_ticks(void)
{
    const uint32_t now = fake_ticks;

    tick_calls++;
    if (try_in_wait) {
        try_frames();
    }
    mac_run(now);
    fake_log_add(FAKE_EV_TICKS, 0u, now);
    fake_ticks += tick_step;
    return now;
}

void timer_delay_us(uint32_t us)
{
    fake_log_add(FAKE_EV_CALL, T_CALL_DELAY_US, us);
}

/* Every awaited register bit is there at once; the end of ECR RESET by reset_rc. EIR GRA too: the
 * MAC sets it before the frame has ended and its descriptor is written back (measured on the
 * board), so a wait for GRA changes no descriptor. */
int32_t timer_wait_reg(uint32_t addr, uint32_t mask, uint32_t want, uint32_t timeout_us)
{
    int32_t rc = TIMER_RC_OK;

    if ((addr == T_ENET_ECR) && (mask == T_ECR_RESET)) {
        reset_waits++;
        reset_len = ring[0].len;
        rc = reset_rc;
    }
    if ((addr == T_ENET_EIR) && (mask == T_EIR_MII) && (want == T_EIR_MII)) {
        fake_log_add(FAKE_EV_CALL, T_CALL_MII_WAIT, timeout_us);
        rc = mii_rc;
    }
    return rc;
}

const struct clock_freqs *clock_get(void)
{
    static struct clock_freqs f;

    f.ipg = fake_ipg_hz;
    return &f;
}

bool ksz9021_speed_valid(uint32_t speed_mbps)
{
    return (speed_mbps == KSZ9021_SPEED_10) || (speed_mbps == KSZ9021_SPEED_100);
}

int32_t ksz9021_check_id(void)
{
    fake_log_add(FAKE_EV_CALL, T_CALL_CHECK_ID, 0u);
    return fake_check_id_rc;
}

int32_t ksz9021_set_skew(const ksz9021_skew_t *skew)
{
    skew_set = *skew;
    fake_log_add(FAKE_EV_CALL, T_CALL_SET_SKEW, 0u);
    return fake_set_skew_rc;
}

int32_t ksz9021_power_down(void)
{
    fake_log_add(FAKE_EV_CALL, T_CALL_POWER_DOWN, 0u);
    return fake_power_down_rc;
}

int32_t ksz9021_power_up(void)
{
    fake_log_add(FAKE_EV_CALL, T_CALL_POWER_UP, 0u);
    return fake_power_up_rc;
}

int32_t ksz9021_set_speed(uint32_t speed_mbps)
{
    fake_log_add(FAKE_EV_CALL, T_CALL_SET_SPEED, speed_mbps);
    return fake_set_speed_rc;
}

int32_t ksz9021_link(uint32_t speed_mbps, bool *up)
{
    link_reads++;
    link_speed = speed_mbps;
    if (fake_link_rc == KSZ9021_RC_OK) {
        *up = fake_link;
    }
    return fake_link_rc;
}

volatile enet_ring_bd_t *enet_dma_desc(void)
{
    return ring;
}

uint32_t enet_dma_desc_bus(void)
{
    return MMU_DMA_BASE;
}

volatile uint8_t *enet_dma_buf(uint32_t index)
{
    static uint8_t bufs[T_RING][ENET_TX_BUF_BYTES];

    return bufs[index];
}

uint32_t enet_dma_buf_bus(uint32_t index)
{
    return MMU_DMA_BASE + 0x1000u + (index * ENET_TX_BUF_BYTES);
}

/* ------------------------------------------------------------------ helpers */

/* Default frame: header at the pool start, body after it, SN byte after the body (pool offsets). */
#define HDR_OFF     0u
#define BODY_OFF    64u
#define BODY_LEN    100u
#define SN_OFF      2048u
/* Deadline of a start: far ahead of the fake counter (not late), unless a test sets it. */
#define DL          (fake_ticks + 0x1000u)

static uint32_t dropped_v;      /* *dropped of the starts of the tests */

static void step_reset(void)
{
    uint32_t i;

    for (i = 0u; i < 8u; i++) {
        sync_rc[i] = L2C_RC_OK;
    }
    sync_calls = 0u;
    dsb_calls = 0u;
    dsb_clear_r_at = 0u;
    mac_frames = 0u;
    tick_step = 0u;
    tick_calls = 0u;
    reset_rc = TIMER_RC_OK;
    reset_waits = 0u;
    reset_len = 0u;
    try_in_wait = false;
    dmb_calls = 0u;
    dmb_set_r_at = 0u;
    dmb_clear_r_at = 0u;
    dmb_release_at = 0u;
    fake_log_clear();
}

/* enet_init(), enet_start(100): ready, path open, position 0. No link and no link read: no transmit
 * call needs one (LLR-ENET-046, LLR-ENET-084). */
static void bring_up(void)
{
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_start(ENET_SPEED_100));
    fake_reg_set(T_ENET_EIR, 0u);   /* EIR is write-1-to-clear: no event pending after the init */
    step_reset();
}

/* enet_tx_start() with the pieces given as the offsets hdr, body, sn and the body length len (a
 * test helper: the calls of the cases keep their argument lists). */
static int32_t start_offsets(uint32_t hdr, uint32_t body, uint32_t len, uint32_t sn,
                             uint32_t deadline, uint32_t *t_ref, uint32_t *dropped)
{
    const enet_tx_pieces_t pieces = { hdr, body, len, sn };

    return enet_tx_start(&pieces, deadline, t_ref, dropped);
}

static int32_t start_default(uint32_t *t_ref)
{
    return start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF, DL, t_ref, &dropped_v);
}

/* The MAC has sent the frame at p: R cleared and BDU set in its three descriptors, then TDAR bit
 * 24 clear (the MAC read the next descriptor with R = 0 and stopped). */
static void mac_done(uint32_t p)
{
    uint32_t k;

    fake_reg_set(T_ENET_TDAR, 0u);

    for (k = 0u; k < 3u; k++) {
        ring[(p + k) % T_RING].status = (uint16_t)(ring[(p + k) % T_RING].status
                                                   & ~ENET_RING_BD_R);
        ring[(p + k) % T_RING].bdu = ENET_RING_BD_BDU;
    }
}

/* Started frames, each sent by the MAC, until the start position is want. */
static void advance_to(uint32_t want)
{
    uint32_t p = 0u;
    uint32_t t = 0u;
    uint32_t n = 0u;

    while ((p != want) && (n < 64u)) {
        watch_p = p;
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
        mac_done(p);
        p = (p + 3u) % T_RING;
        n++;
    }
    TEST_ASSERT_EQUAL_UINT32(want, p);
    step_reset();
}

static void fill_desc(uint32_t pos, uint8_t pattern)
{
    memset(&ring[pos], pattern, sizeof(ring[pos]));
}

/* Three descriptors of a started frame at p: lengths, buffers (MMU_TX_POOL_BASE + offset), status,
 * every other field 0. */
static void check_frame_desc(uint32_t p, uint32_t hdr_off, uint32_t body_off, uint32_t body_len,
                             uint32_t sn_off)
{
    const uint32_t len[3] = { 14u, body_len, 1u };
    const uint32_t buf[3] = { MMU_TX_POOL_BASE + hdr_off, MMU_TX_POOL_BASE + body_off,
                              MMU_TX_POOL_BASE + sn_off };
    uint32_t k;

    for (k = 0u; k < 3u; k++) {
        const uint32_t pos = (p + k) % T_RING;
        const enet_ring_bd_t *bd = &ring[pos];
        uint16_t want = ENET_RING_BD_R;

        if (k == 2u) {
            want = (uint16_t)(want | ENET_RING_BD_L | ENET_RING_BD_TC);
        }
        if (pos == (T_RING - 1u)) {
            want = (uint16_t)(want | ENET_RING_BD_W);
        }
        TEST_ASSERT_EQUAL_HEX16(want, bd->status);
        TEST_ASSERT_EQUAL_UINT16(len[k], bd->len);
        TEST_ASSERT_EQUAL_HEX32(buf[k], bd->buf);
        TEST_ASSERT_EQUAL_HEX16(0u, bd->err);
        TEST_ASSERT_EQUAL_HEX16(0u, bd->ctrl);
        TEST_ASSERT_EQUAL_HEX32(0u, bd->res_0c);
        TEST_ASSERT_EQUAL_HEX16(0u, bd->res_10);
        TEST_ASSERT_EQUAL_HEX16(0u, bd->bdu);
        TEST_ASSERT_EQUAL_HEX32(0u, bd->ts);
        TEST_ASSERT_EQUAL_HEX32(0u, bd->res_18);
        TEST_ASSERT_EQUAL_HEX32(0u, bd->res_1c);
    }
}

/* The next start (default pieces) uses the positions want, want + 1, want + 2. */
static void advance_check_next_at(uint32_t want)
{
    uint32_t t = 0u;

    step_reset();
    watch_p = want;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    check_frame_desc(want, HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF);
}

/* No register access, no barrier, sync or counter read, and the ring unchanged since snapshot. */
static enet_ring_bd_t ring_before[T_RING];

static void snap(void)
{
    memcpy(ring_before, ring, sizeof(ring));
    fake_log_clear();
}

static void check_no_effect(void)
{
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count());
    TEST_ASSERT_EQUAL_MEMORY(ring_before, ring, sizeof(ring));
}

/* First log entries of a check of the last started frame: the DMB of LLR-ENET-093, then the read of
 * TDAR when a frame is recorded, else of EIR. */
static void check_query_begin(bool recorded)
{
    TEST_ASSERT_TRUE(fake_log_count() >= 2u);
    TEST_ASSERT_EQUAL_INT(FAKE_EV_DMB, fake_log_at(0u)->kind);
    TEST_ASSERT_EQUAL_INT(FAKE_EV_READ, fake_log_at(1u)->kind);
    TEST_ASSERT_EQUAL_HEX32(recorded ? T_ENET_TDAR : T_ENET_EIR, fake_log_at(1u)->addr);
}

/* Since snapshot: exactly the DMB of LLR-ENET-093 and one read of EIR (the halt check with no frame
 * recorded, LLR-ENET-088), and the ring unchanged. */
static void check_eir_read(void)
{
    TEST_ASSERT_EQUAL_UINT32(2u, fake_log_count());
    check_query_begin(false);
    TEST_ASSERT_EQUAL_MEMORY(ring_before, ring, sizeof(ring));
}

/* Since snapshot: the DMB of LLR-ENET-093, the TDAR read of the not-taken test of the last started
 * frame, the EIR read of the halt check after it (LLR-ENET-085, 088, 089), then extra entries of
 * the given kinds (DMB), and the ring unchanged. */
static void check_tdar_eir_reads(uint32_t extra, fake_ev_kind_t extra_kind)
{
    uint32_t i;

    TEST_ASSERT_EQUAL_UINT32(3u + extra, fake_log_count());
    check_query_begin(true);
    TEST_ASSERT_EQUAL_INT(FAKE_EV_READ, fake_log_at(2u)->kind);
    TEST_ASSERT_EQUAL_HEX32(T_ENET_EIR, fake_log_at(2u)->addr);
    for (i = 0u; i < extra; i++) {
        TEST_ASSERT_EQUAL_INT(extra_kind, fake_log_at(3u + i)->kind);
    }
    TEST_ASSERT_EQUAL_MEMORY(ring_before, ring, sizeof(ring));
}

void setUp(void)
{
    memset(ring, 0, sizeof(ring));
    fake_regs_reset();
    watch_p = 0u;
    fake_ticks = 0x12345678u;
    fake_link = false;
    fake_link_rc = KSZ9021_RC_OK;
    link_reads = 0u;
    link_speed = 0u;
    fake_power_up_rc = KSZ9021_RC_OK;
    fake_set_speed_rc = KSZ9021_RC_OK;
    fake_check_id_rc = KSZ9021_RC_OK;
    fake_set_skew_rc = KSZ9021_RC_OK;
    fake_power_down_rc = KSZ9021_RC_OK;
    fake_ipg_hz = 66000000u;
    mii_rc = TIMER_RC_OK;
    memset(&skew_set, 0, sizeof(skew_set));
    dropped_v = 0xAAu;
    step_reset();
}

void tearDown(void)
{
}

/* ------------------------------------------------------------ MAC set-up (LLR-ENET-016, 017) */

/* LLR-ENET-016: enet_init() writes TFWR once with 0 (STRFWD clear, threshold field 0: start at 64
 * bytes) and sets no ETHEREN in any ECR write. */
static void test_init_tfwr_no_etheren(void)
{
    uint32_t i;
    uint32_t tfwr_writes = 0u;

    bring_up();                 /* a MAC running before the init: the init stops it */
    fake_log_clear();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());
    for (i = 0u; i < fake_log_count(); i++) {
        const fake_ev_t *ev = fake_log_at(i);

        if ((ev->kind == FAKE_EV_WRITE) && (ev->addr == T_ENET_TFWR)) {
            TEST_ASSERT_EQUAL_HEX32(0u, ev->value);
            tfwr_writes++;
        }
        if ((ev->kind == FAKE_EV_WRITE) && (ev->addr == T_ENET_ECR)) {
            TEST_ASSERT_EQUAL_HEX32(0u, ev->value & T_ECR_ETHEREN);
        }
    }
    TEST_ASSERT_EQUAL_UINT32(1u, tfwr_writes);
    TEST_ASSERT_EQUAL_HEX32(0u, fake_reg_get(T_ENET_TFWR));
}

/* The last ENET register write of enet_start(speed) is ECR = T_ECR_STARTED (one ECR write). */
static void check_start_ecr(uint32_t speed)
{
    uint32_t i;
    uint32_t last = 0u;
    bool seen = false;

    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());
    fake_log_clear();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_start(speed));
    for (i = 0u; i < fake_log_count(); i++) {
        const fake_ev_t *ev = fake_log_at(i);

        if ((ev->kind == FAKE_EV_WRITE) && (ev->addr >= T_ENET_FIRST)
            && (ev->addr <= T_ENET_LAST)) {
            last = i;
            seen = true;
        }
    }
    TEST_ASSERT_TRUE(seen);
    TEST_ASSERT_EQUAL_HEX32(T_ENET_ECR, fake_log_at(last)->addr);
    TEST_ASSERT_EQUAL_HEX32(T_ECR_STARTED, fake_log_at(last)->value);
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_ECR));
}

/* LLR-ENET-017: ECR of enet_start() at 10 and 100 Mb/s: reserved bits 31..28, DBSWP, EN1588 and
 * ETHEREN set, SPEED, RXC_DLY, TXC_DLY 0, as the last ENET register write. */
static void test_start_ecr(void)
{
    check_start_ecr(ENET_SPEED_10);
    check_start_ecr(ENET_SPEED_100);
}

static void check_log_entry(uint32_t i, fake_ev_kind_t kind, uint32_t addr, uint32_t value)
{
    TEST_ASSERT_TRUE(i < fake_log_count());
    TEST_ASSERT_EQUAL_INT(kind, fake_log_at(i)->kind);
    TEST_ASSERT_EQUAL_HEX32(addr, fake_log_at(i)->addr);
    TEST_ASSERT_EQUAL_HEX32(value, fake_log_at(i)->value);
}

/* LLR-ENET-075: the whole start at 10 and 100 Mb/s, nothing else: PHY power down ended, 1000 us
 * wait, the speed set (with its readback) by one call, RCR (RMII_10T only for 10 Mb/s), ECR. */
static void test_start_sequence(void)
{
    static const uint32_t speed[2] = { ENET_SPEED_10, ENET_SPEED_100 };
    static const uint32_t rcr[2] = { 0x05EE0244u, 0x05EE0044u };
    uint32_t i;

    for (i = 0u; i < 2u; i++) {
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());
        fake_log_clear();
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_start(speed[i]));
        TEST_ASSERT_EQUAL_UINT32(5u, fake_log_count());
        check_log_entry(0u, FAKE_EV_CALL, T_CALL_POWER_UP, 0u);
        check_log_entry(1u, FAKE_EV_CALL, T_CALL_DELAY_US, 1000u);
        check_log_entry(2u, FAKE_EV_CALL, T_CALL_SET_SPEED, speed[i]);
        check_log_entry(3u, FAKE_EV_WRITE, T_ENET_RCR, rcr[i]);
        check_log_entry(4u, FAKE_EV_WRITE, T_ENET_ECR, T_ECR_STARTED);
    }
}

/* LLR-ENET-073, LLR-ENET-075: the power up, the speed write or the readback failing: the start
 * stops there (no wait and no speed after a failed power up), RCR and ECR not written, the PHY
 * reset line driven low, ENET_RC_MDIO_TIMEOUT; the driver is neither ready nor startable, a new
 * init makes it startable again. */
static void test_start_phy_failure(void)
{
    uint32_t c;

    for (c = 0u; c < 3u; c++) {
        const uint32_t calls = (c == 0u) ? 1u : 3u;
        bool up = true;

        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());
        fake_power_up_rc = (c == 0u) ? KSZ9021_RC_MDIO_TIMEOUT : KSZ9021_RC_OK;
        fake_set_speed_rc = (c == 2u) ? KSZ9021_RC_READBACK : KSZ9021_RC_MDIO_TIMEOUT;
        fake_reg_set(T_GPIO3_DR, 0xFFFFFFFFu);
        fake_log_clear();
        TEST_ASSERT_EQUAL_INT32(ENET_RC_MDIO_TIMEOUT, enet_start(ENET_SPEED_100));
        TEST_ASSERT_EQUAL_UINT32(calls + 2u, fake_log_count());
        check_log_entry(0u, FAKE_EV_CALL, T_CALL_POWER_UP, 0u);
        if (c != 0u) {
            check_log_entry(1u, FAKE_EV_CALL, T_CALL_DELAY_US, 1000u);
            check_log_entry(2u, FAKE_EV_CALL, T_CALL_SET_SPEED, ENET_SPEED_100);
        }
        check_log_entry(calls, FAKE_EV_READ, T_GPIO3_DR, 0xFFFFFFFFu);
        check_log_entry(calls + 1u, FAKE_EV_WRITE, T_GPIO3_DR, ~T_PHY_RESET);

        fake_power_up_rc = KSZ9021_RC_OK;
        fake_set_speed_rc = KSZ9021_RC_OK;
        fake_log_clear();
        TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_start(ENET_SPEED_100));
        TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_link(&up));
        TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count());
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_start(ENET_SPEED_100));
    }
}

/* LLR-ENET-021: a speed that is not 10 or 100 (also 1000): BAD_ARG without any access or PHY call;
 * the driver stays startable. */
static void test_start_bad_speed(void)
{
    static const uint32_t bad[4] = { 0u, 1000u, 101u, 0xFFFFFFFFu };
    uint32_t i;

    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());
    fake_log_clear();
    for (i = 0u; i < 4u; i++) {
        TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG, enet_start(bad[i]));
    }
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count());
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_start(ENET_SPEED_10));
}

/* ------------------------------------------------------------------ path latch (LLR-ENET-077) */

/* LLR-ENET-077: the start path chosen first, the submit path functions answer NOT_READY at their
 * ready check without any other effect; the start path goes on. */
static void test_path_start_first(void)
{
    static const uint8_t frame[60];
    enet_tx_status_t st;
    uint32_t t = 0u;

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    mac_done(0u);
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_submit(frame, 60u));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_poll(&st));
    check_no_effect();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
}

/* LLR-ENET-077: the submit path chosen first, enet_tx_start() and enet_tx_left() answer NOT_READY
 * without any other effect (no descriptor written); the submit path goes on. */
static void test_path_submit_first(void)
{
    static const uint8_t frame[60];
    enet_tx_status_t st;
    uint32_t t = 0xAAAAAAAAu;

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(frame, 60u));
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, start_default(&t));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_left());
    check_no_effect();
    TEST_ASSERT_EQUAL_HEX32(0xAAAAAAAAu, t);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_poll(&st));
}

/* LLR-ENET-077: a call that fails a check before its ready check does not choose the path: a
 * NULL submit, then the start path; a start with a bad length, then the submit path. */
static void test_path_not_latched_before_ready_check(void)
{
    static const uint8_t frame[60];
    uint32_t t = 0u;

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG, enet_tx_submit(NULL, 60u));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_LEN,
                            start_offsets(HDR_OFF, BODY_OFF, 44u, SN_OFF, DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG, start_offsets(HDR_OFF, BODY_OFF, BODY_LEN,
                                                           SN_OFF, DL, NULL, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(frame, 60u));
}

/* LLR-ENET-077: a call that reaches the ready check chooses the path also when a later check
 * fails (start: data sync time-out; submit: bad length); enet_tx_left() and enet_tx_poll() choose
 * none (each followed by a call of the other path that passes); before
 * the first such call both paths are open and enet_tx_left() reports no frame. */
static void test_path_latched_by_ready_check(void)
{
    static const uint8_t frame[60];
    enet_tx_status_t st;
    uint32_t t = 0u;

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_poll(&st));
    sync_rc[0] = L2C_RC_TIMEOUT;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_DATA_SYNC_TIMEOUT, start_default(&t));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_submit(frame, 60u));

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_LEN, enet_tx_submit(frame, 59u));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, start_default(&t));

    bring_up();                 /* enet_tx_left() does not choose the start path */
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(frame, 60u));
}

/* LLR-ENET-077: enet_init() and enet_start() open the path again. */
static void test_path_reopened_by_init_and_start(void)
{
    static const uint8_t frame[60];
    uint32_t t = 0u;

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(frame, 60u));
    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(frame, 60u));
}

/* ------------------------------------------------------------------ descriptors (LLR-ENET-078) */

static void start_at_and_check(uint32_t p)
{
    const uint32_t hdr = 0x100u;
    const uint32_t body = 0x200u;
    const uint32_t sn = 0x900u;
    uint32_t t = 0u;
    uint32_t i;
    enet_ring_bd_t before[T_RING];

    bring_up();
    advance_to(p);
    for (i = 0u; i < 3u; i++) {
        fill_desc((p + i) % T_RING, 0x5Au);     /* every field written by the start */
    }
    memcpy(before, ring, sizeof(ring));
    watch_p = p;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_offsets(hdr, body, 1000u, sn, DL, &t, &dropped_v));
    check_frame_desc(p, hdr, body, 1000u, sn);
    for (i = 3u; i < T_RING; i++) {             /* the other descriptors untouched */
        const uint32_t pos = (p + i) % T_RING;

        TEST_ASSERT_EQUAL_MEMORY(&before[pos], &ring[pos], sizeof(ring[pos]));
    }
}

/* LLR-ENET-078: frame at p = 0 (no wrap). */
static void test_desc_p0(void)
{
    start_at_and_check(0u);
}

/* LLR-ENET-078: frame at p = 29 (third piece on 31, W). */
static void test_desc_p29(void)
{
    start_at_and_check(29u);
}

/* LLR-ENET-078: frame at p = 30 (wraps after the second piece, W on the second). */
static void test_desc_p30(void)
{
    start_at_and_check(30u);
}

/* LLR-ENET-078: frame at p = 31 (W on the first piece, second and third at 0 and 1). */
static void test_desc_p31(void)
{
    start_at_and_check(31u);
}

/* ------------------------------------------------------------------ publish (LLR-ENET-079, 080) */

/* LLR-ENET-079, LLR-ENET-080, LLR-ENET-088, LLR-ENET-093: access order of a start: a DMB, the EIR
 * read of the halt check, DSB and sync with R on the third and second and not on the first, R on
 * the first, DSB and sync, the counter read, the TDAR write (no access between them), DSB, one TDAR
 * read; *t_ref gets the counter value after the TDAR write and before that DSB (the counter read
 * stays the last access before the TDAR write); each sync bounded by ENET_SYNC_TIMEOUT_US; no
 * re-write while TDAR reads its bit set. */
static void test_publish_order(void)
{
    static const fake_ev_kind_t want_kind[10] = {
        FAKE_EV_DMB, FAKE_EV_READ, FAKE_EV_DSB, FAKE_EV_SYNC, FAKE_EV_DSB, FAKE_EV_SYNC,
        FAKE_EV_TICKS, FAKE_EV_WRITE, FAKE_EV_DSB, FAKE_EV_READ
    };
    static const uint32_t want_r[4] = { 0x6u, 0x6u, 0x7u, 0x7u };
    uint32_t t = 0u;
    uint32_t i;

    bring_up();
    fake_ticks = 0xCAFE0001u;
    TEST_ASSERT_EQUAL_UINT32(10u, ENET_SYNC_TIMEOUT_US);    /* LLR-ENET-081: 10 us */
    fake_log_watch(&t);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    fake_log_watch(NULL);
    /* at the first DSB every field of the three descriptors is written already, only R of the
     * first is still 0 (LLR-ENET-079) */
    for (i = 0u; i < 3u; i++) {
        enet_ring_bd_t want = ring[i];

        if (i == 0u) {
            want.status = (uint16_t)(want.status & ~ENET_RING_BD_R);
        }
        TEST_ASSERT_EQUAL_MEMORY(&want, &ring_at_dsb1[i], sizeof(want));
    }
    TEST_ASSERT_EQUAL_UINT32(10u, fake_log_count());
    for (i = 0u; i < 10u; i++) {
        TEST_ASSERT_EQUAL_INT(want_kind[i], fake_log_at(i)->kind);
    }
    TEST_ASSERT_EQUAL_HEX32(T_ENET_EIR, fake_log_at(1u)->addr);
    for (i = 0u; i < 4u; i++) {
        TEST_ASSERT_EQUAL_HEX32(want_r[i], fake_log_at(i + 2u)->value);
    }
    TEST_ASSERT_EQUAL_UINT32(10u, fake_log_at(3u)->addr);
    TEST_ASSERT_EQUAL_UINT32(10u, fake_log_at(5u)->addr);
    TEST_ASSERT_EQUAL_HEX32(T_ENET_TDAR, fake_log_at(7u)->addr);
    TEST_ASSERT_EQUAL_HEX32(T_TDAR_ACTIVE, fake_log_at(7u)->value);
    TEST_ASSERT_EQUAL_HEX32(T_ENET_TDAR, fake_log_at(9u)->addr);
    TEST_ASSERT_EQUAL_HEX32(0u, fake_log_at(7u)->watched);          /* TDAR write: *t_ref not yet */
    TEST_ASSERT_EQUAL_HEX32(0xCAFE0001u, fake_log_at(8u)->watched); /* DSB after it: written */
    TEST_ASSERT_EQUAL_HEX32(0xCAFE0001u, t);
}

/* LLR-ENET-080: lost TDAR write (bit 24 reads clear) while the first descriptor still has R: the
 * TDAR read, a DMB, one more TDAR write, ENET_RC_OK. */
static void test_lost_kick_rewritten(void)
{
    uint32_t t = 0u;
    uint32_t n;

    bring_up();
    fake_reg_force(T_ENET_TDAR, 0u);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    n = fake_log_count();
    TEST_ASSERT_EQUAL_UINT32(12u, n);
    TEST_ASSERT_EQUAL_INT(FAKE_EV_READ, fake_log_at(n - 3u)->kind);
    TEST_ASSERT_EQUAL_HEX32(T_ENET_TDAR, fake_log_at(n - 3u)->addr);
    TEST_ASSERT_EQUAL_INT(FAKE_EV_DMB, fake_log_at(n - 2u)->kind);
    TEST_ASSERT_EQUAL_INT(FAKE_EV_WRITE, fake_log_at(n - 1u)->kind);
    TEST_ASSERT_EQUAL_HEX32(T_ENET_TDAR, fake_log_at(n - 1u)->addr);
    TEST_ASSERT_EQUAL_HEX32(T_TDAR_ACTIVE, fake_log_at(n - 1u)->value);
    TEST_ASSERT_EQUAL_UINT32(2u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_READ, T_ENET_TDAR));
}

/* LLR-ENET-080: TDAR bit 24 clear but the first descriptor already taken (R clear): no re-write. */
static void test_lost_kick_not_rewritten_when_taken(void)
{
    uint32_t t = 0u;

    bring_up();
    fake_reg_force(T_ENET_TDAR, 0u);
    dsb_clear_r_at = 3u;        /* the MAC takes the first descriptor before the TDAR read */
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_READ, T_ENET_TDAR));
}

/* LLR-ENET-080: TDAR bit 24 set: no re-write, also with R still set in the first descriptor. */
static void test_kick_taken_not_rewritten(void)
{
    uint32_t t = 0u;

    bring_up();
    fake_reg_force(T_ENET_TDAR, T_TDAR_ACTIVE);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
    TEST_ASSERT_EQUAL_UINT32(10u, fake_log_count());
}

/* LLR-ENET-080: the descriptor of the re-write decision is read after the DMB that follows the TDAR
 * read of 0: the MAC has taken the first descriptor by that DMB (R cleared there, an older R = 1
 * before it), so no re-write. */
static void test_lost_kick_desc_after_dmb(void)
{
    uint32_t t = 0u;

    bring_up();
    fake_reg_force(T_ENET_TDAR, 0u);
    watch_p = 0u;
    dmb_clear_r_at = 2u;        /* DMB 1: the check of the last frame; DMB 2: after the TDAR read */
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    TEST_ASSERT_EQUAL_UINT32(2u, dmb_calls);
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_READ, T_ENET_TDAR));
}

/* LLR-ENET-080, LLR-ENET-090: no DMB after the start command when TDAR reads bit 24 set, and none
 * on the late path (no TDAR access there, also with TDAR at 0): the check DMB only. */
static void test_start_command_dmb_only_on_tdar_clear(void)
{
    uint32_t t = 0u;

    bring_up();
    fake_reg_force(T_ENET_TDAR, T_TDAR_ACTIVE);
    dmb_clear_r_at = 2u;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    TEST_ASSERT_EQUAL_UINT32(1u, dmb_calls);
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_DMB, 0u));

    bring_up();
    fake_reg_force(T_ENET_TDAR, 0u);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_LATE, start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF,
                                                           fake_ticks - 1u, &t, &dropped_v));
    TEST_ASSERT_EQUAL_UINT32(1u, dmb_calls);
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
}

/* -------------------------------------------------------------- sync time-out (LLR-ENET-081) */

/* LLR-ENET-081: the first sync times out: ENET_RC_DATA_SYNC_TIMEOUT, no R in the first descriptor,
 * no counter read, no TDAR write (one TDAR read: the not-taken test of the last frame at 0), *t_ref
 * unchanged, start position unchanged (the next start uses the same positions); LLR-ENET-091:
 * *dropped 0 (nothing removed). */
static void test_first_sync_timeout(void)
{
    uint32_t t = 0xAAAAAAAAu;

    bring_up();
    advance_to(3u);
    watch_p = 3u;
    sync_rc[0] = L2C_RC_TIMEOUT;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_DATA_SYNC_TIMEOUT, start_default(&t));
    TEST_ASSERT_EQUAL_UINT32(6u, fake_log_count());     /* DMB, TDAR (0), EIR, DMB, DSB, sync */
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_TICKS, 0u));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_READ, T_ENET_TDAR));
    TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
    TEST_ASSERT_EQUAL_HEX16(0u, ring[3].status & ENET_RING_BD_R);
    TEST_ASSERT_EQUAL_HEX32(0xAAAAAAAAu, t);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());   /* last started frame: at 0, left */
    step_reset();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    check_frame_desc(3u, HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, enet_tx_left());
    mac_done(3u);
    advance_check_next_at(6u);
}

/* LLR-ENET-081: only the second sync times out: the start goes on (counter read, TDAR write,
 * ENET_RC_OK, position advanced). */
static void test_second_sync_timeout(void)
{
    uint32_t t = 0u;

    bring_up();
    sync_rc[1] = L2C_RC_TIMEOUT;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    TEST_ASSERT_EQUAL_UINT32(10u, fake_log_count());
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
    TEST_ASSERT_EQUAL_HEX32(fake_ticks, t);
    mac_done(0u);
    advance_check_next_at(3u);
}

/* ---------------------------------------------------------- positions (LLR-ENET-082, 083) */

/* LLR-ENET-082: after enet_init() the first frame starts at position 0 and enet_tx_left() reports
 * no frame; also after an enet_init() that follows started frames. */
static void test_position_after_init(void)
{
    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
    advance_check_next_at(0u);

    bring_up();
    advance_to(7u);         /* 7 = 3 x 13 mod 32: after a wrap */
    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
    advance_check_next_at(0u);
}

/* LLR-ENET-083: each started frame moves the start position by 3 modulo ENET_TX_RING_SIZE (over
 * two wraps), and the last started frame is the one enet_tx_left() reads. */
static void test_position_after_starts(void)
{
    uint32_t p = 0u;
    uint32_t n;

    bring_up();
    for (n = 0u; n < 24u; n++) {
        advance_check_next_at(p);
        TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, enet_tx_left());
        mac_done(p);
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
        p = (p + 3u) % T_RING;
    }
}

/* ------------------------------------------------------------------ checks (LLR-ENET-084) */

/* LLR-ENET-084, LLR-ENET-091: pieces, t_ref or dropped NULL: ENET_RC_BAD_ARG without any other
 * effect (*t_ref and *dropped not written). LLR-ENET-077: the NULL pieces alone, first call after
 * the start: no register access (no DMB, no hardware read) and no path chosen, the submit path
 * accepts a frame next; after a fresh start the same refusal leaves the start position: the next
 * valid start uses descriptors 0, 1, 2. */
static void test_check_null(void)
{
    static const uint8_t frame[60];
    uint32_t t = 0xAAAAAAAAu;

    bring_up();
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG, enet_tx_start(NULL, DL, &t, &dropped_v));
    check_no_effect();
    TEST_ASSERT_EQUAL_UINT32(0xAAu, dropped_v);
    TEST_ASSERT_EQUAL_HEX32(0xAAAAAAAAu, t);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(frame, 60u));   /* path not latched */

    bring_up();                     /* start position unchanged by the refusal */
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG, enet_tx_start(NULL, DL, &t, &dropped_v));
    check_no_effect();
    advance_check_next_at(0u);      /* the next valid start uses descriptors 0, 1, 2 */

    dropped_v = 0xAAu;              /* written by that start */
    bring_up();
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,
                            start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF,
                                          DL, NULL, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,
                            start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF, DL, &t, NULL));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,
                            start_offsets(HDR_OFF, BODY_OFF, 44u, SN_OFF, DL, &t, NULL));
    check_no_effect();
    TEST_ASSERT_EQUAL_UINT32(0xAAu, dropped_v);
    TEST_ASSERT_EQUAL_HEX32(0xAAAAAAAAu, t);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());   /* no frame, path still open */
}

/* LLR-ENET-084: for each of hdr, body and sn a piece past the pool end at an aligned offset, at
 * the offset check (offset T_POOL + 16) and at the length check (hdr and sn at offset T_POOL, the
 * body at the aligned offset T_POOL - 96 with 100 bytes): ENET_RC_BAD_ARG without any other effect;
 * aligned offsets and lengths whose sum wraps are refused, BAD_ARG before BAD_LEN; *t_ref
 * unchanged. LLR-ENET-078: the pieces at their last valid aligned offsets and at offset 0 pass,
 * buffer addresses MMU_TX_POOL_BASE + offset. */
static void test_check_pool_range(void)
{
    const uint32_t len = BODY_LEN;
    uint32_t t = 0xAAAAAAAAu;

    bring_up();
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,        /* hdr: offset check */
                            start_offsets(T_POOL + 16u, BODY_OFF, len, SN_OFF, DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,        /* hdr: length check (offset = pool size) */
                            start_offsets(T_POOL, BODY_OFF, len, SN_OFF, DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,        /* body: offset check */
                            start_offsets(HDR_OFF, T_POOL + 16u, len, SN_OFF, DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,        /* body: length check (96 bytes room) */
                            start_offsets(HDR_OFF, T_POOL - 96u, len, SN_OFF, DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,        /* sn: offset check */
                            start_offsets(HDR_OFF, BODY_OFF, len, T_POOL + 16u,
                                          DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,        /* sn: length check (offset = pool size) */
                            start_offsets(HDR_OFF, BODY_OFF, len, T_POOL, DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,        /* offset + length wraps: BAD_ARG, not LEN */
                            start_offsets(HDR_OFF, 16u, 0xFFFFFFF0u, SN_OFF, DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,
                            start_offsets(HDR_OFF, BODY_OFF, 0xFFFFFFFFu, SN_OFF,
                                          DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,
                            start_offsets(0xFFFFFFF0u, BODY_OFF, len, SN_OFF, DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,
                            start_offsets(HDR_OFF, 0xFFFFFFF0u, len, SN_OFF, DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,
                            start_offsets(HDR_OFF, BODY_OFF, len, 0xFFFFFFF0u, DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,        /* body offset bad and length bad: ARG first */
                            start_offsets(HDR_OFF, T_POOL + 16u, 44u, SN_OFF, DL, &t, &dropped_v));
    check_no_effect();
    TEST_ASSERT_EQUAL_HEX32(0xAAAAAAAAu, t);
    watch_p = 0u;                                   /* each piece at its last valid offset */
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_offsets(T_POOL - 16u, T_POOL - 112u, len,
                                                      T_POOL - 16u, DL, &t, &dropped_v));
    check_frame_desc(0u, T_POOL - 16u, T_POOL - 112u, len, T_POOL - 16u);
    mac_done(0u);
    watch_p = 3u;                                   /* every piece at offset 0 */
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_offsets(0u, 0u, len, 0u, DL, &t, &dropped_v));
    check_frame_desc(3u, 0u, 0u, len, 0u);
}

/* LLR-ENET-084: for each of hdr, body and sn an offset not a multiple of 16 (the piece moved by 1,
 * 4, 8 and 15 bytes, and near the pool end with room for the piece: hdr T_POOL - 15,
 * body T_POOL - BODY_LEN - 8, sn T_POOL - 1) is ENET_RC_BAD_ARG without any other effect (no
 * descriptor written, *t_ref unchanged), also with a bad body length (BAD_ARG before BAD_LEN); the
 * pieces moved by 16 pass. */
static void test_check_piece_align(void)
{
    static const uint32_t shift[4] = { 1u, 4u, 8u, 15u };
    uint32_t t = 0xAAAAAAAAu;
    uint32_t i;

    bring_up();
    snap();
    for (i = 0u; i < 4u; i++) {
        TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,    /* hdr */
                                start_offsets(HDR_OFF + shift[i], BODY_OFF, BODY_LEN, SN_OFF,
                                              DL, &t, &dropped_v));
        TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,    /* body */
                                start_offsets(HDR_OFF, BODY_OFF + shift[i], BODY_LEN, SN_OFF,
                                              DL, &t, &dropped_v));
        TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,    /* sn */
                                start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF + shift[i],
                                              DL, &t, &dropped_v));
    }
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,        /* hdr near the end, in range */
                            start_offsets(T_POOL - 15u, BODY_OFF, BODY_LEN, SN_OFF,
                                          DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,        /* body near the end, in range */
                            start_offsets(HDR_OFF, T_POOL - BODY_LEN - 8u, BODY_LEN, SN_OFF,
                                          DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,        /* sn in the last pool byte, in range */
                            start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, T_POOL - 1u,
                                          DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,        /* misaligned and too short: ARG first */
                            start_offsets(HDR_OFF, BODY_OFF + 1u, 44u, SN_OFF, DL, &t, &dropped_v));
    check_no_effect();
    TEST_ASSERT_EQUAL_HEX32(0xAAAAAAAAu, t);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());   /* nothing started */
    watch_p = 0u;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK,
                            start_offsets(HDR_OFF + 16u, BODY_OFF + 16u, 45u, SN_OFF + 16u,
                                          DL, &t, &dropped_v));
    check_frame_desc(0u, HDR_OFF + 16u, BODY_OFF + 16u, 45u, SN_OFF + 16u);
}

/* LLR-ENET-084: body_len 44 and 1500 ENET_RC_BAD_LEN without any other effect, 45 and 1499 pass. */
static void test_check_body_len(void)
{
    uint32_t t = 0u;

    bring_up();
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_LEN,
                            start_offsets(HDR_OFF, BODY_OFF, 44u, SN_OFF, DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_LEN,
                            start_offsets(HDR_OFF, BODY_OFF, 1500u, SN_OFF, DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_LEN,
                            start_offsets(HDR_OFF, BODY_OFF, 0u, SN_OFF, DL, &t, &dropped_v));
    check_no_effect();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK,
                            start_offsets(HDR_OFF, BODY_OFF, 45u, SN_OFF, DL, &t, &dropped_v));
    check_frame_desc(0u, HDR_OFF, BODY_OFF, 45u, SN_OFF);
    mac_done(0u);
    watch_p = 3u;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK,
                            start_offsets(HDR_OFF, BODY_OFF, 1499u, SN_OFF, DL, &t, &dropped_v));
    check_frame_desc(3u, HDR_OFF, BODY_OFF, 1499u, SN_OFF);
}

/* LLR-ENET-084: driver not ready (never started after init, stopped): ENET_RC_NOT_READY without
 * any other effect. */
static void test_check_not_ready(void)
{
    uint32_t t = 0u;
    uint32_t aborted = 0u;

    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, start_default(&t));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_left());
    check_no_effect();
    bring_up();
    (void)enet_stop(&aborted);
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, start_default(&t));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_left());
    check_no_effect();
}

/* What the link reads of a test step see before a transmit call: no read at all, a link read down,
 * a failed read, a link read up. */
#define LINK_CASES  4u

static void link_case(uint32_t c)
{
    bool up = (c != 3u);

    fake_link = (c == 3u);
    fake_link_rc = (c == 2u) ? KSZ9021_RC_MDIO_TIMEOUT : KSZ9021_RC_OK;
    if (c != 0u) {
        TEST_ASSERT_EQUAL_INT32((c == 2u) ? ENET_RC_MDIO_TIMEOUT : ENET_RC_OK, enet_link(&up));
        TEST_ASSERT_EQUAL(c == 3u, up);
    }
}

/* LLR-ENET-084, LLR-ENET-062, HLR-TX-016: the start path takes no account of the link: a start is
 * accepted with no link ever read, with the link read down, with a failed read and with the link
 * read up, each with the same accesses (no PHY access) at the next ring position; the frame the MAC
 * released is left OK and the next start follows it. */
static void test_start_without_link(void)
{
    uint32_t accesses = 0u;
    uint32_t c;

    bring_up();
    for (c = 0u; c < (2u * LINK_CASES); c++) {
        const uint32_t p = (3u * c) % T_RING;
        uint32_t reads;
        uint32_t t = 0u;

        link_case(c % LINK_CASES);
        step_reset();
        watch_p = p;
        reads = link_reads;
        dropped_v = 0xAAu;
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
        TEST_ASSERT_EQUAL_HEX32(fake_ticks, t);
        TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
        check_frame_desc(p, HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF);
        TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
        if (c == 1u) {                  /* the first start has no frame before it to check */
            accesses = fake_log_count();
        }
        if (c != 0u) {
            TEST_ASSERT_EQUAL_UINT32(accesses, fake_log_count());
        }
        mac_done(p);
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
        TEST_ASSERT_EQUAL_UINT32(reads, link_reads);
    }
}

/* LLR-ENET-046, LLR-ENET-062, HLR-TX-016: the same for the submit path: the frame is queued and
 * handed over (descriptor with R, one TDAR write) in each link case; the released descriptor is
 * reported completed, none pending; the length check still comes first. */
static void test_submit_without_link(void)
{
    static const uint8_t frame[60];
    enet_tx_status_t st;
    uint32_t c;

    bring_up();
    for (c = 0u; c < LINK_CASES; c++) {
        uint32_t reads;

        link_case(c);
        step_reset();
        reads = link_reads;
        TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_LEN, enet_tx_submit(frame, 59u));
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(frame, 60u));
        TEST_ASSERT_TRUE((ring[c].status & ENET_RING_BD_R) != 0u);
        TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
        ring[c].status = (uint16_t)(ring[c].status & ~ENET_RING_BD_R);  /* sent by the MAC */
        ring[c].bdu = ENET_RING_BD_BDU;
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_poll(&st));
        TEST_ASSERT_EQUAL_UINT32(1u, st.completed);
        TEST_ASSERT_EQUAL_UINT32(0u, st.pending);
        TEST_ASSERT_EQUAL_UINT32(reads, link_reads);
    }
}

/* LLR-ENET-062, LLR-ENET-063: each enet_link() reads the PHY once at the call for the speed of the
 * start and gives that result, whatever the read before gave; a failed read: down and
 * ENET_RC_MDIO_TIMEOUT, the next read up again. */
static void test_link_read_at_call(void)
{
    static const uint32_t cases[6] = { 3u, 1u, 3u, 2u, 3u, 1u };
    static const uint32_t speeds[2] = { ENET_SPEED_10, ENET_SPEED_100 };
    uint32_t i;
    uint32_t k;

    for (k = 0u; k < 2u; k++) {
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_start(speeds[k]));
        for (i = 0u; i < 6u; i++) {
            const uint32_t reads = link_reads;

            link_case(cases[i]);
            TEST_ASSERT_EQUAL_UINT32(reads + 1u, link_reads);
            TEST_ASSERT_EQUAL_UINT32(speeds[k], link_speed);
        }
    }
}

/* LLR-ENET-035: enet_link() NULL before ready, then not ready: no PHY read, *up not written. */
static void test_link_not_read(void)
{
    bool up = true;

    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG, enet_link(NULL));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_link(&up));
    TEST_ASSERT_TRUE(up);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_start(ENET_SPEED_100));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG, enet_link(NULL));
    TEST_ASSERT_EQUAL_UINT32(0u, link_reads);
}

/* LLR-ENET-084: last started frame taken and not released (TDAR bit 24 set; R set, or R clear and
 * BDU clear): ENET_RC_TX_HELD without any other effect but the DMB of LLR-ENET-093, the TDAR read
 * of the not-taken test and the EIR read of the halt check; also with TDAR clear and the first
 * descriptor taken (R clear, read after a DMB) while the third is not released; *dropped 0
 * (LLR-ENET-091); a transmit error of the last frame does not refuse the start. */
static void test_check_held(void)
{
    uint32_t t = 0u;

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, start_default(&t));    /* R set */
    check_tdar_eir_reads(0u, FAKE_EV_DMB);
    TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
    ring[2].status = (uint16_t)(ring[2].status & ~ENET_RING_BD_R);  /* R clear, BDU clear */
    snap();
    dropped_v = 0xAAu;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, start_default(&t));
    check_tdar_eir_reads(0u, FAKE_EV_DMB);
    TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
    ring[2].status = (uint16_t)(ring[2].status | ENET_RING_BD_R);   /* third R set again */
    ring[0].status = (uint16_t)(ring[0].status & ~ENET_RING_BD_R);  /* first taken */
    fake_reg_set(T_ENET_TDAR, 0u);                                  /* no start command */
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, start_default(&t));
    check_tdar_eir_reads(1u, FAKE_EV_DMB);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, enet_tx_left());
    mac_done(0u);
    ring[2].err = ENET_RING_BD_TXE;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_FAILED, enet_tx_left());
    advance_check_next_at(3u);
}

/* LLR-ENET-092, LLR-ENET-090, LLR-ENET-091: last started frame released (third descriptor R clear,
 * BDU set) while TDAR bit 24 still reads 1 (the MAC reads on to the next descriptor, the start
 * position): ENET_RC_TX_BUSY without any other effect but the DMB of LLR-ENET-093, the TDAR read
 * and the EIR read of the halt check (no descriptor written, no DSB, sync or counter read: R never
 * reaches the first descriptor while the MAC may fetch it), *t_ref unchanged, *dropped 0, also with
 * a deadline already passed; enet_tx_left() still OK; TDAR clear: the next start at the same
 * position. Also across the wrap (frame at 30, 31, 0). */
static void test_start_mac_active(void)
{
    static const uint32_t ps[2] = { 0u, 30u };
    uint32_t k;

    for (k = 0u; k < 2u; k++) {
        const uint32_t p = ps[k];
        const uint32_t next = (p + 3u) % T_RING;
        uint32_t t = 0u;

        bring_up();
        advance_to(p);
        watch_p = p;
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
        mac_done(p);
        fake_reg_set(T_ENET_TDAR, T_TDAR_ACTIVE);   /* released, MAC not yet stopped */
        snap();
        t = 0xAAAAAAAAu;
        dropped_v = 0xAAu;
        TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_BUSY, start_default(&t));
        check_tdar_eir_reads(0u, FAKE_EV_DMB);
        TEST_ASSERT_EQUAL_HEX32(0xAAAAAAAAu, t);
        TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
        snap();
        TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_BUSY,
                                start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF,
                                              fake_ticks - 1u, &t, &dropped_v));
        check_tdar_eir_reads(0u, FAKE_EV_DMB);
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
        fake_reg_set(T_ENET_TDAR, 0u);
        advance_check_next_at(next);
    }
}

/* LLR-ENET-084: starts with faults together (bad argument with bad length, bad length while not
 * ready), then not ready alone, then a held frame: the code returned for each; the held frame is
 * reported with the link read down. */
static void test_check_order(void)
{
    uint32_t t = 0u;
    bool up = true;

    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());     /* not ready */
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,
                            start_offsets(HDR_OFF, BODY_OFF, 44u, SN_OFF, DL, NULL, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,
                            start_offsets(T_POOL + 16u, BODY_OFF, 44u, SN_OFF, DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_LEN,
                            start_offsets(HDR_OFF, BODY_OFF, 1500u, SN_OFF, DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, start_default(&t));

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));     /* held from now on */
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_link(&up));
    TEST_ASSERT_FALSE(up);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, start_default(&t));
}

/* ------------------------------------------------------------------ left (LLR-ENET-085) */

/* LLR-ENET-085: with TDAR bit 24 set (taken), answers from the third descriptor of the last started
 * frame: R set HELD, BDU clear HELD, TXE set FAILED, clean OK; the error field read after a DMB
 * (none for HELD but the one of LLR-ENET-093); no register access but the TDAR read and the EIR
 * read of the halt check (LLR-ENET-088), no state change (the same answer twice, the next start
 * position unchanged). */
static void test_left_answers(void)
{
    uint32_t t = 0u;

    bring_up();
    advance_to(30u);            /* frame at 30, 31, 0: the third descriptor is 0 */
    watch_p = 30u;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, enet_tx_left());
    check_tdar_eir_reads(0u, FAKE_EV_DMB);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, enet_tx_left());

    ring[30].status = (uint16_t)(ring[30].status & ~ENET_RING_BD_R);   /* first and second sent */
    ring[31].status = (uint16_t)(ring[31].status & ~ENET_RING_BD_R);
    ring[30].bdu = ENET_RING_BD_BDU;
    ring[31].bdu = ENET_RING_BD_BDU;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, enet_tx_left());           /* third: R set */
    ring[0].status = (uint16_t)(ring[0].status & ~ENET_RING_BD_R);
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, enet_tx_left());           /* third: BDU clear */
    check_tdar_eir_reads(0u, FAKE_EV_DMB);

    ring[0].bdu = ENET_RING_BD_BDU;
    ring[0].err = ENET_RING_BD_TXE;
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_FAILED, enet_tx_left());
    check_tdar_eir_reads(1u, FAKE_EV_DMB);

    ring[0].err = 0x3F00u;      /* detail bits without TXE: TXE alone decides */
    ring[30].err = ENET_RING_BD_TXE;    /* an earlier piece: not read */
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
    check_tdar_eir_reads(1u, FAKE_EV_DMB);
    fake_reg_set(T_ENET_TDAR, 0u);      /* the MAC stopped at the next descriptor */
    advance_check_next_at(1u);
}

/* ------------------------------------ order against the caller's reads (LLR-ENET-093) */

/* Last state of a check: none recorded, not taken, held, active (released, TDAR still 1), released,
 * halted (bus error with a frame recorded). */
typedef enum {
    Q_NONE = 0,
    Q_NOT_TAKEN,
    Q_HELD,
    Q_ACTIVE,
    Q_RELEASED,
    Q_HALTED,
    Q_STATES
} query_state_t;

/* Bring the last started frame (at 0) into the state q; the log is empty afterwards. */
static void query_state(query_state_t q)
{
    uint32_t t = 0u;

    bring_up();
    if (q != Q_NONE) {
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));     /* TDAR 1, R set: held */
    }
    if (q == Q_NOT_TAKEN) {
        fake_reg_set(T_ENET_TDAR, 0u);
    } else if ((q == Q_ACTIVE) || (q == Q_RELEASED)) {
        mac_done(0u);
        fake_reg_set(T_ENET_TDAR, (q == Q_ACTIVE) ? T_TDAR_ACTIVE : 0u);
    } else if (q == Q_HALTED) {
        fake_reg_set(T_ENET_EIR, T_EIR_EBERR);
        fake_reg_set(T_ENET_TDAR, 0u);
    } else {
        /* Q_NONE, Q_HELD: nothing more */
    }
    step_reset();
}

/* LLR-ENET-093: enet_tx_left() in each last state: its first access is a DMB, before the TDAR read
 * (EIR read when no frame is recorded), so before every read of the state. The log shows the place
 * of the barrier, not a reordering: the order rests on the architecture manual. */
static void test_left_dmb_first(void)
{
    static const int32_t want[Q_STATES] = {
        ENET_RC_OK, ENET_RC_TX_NOT_TAKEN, ENET_RC_TX_HELD, ENET_RC_OK, ENET_RC_OK, ENET_RC_BUS_ERROR
    };
    uint32_t q;

    for (q = 0u; q < (uint32_t)Q_STATES; q++) {
        query_state((query_state_t)q);
        TEST_ASSERT_EQUAL_INT32(want[q], enet_tx_left());
        check_query_begin(q != (uint32_t)Q_NONE);
    }
}

/* LLR-ENET-093: the same for the checks of enet_tx_start(). The TDAR read of the check is the one
 * before the EIR read; an accepted start (none, not taken, released) reads TDAR once more, after
 * its TDAR write (LLR-ENET-080), so with no frame recorded that is the only one. Place of the
 * barrier only, as in test_left_dmb_first. */
static void test_start_check_dmb_first(void)
{
    static const int32_t want[Q_STATES] = {
        ENET_RC_OK, ENET_RC_OK, ENET_RC_TX_HELD, ENET_RC_TX_BUSY, ENET_RC_OK, ENET_RC_BUS_ERROR
    };
    uint32_t q;

    for (q = 0u; q < (uint32_t)Q_STATES; q++) {
        const uint32_t check_reads = (q != (uint32_t)Q_NONE) ? 1u : 0u;
        const uint32_t read_back = (want[q] == ENET_RC_OK) ? 1u : 0u;
        uint32_t t = 0u;

        query_state((query_state_t)q);
        TEST_ASSERT_EQUAL_INT32(want[q], start_default(&t));
        check_query_begin(q != (uint32_t)Q_NONE);
        TEST_ASSERT_EQUAL_INT(FAKE_EV_READ, fake_log_at(1u + check_reads)->kind);
        TEST_ASSERT_EQUAL_HEX32(T_ENET_EIR, fake_log_at(1u + check_reads)->addr);
        TEST_ASSERT_EQUAL_UINT32(check_reads + read_back,
                                 fake_log_count_of(FAKE_EV_READ, T_ENET_TDAR));
    }
}

/* LLR-ENET-093: the descriptor is read after the first DMB of enet_tx_left(): a held frame (TDAR
 * active) that the MAC releases at that DMB reads as released. A read of the third descriptor ahead
 * of the DMB leaves the access log unchanged (descriptor reads are not in it) and gives TX_HELD. */
static void test_left_released_at_dmb(void)
{
    query_state(Q_HELD);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, enet_tx_left());
    step_reset();
    dmb_release_at = 1u;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
}

/* LLR-ENET-093, LLR-ENET-092: the same for the checks of enet_tx_start(): the frame released while
 * TDAR still reads 1 gives TX_BUSY, not TX_HELD. */
static void test_start_check_released_at_dmb(void)
{
    uint32_t t = 0u;

    query_state(Q_HELD);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, start_default(&t));
    step_reset();
    dmb_release_at = 1u;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_BUSY, start_default(&t));
}

/* ------------------------------------------------------------- halt (LLR-ENET-088) */

/* LLR-ENET-084, LLR-ENET-088: EIR EBERR set: BAD_ARG, BAD_LEN and NOT_READY come first and read no
 * EIR; then ENET_RC_BUS_ERROR (before TX_HELD: test_halt_start_held): exactly a DMB and the EIR
 * read (no EIR write, no descriptor, TDAR or counter access), *t_ref unchanged. Afterwards the
 * driver is not ready and not startable: enet_tx_start(), enet_tx_left(), enet_link() and
 * enet_start() NOT_READY without any effect, until enet_init() and enet_start(). */
static void test_halt_start(void)
{
    uint32_t t = 0xAAAAAAAAu;
    bool up = true;

    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());     /* not ready */
    fake_reg_set(T_ENET_EIR, T_EIR_EBERR);
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, start_default(&t));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_left());
    check_no_effect();

    bring_up();
    fake_reg_set(T_ENET_EIR, T_EIR_EBERR);
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG,
                            start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF,
                                          DL, NULL, &dropped_v));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_LEN,
                            start_offsets(HDR_OFF, BODY_OFF, 44u, SN_OFF, DL, &t, &dropped_v));
    check_no_effect();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BUS_ERROR, start_default(&t));
    check_eir_read();
    TEST_ASSERT_EQUAL_HEX32(0xAAAAAAAAu, t);
    TEST_ASSERT_EQUAL_HEX32(T_EIR_EBERR, fake_reg_get(T_ENET_EIR));

    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, start_default(&t));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_left());
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_link(&up));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_start(ENET_SPEED_100));
    check_no_effect();

    bring_up();                 /* enet_init() and enet_start(): ready again */
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
}

/* LLR-ENET-084, LLR-ENET-088: EBERR set with the last started frame held: ENET_RC_BUS_ERROR (not
 * TX_HELD), the DMB, the TDAR read and one EIR read only; then NOT_READY. */
static void test_halt_start_held(void)
{
    uint32_t t = 0u;

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));     /* held from now on */
    fake_reg_set(T_ENET_EIR, T_EIR_EBERR);
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BUS_ERROR, start_default(&t));
    check_tdar_eir_reads(0u, FAKE_EV_DMB);
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, start_default(&t));
    check_no_effect();
}

/* LLR-ENET-085, LLR-ENET-088: EBERR set: enet_tx_left() returns ENET_RC_BUS_ERROR after its ready
 * check, with no frame started, with a held frame and with a left frame (these two after the TDAR
 * read), one EIR read only; then
 * the driver is not ready and not startable (NOT_READY, no effect). Not ready or in the submit
 * path: NOT_READY without the EIR read. */
static void test_halt_left(void)
{
    static const uint8_t frame[60];
    uint32_t t = 0u;
    uint32_t k;

    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());     /* not ready */
    fake_reg_set(T_ENET_EIR, T_EIR_EBERR);
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_left());
    check_no_effect();

    bring_up();                 /* submit path */
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(frame, 60u));
    fake_reg_set(T_ENET_EIR, T_EIR_EBERR);
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_left());
    check_no_effect();

    for (k = 0u; k < 3u; k++) {     /* no frame started, a held frame, a left frame */
        bring_up();
        if (k > 0u) {
            TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
        }
        if (k == 2u) {
            mac_done(0u);
        }
        fake_reg_set(T_ENET_EIR, T_EIR_EBERR);
        snap();
        TEST_ASSERT_EQUAL_INT32(ENET_RC_BUS_ERROR, enet_tx_left());
        if (k == 0u) {
            check_eir_read();
        } else {
            check_tdar_eir_reads(0u, FAKE_EV_DMB);
        }
        snap();
        TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_left());
        TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, start_default(&t));
        TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_start(ENET_SPEED_100));
        check_no_effect();
    }
    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
}

/* LLR-ENET-085, LLR-ENET-088, LLR-ENET-089: the MAC halts on a bus error after any register access
 * of the call (EBERR set and, by the ETHEREN clear, TDAR clear; R stays set in the descriptors, RM
 * 23.5.1, 23.5.4, 23.5.5) while the last frame is at the MAC (TDAR read 1 before): the frame is
 * never taken as not taken, so enet_tx_left() answers BUS_ERROR or TX_HELD and enet_tx_start()
 * removes nothing (*dropped 0) and writes no descriptor; the next call answers BUS_ERROR or
 * NOT_READY. k 0: halted before the call. */
static void test_halt_between_reads(void)
{
    uint32_t k;

    for (k = 0u; k < 6u; k++) {
        const uint32_t n = k / 2u;          /* register accesses of the call before the halt */
        uint32_t t = 0u;
        int32_t want = ENET_RC_BUS_ERROR;
        int32_t rc;

        bring_up();
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
        if (n == 0u) {
            fake_reg_set(T_ENET_EIR, T_EIR_EBERR);
            fake_reg_set(T_ENET_TDAR, 0u);
        } else {
            fake_reg_set_later(n, T_ENET_EIR, T_EIR_EBERR);
            fake_reg_set_later(n, T_ENET_TDAR, 0u);
        }
        snap();
        dropped_v = 0xAAu;
        rc = ((k % 2u) == 0u) ? enet_tx_left() : start_default(&t);
        if (n == 2u) {
            want = ENET_RC_TX_HELD;         /* halted after the last register read */
        }
        TEST_ASSERT_EQUAL_INT32(want, rc);
        TEST_ASSERT_EQUAL_UINT32(((k % 2u) == 0u) ? 0xAAu : 0u, dropped_v);
        check_tdar_eir_reads(0u, FAKE_EV_DMB);
        TEST_ASSERT_EQUAL_INT32((n == 2u) ? ENET_RC_BUS_ERROR : ENET_RC_NOT_READY,
                                enet_tx_left());
    }
}

/* LLR-ENET-088: every EIR bit set but EBERR: no halt, one EIR read and no EIR write per call, the
 * results unchanged (start OK, left TX_HELD, then OK). */
static void test_halt_other_eir_bits(void)
{
    uint32_t t = 0u;

    bring_up();
    fake_reg_set(T_ENET_EIR, ~T_EIR_EBERR);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_READ, T_ENET_EIR));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_EIR));
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, enet_tx_left());
    check_tdar_eir_reads(0u, FAKE_EV_DMB);
    mac_done(0u);
    fake_log_clear();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_READ, T_ENET_EIR));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_EIR));
    TEST_ASSERT_EQUAL_HEX32(~T_EIR_EBERR, fake_reg_get(T_ENET_EIR));
}

/* -------------------------------------------- not taken, replace, late (LLR-ENET-085, 089..091) */

/* Start the default frame at p (after the frames before it, each sent) and leave it not taken: the
 * MAC has no start command (TDAR bit 24 reads 0), R still set in its first descriptor. */
static void start_not_taken_at(uint32_t p)
{
    uint32_t t = 0u;

    bring_up();
    advance_to(p);
    watch_p = p;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    fake_reg_set(T_ENET_TDAR, 0u);
    step_reset();
}

/* LLR-ENET-085: a frame left not taken (fake TDAR 0, R still set in its first descriptor):
 * ENET_RC_TX_NOT_TAKEN twice (no state change) with the accesses DMB, TDAR read, EIR read, DMB;
 * the descriptor is read after the second DMB (a DMB that sets R turns a taken first descriptor
 * into not taken); first descriptor taken with TDAR 0: TX_HELD (third R set); TDAR set and the
 * first R set: TX_HELD without the second DMB. */
static void test_left_not_taken(void)
{
    start_not_taken_at(3u);
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_NOT_TAKEN, enet_tx_left());
    check_tdar_eir_reads(1u, FAKE_EV_DMB);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_NOT_TAKEN, enet_tx_left());

    ring[3].status = (uint16_t)(ring[3].status & ~ENET_RING_BD_R);     /* first taken ... */
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, enet_tx_left());
    step_reset();
    dmb_set_r_at = 2u;                              /* ... unless read only after the DMB */
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_NOT_TAKEN, enet_tx_left());
    TEST_ASSERT_EQUAL_UINT32(2u, dmb_calls);

    fake_reg_set(T_ENET_TDAR, T_TDAR_ACTIVE);       /* start command pending: taken */
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, enet_tx_left());
    check_tdar_eir_reads(0u, FAKE_EV_DMB);
}

/* LLR-ENET-089, LLR-ENET-091, LLR-ENET-083, LLR-ENET-078, LLR-ENET-079: a frame not taken at p (3,
 * and 30 across the wrap) is replaced by the next start: ENET_RC_OK, *dropped 1, the new frame in
 * the same three descriptors, no other descriptor written, access order DMB, TDAR read, EIR read,
 * DMB, then the publish of LLR-ENET-079 (R bits 0x6 at the first DSB and sync); the new frame is
 * the last started one (taken: HELD), the next start at p + 3 reports *dropped 0. */
static void test_replace_not_taken(void)
{
    static const fake_ev_kind_t want_kind[12] = {
        FAKE_EV_DMB, FAKE_EV_READ, FAKE_EV_READ, FAKE_EV_DMB, FAKE_EV_DSB, FAKE_EV_SYNC,
        FAKE_EV_DSB, FAKE_EV_SYNC, FAKE_EV_TICKS, FAKE_EV_WRITE, FAKE_EV_DSB, FAKE_EV_READ
    };
    static const uint32_t ps[2] = { 3u, 30u };
    uint32_t k;

    for (k = 0u; k < 2u; k++) {
        const uint32_t p = ps[k];
        enet_ring_bd_t before[T_RING];
        uint32_t t = 0u;
        uint32_t i;

        start_not_taken_at(p);
        memcpy(before, ring, sizeof(ring));
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_offsets(0x400u, 0x800u, 1499u, 0xC00u, DL, &t,
                                                          &dropped_v));
        TEST_ASSERT_EQUAL_UINT32(1u, dropped_v);
        check_frame_desc(p, 0x400u, 0x800u, 1499u, 0xC00u);
        for (i = 3u; i < T_RING; i++) {
            const uint32_t pos = (p + i) % T_RING;

            TEST_ASSERT_EQUAL_MEMORY(&before[pos], &ring[pos], sizeof(ring[pos]));
        }
        TEST_ASSERT_EQUAL_UINT32(12u, fake_log_count());
        for (i = 0u; i < 12u; i++) {
            TEST_ASSERT_EQUAL_INT(want_kind[i], fake_log_at(i)->kind);
        }
        TEST_ASSERT_EQUAL_HEX32(T_ENET_TDAR, fake_log_at(1u)->addr);
        TEST_ASSERT_EQUAL_HEX32(T_ENET_EIR, fake_log_at(2u)->addr);
        TEST_ASSERT_EQUAL_HEX32(0x6u, fake_log_at(4u)->value);
        TEST_ASSERT_EQUAL_HEX32(0x6u, fake_log_at(5u)->value);
        TEST_ASSERT_EQUAL_HEX32(0x7u, fake_log_at(6u)->value);
        TEST_ASSERT_EQUAL_HEX32(T_ENET_TDAR, fake_log_at(9u)->addr);
        TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, enet_tx_left());
        mac_done(p);
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
        dropped_v = 0xAAu;
        advance_check_next_at((p + 3u) % T_RING);
        TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
    }
}

/* LLR-ENET-089, LLR-ENET-091, LLR-ENET-081: the replacing start's first sync times out:
 * ENET_RC_DATA_SYNC_TIMEOUT with *dropped 1; no frame recorded (left OK), first R 0, the next start
 * at the same position with *dropped 0 and no TDAR read before its publish. */
static void test_replace_then_sync_timeout(void)
{
    uint32_t t = 0xAAAAAAAAu;

    start_not_taken_at(6u);
    sync_rc[0] = L2C_RC_TIMEOUT;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_DATA_SYNC_TIMEOUT, start_default(&t));
    TEST_ASSERT_EQUAL_UINT32(1u, dropped_v);
    TEST_ASSERT_EQUAL_HEX32(0xAAAAAAAAu, t);
    TEST_ASSERT_EQUAL_HEX16(0u, ring[6].status & ENET_RING_BD_R);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
    dropped_v = 0xAAu;
    advance_check_next_at(6u);
    TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_READ, T_ENET_TDAR));   /* read-back */
}

/* LLR-ENET-090, LLR-ENET-080, LLR-ENET-086: a start whose start reference is past the deadline
 * (reference - deadline 1): descriptors and publish as a start, then R = 0 written back in the
 * first descriptor, DSB and a third bounded sync, no TDAR write, *t_ref unchanged, ENET_RC_TX_LATE,
 * *dropped 0; the frame before stays the last started one (left OK, its result:
 * test_late_keeps_result), the next start at the same position. A time-out of the third sync
 * changes nothing. */
static void test_late_refused(void)
{
    static const fake_ev_kind_t want_kind[11] = {
        FAKE_EV_DMB, FAKE_EV_READ, FAKE_EV_READ, FAKE_EV_DMB, FAKE_EV_DSB, FAKE_EV_SYNC,
        FAKE_EV_DSB, FAKE_EV_SYNC, FAKE_EV_TICKS, FAKE_EV_DSB, FAKE_EV_SYNC
    };
    uint32_t t = 0xAAAAAAAAu;
    uint32_t k;

    for (k = 0u; k < 2u; k++) {
        uint32_t i;

        bring_up();
        advance_to(3u);
        watch_p = 3u;
        sync_rc[2] = (k == 0u) ? L2C_RC_OK : L2C_RC_TIMEOUT;
        fake_ticks = 0x80000000u;
        TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_LATE, start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF,
                                                               0x7FFFFFFFu, &t, &dropped_v));
        TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
        TEST_ASSERT_EQUAL_HEX32(0xAAAAAAAAu, t);
        TEST_ASSERT_EQUAL_UINT32(11u, fake_log_count());
        for (i = 0u; i < 11u; i++) {
            TEST_ASSERT_EQUAL_INT(want_kind[i], fake_log_at(i)->kind);
        }
        TEST_ASSERT_EQUAL_HEX32(0x7u, fake_log_at(6u)->value);  /* R on the first, then ... */
        TEST_ASSERT_EQUAL_HEX32(0x6u, fake_log_at(9u)->value);  /* ... cleared before the DSB */
        TEST_ASSERT_EQUAL_HEX32(0x6u, fake_log_at(10u)->value);
        TEST_ASSERT_EQUAL_UINT32(10u, fake_log_at(10u)->addr);
        TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
        advance_check_next_at(3u);
    }
}

/* LLR-ENET-085, LLR-ENET-090: late refusals with nothing removed leave the record of the last
 * started frame: its transmit error is still answered (twice: one refusal after the other), also
 * with the frame across the wrap and after a DATA_SYNC_TIMEOUT, until the next accepted start; the
 * stop then counts nothing. */
static void test_late_keeps_result(void)
{
    static const uint32_t ps[2] = { 3u, 30u };
    uint32_t k;

    for (k = 0u; k < 2u; k++) {
        const uint32_t p = ps[k];
        uint32_t aborted = 99u;
        uint32_t t = 0u;
        uint32_t i;

        bring_up();
        advance_to(p);
        watch_p = p;
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
        mac_done(p);
        ring[(p + 2u) % T_RING].err = ENET_RING_BD_TXE;
        TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_FAILED, enet_tx_left());
        for (i = 0u; i < 2u; i++) {
            step_reset();
            TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_LATE,
                                    start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF,
                                                  fake_ticks - 1u, &t, &dropped_v));
            TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
            TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_FAILED, enet_tx_left());
        }
        step_reset();
        sync_rc[0] = L2C_RC_TIMEOUT;
        TEST_ASSERT_EQUAL_INT32(ENET_RC_DATA_SYNC_TIMEOUT, start_default(&t));
        TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_FAILED, enet_tx_left());
        advance_check_next_at((p + 3u) % T_RING);
        TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, enet_tx_left());
        mac_done((p + 3u) % T_RING);
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
        TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_LATE,
                                start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF,
                                              fake_ticks - 1u, &t, &dropped_v));
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_stop(&aborted));
        TEST_ASSERT_EQUAL_UINT32(0u, aborted);
    }
}

/* LLR-ENET-090, LLR-ENET-091: a replacing start that is late: ENET_RC_TX_LATE with *dropped 1, no
 * frame recorded (left OK), the next start at the same position with *dropped 0. */
static void test_replace_then_late(void)
{
    uint32_t t = 0xAAAAAAAAu;

    start_not_taken_at(9u);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_LATE, start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF,
                                                           fake_ticks - 1u, &t, &dropped_v));
    TEST_ASSERT_EQUAL_UINT32(1u, dropped_v);
    TEST_ASSERT_EQUAL_HEX32(0xAAAAAAAAu, t);
    TEST_ASSERT_EQUAL_HEX16(0u, ring[9].status & ENET_RING_BD_R);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_left());
    dropped_v = 0xAAu;
    advance_check_next_at(9u);
    TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
}

/* LLR-ENET-080, LLR-ENET-090: counter and deadline pairs with the difference -1, 0, 1, near
 * 2^31 and across the counter wrap: started (TDAR written, *t_ref the counter) or TX_LATE. */
static void test_deadline_compare(void)
{
    static const uint32_t ticks[] = {
        0x00000005u, 0xFFFFFFF0u, 0x12345678u, 0x12345679u, 0x92345677u, 0x92345678u, 0x00000000u
    };
    static const uint32_t deadline[] = {
        0xFFFFFFF0u, 0x00000005u, 0x12345678u, 0x12345678u, 0x12345678u, 0x12345678u, 0xFFFFFFFFu
    };
    static const int32_t want[] = {
        ENET_RC_TX_LATE, ENET_RC_OK, ENET_RC_OK, ENET_RC_TX_LATE, ENET_RC_TX_LATE, ENET_RC_OK,
        ENET_RC_TX_LATE
    };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(ticks) / sizeof(ticks[0])); i++) {
        uint32_t t = 0xAAAAAAAAu;

        bring_up();
        fake_ticks = ticks[i];
        TEST_ASSERT_EQUAL_INT32(want[i], start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF,
                                                       deadline[i], &t, &dropped_v));
        TEST_ASSERT_EQUAL_HEX32((want[i] == ENET_RC_OK) ? ticks[i] : 0xAAAAAAAAu, t);
        TEST_ASSERT_EQUAL_UINT32((want[i] == ENET_RC_OK) ? 1u : 0u,
                                 fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
    }
}

/* LLR-ENET-091: *dropped (preset 0xAA) after a start that removed nothing and returned BAD_LEN,
 * NOT_READY, BUS_ERROR, TX_HELD, TX_BUSY, OK, DATA_SYNC_TIMEOUT or TX_LATE: 0 each time. */
static void test_dropped_zero(void)
{
    uint32_t t = 0u;

    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());
    dropped_v = 0xAAu;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, start_default(&t));
    TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
    bring_up();
    dropped_v = 0xAAu;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_LEN,
                            start_offsets(HDR_OFF, BODY_OFF, 44u, SN_OFF, DL, &t, &dropped_v));
    TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
    sync_rc[0] = L2C_RC_TIMEOUT;
    dropped_v = 0xAAu;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_DATA_SYNC_TIMEOUT, start_default(&t));
    TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
    step_reset();
    dropped_v = 0xAAu;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_LATE, start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF,
                                                           fake_ticks - 1u, &t, &dropped_v));
    TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
    dropped_v = 0xAAu;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
    dropped_v = 0xAAu;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_HELD, start_default(&t));
    TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
    mac_done(0u);
    fake_reg_set(T_ENET_TDAR, T_TDAR_ACTIVE);
    dropped_v = 0xAAu;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_BUSY, start_default(&t));
    TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
    fake_reg_set(T_ENET_EIR, T_EIR_EBERR);
    dropped_v = 0xAAu;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BUS_ERROR, start_default(&t));
    TEST_ASSERT_EQUAL_UINT32(0u, dropped_v);
}

/* LLR-ENET-087: stop with the last started frame not taken: 1 released, ENET_RC_STOP_ABORTED; after
 * a removal followed by a late refusal (no frame recorded): 0, ENET_RC_OK. */
static void test_stop_not_taken(void)
{
    uint32_t t = 0u;
    uint32_t aborted = 0u;

    start_not_taken_at(0u);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_STOP_ABORTED, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(1u, aborted);

    start_not_taken_at(0u);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_TX_LATE, start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF,
                                                           fake_ticks - 1u, &t, &dropped_v));
    aborted = 99u;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(0u, aborted);
}

/* ------------------------------------------------------------------ stop (LLR-ENET-087) */

/* LLR-ENET-087: stop in the start path with the last started frame held: 1 released,
 * ENET_RC_STOP_ABORTED; ETHEREN cleared. */
static void test_stop_held(void)
{
    uint32_t t = 0u;
    uint32_t aborted = 0u;

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_STOP_ABORTED, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(1u, aborted);
    TEST_ASSERT_EQUAL_HEX32(0u, fake_reg_get(T_ENET_ECR) & T_ECR_ETHEREN);
}

/* ------------------------------------------------- wait of a stop (LLR-ENET-022, 070, 094, 095) */

/* Bound of the wait per frame, by hand: 1538 bytes x 0.8 us + 150 us, rounded up; 3 ticks per us.
 * The step makes three counter steps of one bound. */
#define T_BOUND_US      1381u
#define T_BOUND         (3u * T_BOUND_US)
#define T_STEP          (T_BOUND / 3u)
#define T_PASSES        ((16u * T_BOUND_US) + 1u)

static const uint8_t t_frame[60];

/* n frames given to the MAC, one (n 1) in the start path or n in the submit path, from descriptor
 * first on; each ends by the counter: the first after mac_t ticks, each next one step later. */
static void frames_given(bool submit, uint32_t first, uint32_t n, uint32_t mac_t, uint32_t step)
{
    uint32_t t = 0u;
    uint32_t i;

    for (i = 0u; i < n; i++) {
        if (submit) {
            TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(t_frame, 60u));
        } else {
            TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
        }
        mac_frame[i] = (mac_frame_t){ (first + i) % T_RING, submit ? 1u : 3u,
                                      mac_t + (i * step), 0u };
    }
    step_reset();
    mac_frames = n;
    mac_t0 = fake_ticks;
    tick_step = T_STEP;
}

/* The stop in the log: no TCR write (no graceful stop), the first ECR write clears ETHEREN, no
 * counter read follows it; returns the counter ticks from the first to the last read before it. */
static uint32_t check_stop_log(void)
{
    uint32_t t_first = 0u;
    uint32_t t_last = 0u;
    bool ticks = false;
    bool cleared = false;
    uint32_t i;

    for (i = 0u; i < fake_log_count(); i++) {
        const fake_ev_t *ev = fake_log_at(i);

        if (ev->kind == FAKE_EV_TICKS) {
            TEST_ASSERT_FALSE_MESSAGE(cleared, "wait after the ETHEREN clear");
            t_first = ticks ? t_first : ev->value;
            t_last = ev->value;
            ticks = true;
        } else if ((ev->kind == FAKE_EV_WRITE) && !cleared) {
            TEST_ASSERT_EQUAL_HEX32_MESSAGE(T_ENET_ECR, ev->addr, "write before the ETHEREN clear");
            TEST_ASSERT_EQUAL_HEX32(0u, ev->value & (T_ECR_ETHEREN | T_ECR_RESET));
            cleared = true;
        } else {
            /* reads, barriers, writes after the clear */
        }
    }
    TEST_ASSERT_TRUE(cleared);
    return t_last - t_first;
}

/* LLR-ENET-070, 087, 095: the stop returns only when every frame carries the end mark, then clears
 * ETHEREN: none cut, 0 counted. Start path (one frame) and submit path (1, 3 and 32 frames): mark
 * already there (one pass), coming in the wait, at the last read of the bound. */
static void test_stop_waits_for_the_end_mark(void)
{
    static const struct { bool submit; uint32_t n; uint32_t mac_t; uint32_t step; uint32_t waited; }
    c[] = {
        { false, 1u,     0u,          0u,     T_STEP },
        { false, 1u,     T_STEP + 1u, 0u,     2u * T_STEP },
        { false, 1u,     T_BOUND,     0u,     T_BOUND },
        { true,  1u,     0u,          0u,     T_STEP },
        { true,  1u,     T_BOUND,     0u,     T_BOUND },
        { true,  3u,     T_STEP,      T_STEP, 3u * T_STEP },
        { true,  3u,     T_BOUND,     T_BOUND, 3u * T_BOUND },
        { true,  T_RING, T_BOUND,     T_BOUND, T_RING * T_BOUND },
    };
    uint32_t i;

    for (i = 0u; i < (sizeof(c) / sizeof(c[0])); i++) {
        uint32_t aborted = 99u;

        bring_up();
        frames_given(c[i].submit, 0u, c[i].n, c[i].mac_t, c[i].step);
        TEST_ASSERT_EQUAL_INT32_MESSAGE(ENET_RC_OK, enet_stop(&aborted), "frame cut by the stop");
        TEST_ASSERT_EQUAL_UINT32(0u, aborted);
        TEST_ASSERT_EQUAL_UINT32(c[i].waited, check_stop_log());
    }
}

/* LLR-ENET-094, 095: a stop with every end mark there before the call reads the counter twice
 * (begin and one pass) and does not wait. */
static void test_stop_end_mark_before_the_call(void)
{
    uint32_t path;

    for (path = 0u; path < 2u; path++) {
        uint32_t aborted = 99u;

        bring_up();
        frames_given(path == 1u, 0u, 1u, 0u, 0u);
        mac_run(fake_ticks);
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_stop(&aborted));
        TEST_ASSERT_EQUAL_UINT32(0u, aborted);
        TEST_ASSERT_EQUAL_UINT32(2u, tick_calls);
        (void)check_stop_log();
    }
}

/* LLR-ENET-094, 095: R clear alone is not the end mark: the stop waits for BDU as well; in the
 * submit path also in a descriptor used before, whose BDU is still set from its last frame
 * (LLR-ENET-039). */
static void test_stop_waits_for_bdu(void)
{
    enet_tx_status_t st;
    uint32_t aborted = 99u;
    uint32_t i;

    bring_up();
    frames_given(false, 0u, 1u, 1u, 0u);
    mac_frame[0].bdu_after = T_STEP;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(0u, aborted);
    TEST_ASSERT_EQUAL_UINT32(2u * T_STEP, check_stop_log());

    bring_up();
    for (i = 0u; i < T_RING; i++) {
        frames_given(true, i, 1u, 0u, 0u);
        mac_run(fake_ticks);
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_poll(&st));
    }
    TEST_ASSERT_EQUAL_HEX16(ENET_RING_BD_BDU, ring[1].bdu);
    frames_given(true, 0u, 2u, 1u, 0u);
    mac_frame[1].bdu_after = T_STEP;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(0u, aborted);
    TEST_ASSERT_EQUAL_UINT32(2u * T_STEP, check_stop_log());
}

/* LLR-ENET-070, 087, 095: a frame without the end mark at the last read of the bound: ETHEREN is
 * cleared all the same and the frame counts as aborted; the bound is that of the frames without the
 * mark at the begin; frames that ended are not counted. */
static void test_stop_bound(void)
{
    static const struct {
        bool submit;
        uint32_t n;
        uint32_t mac_t;
        uint32_t step;
        uint32_t aborted;
    } c[] = {
        { false, 1u,     T_BOUND + 1u, 0u,      1u },
        { false, 1u,     T_NEVER,      0u,      1u },
        { true,  1u,     T_BOUND + 1u, 0u,      1u },
        { true,  3u,     T_STEP,       T_NEVER, 2u },
        { true,  T_RING, T_NEVER,      0u,      T_RING },
    };
    uint32_t i;

    for (i = 0u; i < (sizeof(c) / sizeof(c[0])); i++) {
        uint32_t aborted = 99u;

        bring_up();
        frames_given(c[i].submit, 0u, c[i].n, c[i].mac_t, c[i].step);
        TEST_ASSERT_EQUAL_INT32(ENET_RC_STOP_ABORTED, enet_stop(&aborted));
        TEST_ASSERT_EQUAL_UINT32(c[i].aborted, aborted);
        TEST_ASSERT_EQUAL_UINT32(c[i].n * T_BOUND, check_stop_log());
        TEST_ASSERT_EQUAL_HEX32(0u, fake_reg_get(T_ENET_ECR) & T_ECR_ETHEREN);
    }
}

/* LLR-ENET-095: the bound is that of the frames without the mark at the begin: one of three has it
 * already and is not yet reclaimed; the counter wraps in the wait. */
static void test_stop_bound_of_the_frames_left(void)
{
    uint32_t aborted = 0u;

    bring_up();
    fake_ticks = 0xFFFFFFFFu - T_STEP;
    frames_given(true, 0u, 3u, 0u, T_NEVER);
    mac_run(fake_ticks);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_STOP_ABORTED, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(2u, aborted);
    TEST_ASSERT_EQUAL_UINT32(2u * T_BOUND, check_stop_log());
}

/* LLR-ENET-050, 095: a poll between the write of R and that of BDU leaves the frame in the ring, so
 * that a stop right after it still waits for the frame. */
static void test_stop_after_poll_before_bdu(void)
{
    enet_tx_status_t st;
    uint32_t aborted = 99u;

    bring_up();
    frames_given(true, 0u, 1u, 0u, 0u);
    mac_frame[0].bdu_after = T_STEP;
    mac_run(fake_ticks);
    TEST_ASSERT_EQUAL_HEX16(0u, ring[0].status & ENET_RING_BD_R);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_poll(&st));
    TEST_ASSERT_EQUAL_UINT32(0u, st.completed);
    TEST_ASSERT_EQUAL_UINT32(1u, st.pending);
    step_reset();
    tick_step = T_STEP;
    mac_frames = 1u;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(0u, aborted);
    TEST_ASSERT_EQUAL_UINT32(T_STEP, check_stop_log());
}

/* LLR-ENET-095: a counter that does not run: the wait ends after 16 passes per microsecond of the
 * bound plus one (one counter read before the first pass). */
static void test_stop_counter_stopped(void)
{
    uint32_t aborted = 0u;

    bring_up();
    frames_given(false, 0u, 1u, T_NEVER, 0u);
    tick_step = 0u;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_STOP_ABORTED, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(1u, aborted);
    TEST_ASSERT_EQUAL_UINT32(T_PASSES + 1u, tick_calls);
}

/* LLR-ENET-095: ETHEREN clear (bus error halt): no wait, the frame counts as aborted. */
static void test_stop_halted_no_wait(void)
{
    uint32_t aborted = 0u;

    bring_up();
    frames_given(false, 0u, 1u, T_STEP, 0u);
    fake_reg_set(T_ENET_ECR, fake_reg_get(T_ENET_ECR) & ~T_ECR_ETHEREN);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_STOP_ABORTED, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(1u, aborted);
    TEST_ASSERT_EQUAL_UINT32(0u, tick_calls);
}

/* A start and a submit tried from inside the wait: refused, nothing given to the MAC. */
static void try_frames(void)
{
    uint32_t t = 0u;
    uint32_t d = 0u;

    try_in_wait = false;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, start_offsets(HDR_OFF, BODY_OFF, BODY_LEN, SN_OFF,
                                                             DL, &t, &d));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_submit(t_frame, 60u));
    try_in_wait = true;
}

/* LLR-ENET-022, 070: no frame is added while the stop or the init waits. */
static void test_stop_no_new_frame_in_the_wait(void)
{
    uint32_t path;

    for (path = 0u; path < 2u; path++) {
        uint32_t aborted = 99u;

        bring_up();
        frames_given(path == 1u, 0u, 1u, 2u * T_STEP, 0u);
        try_in_wait = true;
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_stop(&aborted));
        TEST_ASSERT_EQUAL_UINT32(0u, aborted);
        TEST_ASSERT_EQUAL_UINT32(3u, tick_calls);

        bring_up();
        frames_given(path == 1u, 0u, 1u, 2u * T_STEP, 0u);
        try_in_wait = true;
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());
        TEST_ASSERT_EQUAL_UINT32(3u, tick_calls);
    }
}

/* LLR-ENET-019, 022, 095: enet_init() on a MAC that is sending, both paths: the same wait before
 * the ETHEREN clear, then the MAC reset; the ring is set up after it. At the bound (never ended)
 * the init goes on and gives a ring without a frame. */
static void test_init_waits_for_the_end_mark(void)
{
    static const struct { bool submit; uint32_t n; uint32_t mac_t; uint32_t waited; } c[] = {
        { false, 1u, 2u * T_STEP, 2u * T_STEP },
        { false, 1u, T_NEVER,     T_BOUND },
        { true,  3u, 2u * T_STEP, 2u * T_STEP },
        { true,  3u, T_NEVER,     3u * T_BOUND },
    };
    uint32_t i;
    uint32_t k;

    for (i = 0u; i < (sizeof(c) / sizeof(c[0])); i++) {
        uint32_t resets = 0u;
        uint32_t aborted = 99u;

        bring_up();
        frames_given(c[i].submit, 0u, c[i].n, c[i].mac_t, 0u);
        fake_log_watch((const uint32_t *)(const void *)&ring[0]);
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());
        TEST_ASSERT_EQUAL_UINT32(c[i].waited, check_stop_log());
        for (k = 0u; k < fake_log_count(); k++) {
            const fake_ev_t *ev = fake_log_at(k);

            if ((ev->kind == FAKE_EV_WRITE) && (ev->addr == T_ENET_ECR)
                && ((ev->value & T_ECR_RESET) != 0u)) {
                resets++;
                /* the ring is not set up yet: length and status of the old frame */
                TEST_ASSERT_NOT_EQUAL_UINT32(0u, ev->watched);
            }
        }
        TEST_ASSERT_EQUAL_UINT32(1u, resets);
        TEST_ASSERT_EQUAL_UINT32(1u, reset_waits);
        TEST_ASSERT_NOT_EQUAL_UINT16(0u, reset_len);     /* nor before the reset has ended */
        for (k = 0u; k < T_RING; k++) {
            TEST_ASSERT_EQUAL_HEX16(0u, ring[k].status & ENET_RING_BD_R);
            TEST_ASSERT_EQUAL_HEX16(0u, ring[k].bdu);
        }
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_stop(&aborted));
        TEST_ASSERT_EQUAL_UINT32(0u, aborted);
    }
}

/* LLR-ENET-006, 019: after a stop at the bound a MAC reset that does not end leaves the old ring
 * unchanged (no new one a late write could meet) and the driver not startable. */
static void test_init_reset_not_ended(void)
{
    static enet_ring_bd_t old[T_RING];
    uint32_t k;

    bring_up();
    frames_given(true, 0u, 3u, T_NEVER, 0u);
    (void)memcpy(old, ring, sizeof(old));
    reset_rc = TIMER_RC_TIMEOUT;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_RESET_TIMEOUT, enet_init());
    TEST_ASSERT_EQUAL_UINT32(3u * T_BOUND, check_stop_log());
    for (k = 0u; k < T_RING; k++) {
        TEST_ASSERT_EQUAL_MEMORY(&old[k], &ring[k], sizeof(old[k]));
    }
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_start(ENET_SPEED_100));
}

/* LLR-ENET-070, LLR-ENET-087: the held frame is released by the first stop only; a second stop
 * (no enet_init() between) reports 0, ENET_RC_OK. */
static void test_stop_twice(void)
{
    uint32_t t = 0u;
    uint32_t aborted = 0u;

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_STOP_ABORTED, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(1u, aborted);
    aborted = 99u;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(0u, aborted);
}

/* LLR-ENET-087: stop in the start path with the last frame left (also with a transmit error) or
 * no frame started: 0 released, ENET_RC_OK. */
static void test_stop_not_held(void)
{
    uint32_t t = 0u;
    uint32_t aborted = 99u;

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    mac_done(0u);
    ring[2].err = ENET_RING_BD_TXE;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(0u, aborted);

    bring_up();
    aborted = 99u;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    mac_done(0u);
    bring_up();                 /* no frame started since this start */
    aborted = 99u;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(0u, aborted);
}

/* LLR-ENET-070, LLR-ENET-087: stop in the submit path still reports the ring count (a frame
 * submitted and not sent). */
static void test_stop_submit_path(void)
{
    static const uint8_t frame[60];
    uint32_t aborted = 0u;

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(frame, 60u));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_STOP_ABORTED, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(1u, aborted);
}

/* Each DMB logged comes after the ECR write of the stop that clears ETHEREN, and there is one. */
static void check_dmb_after_etheren_clear(void)
{
    uint32_t i;
    bool cleared = false;
    bool dmb_seen = false;

    for (i = 0u; i < fake_log_count(); i++) {
        const fake_ev_t *ev = fake_log_at(i);

        if ((ev->kind == FAKE_EV_WRITE) && (ev->addr == T_ENET_ECR)
            && ((ev->value & T_ECR_ETHEREN) == 0u)) {
            cleared = true;
        }
        if (ev->kind == FAKE_EV_DMB) {
            TEST_ASSERT_TRUE_MESSAGE(cleared, "DMB before the ETHEREN clear of the stop");
            dmb_seen = true;
        }
    }
    TEST_ASSERT_TRUE(dmb_seen);
}

/* LLR-ENET-070, LLR-ENET-087: the held test of the start path is made after a DMB that follows the
 * register accesses of the stop: a frame the MAC releases by that DMB (an older, held descriptor
 * before it) is not counted, 0, ENET_RC_OK. */
static void test_stop_held_read_after_dmb(void)
{
    uint32_t t = 0u;
    uint32_t aborted = 99u;

    bring_up();
    watch_p = 0u;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    step_reset();
    dmb_release_at = 1u;
    tick_step = T_STEP;         /* the wait ends by its bound */
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(0u, aborted);
    TEST_ASSERT_EQUAL_UINT32(1u, dmb_calls);
    check_dmb_after_etheren_clear();
}

/* LLR-ENET-070: the reclaim of the submit path reads the ring after the same DMB: a frame the MAC
 * completes by that DMB is reclaimed, not released, 0, ENET_RC_OK. */
static void test_stop_submit_reclaim_after_dmb(void)
{
    static const uint8_t frame[60];
    uint32_t aborted = 99u;

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(frame, 60u));
    TEST_ASSERT_EQUAL_HEX16(ENET_RING_BD_R, ring[0].status & ENET_RING_BD_R);
    step_reset();
    watch_p = 0u;
    dmb_release_at = 1u;
    tick_step = T_STEP;         /* the wait ends by its bound */
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(0u, aborted);
    TEST_ASSERT_EQUAL_UINT32(1u, dmb_calls);
    check_dmb_after_etheren_clear();
}

/* An init that gives the code want: PHY reset line driven low, driver not startable. */
static void check_init_failed(int32_t want)
{
    fake_reg_set(T_GPIO3_DR, 0xFFFFFFFFu);
    fake_log_clear();
    TEST_ASSERT_EQUAL_INT32(want, enet_init());
    TEST_ASSERT_EQUAL_HEX32(0u, fake_reg_get(T_GPIO3_DR) & T_PHY_RESET);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_start(ENET_SPEED_100));
}

/* LLR-ENET-025, LLR-ENET-020: the PHY step of the init stops at its first failure (identifier,
 * skew, power down) and gives ENET_RC_PHY_ID for a rejected identifier, ENET_RC_MDIO_TIMEOUT for a
 * failed access; PHY reset line low, not startable. Skew reached: the three board values. */
static void test_init_phy_failure(void)
{
    static const struct { int32_t id; int32_t skew; int32_t down; uint32_t calls; int32_t want; }
    c[] = {
        { KSZ9021_RC_PHY_ID, KSZ9021_RC_OK, KSZ9021_RC_OK, 1u, ENET_RC_PHY_ID },
        { KSZ9021_RC_MDIO_TIMEOUT, KSZ9021_RC_OK, KSZ9021_RC_OK, 1u, ENET_RC_MDIO_TIMEOUT },
        { KSZ9021_RC_OK, KSZ9021_RC_MDIO_TIMEOUT, KSZ9021_RC_OK, 2u, ENET_RC_MDIO_TIMEOUT },
        { KSZ9021_RC_OK, KSZ9021_RC_OK, KSZ9021_RC_MDIO_TIMEOUT, 3u, ENET_RC_MDIO_TIMEOUT },
    };
    static const uint32_t order[3] = { T_CALL_CHECK_ID, T_CALL_SET_SKEW, T_CALL_POWER_DOWN };
    uint32_t i;
    uint32_t k;

    for (i = 0u; i < (sizeof(c) / sizeof(c[0])); i++) {
        uint32_t calls = 0u;

        fake_check_id_rc = c[i].id;
        fake_set_skew_rc = c[i].skew;
        fake_power_down_rc = c[i].down;
        check_init_failed(c[i].want);
        for (k = 0u; k < fake_log_count(); k++) {
            const fake_ev_t *ev = fake_log_at(k);

            if ((ev->kind == FAKE_EV_CALL)
                && ((ev->addr == order[0]) || (ev->addr == order[1]) || (ev->addr == order[2]))) {
                TEST_ASSERT_TRUE(calls < 3u);
                TEST_ASSERT_EQUAL_UINT32(order[calls], ev->addr);
                calls++;
            }
        }
        TEST_ASSERT_EQUAL_UINT32(c[i].calls, calls);
    }
    TEST_ASSERT_EQUAL_HEX16(0xF0F0u, skew_set.clk_ctl);
    TEST_ASSERT_EQUAL_HEX16(0x0000u, skew_set.rx_data);
    TEST_ASSERT_EQUAL_HEX16(0x7777u, skew_set.tx_data);
}

/* LLR-ENET-023, LLR-ENET-020: IPG clock without MSCR values (LLR-ENET-008: 0, above 320 MHz):
 * ENET_RC_MDIO_TIMEOUT, MSCR not written. */
static void test_init_no_mdc(void)
{
    static const uint32_t ipg[2] = { 0u, 320000001u };
    uint32_t i;

    for (i = 0u; i < 2u; i++) {
        fake_ipg_hz = ipg[i];
        check_init_failed(ENET_RC_MDIO_TIMEOUT);
        TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_MSCR));
    }
}

/* LLR-ENET-070, LLR-ENET-074: the last init did not reach the ring set-up: the stop and the fatal
 * stop access no hardware, the stop reports nothing released. */
static void test_stops_after_failed_init(void)
{
    uint32_t aborted = 99u;

    bring_up();
    reset_rc = TIMER_RC_TIMEOUT;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_RESET_TIMEOUT, enet_init());
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_stop(&aborted));
    TEST_ASSERT_EQUAL_UINT32(0u, aborted);
    enet_fatal_stop();
    check_no_effect();
}

/* LLR-ENET-070: the codes of the stop, called without a place for the number, as netif_stop()
 * does: a held frame STOP_ABORTED with ETHEREN clear, nothing left to release OK. */
static void test_stop_without_count(void)
{
    uint32_t t = 0u;

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, start_default(&t));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_STOP_ABORTED, enet_stop(NULL));
    TEST_ASSERT_EQUAL_HEX32(0u, fake_reg_get(T_ENET_ECR) & T_ECR_ETHEREN);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_stop(NULL));
}

/* LLR-ENET-074: one TCR write, GTS set beside FDEN (LLR-ENET-016), then a DSB, nothing else; the
 * driver stays ready. */
static void test_fatal_stop(void)
{
    bring_up();
    snap();
    enet_fatal_stop();
    TEST_ASSERT_EQUAL_UINT32(2u, fake_log_count());
    check_log_entry(0u, FAKE_EV_WRITE, T_ENET_TCR, 0x5u);
    TEST_ASSERT_EQUAL_INT(FAKE_EV_DSB, fake_log_at(1u)->kind);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(t_frame, 60u));
}

/* The accesses of one MDIO frame from the last log clear: EIR MII cleared, mmfr written, then the
 * wait for EIR MII of at most 1000 us, in this order, each once. */
static void check_mdio_frame(uint32_t mmfr)
{
    check_log_entry(0u, FAKE_EV_WRITE, T_ENET_EIR, T_EIR_MII);
    check_log_entry(1u, FAKE_EV_WRITE, T_ENET_MMFR, mmfr);
    check_log_entry(2u, FAKE_EV_CALL, T_CALL_MII_WAIT, 1000u);
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_MMFR));
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_CALL, T_CALL_MII_WAIT));
}

/* LLR-ENET-010, LLR-ENET-024: one frame at PHY address 6 (LLR-ENET-009) after EIR MII is cleared,
 * then one wait of at most 1000 us for EIR MII; the value read after it. MII not set: the time-out
 * code after the same one wait, no second one. */
static void test_mdio_access(void)
{
    uint16_t v = 0u;

    fake_reg_force(T_ENET_MMFR, 0x6306A55Au);
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, ksz9021_mdio_read(1u, &v));
    TEST_ASSERT_EQUAL_HEX16(0xA55Au, v);
    check_mdio_frame(0x63060000u);
    check_log_entry(fake_log_count() - 1u, FAKE_EV_READ, T_ENET_MMFR, 0x6306A55Au);

    fake_log_clear();
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, ksz9021_mdio_write(31u, 0x1234u));
    check_mdio_frame(0x537E1234u);

    mii_rc = TIMER_RC_TIMEOUT;
    fake_log_clear();
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_MDIO_TIMEOUT, ksz9021_mdio_read(1u, &v));
    check_mdio_frame(0x63060000u);
    fake_log_clear();
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_MDIO_TIMEOUT, ksz9021_mdio_write(31u, 0x1234u));
    check_mdio_frame(0x537E1234u);
}

/* LLR-ENET-024: register above 31 or NULL value: KSZ9021_RC_BAD_ARG without an access. */
static void test_mdio_bad_arguments(void)
{
    uint16_t v = 0u;

    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_mdio_read(32u, &v));
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_mdio_read(1u, NULL));
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_mdio_write(32u, 0u));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count());
}

/* The only submit since the last log clear has queued the len bytes of frame in descriptor pos: its
 * buffer holds them, its length is len, R is set, and TDAR is written once. */
static void check_queued(uint32_t pos, const uint8_t *frame, uint32_t len)
{
    uint8_t copy[ENET_TX_BUF_BYTES];
    uint32_t i;

    TEST_ASSERT_EQUAL_HEX32(enet_dma_buf_bus(pos), ring[pos].buf);
    for (i = 0u; i < len; i++) {
        copy[i] = enet_dma_buf(pos)[i];
    }
    TEST_ASSERT_EQUAL_HEX8_ARRAY(frame, copy, len);
    TEST_ASSERT_EQUAL_UINT16(len, ring[pos].len);
    TEST_ASSERT_EQUAL_HEX16(ENET_RING_BD_R, ring[pos].status & ENET_RING_BD_R);
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
}

/* LLR-ENET-034, LLR-ENET-038, LLR-ENET-043: 1515 bytes refused, nothing queued; 1514 bytes copied
 * into the buffer of descriptor 0 and queued, TDAR written, ENET_RC_OK; a frame of 60 other bytes
 * into the next buffer, the first one unchanged. */
static void test_submit_longest(void)
{
    static uint8_t frame[1515];
    static uint8_t next[60];
    uint32_t i;

    for (i = 0u; i < sizeof(frame); i++) {
        frame[i] = (uint8_t)((i % 251u) + 1u);      /* no byte 0; 251: no period of a buffer */
    }
    memset(next, 0xFF, sizeof(next));
    bring_up();
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_LEN, enet_tx_submit(frame, 1515u));
    check_no_effect();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(frame, 1514u));
    check_queued(0u, frame, 1514u);
    fake_log_clear();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(next, 60u));
    check_queued(1u, next, 60u);
    check_queued(0u, frame, 1514u);
}

/* LLR-ENET-052: one poll with the code want: the count of this call, the frames still pending and
 * the error flags, each compared; the members hold other values before the call. */
static void check_poll(int32_t want, uint32_t completed, uint32_t pending, uint32_t errors)
{
    enet_tx_status_t st = { 0xA5A5A5A5u, 0xA5A5A5A5u, 0xA5A5A5A5u };

    TEST_ASSERT_EQUAL_INT32(want, enet_tx_poll(&st));
    TEST_ASSERT_EQUAL_UINT32(completed, st.completed);
    TEST_ASSERT_EQUAL_UINT32(pending, st.pending);
    TEST_ASSERT_EQUAL_HEX32(errors, st.errors);
}

/* The MAC has sent the frame of the submit path in descriptor pos: R clear, BDU set. */
static void submit_done(uint32_t pos)
{
    ring[pos].status = (uint16_t)(ring[pos].status & ~ENET_RING_BD_R);
    ring[pos].bdu = ENET_RING_BD_BDU;
}

/* The EIR bits cleared (written 1) since the last log clear are exactly want. */
static void check_eir_cleared(uint32_t want)
{
    uint32_t cleared = 0u;
    uint32_t i;

    for (i = 0u; i < fake_log_count(); i++) {
        const fake_ev_t *ev = fake_log_at(i);

        if ((ev->kind == FAKE_EV_WRITE) && (ev->addr == T_ENET_EIR)) {
            cleared |= ev->value;
        }
    }
    TEST_ASSERT_EQUAL_HEX32(want, cleared);
}

/* LLR-ENET-052, LLR-ENET-054: three frames, two of them sent, and the transmit error events late
 * collision, retry limit and underrun: reported by the poll that finds them, with ENET_RC_OK, and
 * not by the next one. Each poll clears exactly the transmit events it has read, not MII or GRA. */
static void test_poll_status(void)
{
    const uint32_t errors = T_EIR_LC | T_EIR_RL | T_EIR_UN;
    uint32_t i;

    bring_up();
    for (i = 0u; i < 3u; i++) {
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(t_frame, 60u));
    }
    submit_done(0u);
    submit_done(1u);
    fake_reg_set(T_ENET_EIR, errors | T_EIR_TXF | T_EIR_MII | T_EIR_GRA);
    fake_log_clear();
    check_poll(ENET_RC_OK, 2u, 1u,
               ENET_TXERR_LATE_COLLISION | ENET_TXERR_RETRY_LIMIT | ENET_TXERR_UNDERRUN);
    check_eir_cleared(errors | T_EIR_TXF);
    /* the fake keeps the value written: the register after the clear, with a new event */
    fake_reg_set(T_ENET_EIR, T_EIR_TXB | T_EIR_MII | T_EIR_GRA);
    fake_log_clear();
    check_poll(ENET_RC_OK, 0u, 1u, 0u);
    check_eir_cleared(T_EIR_TXB);
}

/* LLR-ENET-037, LLR-ENET-046: 32 frames not reclaimed: ENET_RC_RING_FULL, nothing queued; the
 * length check comes first; a reclaimed descriptor is free again. */
static void test_submit_ring_full(void)
{
    uint32_t i;

    bring_up();
    for (i = 0u; i < 32u; i++) {
        TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(t_frame, 60u));
    }
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_RING_FULL, enet_tx_submit(t_frame, 60u));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_LEN, enet_tx_submit(t_frame, 59u));
    check_no_effect();
    submit_done(0u);
    check_poll(ENET_RC_OK, 1u, 31u, 0u);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(t_frame, 60u));
}

/* LLR-ENET-044: sync after the copy not completed: ENET_RC_DATA_SYNC_TIMEOUT, R 0, no TDAR write,
 * nothing queued, the same descriptor used next. */
static void test_submit_data_sync_timeout(void)
{
    bring_up();
    sync_rc[0] = L2C_RC_TIMEOUT;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_DATA_SYNC_TIMEOUT, enet_tx_submit(t_frame, 60u));
    TEST_ASSERT_EQUAL_HEX16(0u, ring[0].status & ENET_RING_BD_R);
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
    check_poll(ENET_RC_OK, 0u, 0u, 0u);
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(t_frame, 60u));
    TEST_ASSERT_TRUE((ring[0].status & ENET_RING_BD_R) != 0u);
    TEST_ASSERT_EQUAL_HEX16(0u, ring[1].status & ENET_RING_BD_R);
}

/* A frame queued whose TDAR write is outstanding; TDAR then reads active, so that only the record
 * asks for a TDAR write (not LLR-ENET-056). */
static void submit_outstanding(void)
{
    bring_up();
    sync_rc[1] = L2C_RC_TIMEOUT;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_SYNC_TIMEOUT, enet_tx_submit(t_frame, 60u));
    TEST_ASSERT_TRUE((ring[0].status & ENET_RING_BD_R) != 0u);
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
    fake_reg_set(T_ENET_TDAR, T_TDAR_ACTIVE);
    step_reset();
}

/* The last three log entries: DSB, sync, TDAR write; the only TDAR write of the step. */
static void check_kick_last(void)
{
    const uint32_t n = fake_log_count();

    TEST_ASSERT_TRUE(n >= 3u);
    TEST_ASSERT_EQUAL_INT(FAKE_EV_DSB, fake_log_at(n - 3u)->kind);
    TEST_ASSERT_EQUAL_INT(FAKE_EV_SYNC, fake_log_at(n - 2u)->kind);
    check_log_entry(n - 1u, FAKE_EV_WRITE, T_ENET_TDAR, T_TDAR_ACTIVE);
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
}

/* LLR-ENET-041, LLR-ENET-042: the outstanding TDAR write is made by the next poll, or by the next
 * submit, also of a refused length; a sync that does not complete keeps the record; then it is
 * cleared: no further TDAR write. A frame accepted by that submit gets its own TDAR write after the
 * outstanding one. */
static void test_outstanding_kick(void)
{
    uint32_t by_submit;

    for (by_submit = 0u; by_submit < 2u; by_submit++) {
        uint32_t i;

        submit_outstanding();
        sync_rc[0] = L2C_RC_TIMEOUT;
        for (i = 0u; i < 3u; i++) {     /* sync time-out, completed, nothing outstanding */
            if (by_submit == 1u) {
                TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_LEN, enet_tx_submit(t_frame, 59u));
            } else {
                check_poll(ENET_RC_OK, 0u, 1u, 0u);
            }
            if (i == 1u) {
                check_kick_last();
            } else {
                TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
            }
            fake_log_clear();
        }
    }
    submit_outstanding();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(t_frame, 60u));
    TEST_ASSERT_EQUAL_INT(FAKE_EV_DSB, fake_log_at(0u)->kind);
    TEST_ASSERT_EQUAL_INT(FAKE_EV_SYNC, fake_log_at(1u)->kind);
    check_log_entry(2u, FAKE_EV_WRITE, T_ENET_TDAR, T_TDAR_ACTIVE);
    TEST_ASSERT_EQUAL_UINT32(2u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
}

/* LLR-ENET-042: a TDAR write is outstanding when enet_init() is called: it writes no TDAR, and
 * neither does the poll after the next start (the record is cleared). enet_stop(): no TDAR write;
 * that it clears the record shows in no call: after it only enet_init() makes the driver ready
 * again, which clears the record too. The frame never ends: both waits end by their bound. */
static void test_outstanding_cleared(void)
{
    enet_tx_status_t st;

    submit_outstanding();
    tick_step = T_STEP;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_start(ENET_SPEED_100));
    fake_reg_set(T_ENET_EIR, 0u);     /* write-1-to-clear, as in bring_up() */
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_poll(&st));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));

    submit_outstanding();
    tick_step = T_STEP;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_STOP_ABORTED, enet_stop(NULL));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
}

/* LLR-ENET-035: poll with NULL: ENET_RC_BAD_ARG, not ready and ready; not ready (initialised,
 * stopped): ENET_RC_NOT_READY; no access. */
static void test_poll_refused(void)
{
    enet_tx_status_t st;

    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_init());
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG, enet_tx_poll(NULL));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_poll(&st));
    check_no_effect();
    bring_up();
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_BAD_ARG, enet_tx_poll(NULL));
    check_no_effect();
    (void)enet_stop(NULL);
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_poll(&st));
    check_no_effect();
}

/* LLR-ENET-055, LLR-ENET-052, LLR-ENET-054: EBERR decoded: ENET_RC_BUS_ERROR with the flag and the
 * pending count, the event cleared, no TDAR write although one is outstanding and TDAR reads 0;
 * then not ready, not startable. */
static void test_poll_bus_error(void)
{
    enet_tx_status_t st;

    submit_outstanding();
    fake_reg_set(T_ENET_TDAR, 0u);
    fake_reg_set(T_ENET_EIR, T_EIR_EBERR);
    check_poll(ENET_RC_BUS_ERROR, 0u, 1u, ENET_TXERR_BUS_ERROR);
    check_eir_cleared(T_EIR_EBERR);
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
    snap();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_poll(&st));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_tx_submit(t_frame, 60u));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_NOT_READY, enet_start(ENET_SPEED_100));
    check_no_effect();
}

/* LLR-ENET-056: a frame pending and TDAR 0: the poll writes TDAR after DSB and sync; the sync not
 * completed: no write, recorded (the next poll writes although TDAR reads active); TDAR active or
 * no frame pending: no write. */
static void test_poll_rekick(void)
{
    enet_tx_status_t st;

    bring_up();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_poll(&st));     /* TDAR 0, nothing pending */
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_submit(t_frame, 60u));
    step_reset();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_poll(&st));     /* TDAR active */
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));

    fake_reg_set(T_ENET_TDAR, 0u);                              /* the write was lost */
    step_reset();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_poll(&st));
    check_kick_last();

    fake_reg_set(T_ENET_TDAR, 0u);
    step_reset();
    sync_rc[0] = L2C_RC_TIMEOUT;
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_poll(&st));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_ENET_TDAR));
    fake_reg_set(T_ENET_TDAR, T_TDAR_ACTIVE);
    step_reset();
    TEST_ASSERT_EQUAL_INT32(ENET_RC_OK, enet_tx_poll(&st));
    check_kick_last();
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_init_tfwr_no_etheren);
    RUN_TEST(test_start_ecr);
    RUN_TEST(test_start_sequence);
    RUN_TEST(test_start_phy_failure);
    RUN_TEST(test_start_bad_speed);
    RUN_TEST(test_path_start_first);
    RUN_TEST(test_path_submit_first);
    RUN_TEST(test_path_not_latched_before_ready_check);
    RUN_TEST(test_path_latched_by_ready_check);
    RUN_TEST(test_path_reopened_by_init_and_start);
    RUN_TEST(test_desc_p0);
    RUN_TEST(test_desc_p29);
    RUN_TEST(test_desc_p30);
    RUN_TEST(test_desc_p31);
    RUN_TEST(test_publish_order);
    RUN_TEST(test_lost_kick_rewritten);
    RUN_TEST(test_lost_kick_not_rewritten_when_taken);
    RUN_TEST(test_kick_taken_not_rewritten);
    RUN_TEST(test_lost_kick_desc_after_dmb);
    RUN_TEST(test_start_command_dmb_only_on_tdar_clear);
    RUN_TEST(test_first_sync_timeout);
    RUN_TEST(test_second_sync_timeout);
    RUN_TEST(test_position_after_init);
    RUN_TEST(test_position_after_starts);
    RUN_TEST(test_check_null);
    RUN_TEST(test_check_pool_range);
    RUN_TEST(test_check_piece_align);
    RUN_TEST(test_check_body_len);
    RUN_TEST(test_check_not_ready);
    RUN_TEST(test_start_without_link);
    RUN_TEST(test_submit_without_link);
    RUN_TEST(test_link_read_at_call);
    RUN_TEST(test_link_not_read);
    RUN_TEST(test_check_held);
    RUN_TEST(test_check_order);
    RUN_TEST(test_left_answers);
    RUN_TEST(test_left_dmb_first);
    RUN_TEST(test_start_check_dmb_first);
    RUN_TEST(test_left_released_at_dmb);
    RUN_TEST(test_start_check_released_at_dmb);
    RUN_TEST(test_halt_start);
    RUN_TEST(test_halt_start_held);
    RUN_TEST(test_halt_left);
    RUN_TEST(test_halt_between_reads);
    RUN_TEST(test_halt_other_eir_bits);
    RUN_TEST(test_stop_held);
    RUN_TEST(test_stop_waits_for_the_end_mark);
    RUN_TEST(test_stop_end_mark_before_the_call);
    RUN_TEST(test_stop_waits_for_bdu);
    RUN_TEST(test_stop_bound);
    RUN_TEST(test_stop_bound_of_the_frames_left);
    RUN_TEST(test_stop_after_poll_before_bdu);
    RUN_TEST(test_stop_counter_stopped);
    RUN_TEST(test_stop_halted_no_wait);
    RUN_TEST(test_stop_no_new_frame_in_the_wait);
    RUN_TEST(test_init_waits_for_the_end_mark);
    RUN_TEST(test_init_reset_not_ended);
    RUN_TEST(test_stop_twice);
    RUN_TEST(test_stop_not_held);
    RUN_TEST(test_stop_submit_path);
    RUN_TEST(test_stop_held_read_after_dmb);
    RUN_TEST(test_stop_submit_reclaim_after_dmb);
    RUN_TEST(test_left_not_taken);
    RUN_TEST(test_replace_not_taken);
    RUN_TEST(test_replace_then_sync_timeout);
    RUN_TEST(test_late_refused);
    RUN_TEST(test_late_keeps_result);
    RUN_TEST(test_replace_then_late);
    RUN_TEST(test_deadline_compare);
    RUN_TEST(test_dropped_zero);
    RUN_TEST(test_start_mac_active);
    RUN_TEST(test_stop_not_taken);
    RUN_TEST(test_init_phy_failure);
    RUN_TEST(test_init_no_mdc);
    RUN_TEST(test_stops_after_failed_init);
    RUN_TEST(test_stop_without_count);
    RUN_TEST(test_fatal_stop);
    RUN_TEST(test_mdio_access);
    RUN_TEST(test_mdio_bad_arguments);
    RUN_TEST(test_submit_longest);
    RUN_TEST(test_poll_status);
    RUN_TEST(test_submit_ring_full);
    RUN_TEST(test_submit_data_sync_timeout);
    RUN_TEST(test_outstanding_kick);
    RUN_TEST(test_outstanding_cleared);
    RUN_TEST(test_poll_refused);
    RUN_TEST(test_poll_bus_error);
    RUN_TEST(test_poll_rekick);
    return UNITY_END();
}
