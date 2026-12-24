/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Generic board interface (board): the platform services the End System stack uses besides the
 * network interface netif.h: bring-up, monotonic time, schedule interrupt, RX software interrupt,
 * watchdog, kept reset information, status indication, safe idle state, fatal error, configuration
 * region and platform characterization. The storage the board gives to core/: es_storage.h.
 * Implemented in bsp/ by one binding file per board, with direct calls to the board support
 * package; selected at build time. No function pointers: the two entry points the board calls are
 * plain functions declared below and defined by core/.
 * The execution levels follow the includes (LLR-BOARD-018).
 */
#ifndef CORE_BOARD_H
#define CORE_BOARD_H

#include <stdint.h>
#include "netif.h"

/*
 * Execution levels on core 0, from highest to lowest:
 * - schedule level: the one hardware timer interrupt, armed by board_sched_arm() and made pending
 *   at once by board_sched_pend(); it runs es_sched_handler(). After board_init() neither board.h
 *   nor core/ masks it (board.h has no masking function; only the entry into the schedule level
 *   itself holds it off while the handler runs), so data shared with the schedule level is
 *   passed without locks (single writer, single reader). The board masks it only on the fatal
 *   and exit paths, which mask it first and do not return: board_fatal(), board_idle(), and the
 *   exit paths of the board's own software (failed bring-up step, unexpected exception, broken
 *   stack guard found by board_wdog_kick(), end of a bench image); and for the few instructions of
 *   its reset information access (board_reset_info_set(), board_reset_info_get()), after which
 *   the mask of the caller is restored.
 * - RX level: a software interrupt, raised by board_rx_raise(); it runs es_rx_service(). It
 *   preempts the thread level and is preempted by the schedule level.
 * - thread level: start-up and the application; preempted by both levels above.
 * A handler does not preempt itself. All calls run on core 0. board_init() is called once, at the
 * thread level, before any other board_* or netif_* call; the other functions are called only
 * after it returned.
 */

/* Status codes of board_init() and board_sched_arm(). */
/* Implements: LLR-BOARD-001 */
#define BOARD_RC_OK               ((int32_t)0)
#define BOARD_RC_NET_INIT_FAILED  ((int32_t)-1)   /* platform up, netif_init() failed */
#define BOARD_RC_SCHED_LATE       ((int32_t)-2)   /* armed value passed, not reached */

/* Status code of board_wdog_start(). */
/* Implements: LLR-BOARD-021 */
#define BOARD_RC_WDOG_BAD_TIMEOUT ((int32_t)-3)   /* time-out not supported by the board */

/*
 * Value of the board timing functions (board_tx_time_ns(), board_tx_frame_ns(), board_tx_var_ns(),
 * board_rx_time_ns()) for a link speed the End System does not support or an argument outside the
 * range of the function: about 4.3 s, above every gap of the schedule period, so a value used by
 * mistake allows nothing. T(x) and R(k) go to the configuration table check: it can only reject a
 * table, never pass one. f(x) and V are no input of that check, core/ uses them at run time: f(x)
 * keeps the next starts on the network back for that time, V leaves no lateness for a start; frames
 * are then not sent, none is started too early or too late.
 */
/* Implements: LLR-BOARD-036 */
#define BOARD_NS_NONE 0xFFFFFFFFu

/*
 * Platform characterization of the board: plain values of this board against which core/ checks
 * the configuration table and itself at start-up. The timing values that depend on the link speed
 * or on a count are not members but the board timing functions below (board_tx_time_ns(),
 * board_tx_frame_ns(), board_tx_var_ns(), board_rx_time_ns()). The link speeds the End System
 * supports are given by netif.h (netif_supported_speeds()).
 * wdog_ms: the watchdog time-out in ms core/ starts the watchdog with: the shortest time-out the
 * board supports that is 256 ms (two schedule periods) or more (SABRE Lite: 500 ms; a board with
 * 100, 200 and 400 ms gives 400), 0 when it supports none (core/ then stays in the safe idle
 * state).
 * bsp_id: the BSP ID of the BSP version the image is built with (compared with the BSP ID of the
 * configuration table for a warning only, board_warn_bsp_id()).
 * rx_ring[n]: the size in frames of the RX ring of network n (NETIF_A, NETIF_B), 0 for a network
 * not in netif_configured().
 * rx_ring_total: the sum of the elements of rx_ring.
 * rx_dma_bytes: the size in bytes of the board memory for received frames, a multiple of 64.
 * Ranges a board binding gives: wdog_ms 256 or more, or 0; rx_ring_total equal to the sum of the
 * elements of rx_ring; the other members and elements any value.
 */
