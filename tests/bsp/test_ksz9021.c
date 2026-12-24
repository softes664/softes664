/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: KSZ9021 PHY helpers. The fake MDIO functions record every access and return
 * read values from a queue; an access can be made to fail by its position.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "unity.h"
#include "ksz9021.h"

#define LOG_MAX     16u
#define NO_FAIL     0xFFFFFFFFu

typedef struct {
    bool write;
    uint32_t reg;
    uint16_t value;     /* written value, or value returned by a read */
} access_t;

static access_t log_acc[LOG_MAX];
static uint32_t n_acc;              /* accesses attempted */
static uint16_t read_queue[LOG_MAX];
static uint32_t n_queue;
static uint32_t read_pos;
static uint32_t fail_at;            /* index of the access that fails, NO_FAIL for none */
static int32_t fail_rc;             /* code returned by the failing access */

/* Board skew values read back from the SABRE Lite. */
static const ksz9021_skew_t board_skew = { 0xF0F0u, 0x0000u, 0x7777u };

static int32_t record(bool write, uint32_t reg, uint16_t value)
{
    int32_t rc = KSZ9021_RC_OK;
    TEST_ASSERT_TRUE_MESSAGE(n_acc < LOG_MAX, "too many MDIO accesses");
    TEST_ASSERT_TRUE_MESSAGE(reg <= 31u, "MDIO register out of range");
    log_acc[n_acc].write = write;
    log_acc[n_acc].reg = reg;
    log_acc[n_acc].value = value;
    if (n_acc == fail_at) {
        rc = fail_rc;
    }
    n_acc++;
    return rc;
}

int32_t ksz9021_mdio_read(uint32_t reg, uint16_t *value)
{
    uint16_t v = 0xDEADu;
    int32_t rc;
    TEST_ASSERT_NOT_NULL(value);
    if (read_pos < n_queue) {
        v = read_queue[read_pos];
        read_pos++;
    }
    rc = record(false, reg, v);
    if (rc == KSZ9021_RC_OK) {
        *value = v;
    }
    return rc;
}

int32_t ksz9021_mdio_write(uint32_t reg, uint16_t value)
{
    return record(true, reg, value);
}

static void queue_reads(const uint16_t *values, uint32_t n)
{
    uint32_t i;
    for (i = 0u; i < n; i++) {
        read_queue[i] = values[i];
    }
    n_queue = n;
    read_pos = 0u;
}

static void reset_fake(void)
{
    n_acc = 0u;
    n_queue = 0u;
    read_pos = 0u;
    fail_at = NO_FAIL;
    fail_rc = KSZ9021_RC_MDIO_TIMEOUT;
}

static void expect_access(uint32_t i, bool write, uint32_t reg, uint16_t value)
{
    TEST_ASSERT_TRUE(i < n_acc);
    TEST_ASSERT_EQUAL(write, log_acc[i].write);
    TEST_ASSERT_EQUAL_UINT32(reg, log_acc[i].reg);
    TEST_ASSERT_EQUAL_HEX16(value, log_acc[i].value);
}

void setUp(void)
{
    reset_fake();
}

void tearDown(void)
{
}

/* ------------------------------------------------------------------ identifier */

static int32_t check_id_with(uint16_t r2, uint16_t r3)
{
    const uint16_t v[2] = { r2, r3 };
    reset_fake();
    queue_reads(v, 2u);
    return ksz9021_check_id();
}

/* LLR-ENET-012: 0x0022 / 0x1610..0x161F accepted; registers 2 then 3 read. */
static void test_id_accepted(void)
{
    uint16_t rev;
    for (rev = 0u; rev <= 0xFu; rev++) {
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, check_id_with(0x0022u, (uint16_t)(0x1610u | rev)));
    }
    TEST_ASSERT_EQUAL_UINT32(2u, n_acc);
    expect_access(0u, false, 2u, 0x0022u);
    expect_access(1u, false, 3u, 0x161Fu);
}

