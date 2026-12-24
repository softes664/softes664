/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: board binding of the SABRE Lite (module board_binding, in
 * bsp/imx6q-sabrelite/board/, with the module board_timing beside it).
 * Fake BSP, netif and core entry point functions record each call with its argument in a call
 * log; bsp_exit() leaves through longjmp(), so "does not return" is testable (only where a test
 * expects it: elsewhere the fake fails the test). The handlers the binding attaches
 * (irq_fiq_attach(), irq_fiq_sgi_attach(), irq_attach()) are captured and called by the tests as
 * the FIQ and IRQ dispatch would call them. The fake compare models the acknowledge count of
 * timer.h: an OF1 flag (fake_reached), a count incremented by timer_cmp_ack(); a fake counter
 * read can take the schedule FIQ (fire_on_ticks), whose es_sched_handler() can arm the next value
 * (rearm_value).
 * The fake counter advances by tick_step after each read (1: running; 0: stopped); OF1 can be set
 * by a given read (of1_at_read), as the GPT sets it one counter clock after the counter equals
 * the compare value (RM 30.4.2.2, Figure 30-5).
 * bsp_idle() leaves through longjmp() as bsp_exit() does (only where a test expects it). The fake
 * stop step bsp_fatal_stop() logs its code and detail (the fatal indication of the SABRE Lite
 * paths is shown inside it, bsp.c) and returns fake_stop_first (true: first entry). The region
 * object of the linker script (mmu_cfg_region, mmu.h) is defined here as a link-time symbol.
 * The stack guard check bsp_stack_guard_check() (bsp_stack.c, host-tested by
 * test_bsp_stack) is faked: it logs its call and returns fake_guard_mask.
 * The console is the real module (bsp/common/console/console.c) over fake UART functions:
 * uart_putc() and uart_write() append to line, the characters on the wire in their order (a run of
 * uart_putc() calls is one log entry); text in the console buffer is seen by console_pending() and
 * sent by console_flush(). Expected texts are written out here, with CR LF.
 */
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "unity.h"
#include "board.h"
#include "netif.h"
#include "bsp.h"
#include "bsp_stack.h"
#include "console.h"
#include "irq.h"
#include "l2c.h"
#include "mmu.h"
#include "timer.h"
#include "uart.h"
#include "wdog.h"

/* ------------------------------------------------------------------ call log */

#define LOG_BYTES 1024u

static char call_log[LOG_BYTES];
static char line[LOG_BYTES];        /* characters sent to the UART (uart_putc(), uart_write()) */

static void log_call(const char *name)
{
    size_t used = strlen(call_log);
    (void)snprintf(&call_log[used], LOG_BYTES - used, "%s%s", (used == 0u) ? "" : " ", name);
}

/* True when the last entry of the call log is name. */
static bool log_ends_with(const char *name)
{
    const size_t used = strlen(call_log);
    const size_t len = strlen(name);

    return (used >= len) && (strcmp(&call_log[used - len], name) == 0) &&
           ((used == len) || (call_log[used - len - 1u] == ' '));
}

static void line_add(char c)
{
    const size_t used = strlen(line);

    TEST_ASSERT_TRUE_MESSAGE(used < (LOG_BYTES - 1u), "line of the fake UART full");
    line[used] = c;
    line[used + 1u] = '\0';
}

static void log_call_arg(const char *name, uint32_t arg)
{
    char text[64];
    (void)snprintf(text, sizeof(text), "%s(%lu)", name, (unsigned long)arg);
    log_call(text);
}

static void log_call_arg2(const char *name, uint32_t arg1, uint32_t arg2)
{
    char text[80];
    (void)snprintf(text, sizeof(text), "%s(%lu,%lu)", name, (unsigned long)arg1,
                   (unsigned long)arg2);
    log_call(text);
}

/* ------------------------------------------------------------------ fakes */

static int32_t fake_l2c_rc;
static bool fake_l2c_on;            /* l2c_enabled(): L2 left enabled by the startup flush */
static int32_t fake_netif_rc;
static int32_t fake_fiq_attach_rc;  /* result of irq_fiq_attach() */
static int32_t fake_attach_rc;      /* result of irq_attach() */
static int32_t fake_sgi_attach_rc;  /* result of irq_fiq_sgi_attach() */
static uint32_t fake_ticks;
static bool fake_reached;          /* OF1 flag of the armed value */
static uint32_t fake_ack_count;     /* acknowledge count (timer_cmp_ack()) */
static bool fire_on_ticks;          /* the next timer_ticks() takes the schedule FIQ first */
static bool of1_on_ticks;           /* the counter read sees OF1 set (value reached meanwhile) */
static uint32_t of1_at_read;        /* > 0: OF1 is set by this counter read (1 = first) */
static uint32_t tick_step;          /* counter increment after each read */
static uint32_t ticks_reads;        /* timer_ticks() calls since setUp() */
static bool rearm_in_handler;       /* es_sched_handler() arms rearm_value once */
static uint32_t rearm_value;
static int32_t rearm_rc;
static int32_t fake_wdog_rc;
static bool fake_wdog_running;      /* wdog_running_at_init(): WDOG1 enabled at entry */
static bool fake_wdog_tz_running;   /* wdog_tz_running_at_init(): WDOG2 enabled at entry */
static uint32_t fake_kept[3];       /* kept words of wdog_kept_write()/wdog_kept_read() */
static irq_handler_t fiq_handler;
static uint32_t fiq_id;
static irq_handler_t irq_handler;
static uint32_t irq_id;
static irq_handler_t sgi_handler;   /* captured by irq_fiq_sgi_attach() */
static uint32_t sgi_id;
static jmp_buf exit_jmp;
static bool exit_armed;             /* set next to setjmp(exit_jmp): bsp_exit() is expected */
static int32_t exit_rc;
static bool idle_armed;             /* set next to setjmp(exit_jmp): bsp_idle() is expected */
static bool fake_stop_first;        /* result of bsp_fatal_stop(): first entry */
static uint32_t fake_guard_mask;    /* result of bsp_stack_guard_check(): broken stacks */

/* Configuration region object (link.ld on the board). */
const uint8_t mmu_cfg_region[MMU_CFG_SIZE];

void bsp_init(void)
{
    log_call("bsp_init");
}

bool l2c_enabled(void)
{
    log_call("l2c_enabled");
    return fake_l2c_on;
}

void mmu_init(void)
{
    log_call("mmu_init");
}

int32_t l2c_init(void)
{
    log_call("l2c_init");
    return fake_l2c_rc;
}

int32_t netif_init(void)
{
    log_call("netif_init");
    return fake_netif_rc;
}

void netif_fatal_stop(void)
{
    log_call("netif_fatal_stop");
}

int32_t irq_fiq_attach(uint32_t id, irq_handler_t handler)
{
    log_call_arg("irq_fiq_attach", id);
    fiq_id = id;
    fiq_handler = handler;
    return fake_fiq_attach_rc;
}

int32_t irq_fiq_sgi_attach(uint32_t id, irq_handler_t handler)
{
    log_call_arg("irq_fiq_sgi_attach", id);
    sgi_id = id;
    sgi_handler = handler;
    return fake_sgi_attach_rc;
}

int32_t irq_attach(uint32_t id, irq_handler_t handler)
{
    log_call_arg("irq_attach", id);
    irq_id = id;
    irq_handler = handler;
    return fake_attach_rc;
}

void irq_sgi_raise(uint32_t id)
{
    log_call_arg("irq_sgi_raise", id);
}

void irq_sgi_raise_fiq(uint32_t id)
{
    log_call_arg("irq_sgi_raise_fiq", id);
}

void irq_fiq_enable(void)
{
    log_call("irq_fiq_enable");
}

void irq_fiq_disable(void)
{
    log_call("irq_fiq_disable");
}

void irq_cpu_enable(void)
{
    log_call("irq_cpu_enable");
}

void irq_cpu_disable(void)
{
    log_call("irq_cpu_disable");
}

/* irq_mask_save() returns fake_mask_saved; irq_mask_restore() logs its argument.
 * Two levels of the kept reset information (LLR-BOARD-056): when preempt_at is PREEMPT_AT_SAVE or
 * PREEMPT_AT_RESTORE, the next irq_mask_save() (before the mask takes effect) or irq_mask_restore()
 * (after the caller's mask is back) runs board_reset_info_set(PRE_REASON, PRE_COUNT) as a call at
 * a higher level that preempts the running one at that point, once. Inside the masked section no
 * preemption can occur. */
#define PREEMPT_NONE        0u
#define PREEMPT_AT_SAVE     1u
#define PREEMPT_AT_RESTORE  2u
#define PRE_REASON          0x77u
#define PRE_COUNT           0x88u
static uint32_t fake_mask_saved;
static uint32_t preempt_at;

uint32_t irq_mask_save(void)
{
    if (preempt_at == PREEMPT_AT_SAVE) {
        preempt_at = PREEMPT_NONE;
        board_reset_info_set(PRE_REASON, PRE_COUNT);
    }
    log_call("irq_mask_save");
    return fake_mask_saved;
}

void irq_mask_restore(uint32_t saved)
{
    log_call_arg("irq_mask_restore", saved);
    if (preempt_at == PREEMPT_AT_RESTORE) {
        preempt_at = PREEMPT_NONE;
        board_reset_info_set(PRE_REASON, PRE_COUNT);
    }
}

/* Barrier of the publication barrier binding (LLR-BOARD-124): logged. */
void barrier_dmb(void)
{
    log_call("barrier_dmb");
}

void irq_mask_all(void)
{
    log_call("irq_mask_all");
}

uint32_t timer_ticks(void)
{
    uint32_t value;

    log_call("timer_ticks");
    ticks_reads++;
    if (of1_on_ticks || (ticks_reads == of1_at_read)) {
        fake_reached = true;
    }
    if (fire_on_ticks) {            /* the FIQ is taken before the read completes */
        fire_on_ticks = false;
        TEST_ASSERT_NOT_NULL(fiq_handler);
        fiq_handler();
    }
    value = fake_ticks;
    fake_ticks += tick_step;
    return value;
}

uint32_t timer_cmp_arm(uint32_t t)
{
    log_call_arg("timer_cmp_arm", t);
    fake_reached = false;           /* OF1 cleared for the new value */
    return fake_ack_count;
}

bool timer_cmp_reached(uint32_t acks)
{
    log_call_arg("timer_cmp_reached", acks);
    return fake_reached || (fake_ack_count != acks);
}

void timer_cmp_ack(void)
{
    log_call("timer_cmp_ack");
    fake_reached = false;
    fake_ack_count++;
}

