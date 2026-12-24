/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Fake register file of the BSP host tests (see regs.h in this directory): register model and
 * access log. Host test code, not airborne.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include "regs.h"

#define FAKE_REG_MAX    256u

typedef struct {
    uint32_t addr;
    uint32_t value;
    uint32_t forced_value;
    bool used;
    bool forced;
} fake_reg_t;

static fake_reg_t regs[FAKE_REG_MAX];
static fake_ev_t log_buf[FAKE_LOG_MAX];
static uint32_t log_n;
static bool log_lost;               /* an entry was dropped since the last clear */
static const uint32_t *log_watch;   /* fake_log_watch() */

typedef struct {
    uint32_t left;              /* accesses until the change; 0: none */
    uint32_t addr;
    uint32_t value;
} fake_later_t;

static fake_later_t later[FAKE_LATER_MAX];

/* Slot of addr; a new slot when create is true (more than FAKE_REG_MAX registers: abort). */
static fake_reg_t *slot(uint32_t addr, bool create)
{
    uint32_t i;
    fake_reg_t *found = NULL;

    for (i = 0u; (i < FAKE_REG_MAX) && (found == NULL); i++) {
        if (regs[i].used && (regs[i].addr == addr)) {
            found = &regs[i];
        }
    }
    for (i = 0u; (i < FAKE_REG_MAX) && (found == NULL) && create; i++) {
        if (!regs[i].used) {
            regs[i].used = true;
            regs[i].addr = addr;
            regs[i].value = 0u;
            regs[i].forced = false;
            found = &regs[i];
        }
    }
    if ((found == NULL) && create) {
        abort();
    }
    return found;
}

void fake_regs_reset(void)
{
    uint32_t i;

    for (i = 0u; i < FAKE_REG_MAX; i++) {
        regs[i].used = false;
        regs[i].forced = false;
    }
    for (i = 0u; i < FAKE_LATER_MAX; i++) {
        later[i].left = 0u;
    }
    fake_log_clear();
    log_watch = NULL;
}

void fake_log_watch(const uint32_t *word)
{
    log_watch = word;
}

void fake_log_clear(void)
{
    log_n = 0u;
    log_lost = false;
}

void fake_log_add(fake_ev_kind_t kind, uint32_t addr, uint32_t value)
{
    if (log_n < FAKE_LOG_MAX) {
        log_buf[log_n].kind = kind;
        log_buf[log_n].addr = addr;
        log_buf[log_n].value = value;
        log_buf[log_n].watched = (log_watch != NULL) ? *log_watch : 0u;
        log_n++;
    } else {
        log_lost = true;
    }
}

/* A test looks at the log: abort when entries are missing, a check of it could not fail. */
static void log_complete(void)
{
    if (log_lost) {
        (void)fputs("fake_regs: the access log was full, entries are missing\n", stderr);
        abort();
    }
}

uint32_t fake_log_count(void)
{
    log_complete();
    return log_n;
}

const fake_ev_t *fake_log_at(uint32_t i)
{
    log_complete();
    return &log_buf[i];
}

static bool ev_match(const fake_ev_t *ev, fake_ev_kind_t kind, uint32_t addr)
{
    bool reg_kind = (kind == FAKE_EV_READ) || (kind == FAKE_EV_WRITE)
                    || (kind == FAKE_EV_READ16) || (kind == FAKE_EV_WRITE16);

    return (ev->kind == kind) && (!reg_kind || (ev->addr == addr));
}

uint32_t fake_log_count_of(fake_ev_kind_t kind, uint32_t addr)
{
    uint32_t i;
    uint32_t n = 0u;

    log_complete();
    for (i = 0u; i < log_n; i++) {
        if (ev_match(&log_buf[i], kind, addr)) {
            n++;
        }
    }
    return n;
}

uint32_t fake_reg_get(uint32_t addr)
{
    const fake_reg_t *r = slot(addr, false);

    return (r != NULL) ? r->value : 0u;
}

void fake_reg_set(uint32_t addr, uint32_t value)
{
    slot(addr, true)->value = value;
}

void fake_reg_force(uint32_t addr, uint32_t value)
{
    fake_reg_t *r = slot(addr, true);

    r->forced = true;
    r->forced_value = value;
}

void fake_reg_set_later(uint32_t n, uint32_t addr, uint32_t value)
{
    uint32_t i = 0u;

    while ((i < FAKE_LATER_MAX) && (later[i].left != 0u)) {
        i++;
    }
    if ((i == FAKE_LATER_MAX) || (n == 0u)) {
        abort();
    }
    later[i].left = n;
    later[i].addr = addr;
    later[i].value = value;
}

/* One register access made: the changes due after it. */
static void accessed(void)
{
    uint32_t i;

    for (i = 0u; i < FAKE_LATER_MAX; i++) {
        if (later[i].left != 0u) {
            later[i].left--;
            if (later[i].left == 0u) {
                fake_reg_set(later[i].addr, later[i].value);
            }
        }
    }
}

uint32_t fake_reg_read(uint32_t addr)
{
    const fake_reg_t *r = slot(addr, false);
    uint32_t v = 0u;

    if (r != NULL) {
        v = r->forced ? r->forced_value : r->value;
    }
    fake_log_add(FAKE_EV_READ, addr, v);
    accessed();
    return v;
}

void fake_reg_write(uint32_t addr, uint32_t value)
{
    slot(addr, true)->value = value;
    fake_log_add(FAKE_EV_WRITE, addr, value);
    accessed();
}

uint16_t fake_reg_read16(uint32_t addr)
{
    const fake_reg_t *r = slot(addr, false);
    uint16_t v = 0u;

    if (r != NULL) {
        v = (uint16_t)(r->forced ? r->forced_value : r->value);
    }
    fake_log_add(FAKE_EV_READ16, addr, v);
    accessed();
    return v;
}

void fake_reg_write16(uint32_t addr, uint16_t value)
{
    slot(addr, true)->value = value;
    fake_log_add(FAKE_EV_WRITE16, addr, value);
    accessed();
}