/* LLR-ENET-012: other register 2 or register 3 values rejected. */
static void test_id_rejected(void)
{
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_PHY_ID, check_id_with(0x0023u, 0x1611u));
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_PHY_ID, check_id_with(0x0000u, 0x1611u));
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_PHY_ID, check_id_with(0xFFFFu, 0xFFFFu));
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_PHY_ID, check_id_with(0x0022u, 0x1620u));  /* KSZ9031 */
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_PHY_ID, check_id_with(0x0022u, 0x1600u));
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_PHY_ID, check_id_with(0x0022u, 0x0000u));
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_PHY_ID, check_id_with(0x0022u, 0xFFFFu));
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_PHY_ID, check_id_with(0x0022u, 0x1E10u));
}

/* LLR-ENET-011: a failing access stops the sequence and its code is returned. */
static void test_id_mdio_failure(void)
{
    uint32_t k;
    for (k = 0u; k < 2u; k++) {
        const uint16_t v[2] = { 0x0022u, 0x1611u };
        reset_fake();
        queue_reads(v, 2u);
        fail_at = k;
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_MDIO_TIMEOUT, ksz9021_check_id());
        TEST_ASSERT_EQUAL_UINT32(k + 1u, n_acc);
    }
}

/* LLR-ENET-011: any failure code of the MDIO functions is reported as KSZ9021_RC_MDIO_TIMEOUT. */
static void test_mdio_failure_code_normalised(void)
{
    const int32_t codes[3] = { -99, 1, (int32_t)0x80000000u };
    uint32_t i;
    for (i = 0u; i < 3u; i++) {
        bool up = true;
        reset_fake();
        fail_rc = codes[i];
        fail_at = 0u;
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_MDIO_TIMEOUT, ksz9021_check_id());
        reset_fake();
        fail_rc = codes[i];
        fail_at = 0u;
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_MDIO_TIMEOUT, ksz9021_set_speed(KSZ9021_SPEED_100));
        reset_fake();
        fail_rc = codes[i];
        fail_at = 0u;
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_MDIO_TIMEOUT, ksz9021_link(KSZ9021_SPEED_100, &up));
        TEST_ASSERT_FALSE(up);
    }
}

/* ------------------------------------------------------------------ extended registers */

/* LLR-ENET-013: write = reg 11 with 0x8000 + number, then reg 12 with the value. */
static void test_ext_write_order(void)
{
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, ksz9021_ext_write(0x104u, 0xF0F0u));
    TEST_ASSERT_EQUAL_UINT32(2u, n_acc);
    expect_access(0u, true, 11u, 0x8104u);
    expect_access(1u, true, 12u, 0xF0F0u);

    reset_fake();
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, ksz9021_ext_write(KSZ9021_EXT_REG_MAX, 0x0001u));
    expect_access(0u, true, 11u, 0x81FFu);
    expect_access(1u, true, 12u, 0x0001u);

    reset_fake();
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, ksz9021_ext_write(0u, 0xFFFFu));
    expect_access(0u, true, 11u, 0x8000u);
    expect_access(1u, true, 12u, 0xFFFFu);
}

/* LLR-ENET-013: read = reg 11 with the number, then read reg 13. */
static void test_ext_read_order(void)
{
    const uint16_t v[1] = { 0x00A6u };
    uint16_t value = 0u;

    queue_reads(v, 1u);
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, ksz9021_ext_read(0x101u, &value));
    TEST_ASSERT_EQUAL_HEX16(0x00A6u, value);
    TEST_ASSERT_EQUAL_UINT32(2u, n_acc);
    expect_access(0u, true, 11u, 0x0101u);
    expect_access(1u, false, 13u, 0x00A6u);
}

/* LLR-ENET-027: extended register number out of range or NULL: no MDIO access. */
static void test_ext_bad_arguments(void)
{
    uint16_t value = 0x1234u;

    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_ext_write(0x200u, 0u));
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_ext_write(0x8104u, 0u));
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_ext_write(0xFFFFFFFFu, 0u));
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_ext_read(0x200u, &value));
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_ext_read(0x104u, NULL));
    TEST_ASSERT_EQUAL_HEX16(0x1234u, value);
    TEST_ASSERT_EQUAL_UINT32(0u, n_acc);
}

