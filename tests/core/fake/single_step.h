/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Single-stepping of the code under test (host, Linux x86-64 only): runs a hook once, as an
 * interrupt of a higher level, right after a chosen machine instruction of unmodified code. The
 * trap flag of the processor raises SIGTRAP after each instruction; the hook runs in the signal
 * handler, where the code it calls is not stepped. The hook must return (no Unity assertion in it:
 * a failed one would leave the handler by longjmp()).
 */
#ifndef TESTS_CORE_SINGLE_STEP_H
#define TESTS_CORE_SINGLE_STEP_H

#include <stdbool.h>
#include <stdint.h>

/* Step from here on; hook runs after instruction number point (from 1), then the stepping ends. */
void single_step_begin(uint32_t point, void (*hook)(void));

/* End the stepping; true when the hook has run, false when fewer instructions were executed. */
bool single_step_end(void);

#endif /* TESTS_CORE_SINGLE_STEP_H */