/* Implements: LLR-BOARD-025, LLR-BOARD-049 */
typedef struct {
    uint32_t wdog_ms;           /* watchdog time-out in ms for board_wdog_start() (256 or more,
                                   0: none) */
    uint32_t bsp_id;            /* BSP ID of the BSP version of the image */
    uint32_t rx_ring[NETIF_COUNT]; /* RX ring size in frames per network (0: not configured) */
    uint32_t rx_ring_total;     /* sum of the elements of rx_ring */
    uint32_t rx_dma_bytes;      /* bytes of memory for received frames */
} board_platform_t;

/*
 * Board status indications (board_indicate()), priority highest first: FATAL > CONFIG_ERROR >
 * DEGRADED > RESTARTED > RUNNING (the enum values ascend with the priority). The board shows one
 * state at a time, with the code and detail of a final state (FATAL, CONFIG_ERROR). The means are
 * the board's: e.g. LEDs (steady, blinking, a code pattern), discrete output lines, an external
 * maintenance or status interface, or nothing on a board without indicators. The board binding
 * states what it uses and how it shows each state, code and detail.
 */
/* Implements: LLR-BOARD-028 */
typedef enum {
    BOARD_IND_RUNNING = 0,          /* running normally */
    BOARD_IND_RESTARTED = 1,        /* running normally after a reset during operation (an
                                       accident), until the application acknowledges it */
    BOARD_IND_DEGRADED = 2,         /* running, health counters show faults */
    BOARD_IND_CONFIG_ERROR = 3,     /* configuration error: safe idle state, no transmission */
    BOARD_IND_FATAL = 4             /* fatal error: until the reset or exit */
} board_ind_t;

/*
 * Bring the board up, in this order: time base, clocks, console, interrupt controller (all
 * interrupts masked), MMU and L1 caches (with the memory protection, below), L2 cache, network
 * interfaces (netif_init(): every configured network initialised, transmission not enabled, see
 * netif.h), schedule interrupt set up (not armed), RX interrupt set up (not raised), schedule and
 * RX levels unmasked on core 0. Network initialisation, with its bounded waits, runs before any
 * interrupt is unmasked. No entry point is called before the first board_sched_arm() or
 * board_rx_raise().
 * Memory protection: the board sets up the protection of its memory before the call returns, with
 * the scope stated by its binding (e.g. code read-only, data and stacks not executable, the
 * configuration region read-only, a no-access guard below each stack area). A board without an
 * MMU or MPU sets up none, and its binding states so. An access the protection forbids is not
 * performed and ends as an unexpected exception of the board (the steps of board_fatal(), with a
 * code of the board binding, see there). core/ needs the protection for no function of its own;
 * the protection only turns such an error into a fatal stop instead of a silent corruption.
 * A failed platform step (time base, clocks, console, interrupt controller with the set-up of
 * the schedule and RX interrupts, L2 cache) is fatal and ends as board_fatal() does, with a code
 * of the board binding: the levels are masked, BOARD_IND_FATAL is shown with that code
 * (board_indicate()), the board reset time-out is started and transmission is stopped (no
 * network is started yet), then the step is reported on the console (not when the console itself
 * failed) and the board is reset; the call does not return. A failed network initialisation is
 * not fatal: the later steps run and the networks that failed are not ready.
 * Returns BOARD_RC_OK, or BOARD_RC_NET_INIT_FAILED when netif_init() did not return NETIF_RC_OK.
 * Precondition: called once, first, at the thread level.
 */
/* Implements: LLR-BOARD-034 */
int32_t board_init(void);

/*
 * Returns the value of the free-running monotonic time counter, which counts at board_time_hz()
 * from board_init() on and wraps from 2^32 - 1 to 0. Wrap period: 2^32 / board_time_hz() seconds
 * (a board constant, stated by each board binding; e.g. 3 MHz: 1431.655765 s, about 23 min 52 s).
 * An interval is the unsigned difference of two values, modulo 2^32: valid only for intervals
 * shorter than the wrap period (a longer one is reported shorter by a multiple of it).
 * Callable at any level. Side effects: none.
 */