/* LLR-ENET-011: failure at each access of an extended write and read stops the sequence. */
static void test_ext_mdio_failure(void)
{
    uint32_t k;
    for (k = 0u; k < 2u; k++) {
        uint16_t value = 0x1234u;
        reset_fake();
        fail_at = k;
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_MDIO_TIMEOUT, ksz9021_ext_write(0x104u, 1u));
        TEST_ASSERT_EQUAL_UINT32(k + 1u, n_acc);
        reset_fake();
        fail_at = k;
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_MDIO_TIMEOUT, ksz9021_ext_read(0x104u, &value));
        TEST_ASSERT_EQUAL_UINT32(k + 1u, n_acc);
        TEST_ASSERT_EQUAL_HEX16(0x1234u, value);
    }
}

/* ------------------------------------------------------------------ skew */

/* LLR-ENET-014: 260, 261, 262 written in order with the board values. */
static void test_skew_board_values(void)
{
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, ksz9021_set_skew(&board_skew));
    TEST_ASSERT_EQUAL_UINT32(6u, n_acc);
    expect_access(0u, true, 11u, 0x8104u);
    expect_access(1u, true, 12u, 0xF0F0u);
    expect_access(2u, true, 11u, 0x8105u);
    expect_access(3u, true, 12u, 0x0000u);
    expect_access(4u, true, 11u, 0x8106u);
    expect_access(5u, true, 12u, 0x7777u);
}

/* LLR-ENET-014: each field goes to its own register. */
static void test_skew_distinct_values(void)
{
    const ksz9021_skew_t s = { 0x1111u, 0x2222u, 0x3333u };
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, ksz9021_set_skew(&s));
    expect_access(1u, true, 12u, 0x1111u);
    expect_access(3u, true, 12u, 0x2222u);
    expect_access(5u, true, 12u, 0x3333u);
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_set_skew(NULL));
    TEST_ASSERT_EQUAL_UINT32(6u, n_acc);
}

/* LLR-ENET-011: failure at each of the 6 accesses stops the sequence. */
static void test_skew_mdio_failure(void)
{
    uint32_t k;
    for (k = 0u; k < 6u; k++) {
        reset_fake();
        fail_at = k;
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_MDIO_TIMEOUT, ksz9021_set_skew(&board_skew));
        TEST_ASSERT_EQUAL_UINT32(k + 1u, n_acc);
    }
}

/* ------------------------------------------------------------------ fixed speed */

/* LLR-ENET-026: 10 and 100 accepted; every other value (also 1000) rejected. */
static void test_speed_valid(void)
{
    TEST_ASSERT_TRUE(ksz9021_speed_valid(10u));
    TEST_ASSERT_TRUE(ksz9021_speed_valid(100u));
    TEST_ASSERT_FALSE(ksz9021_speed_valid(1000u));
    TEST_ASSERT_FALSE(ksz9021_speed_valid(0u));
    TEST_ASSERT_FALSE(ksz9021_speed_valid(99u));
    TEST_ASSERT_FALSE(ksz9021_speed_valid(101u));
    TEST_ASSERT_FALSE(ksz9021_speed_valid(999u));
    TEST_ASSERT_FALSE(ksz9021_speed_valid(1001u));
    TEST_ASSERT_FALSE(ksz9021_speed_valid(0xFFFFFFFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, n_acc);
}

/* Register 0 value per speed (LLR-ENET-015): full duplex (bit 8), 100 Mb/s (bit 13),
 * auto-negotiation (bit 12), power down (bit 11) and 1000 Mb/s (bit 6) clear; the values read back
 * on the board. */
typedef struct {
    uint32_t speed;
    uint16_t reg0;
} fixed_t;

static const fixed_t fixed_values[] = {
    { KSZ9021_SPEED_10, 0x0100u },
    { KSZ9021_SPEED_100, 0x2100u }
};
#define FIXED_COUNT ((uint32_t)(sizeof(fixed_values) / sizeof(fixed_values[0])))

/* MDIO accesses of ksz9021_set_speed(): one write and one read of register 0. */
#define SET_SPEED_ACCESSES  2u

/* Register 0 after the reset of the PHY to its strap values (auto-negotiation on, 1000 Mb/s, full
 * duplex). */
#define REG0_STRAP  0x1140u

/* No logged access to another register than 0 (registers 4 and 9 not written). */
static void expect_register_0_only(void)
{
    uint32_t i;
    for (i = 0u; i < n_acc; i++) {
        TEST_ASSERT_EQUAL_UINT32(0u, log_acc[i].reg);
    }
}

static int32_t set_speed_with(uint32_t speed, uint16_t readback)
{
    reset_fake();
    queue_reads(&readback, 1u);
    return ksz9021_set_speed(speed);
}

/* LLR-ENET-015: one write of register 0 with 0x0100 (10 Mb/s) or 0x2100 (100 Mb/s), then register 0
 * read back (equal: KSZ9021_RC_OK); no access to another register. */
static void test_set_speed(void)
{
    uint32_t i;
    for (i = 0u; i < FIXED_COUNT; i++) {
        const fixed_t *f = &fixed_values[i];
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, set_speed_with(f->speed, f->reg0));
        TEST_ASSERT_EQUAL_UINT32(SET_SPEED_ACCESSES, n_acc);
        expect_access(0u, true, 0u, f->reg0);
        expect_access(1u, false, 0u, f->reg0);
    }
}