int32_t wdog_start(uint32_t timeout_ms)
{
    log_call_arg("wdog_start", timeout_ms);
    return fake_wdog_rc;
}

void wdog_kick(void)
{
    log_call("wdog_kick");
}

void wdog_tz_kick(void)
{
    log_call("wdog_tz_kick");
}

bool wdog_running_at_init(void)
{
    log_call("wdog_running_at_init");
    return fake_wdog_running;
}

bool wdog_tz_running_at_init(void)
{
    log_call("wdog_tz_running_at_init");
    return fake_wdog_tz_running;
}

void wdog_kept_write(uint32_t w0, uint32_t w1, uint32_t w2)
{
    char text[96];
    (void)snprintf(text, sizeof(text), "wdog_kept_write(%lx,%lx,%lx)", (unsigned long)w0,
                   (unsigned long)w1, (unsigned long)w2);
    log_call(text);
    fake_kept[0] = w0;
    fake_kept[1] = w1;
    fake_kept[2] = w2;
}

uint32_t wdog_kept_read(uint32_t i)
{
    log_call_arg("wdog_kept_read", i);
    return (i < 3u) ? fake_kept[i] : 0u;
}

/* UART of the console module: one byte on the line; a run of calls is one "uart_putc" entry. */
void uart_putc(char c)
{
    if (!log_ends_with("uart_putc")) {
        log_call("uart_putc");
    }
    line_add(c);
}

/* The transmit FIFO takes every byte. */
uint32_t uart_write(const uint8_t *p, uint32_t n)
{
    uint32_t i;

    log_call("uart_write");
    for (i = 0u; i < n; i++) {
        line_add((char)p[i]);
    }
    return n;
}

void bsp_logo(void)
{
    log_call("bsp_logo");
}

uint32_t bsp_stack_guard_check(void)
{
    log_call("bsp_stack_guard_check");
    return fake_guard_mask;
}

bool bsp_fatal_stop(int32_t code, uint32_t detail)
{
    log_call_arg2("bsp_fatal_stop", (uint32_t)code, detail);
    return fake_stop_first;
}

void bsp_exit(int32_t rc)
{
    log_call_arg("bsp_exit", (uint32_t)rc);
    exit_rc = rc;
    if (!exit_armed) {
        TEST_FAIL_MESSAGE("unexpected bsp_exit()");
    }
    exit_armed = false;
    longjmp(exit_jmp, 1);
}

void bsp_idle(void)
{
    log_call("bsp_idle");
    if (!idle_armed) {
        TEST_FAIL_MESSAGE("unexpected bsp_idle()");
    }
    idle_armed = false;
    longjmp(exit_jmp, 1);
}

/* Core entry points called by the binding, faked by the test. */
void es_sched_handler(void)
{
    log_call("es_sched_handler");
    if (rearm_in_handler) {
        rearm_in_handler = false;
        rearm_rc = board_sched_arm(rearm_value);
    }
}

void es_rx_service(void)
{
    log_call("es_rx_service");
}

void setUp(void)
{
    console_flush();                    /* the console buffer of the last case emptied */
    call_log[0] = '\0';
    line[0] = '\0';
    fake_l2c_rc = L2C_RC_OK;
    fake_l2c_on = false;
    fake_netif_rc = NETIF_RC_OK;
    fake_fiq_attach_rc = IRQ_RC_OK;
    fake_attach_rc = IRQ_RC_OK;
    fake_sgi_attach_rc = IRQ_RC_OK;
    fake_ticks = 0u;
    fake_reached = false;
    fake_ack_count = 7u;            /* any start value: only differences count */
    fire_on_ticks = false;
    of1_on_ticks = false;
    of1_at_read = 0u;
    tick_step = 1u;
    ticks_reads = 0u;
    rearm_in_handler = false;
    rearm_value = 0u;
    rearm_rc = 1;
    exit_armed = false;
    idle_armed = false;
    fake_stop_first = true;
    fake_guard_mask = 0u;
    fake_wdog_rc = WDOG_RC_OK;
    fake_wdog_running = false;
    fake_wdog_tz_running = false;
    fake_kept[0] = 0u;
    fake_kept[1] = 0u;
    fake_kept[2] = 0u;
    fake_mask_saved = 0x40u;            /* FIQ masked, IRQ not, at the call: passed back as is */
    preempt_at = PREEMPT_NONE;
    fiq_handler = NULL;
    fiq_id = 0xFFFFFFFFu;
    irq_handler = NULL;
    irq_id = 0xFFFFFFFFu;
    sgi_handler = NULL;
    sgi_id = 0xFFFFFFFFu;
    exit_rc = 0;
}

void tearDown(void)
{
}

/* Bring-up log of a board_init() with every step successful. */
#define INIT_LOG_CACHES "bsp_init l2c_enabled mmu_init l2c_init "
#define INIT_LOG_REST " netif_init irq_fiq_attach(87) irq_fiq_sgi_attach(2) irq_attach(1) " \
                      "irq_fiq_enable irq_cpu_enable"
#define INIT_LOG INIT_LOG_CACHES "bsp_logo wdog_running_at_init wdog_tz_running_at_init" \
                 INIT_LOG_REST

/* Text waiting in the console buffer: nothing on the line yet, exactly want waiting, and want on
 * the line once flushed, the buffer then empty. */
static void check_buffered(const char *want)
{
    TEST_ASSERT_EQUAL_STRING("", line);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)strlen(want), console_pending());
    console_flush();
    TEST_ASSERT_EQUAL_STRING(want, line);
    TEST_ASSERT_EQUAL_UINT32(0u, console_pending());
}

/* ------------------------------------------------------------------ board_init() */

/* LLR-BOARD-003, LLR-BOARD-004, LLR-BOARD-101, LLR-BOARD-103, LLR-BOARD-110: full order (WDOG1 and
 * WDOG2 not running at entry: no console line), interrupts set up and
 * unmasked after the network init, nothing armed or raised, no entry point called. */
static void test_init_order(void)
{
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, board_init());
    TEST_ASSERT_EQUAL_STRING(INIT_LOG, call_log);
    TEST_ASSERT_EQUAL_UINT32(IRQ_ID_GPT, fiq_id);
    TEST_ASSERT_EQUAL_UINT32(87u, IRQ_ID_GPT);
    TEST_ASSERT_EQUAL_UINT32(1u, irq_id);
    TEST_ASSERT_NOT_NULL(fiq_handler);
    TEST_ASSERT_NOT_NULL(irq_handler);
    TEST_ASSERT_EQUAL_UINT32(2u, sgi_id);                   /* LLR-BOARD-120, 121 */
    TEST_ASSERT_TRUE(sgi_handler == es_sched_handler);
    TEST_ASSERT_EQUAL_STRING("", line);
    TEST_ASSERT_EQUAL_UINT32(0u, console_pending());
}

/* LLR-BOARD-110: WDOG1 and/or WDOG2 enabled at entry (boot precondition not met): one console line
 * per enabled watchdog (WDOG1 first) into the console buffer right after the logo, then the
 * bring-up as usual (reported, not acted on: no reset, no watchdog call), also with a network
 * init failure; none enabled: no line (test_init_order). */
static void test_init_wdog_running(void)
{
    static const struct {
        bool wdog1;
        bool wdog2;
        const char *log;
        const char *console;
    } cases[] = {
        { true, false,
          INIT_LOG_CACHES "bsp_logo wdog_running_at_init barrier_dmb wdog_tz_running_at_init"
          INIT_LOG_REST,
          "\r\n### WDOG1 running at entry\r\n" },
        { false, true,
          INIT_LOG_CACHES "bsp_logo wdog_running_at_init wdog_tz_running_at_init barrier_dmb"
          INIT_LOG_REST,
          "\r\n### WDOG2 running at entry\r\n" },
        { true, true,
          INIT_LOG_CACHES "bsp_logo wdog_running_at_init barrier_dmb wdog_tz_running_at_init "
          "barrier_dmb" INIT_LOG_REST,
          "\r\n### WDOG1 running at entry\r\n\r\n### WDOG2 running at entry\r\n" },
    };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(cases) / sizeof(cases[0])); i++) {
        setUp();
        fake_wdog_running = cases[i].wdog1;
        fake_wdog_tz_running = cases[i].wdog2;
        TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, board_init());
        TEST_ASSERT_EQUAL_STRING(cases[i].log, call_log);
        check_buffered(cases[i].console);
        setUp();
        fake_wdog_running = cases[i].wdog1;
        fake_wdog_tz_running = cases[i].wdog2;
        fake_netif_rc = NETIF_RC_INIT_FAILED;
        TEST_ASSERT_EQUAL_INT32(BOARD_RC_NET_INIT_FAILED, board_init());
        check_buffered(cases[i].console);
    }
}

/* LLR-BOARD-004: netif_init() failure is not fatal: interrupts still set up and unmasked. */
static void test_init_net_failed(void)
{
    static const int32_t codes[] = { NETIF_RC_INIT_FAILED, NETIF_RC_NOT_READY, (int32_t)1 };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(codes) / sizeof(codes[0])); i++) {
        setUp();
        fake_netif_rc = codes[i];
        TEST_ASSERT_EQUAL_INT32(BOARD_RC_NET_INIT_FAILED, board_init());
        TEST_ASSERT_EQUAL_STRING(INIT_LOG, call_log);
    }
}

/* LLR-BOARD-005, LLR-BOARD-102: l2c_init() failing with codes other than L2C_RC_OK (incl. the
 * invalidation time-out and the cache found enabled): the call log has the fake stop step
 * bsp_fatal_stop(0xE2, 0) before the error line, then bsp_exit(0xE2), no later step; the same with
 * the stop step returning false. */
static void test_init_l2_timeout(void)
{
    static const int32_t codes[] = {
        L2C_RC_TIMEOUT, L2C_RC_ENABLED, (int32_t)-3, (int32_t)1, INT32_MIN
    };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(codes) / sizeof(codes[0])); i++) {
        setUp();
        fake_l2c_rc = codes[i];
        fake_stop_first = ((i % 2u) == 0u);
        exit_armed = true;
        if (setjmp(exit_jmp) == 0) {
            (void)board_init();
            TEST_FAIL_MESSAGE("board_init() returned after an L2 failure");
        }
        TEST_ASSERT_EQUAL_STRING("bsp_init l2c_enabled mmu_init l2c_init "
                                 "bsp_fatal_stop(226,0) uart_putc bsp_exit(226)",
                                 call_log);
        TEST_ASSERT_EQUAL_STRING("\r\n### L2 cache init failed\r\n", line);
        TEST_ASSERT_EQUAL_INT32(0xE2, exit_rc);
    }
}

