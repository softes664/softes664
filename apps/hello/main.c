/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Smoke test of the board interface (bench image, not airborne):
 * board_init() bring-up (time base, clocks, console, GIC, MMU, L1 and L2 caches, network init,
 * schedule FIQ and RX SGI), loader checks, clock values; then for 3 s the schedule handler re-arms
 * itself every 1 ms from its scheduled time (next = prev + hz / 1000) and raises the RX level on
 * every 10th call. Prints the schedule and RX counts, the board_time_now() delta and the largest
 * handler lateness (handler start minus scheduled time: a platform figure, not a requirement).
 * After the run, with no value armed, a thread-level arm of a value 1 ms in the past must return
 * BOARD_RC_SCHED_LATE and cause no handler call.
 * Console: text into the buffer (console.h), drained at every RX call of the run, the rest flushed
 * at the end.
 * main() returns 0 when every check passes, else the code of the first failing check
 * (HELLO_FAIL_*).
 */
#include <stdbool.h>
#include <stdint.h>
#include "board.h"
#include "clock.h"
#include "console.h"
#include "irq.h"
#include "l2c.h"

#define MS_PER_S        1000u   /* milliseconds per second */
#define SCHED_PER_S     1000u   /* schedule calls per second (re-armed every 1 ms) */
#define RX_EVERY        10u     /* the RX level is raised on every 10th schedule call */
#define RUN_S           3u      /* schedule run time */
#define STOP_WAIT_MS    2u      /* the last armed call comes within one period */
#define CALLS_TOL       1u      /* schedule and RX counts: expected value +-1 (run start and end) */
#define LATE_PAST_MS    1u      /* late case: armed value 1 ms in the past */
#define LATE_WAIT_MS    2u      /* late case: no handler call within this time */

/* Exit codes of main() (first failing check). */
#define HELLO_PASS              ((int32_t)0)
#define HELLO_FAIL_INIT         ((int32_t)1)   /* board_init() did not return BOARD_RC_OK */
#define HELLO_FAIL_BSS          ((int32_t)2)   /* .bss object not zero */
#define HELLO_FAIL_DATA         ((int32_t)3)   /* .data object without its initial value */
#define HELLO_FAIL_FIRST_ARM    ((int32_t)4)   /* first arm not BOARD_RC_OK */
#define HELLO_FAIL_LATE_ARMS    ((int32_t)5)   /* a re-arm in the handler was late */
#define HELLO_FAIL_SCHED_CALLS  ((int32_t)6)   /* schedule calls not RUN_S * SCHED_PER_S +-1 */
#define HELLO_FAIL_RX_CALLS     ((int32_t)7)   /* RX calls not schedule calls / RX_EVERY +-1 */
#define HELLO_FAIL_UNHANDLED    ((int32_t)8)   /* unhandled interrupts */
#define HELLO_FAIL_LATE_CASE    ((int32_t)9)   /* past value not late, or handler called */

/* Schedule and RX records: written by the handlers (and before the first arm), read by main().
 * One writer at a time: sched_period and sched_next are written at the thread level only before the
 * first arm (no compare armed: the schedule handler cannot run yet); afterwards sched_next is
 * written only by the handler. */
static volatile uint32_t sched_period;       /* counts per schedule period */
static volatile uint32_t sched_next;         /* scheduled time of the armed call */
static volatile uint32_t sched_count;
static volatile uint32_t sched_late;         /* BOARD_RC_SCHED_LATE results of the re-arm */
static volatile uint32_t sched_lateness_max; /* counts */
static volatile bool sched_stop;             /* set by main(): the handler no longer re-arms */
static volatile uint32_t rx_count;

/* Schedule level (FIQ): count, record the lateness, raise RX every RX_EVERY calls, re-arm from the
 * scheduled time. Short, no console output; the re-arm of a value not ahead waits a bounded
 * time (justified in the board binding, sabrelite_sched_settle()). */
void es_sched_handler(void)
{
    const uint32_t lateness = board_time_now() - sched_next;

    if (lateness > sched_lateness_max) {
        sched_lateness_max = lateness;
    }
    sched_count++;
    if ((sched_count % RX_EVERY) == 0u) {
        board_rx_raise();
    }
    if (!sched_stop) {
        sched_next += sched_period;
        if (board_sched_arm(sched_next) != BOARD_RC_OK) {
            sched_late++;
        }
    }
}

/* RX level (IRQ): count only. */
void es_rx_service(void)
{
    rx_count++;
}

static uint32_t sctlr_read(void)
{
    uint32_t v;
    __asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(v));
    return v;
}

static void print_line(const char *what, uint32_t value)
{
    console_put(what);
    console_puthex(value);
    console_put("\n");
}

/* True when value is within want +-CALLS_TOL. */
static bool near(uint32_t value, uint32_t want)
{
    return (value >= (want - CALLS_TOL)) && (value <= (want + CALLS_TOL));
}

/* Runs the schedule for RUN_S seconds and prints its records; returns HELLO_PASS or the code of
 * the first failing check. */