/* LLR-ENET-015: a readback of register 0 that differs from the written value (the strap value after
 * a late PHY register reset, the power-up value, or any single bit) gives KSZ9021_RC_READBACK;
 * nothing is written again. */
static void test_set_speed_readback_differs(void)
{
    uint32_t i;
    for (i = 0u; i < FIXED_COUNT; i++) {
        const fixed_t *f = &fixed_values[i];
        uint32_t bit;
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_READBACK, set_speed_with(f->speed, REG0_STRAP));
        TEST_ASSERT_EQUAL_UINT32(SET_SPEED_ACCESSES, n_acc);
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_READBACK, set_speed_with(f->speed, 0x0000u));
        for (bit = 0u; bit < 16u; bit++) {
            const uint16_t v = (uint16_t)(f->reg0 ^ (1u << bit));
            TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_READBACK, set_speed_with(f->speed, v));
            TEST_ASSERT_EQUAL_UINT32(SET_SPEED_ACCESSES, n_acc);
        }
    }
}

/* LLR-ENET-027, LLR-ENET-026: invalid speed (also 1000), no MDIO access. */
static void test_set_speed_bad_speed(void)
{
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_set_speed(0u));
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_set_speed(1000u));
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_set_speed(101u));
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_set_speed(0xFFFFFFFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, n_acc);
}

/* LLR-ENET-011: failure of the write and of the read stops the sequence. */
static void test_set_speed_mdio_failure(void)
{
    uint32_t i;
    uint32_t k;
    for (i = 0u; i < FIXED_COUNT; i++) {
        for (k = 0u; k < SET_SPEED_ACCESSES; k++) {
            reset_fake();
            queue_reads(&fixed_values[i].reg0, 1u);
            fail_at = k;
            TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_MDIO_TIMEOUT,
                                    ksz9021_set_speed(fixed_values[i].speed));
            TEST_ASSERT_EQUAL_UINT32(k + 1u, n_acc);
        }
    }
}

/* ------------------------------------------------------------------ power down */

/* LLR-ENET-076: one write, register 0 with bit 11 (power down) set and all other bits 0. */
static void test_power_down(void)
{
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, ksz9021_power_down());
    TEST_ASSERT_EQUAL_UINT32(1u, n_acc);
    expect_access(0u, true, 0u, 0x0800u);
}

/* LLR-ENET-076, LLR-ENET-011: a failing write gives KSZ9021_RC_MDIO_TIMEOUT, whatever the code of
 * the MDIO function. */
static void test_power_down_mdio_failure(void)
{
    const int32_t codes[4] = { KSZ9021_RC_MDIO_TIMEOUT, -99, 1, (int32_t)0x80000000u };
    uint32_t i;
    for (i = 0u; i < 4u; i++) {
        reset_fake();
        fail_rc = codes[i];
        fail_at = 0u;
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_MDIO_TIMEOUT, ksz9021_power_down());
        TEST_ASSERT_EQUAL_UINT32(1u, n_acc);
    }
}

/* LLR-ENET-076: one write, register 0 with every bit 0: power down (bit 11) clear, auto-negotiation
 * (bit 12) off. */
static void test_power_up(void)
{
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, ksz9021_power_up());
    TEST_ASSERT_EQUAL_UINT32(1u, n_acc);
    expect_access(0u, true, 0u, 0x0000u);
}