uint32_t board_time_now(void);

/*
 * Returns the counting rate of board_time_now() in Hz: a constant of the board, a multiple of
 * 1000 and not 0, so the counter counts an integer number of ticks per millisecond (board_time_hz()
 * / 1000, 1 to 4294967; e.g. 3 MHz: 3000 ticks per millisecond, 19.2 MHz: 19200). This is a board
 * requirement of core/: the configuration table holds its times in microseconds and core/ converts
 * them into ticks with this integer (whole milliseconds exactly, other times rounded down, at most
 * one tick early; exact on a board with an integer number of ticks per microsecond); on a board
 * whose rate is 0 or not a multiple of 1000, core/ does not run the schedule (safe idle state,
 * board_idle()).
 * Callable at any level. Side effects: none.
 */
uint32_t board_time_hz(void);

/*
 * Arm the schedule interrupt at the absolute counter value t_next (board_time_now() units): when
 * the counter next reaches t_next, es_sched_handler() is called once at the schedule level. One
 * value is armed at a time: a call replaces a value armed earlier and not yet reached. The caller
 * computes t_next from the previous scheduled time (next = prev + delay), not from the current
 * time, so that the lateness of one run does not move the later ones. Returns without waiting for
 * t_next (the late check below may take a few counter periods for a value not ahead of the counter,
 * stated by the board binding).
 * Precondition: t_next lies less than 2^31 counts ahead of the counter (largest delay
 * 2^31 - 1 counts, half the wrap period; e.g. 3 MHz: 715.8 s); a value 2^31 or more ahead is
 * taken as past.
 * After programming, the value is checked: it is late when the counter has passed it without
 * reaching it, i.e. t_next - board_time_now(), as an unsigned difference modulo 2^32, is 0 or not
 * lower than 2^31 and the schedule interrupt event for t_next has not occurred since the
 * programming. The programming ends when the value is armed in the hardware (the step is stated by
 * the board binding). A value the counter reaches after the programming and before the check is
 * not late: es_sched_handler() is called once for it (after the current level returns) and
 * BOARD_RC_OK is returned. A value the counter reaches during the programming itself (within a few
 * counter periods of the counter at the call, stated by the binding) may be reported late and then
 * causes no call; such values are excluded by the caller's timing. A late value causes no call
 * before the counter wraps round to it; it stays armed until replaced. Late is a timing
 * violation; the board only reports it, the reaction is the caller's (stack requirement).
 * Returns BOARD_RC_OK, or BOARD_RC_SCHED_LATE when the value is late.
 * Called by es_sched_handler(), or at the thread level while no value is armed (first arm).
 */
int32_t board_sched_arm(uint32_t t_next);

/*
 * Make the schedule interrupt pending at once: es_sched_handler() is called once more at the
 * schedule level after the current run of the schedule level returns, one call serving every
 * board_sched_pend() made in that run. The value armed by board_sched_arm() is not changed (the
 * next run arms the next value and replaces it). Constant time, no wait. It works while the
 * schedule interrupt is active (called from es_sched_handler()), and its effect survives the end
 * of that interrupt: the call comes after the current run, not inside it.
 * core/ calls it only after board_sched_arm() returned BOARD_RC_SCHED_LATE: from
 * es_sched_handler(), or once at the thread level at start-up (the first arm, when its entry has
 * already passed: es_sched_handler() then runs at once at the schedule level, which preempts the
 * thread level).
 */
/* Implements: LLR-BOARD-037 */
void board_sched_pend(void);

/*
 * Raise the RX software interrupt: es_rx_service() starts once at the RX level after the call,
 * one start serving every raise made before it. One register write, constant time, no wait.
 * Called only by es_sched_handler().
 */
void board_rx_raise(void);