/* LLR-BOARD-005, LLR-BOARD-101, LLR-BOARD-102: L2 cache found enabled before mmu_init() (the
 * startup flush ended on its bound): the stop step bsp_fatal_stop(0xE2, 0), the line "### L2 cache
 * left enabled" and bsp_exit(0xE2) with the MMU and caches still off (no mmu_init(), no l2c_init(),
 * no later step); the same when the stop step returns false. */
static void test_init_l2_left_enabled(void)
{
    uint32_t i;

    for (i = 0u; i < 2u; i++) {
        setUp();
        fake_l2c_on = true;
        fake_stop_first = (i == 0u);
        exit_armed = true;
        if (setjmp(exit_jmp) == 0) {
            (void)board_init();
            TEST_FAIL_MESSAGE("board_init() returned with the L2 cache left enabled");
        }
        TEST_ASSERT_EQUAL_STRING("bsp_init "
                                 "l2c_enabled bsp_fatal_stop(226,0) uart_putc bsp_exit(226)",
                                 call_log);
        TEST_ASSERT_EQUAL_STRING("\r\n### L2 cache left enabled\r\n", line);
        TEST_ASSERT_EQUAL_INT32(0xE2, exit_rc);
    }
}

/* LLR-BOARD-005, LLR-BOARD-101, LLR-BOARD-102: a refused irq_fiq_attach() of the schedule interrupt
 * (any code other than IRQ_RC_OK): the stop step bsp_fatal_stop(0xE3, 0) before the error line,
 * bsp_exit(0xE3), no later step (no irq_attach(), no unmasking). */
static void test_init_fiq_attach_refused(void)
{
    static const int32_t codes[] = { IRQ_RC_BAD_ID, IRQ_RC_NO_HANDLER, (int32_t)1, INT32_MIN };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(codes) / sizeof(codes[0])); i++) {
        setUp();
        fake_fiq_attach_rc = codes[i];
        fake_stop_first = ((i % 2u) == 0u);
        exit_armed = true;
        if (setjmp(exit_jmp) == 0) {
            (void)board_init();
            TEST_FAIL_MESSAGE("board_init() returned after a refused irq_fiq_attach()");
        }
        TEST_ASSERT_EQUAL_STRING(INIT_LOG_CACHES "bsp_logo wdog_running_at_init "
                                 "wdog_tz_running_at_init netif_init irq_fiq_attach(87) "
                                 "bsp_fatal_stop(227,0) uart_putc bsp_exit(227)",
                                 call_log);
        TEST_ASSERT_EQUAL_STRING("\r\n### interrupt attach failed\r\n", line);
        TEST_ASSERT_EQUAL_INT32(0xE3, exit_rc);
    }
}

/* LLR-BOARD-005, LLR-BOARD-101, LLR-BOARD-102: a refused irq_attach() of the RX software interrupt
 * (any code other than IRQ_RC_OK): the stop step bsp_fatal_stop(0xE3, 0), error line,
 * bsp_exit(0xE3), no unmasking. */
static void test_init_attach_refused(void)
{
    static const int32_t codes[] = { IRQ_RC_BAD_ID, IRQ_RC_NO_HANDLER, (int32_t)1, INT32_MIN };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(codes) / sizeof(codes[0])); i++) {
        setUp();
        fake_attach_rc = codes[i];
        fake_stop_first = ((i % 2u) == 0u);
        exit_armed = true;
        if (setjmp(exit_jmp) == 0) {
            (void)board_init();
            TEST_FAIL_MESSAGE("board_init() returned after a refused irq_attach()");
        }
        TEST_ASSERT_EQUAL_STRING(INIT_LOG_CACHES "bsp_logo wdog_running_at_init "
                                 "wdog_tz_running_at_init netif_init irq_fiq_attach(87) "
                                 "irq_fiq_sgi_attach(2) irq_attach(1) bsp_fatal_stop(227,0) "
                                 "uart_putc bsp_exit(227)",
                                 call_log);
        TEST_ASSERT_EQUAL_STRING("\r\n### interrupt attach failed\r\n", line);
        TEST_ASSERT_EQUAL_INT32(0xE3, exit_rc);
    }
}

/* LLR-BOARD-121, LLR-BOARD-102: a refused irq_fiq_sgi_attach() of the pend source (any code other
 * than IRQ_RC_OK), right after irq_fiq_attach(): the attach failure path (stop step
 * bsp_fatal_stop(0xE3, 0), error line, bsp_exit(0xE3)), no later step (no irq_attach(), no
 * unmasking). A refused irq_fiq_attach() comes before it: no irq_fiq_sgi_attach()
 * (test_init_fiq_attach_refused). */
static void test_init_sgi_attach_refused(void)
{
    static const int32_t codes[] = { IRQ_RC_BAD_ID, IRQ_RC_NO_HANDLER, (int32_t)1, INT32_MIN };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(codes) / sizeof(codes[0])); i++) {
        setUp();
        fake_sgi_attach_rc = codes[i];
        fake_stop_first = ((i % 2u) == 0u);
        exit_armed = true;
        if (setjmp(exit_jmp) == 0) {
            (void)board_init();
            TEST_FAIL_MESSAGE("board_init() returned after a refused irq_fiq_sgi_attach()");
        }
        TEST_ASSERT_EQUAL_STRING(INIT_LOG_CACHES "bsp_logo wdog_running_at_init "
                                 "wdog_tz_running_at_init netif_init irq_fiq_attach(87) "
                                 "irq_fiq_sgi_attach(2) bsp_fatal_stop(227,0) uart_putc "
                                 "bsp_exit(227)",
                                 call_log);
        TEST_ASSERT_EQUAL_STRING("\r\n### interrupt attach failed\r\n", line);
        TEST_ASSERT_EQUAL_INT32(0xE3, exit_rc);
    }
}

/* LLR-BOARD-102: a refused attach with text waiting in the console buffer (the WDOG1 line of
 * board_init()): the stop line alone goes out, at once; the waiting text stays in the buffer
 * (the stop path neither sends it nor puts its line into it). */
static void test_init_attach_refused_text_waiting(void)
{
    static const char wdog_line[] = "\r\n### WDOG1 running at entry\r\n";

    setUp();
    fake_wdog_running = true;
    fake_attach_rc = IRQ_RC_BAD_ID;
    fake_stop_first = true;
    exit_armed = true;
    if (setjmp(exit_jmp) == 0) {
        (void)board_init();
        TEST_FAIL_MESSAGE("board_init() returned after a refused irq_attach()");
    }
    TEST_ASSERT_EQUAL_STRING(INIT_LOG_CACHES "bsp_logo wdog_running_at_init barrier_dmb "
                             "wdog_tz_running_at_init netif_init irq_fiq_attach(87) "
                             "irq_fiq_sgi_attach(2) irq_attach(1) bsp_fatal_stop(227,0) "
                             "uart_putc bsp_exit(227)",
                             call_log);
    TEST_ASSERT_EQUAL_STRING("\r\n### interrupt attach failed\r\n", line);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)strlen(wdog_line), console_pending());
    TEST_ASSERT_EQUAL_INT32(0xE3, exit_rc);
}

/* ------------------------------------------------------------------ time */

/* LLR-BOARD-007, LLR-BOARD-101: board_time_now() is the counter, unchanged. */
static void test_time_now(void)
{
    static const uint32_t values[] = { 0u, 1u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(values) / sizeof(values[0])); i++) {
        fake_ticks = values[i];
        TEST_ASSERT_EQUAL_UINT32(values[i], board_time_now());
    }
    TEST_ASSERT_EQUAL_STRING("timer_ticks timer_ticks timer_ticks timer_ticks timer_ticks",
                             call_log);
}

/* LLR-BOARD-008, LLR-BOARD-101, LLR-BOARD-104: board_time_hz() compared with 3000000 and TIMER_HZ,
 * non-zero, divisible by 1000 (3000 per millisecond), no BSP call. The wrap period and the largest
 * delay derived from it (LLR-BOARD-020, 104) are checked by review, not here; the 2^31 - 1 bound
 * itself is tested through board_sched_arm() below. */
static void test_time_hz(void)
{
    const uint32_t hz = board_time_hz();

    TEST_ASSERT_EQUAL_UINT32(3000000u, hz);
    TEST_ASSERT_EQUAL_UINT32(TIMER_HZ, hz);
    TEST_ASSERT_NOT_EQUAL_UINT32(0u, hz);
    TEST_ASSERT_EQUAL_UINT32(0u, hz % 1000u);
    TEST_ASSERT_EQUAL_UINT32(3000u, hz / 1000u);
    TEST_ASSERT_EQUAL_STRING("", call_log);     /* constant: no BSP call */
}

/* ------------------------------------------------------------------ schedule arm */

/* One arm with counter value now after the programming; reached: the compare event (OF1) occurs
 * between the programming and the counter read (the FIQ stays pending). */
static int32_t arm(uint32_t t_next, uint32_t now, bool reached)
{
    setUp();
    fake_ticks = now;
    of1_on_ticks = reached;
    return board_sched_arm(t_next);
}

/* LLR-BOARD-012, LLR-BOARD-013, LLR-BOARD-103: values ahead by 1 .. 2^31 - 1 are OK, without a
 * wait; the compare is programmed before the counter read, no compare event read. */
static void test_sched_arm_future(void)
{
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, arm(1001u, 1000u, false));
    TEST_ASSERT_EQUAL_STRING("timer_cmp_arm(1001) timer_ticks", call_log);
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, arm(1002u, 1000u, false));
    TEST_ASSERT_EQUAL_STRING("timer_cmp_arm(1002) timer_ticks", call_log);
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, arm(0x7FFFFFFFu + 5u, 5u, false));
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, arm(0xFFFFFFFFu, 0x80000000u, false));
}

/* LLR-BOARD-013, LLR-BOARD-103: across the counter wrap (unsigned difference). */
static void test_sched_arm_wrap(void)
{
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, arm(0x00000010u, 0xFFFFFFF0u, false));
    TEST_ASSERT_EQUAL_STRING("timer_cmp_arm(16) timer_ticks", call_log);
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_SCHED_LATE, arm(0xFFFFFFF0u, 0x00000010u, false));
}

/* LLR-BOARD-013, LLR-BOARD-103: passed values (distance 0 or 2^31 or more) without a compare
 * event are LATE; the compare event is read after the counter, and for a counter read of t_next
 * or t_next + 1 only once the counter has been read at t_next + 2 or later. */