/* LLR-ENET-076, LLR-ENET-011: a failing write gives KSZ9021_RC_MDIO_TIMEOUT. */
static void test_power_up_mdio_failure(void)
{
    const int32_t codes[4] = { KSZ9021_RC_MDIO_TIMEOUT, -99, 1, (int32_t)0x80000000u };
    uint32_t i;
    for (i = 0u; i < 4u; i++) {
        reset_fake();
        fail_rc = codes[i];
        fail_at = 0u;
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_MDIO_TIMEOUT, ksz9021_power_up());
        TEST_ASSERT_EQUAL_UINT32(1u, n_acc);
    }
}

/* LLR-ENET-015, LLR-ENET-076: the PHY accesses of the helpers in the order enet_start() calls them
 * after the enet_init() power down (LLR-ENET-025, LLR-ENET-075), at every speed: register 0
 * written 0x0800, then 0x0000, then with the value of the speed, and read back; registers 4 and 9
 * never accessed. */
static void test_power_down_up_set_speed(void)
{
    uint32_t i;
    for (i = 0u; i < FIXED_COUNT; i++) {
        const fixed_t *f = &fixed_values[i];
        reset_fake();
        queue_reads(&f->reg0, 1u);
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, ksz9021_power_down());
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, ksz9021_power_up());
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, ksz9021_set_speed(f->speed));
        TEST_ASSERT_EQUAL_UINT32(2u + SET_SPEED_ACCESSES, n_acc);
        expect_access(0u, true, 0u, 0x0800u);
        expect_access(1u, true, 0u, 0x0000u);
        expect_access(2u, true, 0u, f->reg0);
        expect_access(3u, false, 0u, f->reg0);
        expect_register_0_only();
    }
}

/* ------------------------------------------------------------------ link */

#define R1_UP       0x796Du     /* readback with link status bit 2 set */
#define R1_DOWN     0x7969u     /* same without bit 2 */
#define R31_1000FD  0x0348u     /* bit 9 jabber, bit 6 1000, bit 3 full duplex */
#define R31_100FD   0x0328u     /* read back from the board at 100 Mb/s full duplex */
#define R31_10FD    0x0318u
#define R31_100HD   0x0320u
#define R31_10HD    0x0310u
#define R31_1000HD  0x0340u
#define R31_NONE    0x0308u     /* full duplex, no speed bit */

static bool link_with(uint32_t speed, uint16_t r1a, uint16_t r1b, uint16_t r31)
{
    const uint16_t v[3] = { r1a, r1b, r31 };
    bool up = true;
    reset_fake();
    queue_reads(v, 3u);
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_OK, ksz9021_link(speed, &up));
    return up;
}

/* LLR-ENET-060: register 1 read twice, the second read counts, then register 31. */
static void test_link_reads(void)
{
    TEST_ASSERT_TRUE(link_with(KSZ9021_SPEED_100, R1_UP, R1_UP, R31_100FD));
    TEST_ASSERT_EQUAL_UINT32(3u, n_acc);
    expect_access(0u, false, 1u, R1_UP);
    expect_access(1u, false, 1u, R1_UP);
    expect_access(2u, false, 31u, R31_100FD);
}

/* LLR-ENET-060: latched-low first read ignored; second read down gives down, no reg 31 read. */
static void test_link_latched_low(void)
{
    TEST_ASSERT_TRUE(link_with(KSZ9021_SPEED_100, R1_DOWN, R1_UP, R31_100FD));
    TEST_ASSERT_FALSE(link_with(KSZ9021_SPEED_100, R1_UP, R1_DOWN, R31_100FD));
    TEST_ASSERT_EQUAL_UINT32(2u, n_acc);
    TEST_ASSERT_FALSE(link_with(KSZ9021_SPEED_100, R1_DOWN, R1_DOWN, R31_100FD));
    TEST_ASSERT_EQUAL_UINT32(2u, n_acc);
    TEST_ASSERT_FALSE(link_with(KSZ9021_SPEED_100, 0xFFFFu, 0xFFFBu, R31_100FD));
    TEST_ASSERT_TRUE(link_with(KSZ9021_SPEED_100, 0x0000u, 0x0004u, R31_100FD));
}

