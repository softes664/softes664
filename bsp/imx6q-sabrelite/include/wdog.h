/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * WDOG1 watchdog and the kept words across a reset (i.MX 6Dual/6Quad Reference Manual, WDOG and
 * SRC chapters). Time-out 0.5-128 s in 0.5 s steps (WDOG_TIMEOUT_MIN_MS..WDOG_TIMEOUT_MAX_MS,
 * WDOG_TIMEOUT_STEP_MS); once started, WDOG1 cannot be stopped until the reset.
 * Requirements: LLR-BSP-160, 162..166, 226, 227.
 */
#ifndef BSP_WDOG_H
#define BSP_WDOG_H

#include <stdbool.h>
#include <stdint.h>
#include "wdog_calc.h"

/* Status codes of wdog_start(). */
#define WDOG_RC_OK              ((int32_t)0)
#define WDOG_RC_BAD_TIMEOUT     ((int32_t)-1)   /* time-out not in range or not a 0.5 s step */

/*
 * Record whether WDOG1 and WDOG2 (TZ watchdog) are enabled at entry (WCR WDE set by the loader: the
 * boot precondition of the SABRE Lite binding is both disabled; WDE cannot be cleared; both WCR are
 * read before any watchdog write; WDOG2 is otherwise accessed only by wdog_tz_kick()), and disable
 * the WDOG1 power-down counter (WMCR PDE cleared: WDOG_B is not driven 16 s after reset).
 * Preconditions: called once, first in bsp_init(). Side effects: WDOG1_WMCR, the records.
 */
void wdog_init(void);

/*
 * Returns true when WDOG1 was enabled (WCR WDE set) when wdog_init() ran, false otherwise (also
 * before it). Preconditions: none. Side effects: none.
 */
bool wdog_running_at_init(void);

/*
 * Returns true when WDOG2 (TZ watchdog) was enabled (WCR WDE set) when wdog_init() ran, false
 * otherwise (also before it). A WDOG2 time-out raises a security violation in the SNVS, which can
 * reset the chip (i.MX 6Dual/6Quad RM, Figure 70-2). Preconditions: none. Side effects: none.
 */
bool wdog_tz_running_at_init(void);

/*
 * Start WDOG1 with a time-out of timeout_ms (WCR: WT, WDE, SRS and WDA set; WDT clear: the
 * time-out resets the board through the SRC, WDOG_B is not driven), then service it once, so the
 * time-out applies also when WDOG1 already runs. Cannot be stopped afterwards.
 * Preconditions: none. Returns WDOG_RC_OK, or WDOG_RC_BAD_TIMEOUT (no register access) when
 * timeout_ms is not a multiple of 500 from 500 to 128000.
 * Side effects: WDOG1 runs; the board resets when it is not serviced within the time-out.
 */
int32_t wdog_start(uint32_t timeout_ms);

/*
 * Service WDOG1 (0x5555 then 0xAAAA to WDOG_WSR): its counter restarts from the time-out.
 * Preconditions: none (no effect on the reset while WDOG1 is not started).
 * Side effects: two register writes.
 */
void wdog_kick(void);

/*
 * Service WDOG2 (TZ watchdog: 0x5555 then 0xAAAA to WDOG2_WSR): its counter restarts from the
 * time-out the loader set. Used only by the safe idle state (bsp_idle()) when WDOG2 was enabled at
 * wdog_init() (wdog_tz_running_at_init()), so that a WDOG2 left running by the loader does not
 * reset the chip in the idle state. No other WDOG2 write.
 * Preconditions: none (no effect on the reset while WDOG2 is not enabled).
 * Side effects: two register writes.
 */
void wdog_tz_kick(void);

/*
 * Write the three kept words: w0 to SRC_GPR4, w1 to SRC_GPR6 and w2 to SRC_GPR8, in this order, one
 * 32-bit write each. The SRC keeps these registers across every system reset (a WDOG1 time-out
 * included); a power-on reset clears them to 0 (i.MX 6Dual/6Quad RM 60.6.1.2.3, 60.7.10, 60.7.12,
 * 60.7.14). The ROM code uses them only as entry arguments of cores 1 to 3, which the image never
 * starts. Storage of the kept reset information of the board binding (board_reset_info_set());
 * the last word is its check word (what a reset between the writes leaves: board_binding.c).
 * Preconditions: none. Constant time, no wait. Side effects: SRC_GPR4, SRC_GPR6, SRC_GPR8.
 */
void wdog_kept_write(uint32_t w0, uint32_t w1, uint32_t w2);

/*
 * Returns the kept word i: SRC_GPR4 for i = 0, SRC_GPR6 for i = 1, SRC_GPR8 for i = 2 (one 32-bit
 * read), and 0 without register access for every other i.
 * Preconditions: none. Constant time, no wait. Side effects: none.
 */
uint32_t wdog_kept_read(uint32_t i);

#endif /* BSP_WDOG_H */