/*
 * Start the board watchdog with a time-out of timeout_ms milliseconds: when it is not kicked
 * (board_wdog_kick()) within the time-out, the board is reset. Once started, the watchdog cannot
 * be stopped until the reset. The time-outs a board supports (range and resolution) are a board
 * constant, stated by each board binding (platform characterization; e.g. SABRE Lite: 500 to
 * 128000 ms in steps of 500 ms); for any other value nothing is started. The value wdog_ms of
 * board_platform(), when it is 256 or more, is a supported time-out (core/ starts the watchdog
 * with it). No wait.
 * Returns BOARD_RC_OK, or BOARD_RC_WDOG_BAD_TIMEOUT when timeout_ms is not supported.
 * Called once, at the thread level, before the schedule runs and only after the configuration
 * table check passed (a rejected table leads to board_idle() with the watchdog not started).
 */
int32_t board_wdog_start(uint32_t timeout_ms);

/*
 * Check the stacks of the board, then kick (service) the board watchdog. First the board checks
 * the guard at the end of each of its stack areas, which an overflow that writes through the end
 * of the area overwrites (a frame larger than the guard can skip it; the binding states the
 * scope).
 * - Every guard intact: the watchdog time-out starts again from the full value given to
 *   board_wdog_start() (no effect on the reset before board_wdog_start()) and the call returns.
 *   This path takes constant time and does not wait.
 * - A guard broken: the watchdog is not kicked and the call does not return. It ends as
 *   board_fatal() does (levels masked, BOARD_IND_FATAL shown, reset time-out started,
 *   transmission stopped, console report, reset), with a fatal code of the board binding
 *   (outside the core/ range 0x100..0x1FF) and as detail the set of broken stacks (encoding
 *   stated by the binding).
 * Contract of core/: core/ kicks it only from es_rx_service(), at the RX level, and only when the
 * last liveness stamp of the application is not older than one schedule period of 128 ms; once it
 * has not kicked for that reason it never kicks again, so the watchdog (time-out wdog_ms of 256 ms
 * or more) resets the board. A hang on any level ends in a reset: the schedule level stops raising
 * the RX level, the RX level does not kick, the application sets no stamp. The configuration table
 * has no watchdog action.
 * Called only by es_rx_service().
 */
/* Implements: LLR-BOARD-033, LLR-BOARD-050, LLR-BOARD-051 */
void board_wdog_kick(void);

/*
 * Keep reason and count across a board reset: the board keeps the values of the last
 * board_reset_info_set() call across every board reset other than a power-on reset;
 * board_reset_info_get() returns them. Each board binding states which resets erase the kept
 * values: such a reset cannot be told from a power-on reset, is one for core/ and is not counted.
 * The meaning of the two values is core/'s (accident reason and count, cleared by maintenance
 * through board_reset_info_set(0, 0)). Constant time, no wait; callable at any level, also while a
 * call of board_reset_info_set() or board_reset_info_get() runs at another level (the board keeps
 * its access from being interleaved, e.g. by masking the levels for it).
 */
/* Implements: LLR-BOARD-039 */
void board_reset_info_set(uint32_t reason, uint32_t count);

/*
 * Write through reason and count the values kept by the board (the arguments of the last
 * board_reset_info_set() call), or 0 and 0 after a power-on reset with no later
 * board_reset_info_set() call or when the board finds the kept values not intact (the board keeps
 * them with a check of its own; a corrupted value reads as a cold start). Writes nothing when
 * reason or count is NULL. Constant time, no wait; callable at any level (as
 * board_reset_info_set()).
 */
/* Implements: LLR-BOARD-039, LLR-BOARD-055 */
void board_reset_info_get(uint32_t *reason, uint32_t *count);

/*
 * Returns the start address of the configuration region, the reserved board memory into which the
 * configuration table is loaded before the image starts, and writes its size in bytes to *size.
 * core/ only reads the region and never writes it, on every board; the board binding does not write
 * it either. Where the binding protects the region (stated by the binding, e.g. a read-only
 * mapping), a write to it is not performed and ends as an unexpected exception of the board (the
 * steps of board_fatal(), with a code of the board binding); where it does not, nothing stops such
 * a write. The content is whatever was loaded or left there and is checked by core/ before use.
 * Same values on every call.
 * Returns NULL and writes nothing when size is NULL.
 * Callable at any level after board_init(). Side effects: none.
 */
/* Implements: LLR-BOARD-035 */
const uint8_t *board_config_area(uint32_t *size);

/*
 * Returns the platform characterization of the board (board_platform_t): a constant object, the
 * same on every call, not NULL.
 * Callable at any level. Side effects: none.
 */
const board_platform_t *board_platform(void);