static int32_t schedule_run(void)
{
    const uint32_t hz = board_time_hz();
    const uint32_t ticks_per_ms = hz / MS_PER_S;
    const uint32_t t0 = board_time_now();
    uint32_t t1;
    uint32_t calls;
    uint32_t rx;
    int32_t arm_rc;
    int32_t rc = HELLO_PASS;

    sched_period = hz / SCHED_PER_S;
    sched_next = t0 + sched_period;
    arm_rc = board_sched_arm(sched_next);       /* first arm, thread level */
    t1 = board_time_now();
    while ((t1 - t0) < (RUN_S * hz)) {
        t1 = board_time_now();
    }
    calls = sched_count;
    rx = rx_count;
    sched_stop = true;
    while ((board_time_now() - t1) < (STOP_WAIT_MS * ticks_per_ms)) {
        /* the call armed last runs and does not re-arm */
    }

    print_line("first arm rc=", (uint32_t)arm_rc);
    print_line("schedule calls=", calls);
    print_line("rx calls=", rx);
    print_line("late arms=", sched_late);
    print_line("time delta=", t1 - t0);
    print_line("max lateness ticks=", sched_lateness_max);
    if (arm_rc != BOARD_RC_OK) {
        rc = HELLO_FAIL_FIRST_ARM;
    } else if (sched_late != 0u) {
        rc = HELLO_FAIL_LATE_ARMS;
    } else if (!near(calls, RUN_S * SCHED_PER_S)) {
        rc = HELLO_FAIL_SCHED_CALLS;
    } else if (!near(rx, RUN_S * (SCHED_PER_S / RX_EVERY))) {
        rc = HELLO_FAIL_RX_CALLS;
    } else {
        /* all schedule checks passed */
    }
    return rc;
}

/* Late case (LLR-BOARD-013): after the run (no value armed: the last call did not re-arm), a value
 * 1 ms in the past armed at the thread level is late and causes no handler call (the value stays
 * armed and would be reached only after the counter wraps, long after the image ends). */
static int32_t late_case(void)
{
    const uint32_t ticks_per_ms = board_time_hz() / MS_PER_S;
    const uint32_t c0 = sched_count;
    uint32_t t0;
    int32_t arm_rc;
    uint32_t calls;

    arm_rc = board_sched_arm(board_time_now() - (LATE_PAST_MS * ticks_per_ms));
    t0 = board_time_now();
    while ((board_time_now() - t0) < (LATE_WAIT_MS * ticks_per_ms)) {
        /* a wrong call would come within this time */
    }
    calls = sched_count - c0;
    print_line("past value arm rc=", (uint32_t)arm_rc);
    print_line("past value calls=", calls);
    return ((arm_rc == BOARD_RC_SCHED_LATE) && (calls == 0u)) ? HELLO_PASS
                                                               : HELLO_FAIL_LATE_CASE;
}

int main(void)
{
    static volatile uint32_t data_check = 664u;  /* in .data: must keep its initial value */
    const int32_t rc = board_init();
    const bool bss_ok = (sched_count == 0u) && (rx_count == 0u);
    int32_t result = (rc == BOARD_RC_OK) ? HELLO_PASS : HELLO_FAIL_INIT;
    int32_t sched_rc;
    int32_t late_rc;
    uint32_t unhandled;

    console_put("\nhello from softes664\n");
    print_line("board_init rc=", (uint32_t)rc);
    /* zero-initialised objects (.bss), read before the first arm */
    console_put(bss_ok ? "bss ok\n" : "bss FAIL\n");
    if ((result == HELLO_PASS) && !bss_ok) {
        result = HELLO_FAIL_BSS;
    }
    /* cppcheck-suppress knownConditionTrueFalse ; checks the loader, not the logic */
    if (data_check == 664u) {
        console_put("data ok\n");
    } else {
        console_put("data FAIL\n");
        if (result == HELLO_PASS) {
            result = HELLO_FAIL_DATA;
        }
    }

    console_put("clk arm=");
    console_puthex(clock_get()->arm);
    console_put(" ahb=");
    console_puthex(clock_get()->ahb);
    console_put(" ipg=");
    console_puthex(clock_get()->ipg);
    console_put(" uart=");
    console_puthex(clock_get()->uart);
    console_put("\n");
    print_line("sctlr=", sctlr_read());
    print_line("l2 enabled=", l2c_enabled() ? 1u : 0u);
    print_line("time hz=", board_time_hz());

    sched_rc = schedule_run();
    late_rc = late_case();
    unhandled = irq_unhandled_count();
    print_line("unhandled irqs: ", unhandled);
    if (result == HELLO_PASS) {
        result = sched_rc;
    }
    if ((result == HELLO_PASS) && (unhandled != 0u)) {
        result = HELLO_FAIL_UNHANDLED;
    }
    if (result == HELLO_PASS) {
        result = late_rc;
    }
    console_put((result == HELLO_PASS) ? "hello: PASS\n" : "hello: FAIL\n");
    irq_cpu_disable();              /* no drain during the flush */
    console_flush();
    return result;
}
