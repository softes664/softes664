/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Board support bring-up and exit paths of the SABRE Lite (bsp.h): bsp_init() (stack guards, clock,
 * timer, console, interrupts, watchdog state), the start-up logo bsp_logo(), bsp_exit(),
 * bsp_exception() and bsp_idle(). Module bsp; the stop step is in bsp_stop.c. Details: bsp.h.
 */
#include <stdbool.h>
#include <stdint.h>
#include "bsp.h"
#include "bsp_stack.h"
#include "clock.h"
#include "console.h"
#include "es_logo.h"
#include "es_version.h"
#include "irq.h"
#include "timer.h"
#include "uart.h"
#include "wdog.h"

/* Exit and fatal paths: every path that ends the image in a reset takes the fatal stop step first
 * (bsp_stop.c: bsp_fatal_stop(), or bsp_quiet_stop(), the same steps without the indication, for
 * bsp_exit(0)): asynchronous aborts, IRQ and FIQ masked, the fatal indication with the path's code
 * (board.h board_indicate(); no effect on the SABRE Lite), WDOG1 started with 0.5 s (wdog_start():
 * no software reset, no external WDOG_B; a direct SRS/WDOG_B reset left this board hung) and the
 * transmit stop of every network (netif_fatal_stop(), no effect before netif_init()), all before
 * the first console line. The lines go out by the direct output of the console (console.h: the text
 * forms of the buffer, sent at once), which is bounded per character and writes nothing while the
 * console is off (uart.h), so it can neither delay nor prevent the reset. */

#define UART_FALLBACK_HZ 80000000u  /* try to report a clock error anyway */

/* Start-up logo of the product (es_logo.h) with the version and the board name at the line ends,
 * after an empty line so that it never shares the line of the loader's go message: the first text
 * of a normal start, through the console buffer (no wait). The board name is board data of the one
 * BSP of this board. */
/* Implements: LLR-BSP-239 */
void bsp_logo(void)
{
    static const char board_name[] = "SABRE Lite";
    uint32_t i;

    console_put("\n");
    for (i = 0u; i < ES_LOGO_LINES; i++) {
        console_put(es_logo_line(i));
        if (i == ES_LOGO_LINE_VERSION) {
            console_put(es_version());
        } else if (i == ES_LOGO_LINE_BOARD) {
            console_put(board_name);
        } else {
            /* no field on this line */
        }
        console_put("\n");
    }
}

/* A failure of bsp_init() once the console is up: stop step (indication BSP_RC_INIT, WDOG1, network
 * stop) before its line, which is sent by the direct output, then the exit. board_binding.c has the
 * same three calls for board_init() (sabrelite_init_stop()): each component keeps its own static,
 * tagged with its own LLR; one shared function would be a new bsp.h interface. */
/* Implements: LLR-BSP-081 */
static void bsp_init_stop(const char *line)
{
    (void)bsp_fatal_stop((int32_t)BSP_RC_INIT, 0u);
    console_direct_put(line);
    bsp_exit(BSP_RC_INIT);                  /* does not return */
}

/* Each failure: stop step before its line (bsp_init_stop()); console off: no line. */
/* Implements: LLR-BSP-080, LLR-BSP-081 */
void bsp_init(void)
{
    int32_t timer_rc;
    int32_t clk_rc;
    int32_t uart_rc;
    int32_t irq_rc;
    uint32_t uart_hz;

    bsp_stack_guard_write();        /* first: only the start-up SVC stack used so far */
    wdog_init();                    /* watchdog records, WDOG_B power-down counter off */
    timer_rc = timer_init();        /* 24 MHz OSC: no PLL needed */
    clk_rc = clock_init();
    uart_hz = clock_get()->uart;
    uart_rc = uart_init((uart_hz != 0u) ? uart_hz : UART_FALLBACK_HZ);
    if (uart_rc != UART_RC_OK) {    /* console off: no line, bsp_exit() writes nothing either */
        (void)bsp_fatal_stop((int32_t)BSP_RC_INIT, 0u);
        bsp_exit(BSP_RC_INIT);
    }
    if (timer_rc != TIMER_RC_OK) {  /* reported once the console is up */
        bsp_init_stop("\n### timer init failed\n");
    }
    if (clk_rc != CLOCK_RC_OK) {
        bsp_init_stop("\n### clock init failed\n");
    }
    irq_rc = irq_init();
    if (irq_rc == IRQ_RC_BAD_BASE) {
        bsp_init_stop("\n### GIC base does not match CBAR\n");
    } else if (irq_rc == IRQ_RC_BAD_LINES) {
        bsp_init_stop("\n### GIC line count not 160\n");    /* IRQ_COUNT */
    } else if (irq_rc == IRQ_RC_ACTIVE) {
        bsp_init_stop("\n### GIC interrupt left active\n");
    } else if (irq_rc != IRQ_RC_OK) {
        bsp_init_stop("\n### GIC SGI still pending\n");
    } else {
        /* GIC up */
    }
}