/* LLR-ENET-061: up only at the configured speed (100 or 10) in full duplex; a 1000 Mb/s link is
 * down at every configured speed. */
static void test_link_speed_and_duplex(void)
{
    const uint16_t r31[7] = { R31_1000FD, R31_100FD, R31_10FD, R31_1000HD, R31_100HD, R31_10HD,
                              R31_NONE };
    const uint32_t speed[2] = { KSZ9021_SPEED_100, KSZ9021_SPEED_10 };
    uint32_t s;
    uint32_t r;

    for (s = 0u; s < 2u; s++) {
        for (r = 0u; r < 7u; r++) {
            bool expected = (r == (s + 1u));
            TEST_ASSERT_EQUAL(expected, link_with(speed[s], R1_UP, R1_UP, r31[r]));
        }
    }
}

/* LLR-ENET-061: more than one speed bit is not the configured speed alone: down. */
static void test_link_ambiguous_speed(void)
{
    TEST_ASSERT_FALSE(link_with(KSZ9021_SPEED_100, R1_UP, R1_UP, 0x0068u));
    TEST_ASSERT_FALSE(link_with(KSZ9021_SPEED_10, R1_UP, R1_UP, 0x0058u));
    TEST_ASSERT_FALSE(link_with(KSZ9021_SPEED_10, R1_UP, R1_UP, 0x0078u));
    TEST_ASSERT_TRUE(link_with(KSZ9021_SPEED_10, R1_UP, R1_UP, (uint16_t)(0xFF8Fu | 0x0010u)));
}

/* LLR-ENET-027, LLR-ENET-026: invalid speed (also 1000) or NULL, no MDIO access, down. */
static void test_link_bad_arguments(void)
{
    bool up = true;
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_link(99u, &up));
    TEST_ASSERT_FALSE(up);
    up = true;
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_link(1000u, &up));
    TEST_ASSERT_FALSE(up);
    TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_BAD_ARG, ksz9021_link(KSZ9021_SPEED_100, NULL));
    TEST_ASSERT_EQUAL_UINT32(0u, n_acc);
}

/* LLR-ENET-011, LLR-ENET-061: MDIO time-out at each link read, code returned, down. */
static void test_link_mdio_failure(void)
{
    uint32_t k;
    for (k = 0u; k < 3u; k++) {
        const uint16_t v[3] = { R1_UP, R1_UP, R31_100FD };
        bool up = true;
        reset_fake();
        queue_reads(v, 3u);
        fail_at = k;
        TEST_ASSERT_EQUAL_INT32(KSZ9021_RC_MDIO_TIMEOUT, ksz9021_link(KSZ9021_SPEED_100, &up));
        TEST_ASSERT_FALSE(up);
        TEST_ASSERT_EQUAL_UINT32(k + 1u, n_acc);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_id_accepted);
    RUN_TEST(test_id_rejected);
    RUN_TEST(test_id_mdio_failure);
    RUN_TEST(test_mdio_failure_code_normalised);
    RUN_TEST(test_ext_write_order);
    RUN_TEST(test_ext_read_order);
    RUN_TEST(test_ext_bad_arguments);
    RUN_TEST(test_ext_mdio_failure);
    RUN_TEST(test_skew_board_values);
    RUN_TEST(test_skew_distinct_values);
    RUN_TEST(test_skew_mdio_failure);
    RUN_TEST(test_speed_valid);
    RUN_TEST(test_set_speed);
    RUN_TEST(test_set_speed_readback_differs);
    RUN_TEST(test_set_speed_bad_speed);
    RUN_TEST(test_set_speed_mdio_failure);
    RUN_TEST(test_power_down);
    RUN_TEST(test_power_down_mdio_failure);
    RUN_TEST(test_power_up);
    RUN_TEST(test_power_up_mdio_failure);
    RUN_TEST(test_power_down_up_set_speed);
    RUN_TEST(test_link_reads);
    RUN_TEST(test_link_latched_low);
    RUN_TEST(test_link_speed_and_duplex);
    RUN_TEST(test_link_ambiguous_speed);
    RUN_TEST(test_link_bad_arguments);
    RUN_TEST(test_link_mdio_failure);
    return UNITY_END();
}