static void test_sched_arm_late(void)
{
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_SCHED_LATE, arm(1000u, 1000u, false));
    TEST_ASSERT_EQUAL_STRING("timer_cmp_arm(1000) timer_ticks timer_ticks timer_ticks "
                             "timer_cmp_reached(7)", call_log);
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_SCHED_LATE, arm(1000u, 1001u, false));
    TEST_ASSERT_EQUAL_STRING("timer_cmp_arm(1000) timer_ticks timer_ticks timer_cmp_reached(7)",
                             call_log);
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_SCHED_LATE, arm(1000u, 1002u, false));
    TEST_ASSERT_EQUAL_STRING("timer_cmp_arm(1000) timer_ticks timer_cmp_reached(7)", call_log);
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_SCHED_LATE, arm(5u, 0x80000005u, false));
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_SCHED_LATE, arm(0u, 1u, false));
}

/* LLR-BOARD-013, LLR-BOARD-014: a passed value whose compare event occurred during the check (OF1
 * set after the arm, FIQ pending) is not late (its handler call comes once); the event is read
 * with the acknowledge count returned by this arm. */
static void test_sched_arm_reached_during_check(void)
{
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, arm(1000u, 1000u, true));
    TEST_ASSERT_EQUAL_STRING("timer_cmp_arm(1000) timer_ticks timer_ticks timer_ticks "
                             "timer_cmp_reached(7)", call_log);
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, arm(1000u, 1002u, true));
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, arm(5u, 0x80000005u, true));
}

/* LLR-BOARD-013, LLR-BOARD-014, LLR-BOARD-103, LLR-BOARD-118: the GPT sets OF1 one counter clock
 * after the counter equals the compare value (RM 30.4.2.2, Figure 30-5). The counter read after the
 * arming returns t_next (or t_next + 1) and OF1 becomes visible only on a later read: the value is
 * reached (its FIQ comes once), so it is not late. */
static void test_sched_arm_event_after_counter_read(void)
{
    setUp();
    fake_ticks = 1000u;
    of1_at_read = 2u;                       /* OF1 set while the counter goes 1000 -> 1001 */
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, board_sched_arm(1000u));
    TEST_ASSERT_EQUAL_STRING("timer_cmp_arm(1000) timer_ticks timer_ticks timer_ticks "
                             "timer_cmp_reached(7)", call_log);

    setUp();
    fake_ticks = 1000u;
    of1_at_read = 3u;                       /* visible only at the read of t_next + 2 */
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, board_sched_arm(1000u));

    setUp();
    fake_ticks = 1001u;
    of1_at_read = 2u;
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, board_sched_arm(1000u));
    TEST_ASSERT_EQUAL_STRING("timer_cmp_arm(1000) timer_ticks timer_ticks timer_cmp_reached(7)",
                             call_log);

    setUp();                                /* across the counter wrap */
    fake_ticks = 0xFFFFFFFFu;
    of1_at_read = 3u;
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, board_sched_arm(0xFFFFFFFFu));
}

/* LLR-BOARD-013, LLR-BOARD-103, LLR-BOARD-118: a counter that does not move (read t_next every
 * time) ends the settling after the read bound of the binding (256 reads after the first); the
 * value is then decided from the compare event: none, so late (the call log is too short for the
 * reads; LATE shows that the event was read). */
static void test_sched_arm_settle_bound(void)
{
    setUp();
    fake_ticks = 1000u;
    tick_step = 0u;
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_SCHED_LATE, board_sched_arm(1000u));
    TEST_ASSERT_EQUAL_UINT32(1u + 256u, ticks_reads);
}

/* LLR-BOARD-013, LLR-BOARD-014, LLR-BOARD-103: first arm at the thread level; the value is reached
 * and its FIQ taken before the counter read; the handler acknowledges (OF1 cleared) and arms the
 * next value (nested board_sched_arm()). The first value is not late: its handler ran once. */
static void test_sched_arm_fiq_with_rearm_during_check(void)
{
    (void)board_init();
    call_log[0] = '\0';
    fake_ticks = 1000u;
    fire_on_ticks = true;
    rearm_in_handler = true;
    rearm_value = 4000u;
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, board_sched_arm(1000u));
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, rearm_rc);
    TEST_ASSERT_EQUAL_STRING("timer_cmp_arm(1000) timer_ticks timer_cmp_ack es_sched_handler "
                             "timer_cmp_arm(4000) timer_ticks timer_ticks timer_cmp_reached(7)",
                             call_log);
}

/* LLR-BOARD-013, LLR-BOARD-014: as above, the handler does not arm again: not late either. */
static void test_sched_arm_fiq_without_rearm_during_check(void)
{
    (void)board_init();
    call_log[0] = '\0';
    fake_ticks = 1000u;
    fire_on_ticks = true;
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, board_sched_arm(1000u));
    TEST_ASSERT_EQUAL_STRING("timer_cmp_arm(1000) timer_ticks timer_cmp_ack es_sched_handler "
                             "timer_ticks timer_ticks timer_cmp_reached(7)", call_log);
}

/* ------------------------------------------------------------------ handlers, RX raise */

/* LLR-BOARD-014, LLR-BOARD-103: the FIQ handler clears the compare event, then calls
 * es_sched_handler() once. */
static void test_sched_handler_call(void)
{
    (void)board_init();
    call_log[0] = '\0';
    TEST_ASSERT_NOT_NULL(fiq_handler);
    fiq_handler();
    TEST_ASSERT_EQUAL_STRING("timer_cmp_ack es_sched_handler", call_log);
}

/* LLR-BOARD-016, LLR-BOARD-103: the SGI handler drains the console, then calls es_rx_service(),
 * each once per start (acknowledge and end of interrupt are irq_dispatch()'s): text waiting in the
 * buffer goes to the UART FIFO (uart_write(), no wait) before es_rx_service(); an empty buffer
 * gives no UART call. */
static void test_rx_service_call(void)
{
    (void)board_init();
    console_put("waiting\n");
    call_log[0] = '\0';
    TEST_ASSERT_NOT_NULL(irq_handler);
    irq_handler();
    TEST_ASSERT_EQUAL_STRING("uart_write es_rx_service", call_log);
    TEST_ASSERT_EQUAL_STRING("waiting\r\n", line);
    TEST_ASSERT_EQUAL_UINT32(0u, console_pending());
    call_log[0] = '\0';
    irq_handler();
    TEST_ASSERT_EQUAL_STRING("es_rx_service", call_log);
    TEST_ASSERT_EQUAL_STRING("waiting\r\n", line);
}

/* LLR-BOARD-015, LLR-BOARD-103: one SGI 1 raise, nothing else. */
static void test_rx_raise(void)
{
    board_rx_raise();
    TEST_ASSERT_EQUAL_STRING("irq_sgi_raise(1)", call_log);
}

/* LLR-BOARD-044, LLR-BOARD-120: board_sched_pend() is one irq_sgi_raise_fiq(2) per call, nothing
 * else: no timer_cmp_ack(), no GPT access (no timer_* call; the acknowledge count and the armed
 * value of the fake compare unchanged), no wait. Three calls give three raises (merged by the GIC,
 * LLR-BSP-216). */
static void test_sched_pend(void)
{
    (void)board_init();
    fake_ticks = 1000u;
    (void)board_sched_arm(2000u);
    call_log[0] = '\0';
    {
        const uint32_t acks = fake_ack_count;
        const uint32_t reads = ticks_reads;

        board_sched_pend();
        TEST_ASSERT_EQUAL_STRING("irq_sgi_raise_fiq(2)", call_log);
        board_sched_pend();
        board_sched_pend();
        TEST_ASSERT_EQUAL_STRING("irq_sgi_raise_fiq(2) irq_sgi_raise_fiq(2) irq_sgi_raise_fiq(2)",
                                 call_log);
        TEST_ASSERT_EQUAL_UINT32(acks, fake_ack_count);
        TEST_ASSERT_EQUAL_UINT32(reads, ticks_reads);
    }
}

/* LLR-BOARD-037, LLR-BOARD-044, LLR-BOARD-120: the first arm of the start-up at the thread level
 * with its value already passed: board_sched_arm() BOARD_RC_SCHED_LATE, then one thread-level
 * board_sched_pend() is one irq_sgi_raise_fiq(2) (the raised SGI is taken at once: FIQ unmasked
 * after board_init()), no GPT access, the armed value unchanged. */
static void test_sched_pend_first_arm(void)
{
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_SCHED_LATE, arm(1000u, 5000u, false));
    {
        const uint32_t acks = fake_ack_count;
        const uint32_t reads = ticks_reads;

        call_log[0] = '\0';
        board_sched_pend();
        TEST_ASSERT_EQUAL_STRING("irq_sgi_raise_fiq(2)", call_log);
        TEST_ASSERT_EQUAL_UINT32(acks, fake_ack_count);
        TEST_ASSERT_EQUAL_UINT32(reads, ticks_reads);
    }
}

/* LLR-BOARD-120: the FIQ handler of the pend source is es_sched_handler() itself: one call, no
 * timer_cmp_ack() (the armed compare stays as it is). */
static void test_sched_pend_handler(void)
{
    (void)board_init();
    call_log[0] = '\0';
    TEST_ASSERT_TRUE(sgi_handler == es_sched_handler);
    sgi_handler();
    TEST_ASSERT_EQUAL_STRING("es_sched_handler", call_log);
}

/* Calls a binding function may make after board_init() (board_fatal() and board_idle() excepted):
 * none masks except the save/restore pair around the kept words (LLR-BOARD-018, 122; the pair and
 * its order are checked by the reset information tests). */
static const char *const run_time_calls[] = {
    "timer_cmp_arm", "timer_ticks", "timer_cmp_reached", "timer_cmp_ack", "irq_sgi_raise",
    "irq_sgi_raise_fiq",
    "wdog_start", "bsp_stack_guard_check", "wdog_kick", "wdog_kept_write", "wdog_kept_read",
    "irq_mask_save", "irq_mask_restore", "es_sched_handler", "es_rx_service", "barrier_dmb",
    "uart_write"
};

/* True when every call in call_log (name, optionally with "(arg)") is in run_time_calls. */
static bool only_run_time_calls(void)
{
    char copy[LOG_BYTES];
    char *name;
    bool ok = true;

    (void)snprintf(copy, sizeof(copy), "%s", call_log);
    for (name = strtok(copy, " "); (name != NULL) && ok; name = strtok(NULL, " ")) {
        const size_t len = strcspn(name, "(");
        uint32_t i;
        bool found = false;

        for (i = 0u; i < (uint32_t)(sizeof(run_time_calls) / sizeof(run_time_calls[0])); i++) {
            if ((strlen(run_time_calls[i]) == len) &&
                (strncmp(name, run_time_calls[i], len) == 0)) {
                found = true;
            }
        }
        ok = found;
    }
    return ok;
}