/*
 * Board timing functions: worst-case values of the board in ns that already hold the board's own
 * margin; core/ uses them as they are. Each function depends only on its arguments, reads no
 * hardware, keeps no state and is callable at any level. s is the link speed index 0, 1 or 2 for
 * 10, 100 or 1000 Mb/s (the bit position of NETIF_SPEED_10, NETIF_SPEED_100 and NETIF_SPEED_1000 of
 * netif.h). Each returns BOARD_NS_NONE for a speed that is not in netif_supported_speeds() or an
 * argument outside its range stated below. core/ passes board_tx_time_ns() and board_rx_time_ns()
 * to the configuration table check; board_tx_frame_ns() is no input of the check, core/ uses it
 * before a start at run time.
 */

/*
 * Returns T(x) in ns: for x = 64 to 1518 the smallest time the configuration table keeps from the
 * scheduled time of a TX entry to that of the next one after a frame of x bytes (MAC header to
 * FCS), T(x) = f(x) + m (see board_tx_frame_ns()); the actual starts of the two can be closer, not
 * below f(x). For x = 0 the worst-case time of the schedule handler from the scheduled time to its
 * exit; BOARD_NS_NONE for any other x (see above).
 */
/* Implements: LLR-BOARD-036, LLR-BOARD-052, LLR-BOARD-053 */
uint32_t board_tx_time_ns(uint32_t x, uint32_t s);

/*
 * Returns f(x) in ns, for x = 64 to 1518: the time from the start reference of a frame of x bytes
 * (MAC header to FCS) until the board has surely sent and released it (netif_tx_left() no longer
 * finds it held), with or without a link; BOARD_NS_NONE for any other x, 0 included (see above).
 * Not above T(x) = f(x) + m of board_tx_time_ns(), m the board's margin for the variation of the
 * schedule handler from run to run, and not below the wire time of the frame. A value too small
 * costs the network: core/ takes a frame held f(x) after its start for a hardware fault.
 */
/* Implements: LLR-BOARD-036, LLR-BOARD-052, LLR-BOARD-053 */
uint32_t board_tx_frame_ns(uint32_t x, uint32_t s);

/*
 * Returns V in ns: the variation of the path from the start reference of a transmission to the
 * first bit on the wire (see above).
 */
/* Implements: LLR-BOARD-036, LLR-BOARD-052, LLR-BOARD-053 */
uint32_t board_tx_var_ns(uint32_t s);

/*
 * Returns R(k) in ns: the worst-case time of one run of the RX service that handles at most k
 * frames, for k = 0 to rx_ring_total of board_platform(); BOARD_NS_NONE for any other k (see
 * above).
 */
/* Implements: LLR-BOARD-036, LLR-BOARD-052, LLR-BOARD-053 */
uint32_t board_rx_time_ns(uint32_t k, uint32_t s);

/*
 * Report a BSP ID mismatch: the board reports table_id (the BSP ID of the configuration table) and
 * board_id (bsp_id of board_platform()) as a warning on its console or other maintenance output
 * (the means stated by its binding) and returns; it never waits for the console.
 * core/ calls it at the thread level at start-up, once, after a passed configuration table check
 * when the two IDs differ (acceptance of the table does not depend on them).
 */
/* Implements: LLR-BOARD-040 */
void board_warn_bsp_id(uint32_t table_id, uint32_t board_id);

/*
 * Send code and detail on the console or other maintenance output of the board (the means stated
 * by its binding) and return; it never waits for the console. core/ calls it only at
 * the thread level before the first schedule entry is armed (start report: kept reset reason and
 * accident count).
 */
/* Implements: LLR-BOARD-057 */
void board_report(int32_t code, uint32_t detail);

/*
 * Publication barrier: every memory access the caller made before the call takes effect, as seen
 * at every level of board.h, before every memory access the caller makes after it. Constant time,
 * no wait, callable at any level. core/ calls it at the thread level before the store that
 * publishes a transmit message.
 */
/* Implements: LLR-BOARD-059 */
void board_publish_barrier(void);

