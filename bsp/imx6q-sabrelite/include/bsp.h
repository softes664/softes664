/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Board support entry points: bring-up, fatal stop step, exit with board reset, exception report,
 * idle wait.
 * Requirements: LLR-BSP-080..083, 087, 239, 241. */
#ifndef BSP_BSP_H
#define BSP_BSP_H

#include <stdbool.h>
#include <stdint.h>

/* Console fatal codes of the BSP. The board binding has its own: BOARD_SABRELITE_RC_L2_INIT 0xE2u,
 * BOARD_SABRELITE_RC_IRQ_ATTACH 0xE3u, BOARD_SABRELITE_RC_STACK_GUARD 0xE4u (board_binding.c);
 * core/ uses 0x100..0x1FF only (board.h). */
#define BSP_RC_EXCEPTION  0xEEu
#define BSP_RC_INIT       0xE1u

/*
 * Exit and fatal paths: every path that ends the image in a reset starts with the fatal stop step,
 * bsp_fatal_stop(code, detail) with the path's fatal code
 * (board.h board_indicate() shows it), before any console output: so WDOG1 runs and every network
 * is stopped before the first line, and the console output (bounded per character, uart.h) can
 * neither delay nor prevent the reset. The paths: bsp_exception() (first action), each failure
 * branch of bsp_init(), bsp_exit() (rc != 0; rc == 0 the same steps without the fatal indication),
 * and in the board binding board_fatal(), the bring-up failures of board_init() and
 * board_wdog_kick() with a broken stack guard. The safe idle
 * state (board_idle(), bsp_idle()) is not an exit path: no reset.
 */

/*
 * Board bring-up after startup: bsp_stack_guard_write() (bsp_stack.h: the guard words of the six
 * stacks, first), wdog_init(), timer_init(), clock_init(), uart_init() with the UART
 * clock of clock_get() (a fallback of 80 MHz when it is 0), irq_init(), in this order.
 * Results checked, in this order, each failure ending in bsp_fatal_stop(BSP_RC_INIT, 0), its
 * console line and bsp_exit(BSP_RC_INIT) (no return):
 * - uart_init() not UART_RC_OK: no line (the console is off; the exit line is not sent either);
 * - timer_init() TIMER_RC_RESET_TIMEOUT: "### timer init failed";
 * - clock_init() not CLOCK_RC_OK: "### clock init failed";
 * - irq_init() not IRQ_RC_OK: one line per code ("### GIC base does not match CBAR",
 *   "### GIC line count not 160", "### GIC interrupt left active", "### GIC SGI still pending").
 * The timer and clock results are checked after uart_init(), so that they can be reported.
 * Preconditions: called once, first thing in main(), IRQs and FIQs masked, asynchronous aborts
 * unmasked (startup.S), MMU and caches off.
 * Returns only when all steps succeeded.
 * Side effects: stack guard words written (bsp_stack.h); WDOG1 and WDOG2 enable recorded and WDOG1
 * power-down counter off (wdog.h); GPT, CCM (PLL3 when not running), UART2 and GIC set up; IRQs and
 * FIQs stay masked; nothing on the console when every step succeeds.
 * Call mmu_init() (mmu.h) afterwards to turn on MMU and caches.
 */
void bsp_init(void);

/*
 * Put the start-up logo into the console buffer (console.h; no wait): an empty line, then the 12
 * lines of es_logo_line() (es_logo.h) with es_version() and the board name "SABRE Lite" at the ends
 * of the last two.
 * Preconditions: called once, at the thread level, after the MMU and the caches are on and before
 * any other text of the start (board_init()). A bench image that brings the board up by hand may
 * call it with the caches still off (only slower).
 */
void bsp_logo(void);

/* Exception (module files): bsp_fatal_stop() and bsp_quiet_stop() are defined in bsp_stop.c but
 * declared here with the bsp_ prefix, without a bsp_stop.h: one public BSP interface for the
 * bring-up and every fatal and exit path. bsp_stop.c is split from bsp.c only so that the stop
 * step, which has no assembly and no register access of its own, is host-tested alone
 * (tests/bsp/test_bsp_stop.c). */