/* LLR-BOARD-018: after board_init(), every run-time binding function and the three handlers
 * called once (all guards intact): the call log holds no irq_fiq_disable(), irq_cpu_disable(),
 * irq_mask_all() or bsp_fatal_stop(), and only calls of a reviewed list (a new BSP call fails the
 * test until it is reviewed and listed). */
static void test_no_fiq_mask_at_run_time(void)
{
    uint32_t size = 0u;
    uint32_t reason = 0u;
    uint32_t count = 0u;

    (void)board_init();
    call_log[0] = '\0';
    fake_ticks = 1000u;
    (void)board_sched_arm(1000u);
    (void)board_sched_arm(2000u);
    board_rx_raise();
    board_sched_pend();
    (void)board_time_now();
    (void)board_wdog_start(500u);
    board_wdog_kick();
    board_reset_info_set(1u, 2u);
    board_reset_info_get(&reason, &count);
    board_indicate(BOARD_IND_RUNNING, 0, 0u);
    board_indicate(BOARD_IND_DEGRADED, 0, 0u);
    (void)board_platform();
    (void)board_config_area(&size);
    TEST_ASSERT_NOT_NULL(fiq_handler);
    TEST_ASSERT_NOT_NULL(irq_handler);
    TEST_ASSERT_NOT_NULL(sgi_handler);
    fiq_handler();
    irq_handler();
    sgi_handler();
    TEST_ASSERT_NULL(strstr(call_log, "irq_fiq_disable"));
    TEST_ASSERT_NULL(strstr(call_log, "irq_cpu_disable"));
    TEST_ASSERT_NULL(strstr(call_log, "irq_mask_all"));
    TEST_ASSERT_NULL(strstr(call_log, "bsp_fatal_stop"));
    TEST_ASSERT_TRUE_MESSAGE(only_run_time_calls(), call_log);
}

/* ------------------------------------------------------------------ watchdog */

/* LLR-BOARD-022, LLR-BOARD-105: start passed to wdog_start(), result mapped: WDOG_RC_OK to
 * BOARD_RC_OK, any other code to BOARD_RC_WDOG_BAD_TIMEOUT. */
static void test_wdog_start(void)
{
    static const int32_t codes[] = { WDOG_RC_BAD_TIMEOUT, (int32_t)-2, (int32_t)1, INT32_MIN };
    uint32_t i;

    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, board_wdog_start(500u));
    TEST_ASSERT_EQUAL_STRING("wdog_start(500)", call_log);
    setUp();
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, board_wdog_start(128000u));
    TEST_ASSERT_EQUAL_STRING("wdog_start(128000)", call_log);
    for (i = 0u; i < (uint32_t)(sizeof(codes) / sizeof(codes[0])); i++) {
        setUp();
        fake_wdog_rc = codes[i];
        TEST_ASSERT_EQUAL_INT32(BOARD_RC_WDOG_BAD_TIMEOUT, board_wdog_start(750u));
        TEST_ASSERT_EQUAL_STRING("wdog_start(750)", call_log);
    }
}

/* LLR-BOARD-022, LLR-BOARD-105, LLR-BOARD-107: wdog_ms of board_platform() compared with 500,
 * with the wdog_start() range and step of wdog_calc.h and with 256 ms (one step less is below it);
 * board_wdog_start() with it: one wdog_start(500) call and BOARD_RC_OK. */
static void test_wdog_start_platform_timeout(void)
{
    const uint32_t ms = board_platform()->wdog_ms;

    TEST_ASSERT_EQUAL_UINT32(500u, ms);
    TEST_ASSERT_TRUE(ms >= 256u);
    TEST_ASSERT_TRUE((ms >= WDOG_TIMEOUT_MIN_MS) && (ms <= WDOG_TIMEOUT_MAX_MS));
    TEST_ASSERT_EQUAL_UINT32(0u, ms % WDOG_TIMEOUT_STEP_MS);
    TEST_ASSERT_TRUE((ms == WDOG_TIMEOUT_MIN_MS) || ((ms - WDOG_TIMEOUT_STEP_MS) < 256u));
    setUp();
    TEST_ASSERT_EQUAL_INT32(BOARD_RC_OK, board_wdog_start(ms));
    TEST_ASSERT_EQUAL_STRING("wdog_start(500)", call_log);
}

/* LLR-BOARD-023, LLR-BOARD-119: every guard intact: the guard check first, then one service, no
 * stop step, no console output; returns. */
static void test_wdog_kick(void)
{
    board_wdog_kick();
    TEST_ASSERT_EQUAL_STRING("bsp_stack_guard_check wdog_kick", call_log);
    TEST_ASSERT_EQUAL_STRING("", line);
}

/* LLR-BOARD-023, LLR-BOARD-119, LLR-BOARD-018: kick with a broken guard (one stack, IRQ and SVC
 * together, all six, any other non-zero value): the call log has no service, the fake stop step
 * bsp_fatal_stop(0xE4, m) first, then the line "### stack guard broken mask=<m>" and
 * bsp_exit(0xE4); the same with the stop step returning false (the line still sent). */
static void test_wdog_kick_guard_broken(void)
{
    static const uint32_t masks[] = { 0x01u, 0x02u, 0x20u, 0x22u, 0x3Fu, 0xFFFFFFFFu };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(masks) / sizeof(masks[0])); i++) {
        volatile bool left = true;
        char want[LOG_BYTES];

        setUp();
        fake_guard_mask = masks[i];
        fake_stop_first = ((i % 2u) == 0u);
        exit_armed = true;
        if (setjmp(exit_jmp) == 0) {
            board_wdog_kick();
            left = false;
        }
        TEST_ASSERT_TRUE_MESSAGE(left, "board_wdog_kick() returned with a broken guard");
        (void)snprintf(want, sizeof(want), "bsp_stack_guard_check bsp_fatal_stop(228,%lu) "
                       "uart_putc bsp_exit(228)", (unsigned long)masks[i]);
        TEST_ASSERT_EQUAL_STRING(want, call_log);
        (void)snprintf(want, sizeof(want), "\r\n### stack guard broken mask=0x%08lx\r\n",
                       (unsigned long)masks[i]);
        TEST_ASSERT_EQUAL_STRING(want, line);
        TEST_ASSERT_EQUAL_INT32(0xE4, exit_rc);
        TEST_ASSERT_NULL(strstr(call_log, "wdog_kick"));
    }
}

/* Check word constant of LLR-BOARD-122, written out here independently of the binding. */
#define T_KEPT_CHECK    0xA5C35A3Cu

/* LLR-BOARD-047, LLR-BOARD-122: board_reset_info_set(reason, count) is one
 * wdog_kept_write(reason, count, reason ^ count ^ 0xA5C35A3C) between irq_mask_save() and
 * irq_mask_restore() of the saved value, and nothing else; the get after it reads the three words
 * (indexes 0, 1, 2, in this order) between the same pair and returns the set values (round trip,
 * also 0, 0 (the clear by maintenance) and the extreme values). */
static void test_reset_info_round_trip(void)
{
    static const uint32_t reasons[] = { 1u, 0u, 0xFFFFFFFFu, 0x12345678u, T_KEPT_CHECK };
    static const uint32_t counts[] = { 2u, 0u, 0xFFFFFFFFu, 0x00000001u, 0u };
    char expected[LOG_BYTES];
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(reasons) / sizeof(reasons[0])); i++) {
        uint32_t reason = 0xDEADDEADu;
        uint32_t count = 0xDEADDEADu;

        call_log[0] = '\0';
        board_reset_info_set(reasons[i], counts[i]);
        (void)snprintf(expected, sizeof(expected),
                       "irq_mask_save wdog_kept_write(%lx,%lx,%lx) irq_mask_restore(64)",
                       (unsigned long)reasons[i], (unsigned long)counts[i],
                       (unsigned long)(reasons[i] ^ counts[i] ^ T_KEPT_CHECK));
        TEST_ASSERT_EQUAL_STRING(expected, call_log);
        TEST_ASSERT_EQUAL_HEX32(reasons[i] ^ counts[i] ^ T_KEPT_CHECK, fake_kept[2]);

        call_log[0] = '\0';
        board_reset_info_get(&reason, &count);
        TEST_ASSERT_EQUAL_STRING("irq_mask_save wdog_kept_read(0) wdog_kept_read(1) "
                                 "wdog_kept_read(2) irq_mask_restore(64)", call_log);
        TEST_ASSERT_EQUAL_HEX32(reasons[i], reason);
        TEST_ASSERT_EQUAL_HEX32(counts[i], count);
    }
    TEST_ASSERT_EQUAL_STRING("", line);
}

/* LLR-BOARD-047, LLR-BOARD-122: the words of a power-on reset (all three 0: the check word of 0,
 * 0 is 0xA5C35A3C, not 0) read as 0, 0; so does every mismatching check word (one bit off, a
 * reset between the writes that left the old check word, reason and count swapped into a wrong
 * check word). The read is always the three wdog_kept_read() calls. */
static void test_reset_info_not_intact(void)
{
    static const uint32_t w0[] = { 0u, 5u, 5u, 0xFFFFFFFFu, 0x00000001u };
    static const uint32_t w1[] = { 0u, 3u, 3u, 0u, 0x00000002u };
    static const uint32_t w2[] = { 0u, 5u ^ 3u ^ T_KEPT_CHECK ^ 1u, 0u,
                                   0xFFFFFFFFu ^ T_KEPT_CHECK ^ 0x80000000u,
                                   0x00000001u ^ 0x00000003u ^ T_KEPT_CHECK };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(w0) / sizeof(w0[0])); i++) {
        uint32_t reason = 0xDEADDEADu;
        uint32_t count = 0xDEADDEADu;

        fake_kept[0] = w0[i];
        fake_kept[1] = w1[i];
        fake_kept[2] = w2[i];
        call_log[0] = '\0';
        board_reset_info_get(&reason, &count);
        TEST_ASSERT_EQUAL_STRING("irq_mask_save wdog_kept_read(0) wdog_kept_read(1) "
                                 "wdog_kept_read(2) irq_mask_restore(64)", call_log);
        TEST_ASSERT_EQUAL_HEX32(0u, reason);
        TEST_ASSERT_EQUAL_HEX32(0u, count);
    }
}

/* LLR-BOARD-047, LLR-BOARD-122: a NULL reason or count (or both): nothing written through the
 * other pointer, no wdog_kept_read() call and no mask, also with intact kept words. */
static void test_reset_info_null(void)
{
    uint32_t reason = 0xDEADDEADu;
    uint32_t count = 0xDEADDEADu;

    board_reset_info_set(9u, 4u);
    call_log[0] = '\0';
    board_reset_info_get(NULL, &count);
    board_reset_info_get(&reason, NULL);
    board_reset_info_get(NULL, NULL);
    TEST_ASSERT_EQUAL_STRING("", call_log);
    TEST_ASSERT_EQUAL_HEX32(0xDEADDEADu, reason);
    TEST_ASSERT_EQUAL_HEX32(0xDEADDEADu, count);
}