/*
 * Show a status indication: the board shows state, with code and detail, on the indicators it has
 * (board_ind_t: LEDs, discrete output lines, an external maintenance or status interface; stated
 * by its binding), until the next call that takes effect. code and detail are those of the final
 * state: for BOARD_IND_FATAL the fatal code and detail (board_fatal(), or a code of the board's own
 * fatal and exit paths), for BOARD_IND_CONFIG_ERROR the idle code and detail (board_idle()); for
 * the running states the caller passes 0 and 0. A board that can show a code shows these values
 * unchanged; a board that cannot shows the state only. The priority of the final states is kept
 * here: while BOARD_IND_FATAL or BOARD_IND_CONFIG_ERROR is shown, a call with a state of lower
 * priority has no effect (also not on the code and detail shown). Among the running states
 * (DEGRADED > RESTARTED > RUNNING) the caller picks the one of highest priority that holds. Before
 * the first call the board shows its reset state of the indicators. A board without indicators
 * does nothing (stated by its binding). Constant time, no wait: a time pattern (e.g. a blinking
 * code) is driven from the wait of board_idle(), not from this call.
 * Callable at any level.
 */
/* Implements: LLR-BOARD-028 */
void board_indicate(board_ind_t state, int32_t code, uint32_t detail);

/*
 * Enter the safe idle state after a rejected configuration table, without reset. Does not return.
 * In this order: the schedule and RX levels are masked, BOARD_IND_CONFIG_ERROR is shown with code
 * and detail (board_indicate()), code and detail are sent on the console in hexadecimal in the line
 * "### softes664 idle code=<code> detail=<detail>", then the board waits at the thread level for
 * ever without reset. A watchdog of the board that was already running at board_init() (left
 * running by the loader against the boot precondition, reported by board_init()) is serviced in
 * this wait, so the state stays without reset; no watchdog is started. A board whose indicators
 * show the code by a time pattern drives it from this wait, timed by board_time_now() (no
 * interrupt; e.g. an LED blinks the code 0x1GN: G pulses, a pause, N + 1 pulses, a longer pause,
 * repeated; pattern and timing stated by its binding). Code and detail as for board_fatal(), and
 * code 0 with detail 0 from es_config_init() when no rule failed but the storage of the board has a
 * NULL pointer.
 * Precondition: called at the thread level, before any netif_start() (no network transmits) and
 * before board_wdog_start() (a started watchdog cannot be stopped and would reset the board; the
 * idle wait services only a watchdog running at board_init()).
 */
/* Implements: LLR-BOARD-028 */
void board_idle(int32_t code, uint32_t detail);

/*
 * Report code and detail on the console and reset the board. Does not return. In this order: the
 * schedule and RX levels are masked (nothing more runs at those levels), BOARD_IND_FATAL is shown
 * with code and detail (board_indicate()), the board reset time-out is started (the reset comes
 * also when the console output does not complete), transmission is stopped on every configured
 * network without waiting (netif_fatal_stop(), netif.h: frames whose reading by the controller
 * began before the stop took effect may still be sent, each whole, none cut; no other is started),
 * code and detail are sent on the console in hexadecimal, the board is reset.
 * Callable at any level. The board's own fatal and exit paths (failed bring-up step, unexpected
 * exception, broken stack guard found by board_wdog_kick()) take the same steps, with their own
 * code, before their console output.
 * Fatal error codes: the range 0x100..0x1FF is reserved for core/; core/ passes only codes in it.
 * The board binding and its board support package use codes outside it, so a console report is
 * unambiguous. detail qualifies the code and is reported unchanged; core/ passes the indices of
 * the element concerned as (index1 << 16) | index2 (0 when the code names no element).
 * A rejected configuration table is not fatal: board_idle(), no reset.
 */
/* Implements: LLR-BOARD-019 */
void board_fatal(int32_t code, uint32_t detail);

/*
 * Entry points: defined by core/, called only by the board binding (no function pointers). Each
 * returns to the interrupted level and leaves it unchanged.
 *
 * Schedule handler: called at the schedule level once per value armed by board_sched_arm(), when
 * the counter reaches that value, with the interrupt event already cleared, and once per run of
 * board_sched_pend() calls (see there); it arms the next value itself (board_sched_arm()), else
 * no further call comes.
 */
void es_sched_handler(void);

/*
 * RX service: called at the RX level once per start after board_rx_raise() (see there); a raise
 * during the service starts it once more after it returned.
 */
void es_rx_service(void);

#endif /* CORE_BOARD_H */