/* The text of the console buffer that the exit loses: the stop step has masked the drain. A line of
 * its own, so that the exit line keeps the form by which a test script finds the end of a run. */
/* Implements: LLR-BSP-241 */
static void bsp_exit_unsent(void)
{
    const uint32_t unsent = console_pending();
    const uint32_t dropped = console_dropped();

    if ((unsent != 0u) || (dropped != 0u)) {
        console_direct_put("\n### console unsent=");
        console_direct_puthex(unsent);
        console_direct_put(" dropped=");
        console_direct_puthex(dropped);
        console_direct_put("\n");
    }
}

/* The stop step first (rc != 0: with the fatal indication; rc == 0, the normal end of a bench
 * image: without), so WDOG1 runs and every network is stopped before the exit line; after
 * board_fatal() or an exception report the step has already run and its later entry only reloads
 * the 0.5 s (or makes no hardware access), and the exit line is still sent: a test script ends a
 * run on it. The output is bounded (direct output, uart.h: 200 us per character, flush 6000 us). */
/* Implements: LLR-BSP-082, LLR-BSP-241 */
void bsp_exit(int32_t rc)
{
    if (rc != 0) {
        (void)bsp_fatal_stop(rc, 0u);
    } else {
        (void)bsp_quiet_stop();
    }
    bsp_exit_unsent();
    console_direct_put("\n### softes664 exit rc=");
    console_direct_puthex((uint32_t)rc);
    console_direct_put("\n");
    uart_flush();
    for (;;) {
        /* wait for the WDOG1 reset started by the stop step */
    }
}

/* Safe idle state (board_idle()): final halt loop without reset; asynchronous aborts, FIQ and IRQ
 * were masked by the caller. A watchdog enabled at wdog_init() (left running by the loader, against
 * the boot precondition of board_wdog_start()) is serviced in every pass, so it cannot reset the
 * idle state; both enables are write-once and the idle state is entered only before any watchdog
 * start (board.h), so the record of wdog_init() holds. No other hardware access, no watchdog
 * start. */
/* Implements: LLR-BSP-087 */
void bsp_idle(void)
{
    for (;;) {
        if (wdog_running_at_init()) {
            wdog_kick();
        }
        if (wdog_tz_running_at_init()) {
            wdog_tz_kick();
        }
    }
}

/* Data Fault Status Register. */
/* Implements: LLR-BSP-083 */
static uint32_t cp15_dfsr(void)
{
    uint32_t v;
    __asm__ volatile("mrc p15, 0, %0, c5, c0, 0" : "=r"(v));
    return v;
}

/* Data Fault Address Register. */
/* Implements: LLR-BSP-083 */
static uint32_t cp15_dfar(void)
{
    uint32_t v;
    __asm__ volatile("mrc p15, 0, %0, c6, c0, 0" : "=r"(v));
    return v;
}

/* Instruction Fault Status Register. */
/* Implements: LLR-BSP-083 */
static uint32_t cp15_ifsr(void)
{
    uint32_t v;
    __asm__ volatile("mrc p15, 0, %0, c5, c0, 1" : "=r"(v));
    return v;
}

/* Instruction Fault Address Register. */
/* Implements: LLR-BSP-083 */
static uint32_t cp15_ifar(void)
{
    uint32_t v;
    __asm__ volatile("mrc p15, 0, %0, c6, c0, 2" : "=r"(v));
    return v;
}

#define EXC_PABT  3u
#define EXC_DABT  4u

/* The stop step first (re-entry guard): on its first entry the report follows
 * (console off: nothing written, uart.h); on a later entry (an exception inside a fatal or exit
 * path, e.g. a faulting console or network access) nothing is written and the wait for the WDOG1
 * reset started by an earlier entry follows, so the exception cannot recurse on the stack of its
 * mode. */
/* Implements: LLR-BSP-083 */
void bsp_exception(uint32_t id, uint32_t lr)
{
    static const char *const exc_names[] = {
        "?", "undef", "svc", "prefetch abort", "data abort", "unused"
    };

    if (!bsp_fatal_stop((int32_t)BSP_RC_EXCEPTION, id)) {
        for (;;) {
            /* later entry: no output, wait for the reset */
        }
    }
    /* name looked up only after the stop step: no table read before the guard */
    console_direct_put("\n### exception: ");
    console_direct_put((id < (sizeof(exc_names) / sizeof(exc_names[0]))) ? exc_names[id] : "?");
    console_direct_put(", lr=");
    console_direct_puthex(lr);
    if (id == EXC_DABT) {
        console_direct_put(", dfsr=");
        console_direct_puthex(cp15_dfsr());
        console_direct_put(", dfar=");
        console_direct_puthex(cp15_dfar());
    } else if (id == EXC_PABT) {
        console_direct_put(", ifsr=");
        console_direct_puthex(cp15_ifsr());
        console_direct_put(", ifar=");
        console_direct_puthex(cp15_ifar());
    } else {
        /* no fault status for other exceptions */
    }
    console_direct_put("\n");
    bsp_exit(BSP_RC_EXCEPTION);
}