/* LLR-BOARD-056, LLR-BOARD-122: a set at a higher level preempting at four points, with the
 * values read after it: a set before its mask (the preempted values stay), a set after its restore
 * (the preempting values stay), a get before its mask (it reads the new pair), a get after its
 * restore (it returns the old pair, the next get the new one); never a mixed or broken pair. */
static void test_reset_info_two_levels(void)
{
    uint32_t reason = 0u;
    uint32_t count = 0u;

    preempt_at = PREEMPT_AT_SAVE;
    board_reset_info_set(1u, 2u);
    board_reset_info_get(&reason, &count);
    TEST_ASSERT_EQUAL_HEX32(1u, reason);
    TEST_ASSERT_EQUAL_HEX32(2u, count);

    preempt_at = PREEMPT_AT_RESTORE;
    board_reset_info_set(3u, 4u);
    board_reset_info_get(&reason, &count);
    TEST_ASSERT_EQUAL_HEX32(PRE_REASON, reason);
    TEST_ASSERT_EQUAL_HEX32(PRE_COUNT, count);

    board_reset_info_set(5u, 6u);
    preempt_at = PREEMPT_AT_SAVE;
    board_reset_info_get(&reason, &count);
    TEST_ASSERT_EQUAL_HEX32(PRE_REASON, reason);
    TEST_ASSERT_EQUAL_HEX32(PRE_COUNT, count);

    board_reset_info_set(5u, 6u);
    preempt_at = PREEMPT_AT_RESTORE;
    board_reset_info_get(&reason, &count);
    TEST_ASSERT_EQUAL_HEX32(5u, reason);
    TEST_ASSERT_EQUAL_HEX32(6u, count);
    board_reset_info_get(&reason, &count);
    TEST_ASSERT_EQUAL_HEX32(PRE_REASON, reason);
    TEST_ASSERT_EQUAL_HEX32(PRE_COUNT, count);
    TEST_ASSERT_EQUAL_UINT32(PREEMPT_NONE, preempt_at);
}

/* ------------------------------------------------------------------ fatal */

/* Log of board_fatal() after the stop step: the console report (code and detail) comes after the
 * stop step (mask, indication, WDOG1, transmit stop: bsp_fatal_stop(), LLR-BSP-088) and before
 * bsp_exit(). */
#define FATAL_LOG_REPORT "uart_putc bsp_exit("

/* Text a case leaves waiting in the console buffer before the call, and the same as it is sent. */
#define WAITING_TEXT    "waiting\n"
#define WAITING_SENT    "waiting\r\n"

/* One board_fatal(code, detail) call with the stop step result first, WAITING_TEXT in the console
 * buffer before it when waiting is true; true when it did not return. */
static bool fatal(int32_t code, uint32_t detail, bool first, bool waiting)
{
    volatile bool left = true;

    setUp();
    if (waiting) {
        console_put(WAITING_TEXT);
        call_log[0] = '\0';
    }
    fake_stop_first = first;
    exit_armed = true;
    if (setjmp(exit_jmp) == 0) {
        board_fatal(code, detail);
        left = false;
    }
    return left;
}

/* LLR-BOARD-011, LLR-BOARD-101: board_fatal() call logs for codes 0x100 and 0x1FF (LLR-BOARD-019)
 * and outside that range (a board code, 0, negative, the int32_t limits) with details 0, index
 * pairs and all ones: the fake stop step with code and detail unchanged first, no other masking,
 * indication, watchdog or netif call, the console line in hexadecimal, then bsp_exit(code); the
 * same with the stop step returning false (the line still sent). */
static void test_fatal(void)
{
    static const int32_t codes[] = { 0x100, 0x1FF, 0xE2, 0, -1, INT32_MIN, INT32_MAX };
    static const uint32_t details[] = { 0u, 0x00030001u, 0xFFFF0000u, 0x0000FFFFu, 0u,
                                        0xFFFFFFFFu, 0x12345678u };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(codes) / sizeof(codes[0])); i++) {
        char want[LOG_BYTES];

        TEST_ASSERT_TRUE(fatal(codes[i], details[i], (i % 2u) == 0u, false));
        (void)snprintf(want, sizeof(want), "bsp_fatal_stop(%lu,%lu) " FATAL_LOG_REPORT "%lu)",
                       (unsigned long)(uint32_t)codes[i], (unsigned long)details[i],
                       (unsigned long)(uint32_t)codes[i]);
        TEST_ASSERT_EQUAL_STRING(want, call_log);
        TEST_ASSERT_EQUAL_INT32(codes[i], exit_rc);
        (void)snprintf(want, sizeof(want), "\r\n### fatal code=0x%08lx detail=0x%08lx\r\n",
                       (unsigned long)(uint32_t)codes[i], (unsigned long)details[i]);
        TEST_ASSERT_EQUAL_STRING(want, line);
    }
}

/* LLR-BOARD-011, LLR-BOARD-101: with text waiting in the console buffer, board_fatal() sends only
 * its own line, at once and in this order of characters; the waiting text stays in the buffer
 * (the stop path does not send it). */
static void test_fatal_text_waiting(void)
{
    TEST_ASSERT_TRUE(fatal(0x1FF, 0x00030001u, true, true));
    TEST_ASSERT_EQUAL_STRING("bsp_fatal_stop(511,196609) uart_putc bsp_exit(511)", call_log);
    TEST_ASSERT_EQUAL_STRING("\r\n### fatal code=0x000001ff detail=0x00030001\r\n", line);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)strlen(WAITING_SENT), console_pending());
}

/* ------------------------------------------------------------ configuration region, platform */

/* LLR-BOARD-026, LLR-BOARD-106: the region object of mmu.h (mmu_cfg_region, placed at
 * MMU_CFG_BASE by link.ld) and MMU_CFG_SIZE bytes (0x11000000, 1 MB), the same on every call;
 * size NULL gives NULL; no BSP call. */
static void test_config_area(void)
{
    uint32_t size = 0u;
    uint32_t i;

    TEST_ASSERT_EQUAL_HEX32(0x11000000u, MMU_CFG_BASE);
    TEST_ASSERT_EQUAL_HEX32(0x00100000u, MMU_CFG_SIZE);
    TEST_ASSERT_EQUAL_UINT32(MMU_CFG_SIZE, (uint32_t)sizeof(mmu_cfg_region));
    for (i = 0u; i < 3u; i++) {
        size = 0u;
        TEST_ASSERT_TRUE(board_config_area(&size) == mmu_cfg_region);
        TEST_ASSERT_EQUAL_HEX32(MMU_CFG_SIZE, size);
    }
    TEST_ASSERT_NULL(board_config_area(NULL));
    TEST_ASSERT_EQUAL_STRING("", call_log);
}

/* LLR-BOARD-025, LLR-BOARD-027, LLR-BOARD-049, LLR-BOARD-107: board_platform() twice (same
 * pointer), each member compared with the SABRE Lite value (wdog_ms 500, provisional bsp_id
 * 0x00000001, rx_ring {64, 0}, rx_ring_total 64, rx_dma_bytes 1048576 of LLR-BOARD-117) and with
 * the ranges of board.h; the size of the object six words (no further member); no BSP call. */
static void test_platform(void)
{
    const board_platform_t *p = board_platform();
    uint32_t sum = 0u;
    uint32_t n;

    TEST_ASSERT_NOT_NULL(p);
    TEST_ASSERT_TRUE(board_platform() == p);
    TEST_ASSERT_EQUAL_UINT32(500u, p->wdog_ms);
    TEST_ASSERT_EQUAL_HEX32(0x00000001u, p->bsp_id);
    TEST_ASSERT_EQUAL_UINT32(2u, NETIF_COUNT);
    TEST_ASSERT_EQUAL_UINT32(64u, p->rx_ring[NETIF_A]);
    TEST_ASSERT_EQUAL_UINT32(0u, p->rx_ring[NETIF_B]);
    TEST_ASSERT_EQUAL_UINT32(64u, p->rx_ring_total);
    TEST_ASSERT_EQUAL_UINT32(1048576u, p->rx_dma_bytes);
    for (n = 0u; n < NETIF_COUNT; n++) {
        sum += p->rx_ring[n];
    }
    TEST_ASSERT_EQUAL_UINT32(sum, p->rx_ring_total);
    TEST_ASSERT_EQUAL_UINT32(0u, p->rx_dma_bytes % 64u);
    TEST_ASSERT_TRUE((p->wdog_ms >= 256u) || (p->wdog_ms == 0u));
    TEST_ASSERT_EQUAL_UINT32(6u * (uint32_t)sizeof(uint32_t), (uint32_t)sizeof(board_platform_t));
    TEST_ASSERT_EQUAL_STRING("", call_log);
}

/* ------------------------------------------------------------------ board timing functions */

/* Speed indexes of the SABRE Lite binding (LLR-BOARD-112..114): 0 = 10 Mb/s and 1 = 100 Mb/s
 * give values; 2 (1000 Mb/s, not supported by the SABRE Lite BSP) and every other index
 * BOARD_NS_NONE. */
#define S_10    0u
#define S_100   1u
#define S_1000  2u

/* m and T(x) = f(x) + m of LLR-BOARD-112 and LLR-BOARD-125, computed here independently:
 * f(x) 100 Mb/s 80 x + 11700, 10 Mb/s 800 x + 28400 for x = 64..1518. */
#define WANT_M_100_NS  12000u
#define WANT_M_10_NS   12400u

static uint32_t want_tx_time(uint32_t x, uint32_t s)
{
    return (s == S_100) ? ((80u * x) + 11700u + WANT_M_100_NS)
                        : ((800u * x) + 28400u + WANT_M_10_NS);
}

/* LLR-BOARD-036, LLR-BOARD-041, LLR-BOARD-112: BOARD_NS_NONE is 0xFFFFFFFF; T(0) 19000 at
 * 100 Mb/s and 18667 at 10 Mb/s; the boundary lengths 63 and 1519 and the speed indexes 2 and 3
 * give BOARD_NS_NONE; values at 64 and 1518 (100 Mb/s: 28820 and 145140; 10 Mb/s: 92000 and
 * 1255200); no BSP call. */
