/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Board binding of the i.MX6Q SABRE Lite: implements core/include/board.h with direct calls to the
 * board support package. No function pointers of its own, no run-time selection; the schedule and
 * RX handlers below are attached to the BSP interrupt dispatch (irq.h).
 * Levels: schedule interrupt = GPT output compare 1 (one compare channel only) routed as FIQ (GIC
 * group 0, priority 0x80), made pending at once by board_sched_pend() through the GIC
 * software-generated interrupt SCHED_PEND_SGI_ID (group 0, priority 0x80, FIQ handler
 * es_sched_handler() itself); RX interrupt = GIC software-generated interrupt RX_SGI_ID to core 0,
 * IRQ (group 1, priority 0xA0, below the FIQ).
 * FIQ is masked only during start-up, for the kept-word access of board_reset_info_set/get() (a
 * few instructions, the caller's mask restored) and on the fatal, exit and idle paths, which do not
 * return: board_fatal(), the bring-up failures of board_init() and board_wdog_kick() with a broken
 * stack guard (through the BSP fatal stop step bsp_fatal_stop()), board_idle() (irq_mask_all()),
 * and the BSP exit paths (bsp_exit(), exception entries of startup.S and bsp_exception()).
 * What the binding states for board.h is at its functions: memory protection at board_init(), time
 * base at board_time_now(), watchdog at board_wdog_start(), kept reset information at
 * board_reset_info_set(), status indication at board_indicate(). Platform and timing values:
 * board_timing.c; storage of core/: bsp/common/board/board_storage.c.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "board.h"
#include "board_config.h"
#include "netif.h"
#include "barrier.h"
#include "bsp.h"
#include "bsp_stack.h"
#include "console.h"
#include "irq.h"
#include "l2c.h"
#include "mmu.h"
#include "timer.h"
#include "wdog.h"

/* Software interrupts (irq.h: SGI IDs chosen by the board binding): the RX level (group 1) and the
 * schedule pend (group 0, FIQ). */
#define RX_SGI_ID           1u
#define SCHED_PEND_SGI_ID   2u

/* Console fatal codes of the bring-up failures (L2 cache left enabled by the startup flush or its
 * set-up failed; schedule, schedule pend or RX interrupt attach refused) and of a broken stack
 * guard found by board_wdog_kick(): board codes, next to the BSP codes of bsp.h (BSP_RC_INIT 0xE1u,
 * BSP_RC_EXCEPTION 0xEEu); not in board.h (outside the core/ range 0x100..0x1FF). Shown by the stop
 * step with detail 0 (bring-up) or the mask of the broken stacks (bits as bsp_stack.h
 * BSP_STACK_MASK_*). */
#define BOARD_SABRELITE_RC_L2_INIT      0xE2u
#define BOARD_SABRELITE_RC_IRQ_ATTACH   0xE3u
#define BOARD_SABRELITE_RC_STACK_GUARD  0xE4u

/* A schedule value is ahead of the counter when t_next - now (mod 2^32) is in 1 .. 2^31 - 1. */
#define SCHED_AHEAD_MAX     0x7FFFFFFFu

/* The GPT sets OF1 one counter clock after the counter equals OCR1 (i.MX6DQ RM 30.4.2.2, Figure
 * 30-5): the compare event of a value not ahead is read only once the counter has been read at
 * least SCHED_SETTLE_COUNTS past it. Bound of the further counter reads: one GPT_CNT read takes
 * about 140 ns on the board, so 256 reads last about 36 us (at least 256 IPG cycles, 3.8 us), far
 * more than 2 counts (0.67 us at 3 MHz); reached only if the counter does not run. */
#define SCHED_SETTLE_COUNTS 2u
#define SCHED_SETTLE_READS_MAX 256u

/* Check word constant of the kept reset information (board_reset_info_set()/get()). */
#define SABRELITE_KEPT_CHECK    0xA5C35A3Cu

/* Schedule FIQ handler (irq_fiq_dispatch()): clear the compare event (and disable the compare
 * interrupt, so the counter coming round to the same value after the wrap gives no second call),
 * then the schedule handler of core/. */
/* Implements: LLR-BOARD-014, LLR-BOARD-103 */
static void sabrelite_sched_fiq(void)
{
    timer_cmp_ack();
    es_sched_handler();
}

/* RX SGI handler (irq_dispatch(), IRQ mode; acknowledge and end of interrupt are the dispatch's):
 * one drain of the console buffer (no wait, at most CONSOLE_DRAIN_MAX_BYTES; its time is in R(0) of
 * board_rx_time_ns()), then the RX service of core/. Raises while the SGI is pending are merged by
 * the GIC.
 * Exception (console output in an interrupt handler): the one output of this kind; the drain never
 * waits: it writes only what the UART FIFO takes at once. */
/* Implements: LLR-BOARD-016, LLR-BOARD-103 */
static void sabrelite_rx_irq(void)
{
    console_drain();
    es_rx_service();
}

/* Boot precondition not met (board_wdog_start()): a watchdog the loader left running is reported
 * only. */
/* Implements: LLR-BOARD-110 */
static void sabrelite_report_wdog(void)
{
    if (wdog_running_at_init()) {
        console_put("\n### WDOG1 running at entry\n");
    }
    if (wdog_tz_running_at_init()) {
        console_put("\n### WDOG2 running at entry\n");    /* the TZ watchdog */
    }
}

/* A bring-up failure of board_init(): the stop step first (mask, FATAL with the code, WDOG1 0.5 s,
 * network stop; no network started: no effect), then the line, sent at once (console.h direct
 * output), then bsp_exit(), which does not return; a later stop step entry only reloads WDOG1.
 * bsp.c has the same three calls for bsp_init() (bsp_init_stop()): each component keeps its own
 * static, tagged with its own LLR; one shared function would be a new bsp.h interface. */
/* Implements: LLR-BOARD-102 */
static void sabrelite_init_stop(uint32_t code, const char *line)
{
    (void)bsp_fatal_stop((int32_t)code, 0u);
    console_direct_put(line);
    bsp_exit((int32_t)code);                /* does not return */
}

/*
 * Memory protection (board.h board_init()): set up by the mmu_init() call of board_init(), the one
 * protection step of this binding (map of mmu.h, page layout of link.ld). At PL1 (all code; no user
 * mode): code of the image read-only and executable; read-only data read-only, execute-never; data,
 * zero-initialised data and stacks read/write, execute-never; the 4 KB page directly below each of
 * the six stack areas (guard page) and every page of the image section above the image end no
 * access; the configuration region read-only, execute-never; the other write-back DDR sections,
 * among them the storage of core/ (board_storage.c), read/write, execute-never; device and DMA
 * regions execute-never; the RX DMA region of mmu.h (kept for the receive driver, not implemented
 * yet) normal non-cacheable, read/write, execute-never. A forbidden access is a data or prefetch
 * abort and ends in bsp_exception() (stop step with BSP_RC_EXCEPTION and the exception id, report,
 * reset): the fatal path of board.h. Limits: one frame of at most 4024 bytes cannot pass a guard
 * page (a chain of untouched frames is left to the stack analysis); a guard-page hit on the abort
 * stack itself takes the same path, because each exception entry reloads the stack pointer with the
 * top of its mode's stack before bsp_exception() (startup.S); the DDR outside the image section and
 * the configuration region is not faulted.
 */
/* Implements: LLR-BOARD-003, LLR-BOARD-004, LLR-BOARD-005, LLR-BOARD-016, LLR-BOARD-017,
 * LLR-BOARD-018, LLR-BOARD-101, LLR-BOARD-102, LLR-BOARD-103, LLR-BOARD-110, LLR-BOARD-111,
 * LLR-BOARD-121 */
int32_t board_init(void)
{
    int32_t net_rc;
    int32_t attach_rc;

    bsp_init();             /* watchdog records, GPT, clocks, UART, GIC; fatal on error */
    if (l2c_enabled()) {
        /* startup flush ended on its bound: stop with the MMU and caches still off, before any
         * cacheable access could hit a stale L2 line */
        sabrelite_init_stop(BOARD_SABRELITE_RC_L2_INIT, "\n### L2 cache left enabled\n");
    }
    mmu_init();             /* memory map with the protection of this binding (comment above) */
    if (l2c_init() != L2C_RC_OK) {
        sabrelite_init_stop(BOARD_SABRELITE_RC_L2_INIT, "\n### L2 cache init failed\n");
    }
    bsp_logo();             /* first text of a normal start, into the console buffer */
    sabrelite_report_wdog();
    net_rc = netif_init();  /* bounded waits, before any interrupt is unmasked */
    attach_rc = irq_fiq_attach(IRQ_ID_GPT, sabrelite_sched_fiq);  /* compare off until the first
                                                                   * arm */
    if (attach_rc == IRQ_RC_OK) {
        /* pend source, right after the FIQ source: not raised before board_sched_pend() */
        attach_rc = irq_fiq_sgi_attach(SCHED_PEND_SGI_ID, es_sched_handler);
    }
    if (attach_rc == IRQ_RC_OK) {
        attach_rc = irq_attach(RX_SGI_ID, sabrelite_rx_irq);    /* not pending: drained by
                                                                 * irq_init(), not raised before
                                                                 * board_rx_raise() */
    }
    if (attach_rc != IRQ_RC_OK) {   /* not with these constant arguments: a safety net */
        sabrelite_init_stop(BOARD_SABRELITE_RC_IRQ_ATTACH, "\n### interrupt attach failed\n");
    }
    irq_fiq_enable();
    irq_cpu_enable();
    return (net_rc == NETIF_RC_OK) ? BOARD_RC_OK : BOARD_RC_NET_INIT_FAILED;
}

/*
 * Time base: 32-bit GPT counter at TIMER_HZ (3 MHz): wrap period 2^32 / 3 MHz = 1431.655765 s
 * (about 23 min 52 s), largest schedule delay 2^31 - 1 counts (715.827882 s).
 */
/* Implements: LLR-BOARD-007, LLR-BOARD-020, LLR-BOARD-101, LLR-BOARD-104 */
uint32_t board_time_now(void)
{
    return timer_ticks();
}

/* Implements: LLR-BOARD-008, LLR-BOARD-101, LLR-BOARD-104 */
uint32_t board_time_hz(void)
{
    return TIMER_HZ;
}

/* For a value not ahead of the counter (now = the counter read after the arming): reads the
 * counter until it is SCHED_SETTLE_COUNTS or more past t_next (modulo 2^32), at most
 * SCHED_SETTLE_READS_MAX reads; no read when it already is. An event latched one counter clock
 * after the counter reached t_next is then visible in OF1.
 * Exception (wait in an interrupt handler): bounded busy wait at the schedule level (FIQ, called
 * through board_sched_arm() by es_sched_handler()), needed for the OF1 latch delay (i.MX6DQ RM
 * 30.4.2.2, Figure 30-5); only for a value not ahead (late or near, not expected in normal
 * operation); while the counter runs at most 2 counts plus one counter read (0.81 us calculated,
 * about 0.88 us measured, bound 1.4 us), at most SCHED_SETTLE_READS_MAX counter reads if it does
 * not (34.9 to 36.4 us measured, bound 55 us); part of the schedule handler worst-case time. */
/* Implements: LLR-BOARD-013, LLR-BOARD-103, LLR-BOARD-118 */
static void sabrelite_sched_settle(uint32_t t_next, uint32_t now)
{
    uint32_t past = now - t_next;           /* 0 .. 2^31: the value is not ahead */
    uint32_t n = 0u;

    while ((past < SCHED_SETTLE_COUNTS) && (n < SCHED_SETTLE_READS_MAX)) {
        past = timer_ticks() - t_next;
        n++;
    }
}

/*
 * The counter is read after the programming and the compare event after the counter: a value the
 * counter reaches between the programming and the counter read is seen as reached (not late; its
 * FIQ is pending and comes once, or has already run). The event is read only for a value not ahead
 * of the counter, once the counter is 2 counts past it (OF1 latch delay), with the acknowledge
 * count of this arm: a schedule FIQ taken in between, whose handler arms the next value (nested
 * call of this function), still counts as reached. Called at the schedule level (FIQ): the wait of
 * a value not ahead is bounded and justified at sabrelite_sched_settle().
 */
/* Implements: LLR-BOARD-012, LLR-BOARD-013, LLR-BOARD-103, LLR-BOARD-104, LLR-BOARD-118 */
int32_t board_sched_arm(uint32_t t_next)
{
    uint32_t acks;
    uint32_t now;
    uint32_t ahead;
    int32_t rc = BOARD_RC_OK;

    acks = timer_cmp_arm(t_next);
    now = timer_ticks();
    ahead = t_next - now;                   /* modulo 2^32 */
    if ((ahead == 0u) || (ahead > SCHED_AHEAD_MAX)) {
        sabrelite_sched_settle(t_next, now);
        if (!timer_cmp_reached(acks)) {
            rc = BOARD_RC_SCHED_LATE;
        }
    }
    return rc;
}

/* The pend source is SGI 2 as group 0 (FIQ), at the priority of the GPT compare, attached by
 * board_init() with es_sched_handler() itself as its FIQ handler: taken at the schedule level after
 * the end of interrupt of the current run; raises within one run merge in the GIC. No GPT access
 * and no timer_cmp_ack(): the armed compare stays (the next run replaces it). One register write,
 * constant time. */
/* Implements: LLR-BOARD-044, LLR-BOARD-120 */
void board_sched_pend(void)
{
    irq_sgi_raise_fiq(SCHED_PEND_SGI_ID);
}

/* Implements: LLR-BOARD-015, LLR-BOARD-103 */
void board_rx_raise(void)
{
    irq_sgi_raise(RX_SGI_ID);
}

/*
 * Watchdog: WDOG1, time-outs 500 to 128000 ms in steps of 500 ms (wdog.h). Boot precondition: the
 * loader leaves WDOG1 and WDOG2 (TZ watchdog, not used by the binding) disabled (WCR WDE clear;
 * U-Boot of this board leaves WDOG1 so), so nothing resets the board before core/ starts the
 * watchdog and the safe idle state (board_idle()) stays without reset. WDE cannot be cleared once
 * set: board_init() reports each watchdog enabled at entry on the console and goes on; the safe
 * idle state services it (bsp_idle()), no other reaction.
 */
/* Implements: LLR-BOARD-022, LLR-BOARD-105 */
int32_t board_wdog_start(uint32_t timeout_ms)
{
    return (wdog_start(timeout_ms) == WDOG_RC_OK) ? BOARD_RC_OK : BOARD_RC_WDOG_BAD_TIMEOUT;
}

/* The guard words of the six stacks first (bsp_stack_guard_check(): twelve reads, constant time).
 * All intact: one WDOG1 service. A guard broken: no service; the path of the bring-up failures of
 * board_init(): the stop step first (levels masked, FATAL with 0xE4 and the mask, WDOG1 0.5 s,
 * network stop), then the line with the mask and bsp_exit(), which does not return (the reset comes
 * from the stop step's 0.5 s). Called at the RX level (es_rx_service()); the fatal path is callable
 * at any level, like board_fatal(). */
/* Implements: LLR-BOARD-023, LLR-BOARD-119 */
void board_wdog_kick(void)
{
    const uint32_t broken = bsp_stack_guard_check();

    if (broken == 0u) {
        wdog_kick();
    } else {
        (void)bsp_fatal_stop((int32_t)BOARD_SABRELITE_RC_STACK_GUARD, broken);
        console_direct_put("\n### stack guard broken mask=");
        console_direct_puthex(broken);
        console_direct_put("\n");
        bsp_exit(BOARD_SABRELITE_RC_STACK_GUARD);   /* does not return */
    }
}

/* Kept reset information (board_reset_info_set/get()): reason and count in the kept words 0 and 1
 * of wdog.h (SRC_GPR4, SRC_GPR6), the check word reason ^ count ^ SABRELITE_KEPT_CHECK in word 2
 * (SRC_GPR8), written last. Resets that erase them on this board: every source of the POR_B reset
 * of the SRC (RM 60.6.1.2.3), i.e. a power cycle or loss of the 3.3 V supply, the reset button SW4
 * and the reset pin of the JTAG connector; such a reset cannot be told from a power-on reset and is
 * not counted. Every other reset keeps them (RM 60.7.10 to 60.7.14): WDOG1 time-out (the reset of
 * board_fatal() and of the BSP exit paths; seen on the board, also across U-Boot), the software and
 * JTAG system resets of the SRC. A power-on reset clears all three to 0, whose check word
 * (SABRELITE_KEPT_CHECK) is not 0, so the get gives 0, 0. After a reset between the writes over an
 * intact old pair the get returns the complete old pair, the complete new pair or 0, 0, never a
 * mix: after the first write the old check word matches only when the new reason equals the old
 * one, after the second only when reason ^ count is that of the old pair, and then the new pair is
 * complete. Over the zero words of a power-on reset it returns the new pair or 0, 0, unless the
 * reason is SABRELITE_KEPT_CHECK (no reason of core/). IRQ and FIQ are masked for the three writes
 * and the three reads (irq_mask_save(), irq_mask_restore(): the mask of the caller restored): safe
 * at any level, constant time. */
/* Implements: LLR-BOARD-047, LLR-BOARD-056, LLR-BOARD-122 */
void board_reset_info_set(uint32_t reason, uint32_t count)
{
    const uint32_t saved = irq_mask_save();

    wdog_kept_write(reason, count, reason ^ count ^ SABRELITE_KEPT_CHECK);
    irq_mask_restore(saved);
}

/* Implements: LLR-BOARD-047, LLR-BOARD-056, LLR-BOARD-122 */
void board_reset_info_get(uint32_t *reason, uint32_t *count)
{
    if ((reason != NULL) && (count != NULL)) {
        const uint32_t saved = irq_mask_save();
        const uint32_t w0 = wdog_kept_read(0u);
        const uint32_t w1 = wdog_kept_read(1u);
        const uint32_t w2 = wdog_kept_read(2u);
        bool intact;

        irq_mask_restore(saved);
        intact = (w2 == (w0 ^ w1 ^ SABRELITE_KEPT_CHECK));
        *reason = intact ? w0 : 0u;
        *count = intact ? w1 : 0u;
    }
}

/*
 * The first four steps of board.h are the BSP fatal stop step (bsp_fatal_stop(), the same step
 * every exit path of the BSP takes first): asynchronous aborts, IRQ and FIQ masked (no schedule or
 * RX call after it, so core/ requests no further transmission), FATAL shown with code and detail
 * (no effect on this board), WDOG1 started with 0.5 s, transmit stop of every network (the DMA
 * would otherwise keep sending frames already queued: no frame is started after it, a frame on the
 * wire is completed; no wait). Then the console report of code and detail, sent at once
 * (console_report() direct, bounded per character, uart.h) and bsp_exit(): its stop step entry only
 * reloads the 0.5 s and it reports the code again in its exit line. The result of the stop step is
 * not needed: a later entry (an exit path already running) still sends the line.
 */
/* Implements: LLR-BOARD-011, LLR-BOARD-101 */
void board_fatal(int32_t code, uint32_t detail)
{
    (void)bsp_fatal_stop(code, detail);
    console_report(CONSOLE_DEST_DIRECT, "\n### fatal code=", code, detail);
    bsp_exit(code);                         /* does not return */
}

/* The configuration region of mmu.h: the object mmu_cfg_region that link.ld places at the start of
 * its CFG region (checked equal to MMU_CFG_BASE by the link), MMU_CFG_SIZE bytes, mapped read-only
 * by mmu_init() (a write is a data abort, permission fault; the binding only returns the
 * address). */
/* Implements: LLR-BOARD-026, LLR-BOARD-106 */
const uint8_t *board_config_area(uint32_t *size)
{
    const uint8_t *area = NULL;

    if (size != NULL) {
        *size = MMU_CFG_SIZE;
        area = mmu_cfg_region;
    }
    return area;
}

/* BSP ID warning through the console buffer (console.h: no wait), in the form of the idle line; no
 * other state changed. */
/* Implements: LLR-BOARD-048, LLR-BOARD-116 */
void board_warn_bsp_id(uint32_t table_id, uint32_t board_id)
{
    console_put("\n### softes664 warning bsp_id table=");
    console_puthex(table_id);
    console_put(" board=");
    console_puthex(board_id);
    console_put("\n");
}

/* Start report through the console buffer (console.h: no wait), in the form of the warning line;
 * the code as its 32-bit pattern; five texts of the buffer, so a drain may send a piece before the
 * next. No other state changed. */
/* Implements: LLR-BOARD-058, LLR-BOARD-123 */
void board_report(int32_t code, uint32_t detail)
{
    console_report(CONSOLE_DEST_BUFFER, "\n### softes664 report code=", code, detail);
}

/* Publication barrier: one DMB (barrier.c, out of line), which orders every access before it before
 * every access after it for every observer on this one-core board; the call into another
 * translation unit is also the compiler barrier. Constant time, any level. */
/* Implements: LLR-BOARD-060, LLR-BOARD-124 */
void board_publish_barrier(void)
{
    barrier_dmb();
}

/*
 * The SABRE Lite has no status indicator the software can drive: one LED, D1, the 5 V power
 * indicator (SABRE Lite user manual, element14, v1.2, section 3.3.18, Table 3-19); the LEDs of the
 * RJ45 jack are driven by the KSZ9021RN PHY (function set by its LED_MODE strap, no register); the
 * hardware manual (rev 1.1) lists no user LED; no discrete output or maintenance interface is used.
 * So no state, code or detail is shown or kept, and the priority of the final states (board.h)
 * holds trivially. The console lines of board_idle(), board_fatal() and the BSP exit paths, with
 * code and detail, are the indication on this board.
 */
/* Implements: LLR-BOARD-029, LLR-BOARD-108 */
void board_indicate(board_ind_t state, int32_t code, uint32_t detail)
{
    (void)state;                            /* no indicator: no effect */
    (void)code;
    (void)detail;
}

/* Safe idle state after a rejected configuration table: asynchronous aborts, IRQ and FIQ masked
 * first (no schedule or RX call and no asynchronous abort after it), indication with code and
 * detail (no effect on this board), the text still in the console buffer (logo, reports) and the
 * idle line sent polled, then the BSP wait without end. A watchdog left running by the loader
 * (WDOG1, WDOG2 enabled at wdog_init()) is serviced before the text, then by that wait.
 * No watchdog start and no netif call (precondition of board.h: no network started, watchdog not
 * started), so nothing resets the board and nothing transmits. No time pattern: no indicator. */
/* Implements: LLR-BOARD-030, LLR-BOARD-109 */
void board_idle(int32_t code, uint32_t detail)
{
    irq_mask_all();
    board_indicate(BOARD_IND_CONFIG_ERROR, code, detail);
    if (wdog_running_at_init()) {
        wdog_kick();
    }
    if (wdog_tz_running_at_init()) {
        wdog_tz_kick();
    }
    console_flush();                        /* no drain runs any more, nothing waits for the ES */
    console_report(CONSOLE_DEST_DIRECT, "\n### softes664 idle code=", code, detail);
    bsp_idle();                             /* does not return */
}
