/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Single-stepping of the code under test by the x86-64 trap flag and SIGTRAP (single_step.h). */
#define _GNU_SOURCE                      /* REG_EFL of <ucontext.h> */
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>
#include "single_step.h"

#if !defined(__linux__) || !defined(__x86_64__)
#error "single_step needs a Linux x86-64 host"
#endif

#define EFLAGS_TF  0x100

static void (*step_hook)(void);
static volatile uint32_t step_left;      /* instructions up to the hook; 0: not stepping */

/* First the int3 of single_step_begin(), then one trap per instruction. The trap flag is changed
 * in the saved flags, so it acts on the interrupted code only. */
static void on_trap(int sig, siginfo_t *info, void *context)
{
    ucontext_t *uc = context;
    greg_t *flags = &uc->uc_mcontext.gregs[REG_EFL];

    (void)sig;
    (void)info;
    if (((*flags & EFLAGS_TF) != 0) && (step_left != 0u)) {
        step_left--;
        if (step_left == 0u) {
            step_hook();
        }
    }
    if (step_left != 0u) {
        *flags |= EFLAGS_TF;
    } else {
        *flags &= ~(greg_t)EFLAGS_TF;
    }
}

void single_step_begin(uint32_t point, void (*hook)(void))
{
    struct sigaction sa;

    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_trap;
    sa.sa_flags = SA_SIGINFO;
    if (sigaction(SIGTRAP, &sa, NULL) != 0) {
        abort();
    }
    step_hook = hook;
    step_left = point;
    __asm__ volatile ("int3" : : : "memory");
}

bool single_step_end(void)
{
    const bool done = (step_left == 0u);

    step_left = 0u;                      /* the next trap clears the trap flag */
    return done;
}