static void test_tx_time_values(void)
{
    static const uint32_t xs[] = { 0u, 1u, 63u, 64u, 65u, 1000u, 1518u, 1519u, 0xFFFFFFFFu };
    uint32_t i;

    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFu, BOARD_NS_NONE);
    TEST_ASSERT_EQUAL_UINT32(19000u, board_tx_time_ns(0u, S_100));
    TEST_ASSERT_EQUAL_UINT32(18667u, board_tx_time_ns(0u, S_10));
    TEST_ASSERT_EQUAL_UINT32(28820u, board_tx_time_ns(64u, S_100));     /* 5120 + 23700 */
    TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_tx_time_ns(63u, S_100));
    TEST_ASSERT_EQUAL_UINT32(28900u, board_tx_time_ns(65u, S_100));     /* 5200 + 23700 */
    TEST_ASSERT_EQUAL_UINT32(145140u, board_tx_time_ns(1518u, S_100));  /* 121440 + 23700 */
    TEST_ASSERT_EQUAL_UINT32(92000u, board_tx_time_ns(64u, S_10));
    TEST_ASSERT_EQUAL_UINT32(1255200u, board_tx_time_ns(1518u, S_10));
    for (i = 0u; i < (uint32_t)(sizeof(xs) / sizeof(xs[0])); i++) {
        const uint32_t x = xs[i];
        const bool valid = (x == 0u) || ((x >= 64u) && (x <= 1518u));

        TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_tx_time_ns(x, S_1000));
        TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_tx_time_ns(x, 3u));
        TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_tx_time_ns(x, 0xFFFFFFFFu));
        if (!valid) {
            TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_tx_time_ns(x, S_10));
            TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_tx_time_ns(x, S_100));
        }
    }
    TEST_ASSERT_EQUAL_STRING("", call_log);
}

/* LLR-BOARD-041, LLR-BOARD-053, LLR-BOARD-112: for each supported speed index (10, 100 Mb/s) and
 * every x from 64 to 1518: T(x) as LLR-BOARD-112 states, not BOARD_NS_NONE, not lower than T(0)
 * and not lower than the wire time (x + 20) x 8000 / v ns (compared by multiplication: T(x) x v >=
 * (x + 20) x 8000); the same value on a second call (no state); no BSP call. */
static void test_tx_time_properties(void)
{
    static const uint32_t speeds[] = { S_10, S_100 };
    static const uint32_t mbps[] = { 10u, 100u };
    uint32_t k;

    for (k = 0u; k < 2u; k++) {
        const uint32_t s = speeds[k];
        const uint32_t t0 = board_tx_time_ns(0u, s);
        uint32_t x;

        TEST_ASSERT_NOT_EQUAL(BOARD_NS_NONE, t0);
        for (x = 64u; x <= 1518u; x++) {
            const uint32_t t = board_tx_time_ns(x, s);

            TEST_ASSERT_EQUAL_UINT32(want_tx_time(x, s), t);
            TEST_ASSERT_NOT_EQUAL(BOARD_NS_NONE, t);
            TEST_ASSERT_TRUE(t >= t0);
            TEST_ASSERT_TRUE(((uint64_t)t * mbps[k]) >= ((uint64_t)(x + 20u) * 8000u));
            TEST_ASSERT_EQUAL_UINT32(t, board_tx_time_ns(x, s));
        }
    }
    TEST_ASSERT_EQUAL_STRING("", call_log);
}

/* LLR-BOARD-036, LLR-BOARD-061, LLR-BOARD-125: f(64) 16820 and f(1518) 133140 at 100 Mb/s, 79600
 * and 1242800 at 10 Mb/s; BOARD_NS_NONE for x 0, 1, 63, 1519 and 0xFFFFFFFF and for the speed
 * indexes 2, 3 and 0xFFFFFFFF; no BSP call. */
static void test_tx_frame_values(void)
{
    static const uint32_t xs[] = { 0u, 1u, 63u, 64u, 65u, 1000u, 1518u, 1519u, 0xFFFFFFFFu };
    uint32_t i;

    TEST_ASSERT_EQUAL_UINT32(16820u, board_tx_frame_ns(64u, S_100));
    TEST_ASSERT_EQUAL_UINT32(16900u, board_tx_frame_ns(65u, S_100));
    TEST_ASSERT_EQUAL_UINT32(133140u, board_tx_frame_ns(1518u, S_100));
    TEST_ASSERT_EQUAL_UINT32(79600u, board_tx_frame_ns(64u, S_10));
    TEST_ASSERT_EQUAL_UINT32(1242800u, board_tx_frame_ns(1518u, S_10));
    for (i = 0u; i < (uint32_t)(sizeof(xs) / sizeof(xs[0])); i++) {
        const uint32_t x = xs[i];

        TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_tx_frame_ns(x, S_1000));
        TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_tx_frame_ns(x, 3u));
        TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_tx_frame_ns(x, 0xFFFFFFFFu));
        if ((x < 64u) || (x > 1518u)) {
            TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_tx_frame_ns(x, S_10));
            TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_tx_frame_ns(x, S_100));
        }
    }
    TEST_ASSERT_EQUAL_STRING("", call_log);
}

/* LLR-BOARD-053, LLR-BOARD-061, LLR-BOARD-112, LLR-BOARD-125: for 10 and 100 Mb/s and every x from
 * 64 to 1518: f(x) the independent value, not BOARD_NS_NONE, not above T(x), T(x) = f(x) + m, not
 * lower than the wire time (x + 20) x 8000 / v ns (compared by multiplication); the same value on
 * a second call (no state); no BSP call. */
static void test_tx_frame_properties(void)
{
    static const uint32_t speeds[] = { S_10, S_100 };
    static const uint32_t mbps[] = { 10u, 100u };
    uint32_t k;

    for (k = 0u; k < 2u; k++) {
        const uint32_t s = speeds[k];
        const uint32_t m = (s == S_100) ? WANT_M_100_NS : WANT_M_10_NS;
        uint32_t x;

        for (x = 64u; x <= 1518u; x++) {
            const uint32_t f = board_tx_frame_ns(x, s);
            const uint32_t t = board_tx_time_ns(x, s);

            TEST_ASSERT_NOT_EQUAL(BOARD_NS_NONE, f);
            TEST_ASSERT_EQUAL_UINT32(want_tx_time(x, s) - m, f);
            TEST_ASSERT_TRUE(f <= t);
            TEST_ASSERT_EQUAL_UINT32(m, t - f);
            TEST_ASSERT_TRUE(((uint64_t)f * mbps[k]) >= ((uint64_t)(x + 20u) * 8000u));
            TEST_ASSERT_EQUAL_UINT32(f, board_tx_frame_ns(x, s));
        }
    }
    TEST_ASSERT_EQUAL_STRING("", call_log);
}

/* LLR-BOARD-036, LLR-BOARD-042, LLR-BOARD-053, LLR-BOARD-113: V 1775 ns at 100 Mb/s and 2295 ns at
 * 10 Mb/s (provisional), each below 40000 and the same on a second call; BOARD_NS_NONE for the
 * speed indexes 2, 3 and 0xFFFFFFFF; no BSP call. */
static void test_tx_var(void)
{
    TEST_ASSERT_EQUAL_UINT32(1775u, board_tx_var_ns(S_100));
    TEST_ASSERT_EQUAL_UINT32(2295u, board_tx_var_ns(S_10));
    TEST_ASSERT_TRUE(board_tx_var_ns(S_100) < 40000u);
    TEST_ASSERT_TRUE(board_tx_var_ns(S_10) < 40000u);
    TEST_ASSERT_EQUAL_UINT32(1775u, board_tx_var_ns(S_100));
    TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_tx_var_ns(S_1000));
    TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_tx_var_ns(3u));
    TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_tx_var_ns(0xFFFFFFFFu));
    TEST_ASSERT_EQUAL_STRING("", call_log);
}

/* LLR-BOARD-036, LLR-BOARD-043, LLR-BOARD-053, LLR-BOARD-114: R(k) = 3334 + 22900 (console drain) +
 * 2667 k ns (provisional) at 10 and 100 Mb/s for k = 0 to rx_ring_total (64): R(0) 26234,
 * R(1) 28901, R(64) 196922; not BOARD_NS_NONE and non-decreasing over the whole range;
 * k = rx_ring_total + 1 and 0xFFFFFFFF and the speed indexes 2 and 3 give BOARD_NS_NONE; no BSP
 * call. */
static void test_rx_time(void)
{
    static const uint32_t speeds[] = { S_10, S_100 };
    const uint32_t total = board_platform()->rx_ring_total;
    uint32_t i;

    TEST_ASSERT_EQUAL_UINT32(64u, total);
    for (i = 0u; i < 2u; i++) {
        const uint32_t s = speeds[i];
        uint32_t prev = 0u;
        uint32_t k;

        TEST_ASSERT_EQUAL_UINT32(26234u, board_rx_time_ns(0u, s));
        TEST_ASSERT_EQUAL_UINT32(28901u, board_rx_time_ns(1u, s));
        TEST_ASSERT_EQUAL_UINT32(196922u, board_rx_time_ns(total, s));
        TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_rx_time_ns(total + 1u, s));
        TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_rx_time_ns(0xFFFFFFFFu, s));
        for (k = 0u; k <= total; k++) {
            const uint32_t r = board_rx_time_ns(k, s);

            TEST_ASSERT_EQUAL_UINT32(26234u + (2667u * k), r);
            TEST_ASSERT_NOT_EQUAL(BOARD_NS_NONE, r);
            TEST_ASSERT_TRUE(r >= prev);
            prev = r;
        }
    }
    TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_rx_time_ns(0u, S_1000));
    TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_rx_time_ns(1u, 3u));
    TEST_ASSERT_EQUAL_HEX32(BOARD_NS_NONE, board_rx_time_ns(0u, 0xFFFFFFFFu));
    TEST_ASSERT_EQUAL_STRING("", call_log);
}

/* ------------------------------------------------------------------ BSP ID warning */

/* LLR-BOARD-040, LLR-BOARD-048, LLR-BOARD-116: board_warn_bsp_id(table_id, board_id) puts the line
 * "### softes664 warning bsp_id table=<table_id> board=<board_id>" into the console buffer (five
 * texts, one barrier each), no UART call (no wait), makes no other BSP call and returns. */
static void test_warn_bsp_id(void)
{
    static const uint32_t table_ids[] = { 0x00000002u, 0u, 0xFFFFFFFFu, 0x12345678u };
    static const uint32_t board_ids[] = { 0x00000001u, 0x00000001u, 0u, 0x9ABCDEF0u };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(table_ids) / sizeof(table_ids[0])); i++) {
        char want[LOG_BYTES];

        setUp();
        board_warn_bsp_id(table_ids[i], board_ids[i]);
        TEST_ASSERT_EQUAL_STRING("barrier_dmb barrier_dmb barrier_dmb barrier_dmb barrier_dmb",
                                 call_log);
        (void)snprintf(want, sizeof(want),
                       "\r\n### softes664 warning bsp_id table=0x%08lx board=0x%08lx\r\n",
                       (unsigned long)table_ids[i], (unsigned long)board_ids[i]);
        check_buffered(want);
    }
}