/*
 * Fatal stop step (bsp_stop.c), in this order: mask asynchronous aborts, IRQ and FIQ
 * (irq_mask_all(), a CPSR write: no schedule or RX call and no asynchronous abort after it); then
 * read the entry count (a volatile count, held at 3 from the third entry on, written before the
 * next step) and:
 * - first entry since the reset (count 0, or a value no entry writes): show BOARD_IND_FATAL with
 *   code and detail (board.h board_indicate()), start WDOG1 with 0.5 s (wdog_start(), also when it
 *   already runs: the time-out is reloaded), stop transmission on every configured network
 *   (netif.h netif_fatal_stop(), no wait; no effect before netif_init());
 * - second entry: show BOARD_IND_FATAL with code and detail only when the first entry was
 *   bsp_quiet_stop() (a fault on the normal exit path), then start WDOG1 again with 0.5 s (no
 *   network stop: the first entry did it, or an exception inside it led here);
 * - third and later entries: no hardware access at all (a fault in the WDOG1 access of the second
 *   entry cannot recur; the reset comes from the WDOG1 start of an earlier entry).
 * code and detail are those of the caller's path: the fatal code (BSP_RC_INIT, BSP_RC_EXCEPTION
 * with the exception id as detail, the rc of bsp_exit(), the code and detail of board.h
 * board_fatal(), a bring-up failure code of the board binding with 0); used only for the
 * indication.
 * Returns true on the first entry, false on a later one: the caller writes its console output and
 * ends in bsp_exit(); bsp_exception() on false writes nothing and waits for the reset (re-entry
 * guard: a fault inside a fatal or exit path, e.g. in the network stop or a console access, cannot
 * recurse on the exception stack).
 * Preconditions: none; callable at any level and in any mode, also before netif_init() and before
 * the console is set up. The count is in .bss, which startup.S clears before it installs the
 * exception vectors, so every entry after the reset finds 0 or a value written by this step.
 * Side effects: CPSR A, I, F set; the count; on the first and second entry WDOG1 runs (the board
 * resets 0.5 s later unless serviced: nothing services it on these paths); the indication once;
 * on the first entry the transmit stop.
 */
bool bsp_fatal_stop(int32_t code, uint32_t detail);

/*
 * The stop step of bsp_fatal_stop() without the fatal indication, for bsp_exit(0) (the normal
 * end): the same masking, entry count, WDOG1 start and network stop; it never calls
 * board_indicate(), so a later bsp_fatal_stop() entry (a fault on the normal exit path) shows it.
 * Returns true on the first entry. Preconditions and side effects as bsp_fatal_stop().
 */
bool bsp_quiet_stop(void);

/*
 * End the image with a board reset. rc != 0: bsp_fatal_stop(rc, 0). rc == 0 (normal end):
 * bsp_quiet_stop(), the same steps without the fatal indication. Then, when text was left in the
 * console buffer or dropped (console.h), send "### console unsent=<bytes left> dropped=<bytes
 * dropped>" (hex): the stop step masks the drain, so this text is lost; an image that wants it out
 * calls console_flush() before. Then send "### softes664 exit rc=<rc in hex>" on the console, wait
 * for transmit complete (uart_flush(), bounded) and wait for the WDOG1 reset.
 * Preconditions: none (console off: no output; the reset still comes).
 * Does not return. Side effects: as bsp_fatal_stop(); console output; the board resets.
 */
void bsp_exit(int32_t rc) __attribute__((noreturn));

/*
 * Exception report: bsp_fatal_stop(BSP_RC_EXCEPTION, id) first. On its first entry: send the
 * exception name for id (1 undef, 2 svc, 3 prefetch abort, 4 data abort, 5 unused, else "?"; IRQ
 * and FIQ have entries of their own), lr and, for aborts, the fault status and address registers
 * on the console (console off: nothing is written, uart.h), then call bsp_exit(BSP_RC_EXCEPTION).
 * On a later entry: no output, wait for the WDOG1 reset started by an earlier entry of
 * bsp_fatal_stop().
 * Preconditions: called only from the exception entries of startup.S (lr: the exception mode's
 * lr as the processor set it, not adjusted: the address of the undefined instruction, SVC or
 * aborted instruction fetch + 4, of the aborting instruction + 8 for a data abort (asynchronous:
 * of the first instruction not executed + 8); asynchronous aborts, FIQ and IRQ masked there).
 * Does not return. Side effects: as bsp_fatal_stop(); console output; board reset.
 */
void bsp_exception(uint32_t id, uint32_t lr) __attribute__((noreturn));

/*
 * Idle wait of the safe idle state (board_idle(), board.h): waits for ever without reset and
 * without console output. In the wait it services each watchdog that was enabled at wdog_init():
 * WDOG1 (wdog_running_at_init(): wdog_kick()) and WDOG2 (wdog_tz_running_at_init():
 * wdog_tz_kick()), so a watchdog the loader left running cannot reset the idle state; no other
 * hardware access, no watchdog start. Both enables are write-once and board_idle() is not called
 * after board_wdog_start() (board.h), so the state recorded at wdog_init() is the state at the
 * idle entry.
 * Preconditions: asynchronous aborts, FIQ and IRQ masked by the caller (irq_mask_all()), the
 * console line already sent.
 * Does not return. Side effects: watchdog service writes as stated.
 */
void bsp_idle(void) __attribute__((noreturn));

#endif /* BSP_BSP_H */