/* LLR-BOARD-057, LLR-BOARD-058, LLR-BOARD-123: board_report(code, detail) puts the line
 * "### softes664 report code=<code> detail=<detail>" into the console buffer (five texts, one
 * barrier each; a negative code as its 32-bit pattern), no UART call (no wait), makes no other BSP
 * call and returns. */
static void test_report(void)
{
    static const int32_t codes[] = { 0x1E1, 0, (int32_t)-1, INT32_MAX };
    static const uint32_t details[] = { 0x00030002u, 0u, 0xFFFFFFFFu, 0x12345678u };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(codes) / sizeof(codes[0])); i++) {
        char want[LOG_BYTES];

        setUp();
        board_report(codes[i], details[i]);
        TEST_ASSERT_EQUAL_STRING("barrier_dmb barrier_dmb barrier_dmb barrier_dmb barrier_dmb",
                                 call_log);
        (void)snprintf(want, sizeof(want),
                       "\r\n### softes664 report code=0x%08lx detail=0x%08lx\r\n",
                       (unsigned long)(uint32_t)codes[i], (unsigned long)details[i]);
        check_buffered(want);
    }
}

/* LLR-BOARD-058, LLR-BOARD-123: with text waiting in the console buffer, board_report() sends
 * nothing (no UART call, the line empty); the next flush sends the waiting text, then the report
 * line, in this order of characters. */
static void test_report_text_waiting(void)
{
    console_put(WAITING_TEXT);
    call_log[0] = '\0';
    board_report(0x1E1, 0x00030002u);
    TEST_ASSERT_EQUAL_STRING("barrier_dmb barrier_dmb barrier_dmb barrier_dmb barrier_dmb",
                             call_log);
    check_buffered("waiting\r\n\r\n### softes664 report code=0x000001e1 detail=0x00030002\r\n");
}

/* LLR-BOARD-060, LLR-BOARD-124: board_publish_barrier() is one barrier_dmb() call and nothing else
 * (also before board_init(): no state). */
static void test_publish_barrier(void)
{
    board_publish_barrier();
    TEST_ASSERT_EQUAL_STRING("barrier_dmb", call_log);
    (void)board_init();
    call_log[0] = '\0';
    board_publish_barrier();
    board_publish_barrier();
    TEST_ASSERT_EQUAL_STRING("barrier_dmb barrier_dmb", call_log);
    TEST_ASSERT_EQUAL_STRING("", line);
}

/* ------------------------------------------------------------------ indication, safe idle */

/* LLR-BOARD-028, LLR-BOARD-029, LLR-BOARD-108: the SABRE Lite has no indicator:
 * board_indicate(state, code, detail) makes no BSP call and no console output for any state, code
 * and detail (codes and details other than 0 too: fatal codes of core/ and of the board, the idle
 * codes, negative values and the limits), in any order (FATAL then a lower state too), and
 * returns. */
static void test_indicate_no_effect(void)
{
    static const board_ind_t states[] = {
        BOARD_IND_RUNNING, BOARD_IND_RESTARTED, BOARD_IND_DEGRADED, BOARD_IND_CONFIG_ERROR,
        BOARD_IND_FATAL, BOARD_IND_RUNNING, BOARD_IND_CONFIG_ERROR, BOARD_IND_RESTARTED
    };
    static const int32_t codes[] = { 0, 0, 0, 0x161, 0xE2, 0, 0x1FF, INT32_MIN };
    static const uint32_t details[] = { 0u, 0u, 0u, 0x00030001u, 0u, 0xFFFFFFFFu, 0x00010000u,
                                        0x12345678u };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(states) / sizeof(states[0])); i++) {
        board_indicate(states[i], codes[i], details[i]);
        board_indicate(states[i], INT32_MAX, 0xFFFFFFFFu);
        board_indicate(states[i], -1, 1u);
    }
    TEST_ASSERT_EQUAL_STRING("", call_log);
    TEST_ASSERT_EQUAL_STRING("", line);
    (void)board_init();                     /* the binding behaves as before */
    TEST_ASSERT_EQUAL_STRING(INIT_LOG, call_log);
}

/* Log of board_idle(): asynchronous aborts, IRQ and FIQ masked (irq_mask_all()), a watchdog
 * running at wdog_init() serviced, the console buffer flushed and the console line (code and
 * detail) sent, both by uart_putc(), then the idle wait (bsp_idle(), which services it from then
 * on); no stop step, no wdog_start(), no netif call, no bsp_exit(). */
#define IDLE_LOG_TEXT "uart_putc bsp_idle"
#define IDLE_LOG "irq_mask_all wdog_running_at_init wdog_tz_running_at_init " IDLE_LOG_TEXT
#define IDLE_LOG_WDOG "irq_mask_all wdog_running_at_init wdog_kick wdog_tz_running_at_init " \
                      "wdog_tz_kick " IDLE_LOG_TEXT

/* One board_idle(code, detail) call, WDOG1 and WDOG2 running at entry when wdog is true,
 * WAITING_TEXT in the console buffer before it when waiting is true; true when it did not
 * return. */
static bool idle(int32_t code, uint32_t detail, bool wdog, bool waiting)
{
    volatile bool left = true;

    setUp();
    if (waiting) {
        console_put(WAITING_TEXT);
        call_log[0] = '\0';
    }
    fake_wdog_running = wdog;
    fake_wdog_tz_running = wdog;
    idle_armed = true;
    if (setjmp(exit_jmp) == 0) {
        board_idle(code, detail);
        left = false;
    }
    return left;
}

/* LLR-BOARD-030, LLR-BOARD-109: board_idle() call logs for the first and last rule codes and the
 * bounds of the core/ range with details 0, index pairs and all ones: one irq_mask_all() (no
 * irq_fiq_disable()/irq_cpu_disable()), the line "### softes664 idle code=<code> detail=<detail>",
 * then bsp_idle(); watchdogs running at entry serviced before the text; no netif or reset call (the
 * CONFIG_ERROR indication makes no BSP call
 * on this board, LLR-BOARD-108: reviewed). */
static void test_idle(void)
{
    static const int32_t codes[] = { 0x110, 0x190, 0x100, 0x1FF, 0x161, 0x123 };
    static const uint32_t details[] = { 0u, 0u, 0xFFFFFFFFu, 0x00030001u, 0x00010000u,
                                        0x0000FFFFu };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(codes) / sizeof(codes[0])); i++) {
        char want[LOG_BYTES];

        TEST_ASSERT_TRUE(idle(codes[i], details[i], false, false));
        TEST_ASSERT_EQUAL_STRING(IDLE_LOG, call_log);
        (void)snprintf(want, sizeof(want),
                       "\r\n### softes664 idle code=0x%08lx detail=0x%08lx\r\n",
                       (unsigned long)(uint32_t)codes[i], (unsigned long)details[i]);
        TEST_ASSERT_EQUAL_STRING(want, line);
    }
    TEST_ASSERT_TRUE(idle(codes[0], details[0], true, false));
    TEST_ASSERT_EQUAL_STRING(IDLE_LOG_WDOG, call_log);
}

/* LLR-BOARD-030, LLR-BOARD-109: with text waiting in the console buffer, board_idle() sends it
 * first, then its own line, in this order of characters, after the watchdog services and before
 * bsp_idle(); the buffer is then empty. */
static void test_idle_text_waiting(void)
{
    TEST_ASSERT_TRUE(idle(0x161, 0x00030001u, true, true));
    TEST_ASSERT_EQUAL_STRING(IDLE_LOG_WDOG, call_log);
    TEST_ASSERT_EQUAL_STRING("waiting\r\n"
                             "\r\n### softes664 idle code=0x00000161 detail=0x00030001\r\n", line);
    TEST_ASSERT_EQUAL_UINT32(0u, console_pending());
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_init_order);
    RUN_TEST(test_init_wdog_running);
    RUN_TEST(test_init_net_failed);
    RUN_TEST(test_init_l2_timeout);
    RUN_TEST(test_init_l2_left_enabled);
    RUN_TEST(test_init_fiq_attach_refused);
    RUN_TEST(test_init_attach_refused);
    RUN_TEST(test_init_sgi_attach_refused);
    RUN_TEST(test_init_attach_refused_text_waiting);
    RUN_TEST(test_time_now);
    RUN_TEST(test_time_hz);
    RUN_TEST(test_sched_arm_future);
    RUN_TEST(test_sched_arm_wrap);
    RUN_TEST(test_sched_arm_late);
    RUN_TEST(test_sched_arm_reached_during_check);
    RUN_TEST(test_sched_arm_event_after_counter_read);
    RUN_TEST(test_sched_arm_settle_bound);
    RUN_TEST(test_sched_arm_fiq_with_rearm_during_check);
    RUN_TEST(test_sched_arm_fiq_without_rearm_during_check);
    RUN_TEST(test_sched_handler_call);
    RUN_TEST(test_rx_service_call);
    RUN_TEST(test_rx_raise);
    RUN_TEST(test_sched_pend);
    RUN_TEST(test_sched_pend_first_arm);
    RUN_TEST(test_sched_pend_handler);
    RUN_TEST(test_no_fiq_mask_at_run_time);
    RUN_TEST(test_wdog_start);
    RUN_TEST(test_wdog_start_platform_timeout);
    RUN_TEST(test_wdog_kick);
    RUN_TEST(test_wdog_kick_guard_broken);
    RUN_TEST(test_reset_info_round_trip);
    RUN_TEST(test_reset_info_not_intact);
    RUN_TEST(test_reset_info_null);
    RUN_TEST(test_reset_info_two_levels);
    RUN_TEST(test_fatal);
    RUN_TEST(test_fatal_text_waiting);
    RUN_TEST(test_config_area);
    RUN_TEST(test_platform);
    RUN_TEST(test_tx_time_values);
    RUN_TEST(test_tx_time_properties);
    RUN_TEST(test_tx_frame_values);
    RUN_TEST(test_tx_frame_properties);
    RUN_TEST(test_tx_var);
    RUN_TEST(test_rx_time);
    RUN_TEST(test_warn_bsp_id);
    RUN_TEST(test_report);
    RUN_TEST(test_report_text_waiting);
    RUN_TEST(test_publish_barrier);
    RUN_TEST(test_indicate_no_effect);
    RUN_TEST(test_idle);
    RUN_TEST(test_idle_text_waiting);
    return UNITY_END();
}
