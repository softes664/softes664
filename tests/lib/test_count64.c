/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host unit tests: 64-bit count of the shared library (count64): clear, increment with the carry
 * into the high half, and the consistent read by its combine step (LLR-LIB-006, 007).
 *
 * Interleavings of count64_read(): the reader loads hi (h1), lo (l) and hi again (h2); an increment
 * (writer level, never interrupted by the reader) may run between two loads. The combine tests
 * build the three loads of an interleaving from the count before the read, apply
 * count64_combine() and check that the result is a value the count had from the first to the last
 * load. test_read_between_loads (Linux x86-64 host) runs count64_read() itself on a count in a
 * page without access: each load faults, the SIGSEGV handler records the address of the load, runs
 * the increments of the case (the writer between two loads), opens the page and sets the trap flag;
 * the SIGTRAP after the load closes the page again. So the load order (hi, lo, hi) and the
 * argument order of the combine step are tested on the real function. */
#define _GNU_SOURCE
#include <stddef.h>
#include <string.h>
#include <stdint.h>
#include "unity.h"
#include "count64.h"
#if defined(__linux__) && defined(__x86_64__)
#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>
#define COUNT64_TRAP_TEST 1
#endif

#define HI_OF(v) ((uint32_t)((uint64_t)(v) >> 32))
#define LO_OF(v) ((uint32_t)((uint64_t)(v) & 0xFFFFFFFFu))

void setUp(void)
{
}

void tearDown(void)
{
}

/* Count set to the value v (both halves), for the test only. */
static void set_count(volatile count64_t *c, uint64_t v)
{
    c->hi = HI_OF(v);
    c->lo = LO_OF(v);
}

/* LLR-LIB-006: count64_clear() sets both halves to 0. */
static void test_clear(void)
{
    volatile count64_t c;

    c.hi = 0x12345678u;
    c.lo = 0x9ABCDEF0u;
    count64_clear(&c);
    TEST_ASSERT_EQUAL_HEX32(0u, c.hi);
    TEST_ASSERT_EQUAL_HEX32(0u, c.lo);
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&c));
}

/* LLR-LIB-006: count64_inc() adds one to the low half and keeps the high half. */
static void test_inc(void)
{
    volatile count64_t c;

    count64_clear(&c);
    count64_inc(&c);
    TEST_ASSERT_EQUAL_HEX32(0u, c.hi);
    TEST_ASSERT_EQUAL_HEX32(1u, c.lo);
    c.hi = 7u;
    c.lo = 0xFFFFFFFEu;
    count64_inc(&c);
    TEST_ASSERT_EQUAL_HEX32(7u, c.hi);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFu, c.lo);
}

/* LLR-LIB-006: a low half of 0xFFFFFFFF goes to 0 and the high half gets one more; the high half at
 * 0xFFFFFFFF wraps with it (2^64 is never reached in service). */
static void test_inc_carry(void)
{
    volatile count64_t c;

    c.hi = 0u;
    c.lo = 0xFFFFFFFFu;
    count64_inc(&c);
    TEST_ASSERT_EQUAL_HEX32(1u, c.hi);
    TEST_ASSERT_EQUAL_HEX32(0u, c.lo);
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&c));
    c.hi = 0x12345678u;
    c.lo = 0xFFFFFFFFu;
    count64_inc(&c);
    TEST_ASSERT_EQUAL_HEX32(0x12345679u, c.hi);
    TEST_ASSERT_EQUAL_HEX32(0u, c.lo);
    c.hi = 0xFFFFFFFFu;
    c.lo = 0xFFFFFFFFu;
    count64_inc(&c);
    TEST_ASSERT_EQUAL_HEX32(0u, c.hi);
    TEST_ASSERT_EQUAL_HEX32(0u, c.lo);
}

/* True when r lies in [v, v + k] counted modulo 2^64 (wrap-aware): r is one of the values the
 * count had from the first to the last load when k increments ran during the read. */
static int in_range(uint64_t r, uint64_t v, uint64_t k)
{
    return ((uint64_t)(r - v) <= k) ? 1 : 0;
}

/* Combine of the loads of one interleaving: the count is v at the first load of hi, k1 increments
 * run between that load and the load of lo, k2 between the load of lo and the second load of hi. */
static uint64_t read_of(uint64_t v, uint64_t k1, uint64_t k2)
{
    return count64_combine(HI_OF(v), LO_OF(v + k1), HI_OF(v + k1 + k2));
}

/* LLR-LIB-007: every interleaving of up to 3 increments before and up to 3 after the load of lo,
 * for start values around a carry of the low half and around the wrap of the high half: each
 * result a value the count had during the read; a read that starts after another one ended (up to
 * 3 + 3 increments again) returns no smaller value (modulo 2^64). No increment: the count itself. */
static void test_combine_interleavings(void)
{
    static const uint64_t starts[] = {
        0x0000000000000000ull, 0x00000005FFFFFFF0ull, 0x00000005FFFFFFFAull,
        0x00000005FFFFFFFBull, 0x00000005FFFFFFFCull, 0x00000005FFFFFFFDull,
        0x00000005FFFFFFFEull, 0x00000005FFFFFFFFull, 0x0000000600000000ull,
        0xFFFFFFFEFFFFFFFEull, 0xFFFFFFFFFFFFFFFAull, 0xFFFFFFFFFFFFFFFEull,
        0xFFFFFFFFFFFFFFFFull
    };
    uint32_t si;
    uint64_t k1;
    uint64_t k2;
    uint64_t k3;
    uint64_t k4;

    for (si = 0u; si < (uint32_t)(sizeof starts / sizeof starts[0]); si++) {
        const uint64_t v = starts[si];

        TEST_ASSERT_EQUAL_UINT64(v, read_of(v, 0u, 0u));
        for (k1 = 0u; k1 <= 3u; k1++) {
            for (k2 = 0u; k2 <= 3u; k2++) {
                const uint64_t r = read_of(v, k1, k2);
                const uint64_t e = v + k1 + k2;      /* count at the end of the read */

                TEST_ASSERT_TRUE(in_range(r, v, k1 + k2));
                for (k3 = 0u; k3 <= 3u; k3++) {
                    for (k4 = 0u; k4 <= 3u; k4++) {
                        const uint64_t r2 = read_of(e, k3, k4);

                        TEST_ASSERT_TRUE(in_range(r2, e, k3 + k4));
                        TEST_ASSERT_TRUE(in_range(r2, r, (e - r) + k3 + k4));
                    }
                }
            }
        }
    }
}

/* LLR-LIB-007: two carries during the read (2^32 + 1 or more increments): the result is the value
 * h2 x 2^32 the last carry set, a value the count had before the second load of hi. */
static void test_combine_two_carries(void)
{
    const uint64_t b = 0x00000005FFFFFFFFull;    /* the next increment carries */
    const uint64_t two = 0x100000001ull;         /* b + two passes 7 x 2^32 */
    uint64_t r;

    /* two increments before the load of lo (lo 1 of b + 2), the rest after it */
    r = read_of(b, 2u, two - 2u);
    TEST_ASSERT_EQUAL_UINT64(0x0000000700000000ull, r);
    TEST_ASSERT_TRUE(in_range(r, b, two));
    /* all after the load of lo */
    r = read_of(b, 0u, two);
    TEST_ASSERT_EQUAL_UINT64(0x0000000700000000ull, r);
    TEST_ASSERT_TRUE(in_range(r, b, two));
    /* all before the load of lo */
    r = read_of(b, two, 0u);
    TEST_ASSERT_EQUAL_UINT64(0x0000000700000000ull, r);
    TEST_ASSERT_TRUE(in_range(r, b, two));
}

/* LLR-LIB-007: count64_read() of a quiet count returns hi x 2^32 + lo. */
static void test_read_quiet(void)
{
    volatile count64_t c;

    set_count(&c, 0u);
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&c));
    set_count(&c, 0xFFFFFFFFull);
    TEST_ASSERT_EQUAL_UINT64(0xFFFFFFFFull, count64_read(&c));
    set_count(&c, 0x0123456789ABCDEFull);
    TEST_ASSERT_EQUAL_UINT64(0x0123456789ABCDEFull, count64_read(&c));
    TEST_ASSERT_EQUAL_HEX32(0x01234567u, c.hi);
    TEST_ASSERT_EQUAL_HEX32(0x89ABCDEFu, c.lo);
}

/* LLR-LIB-007: after increments across a carry the read follows the count. */
static void test_read_after_carry(void)
{
    volatile count64_t c;

    set_count(&c, 0xFFFFFFFEull);
    count64_inc(&c);
    TEST_ASSERT_EQUAL_UINT64(0xFFFFFFFFull, count64_read(&c));
    count64_inc(&c);
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&c));
    count64_inc(&c);
    TEST_ASSERT_EQUAL_UINT64(0x100000001ull, count64_read(&c));
}

#ifdef COUNT64_TRAP_TEST
#define TRAP_MAX 8u
#define TRAP_FLAG 0x100                  /* EFLAGS TF: single step */

static volatile count64_t *trap_count;   /* the count, at the start of trap_page */
static void *trap_page;
static size_t trap_bytes;
static volatile uint32_t trap_n;         /* loads trapped */
static uintptr_t trap_addr[TRAP_MAX];    /* address of load k */
static uint32_t trap_incs[TRAP_MAX];     /* increments run right before load k */

/* A load of the count: record it, run the increments of this load, open the page, step once. */
static void trap_segv(int sig, siginfo_t *info, void *ctx)
{
    ucontext_t *uc = (ucontext_t *)ctx;
    const uint32_t k = trap_n;
    uint32_t i;

    (void)sig;
    (void)mprotect(trap_page, trap_bytes, PROT_READ | PROT_WRITE);
    if (k < TRAP_MAX) {
        trap_addr[k] = (uintptr_t)info->si_addr;
        for (i = 0u; i < trap_incs[k]; i++) {
            count64_inc(trap_count);
        }
    }
    trap_n = k + 1u;
    uc->uc_mcontext.gregs[REG_EFL] |= TRAP_FLAG;
}

/* After the load: close the page again, no more stepping. */
static void trap_step(int sig, siginfo_t *info, void *ctx)
{
    ucontext_t *uc = (ucontext_t *)ctx;

    (void)sig;
    (void)info;
    (void)mprotect(trap_page, trap_bytes, PROT_NONE);
    uc->uc_mcontext.gregs[REG_EFL] &= ~(greg_t)TRAP_FLAG;
}

/* count64_read() of a count of value v, with i0, i1, i2 increments right before the first load
 * of hi, the load of lo and the second load of hi. */
static uint64_t trapped_read(uint64_t v, uint32_t i0, uint32_t i1, uint32_t i2)
{
    uint64_t r;
    uint32_t k;

    set_count(trap_count, v);
    for (k = 0u; k < TRAP_MAX; k++) {
        trap_addr[k] = 0u;
        trap_incs[k] = 0u;
    }
    trap_incs[0] = i0;
    trap_incs[1] = i1;
    trap_incs[2] = i2;
    trap_n = 0u;
    TEST_ASSERT_EQUAL_INT(0, mprotect(trap_page, trap_bytes, PROT_NONE));
    r = count64_read(trap_count);
    TEST_ASSERT_EQUAL_INT(0, mprotect(trap_page, trap_bytes, PROT_READ | PROT_WRITE));
    return r;
}

/* The three loads were hi, lo, hi, each once. */
static void assert_load_order(void)
{
    TEST_ASSERT_EQUAL_UINT32(3u, trap_n);
    TEST_ASSERT_EQUAL_HEX64((uintptr_t)&trap_count->hi, trap_addr[0]);
    TEST_ASSERT_EQUAL_HEX64((uintptr_t)&trap_count->lo, trap_addr[1]);
    TEST_ASSERT_EQUAL_HEX64((uintptr_t)&trap_count->hi, trap_addr[2]);
}

/* LLR-LIB-007: count64_read() itself with the writer between its loads (see the file header):
 * loads hi, lo, hi in that order; a carry before the load of lo or before the second load of hi
 * gives h2 x 2^32 (a swapped h1/h2 would give the old high half with low 0, a value below the
 * count before the read); increments without carry give a value the count had. */
static void test_read_between_loads(void)
{
    const uint64_t a = 0x00000005FFFFFFF0ull;    /* no carry near */
    const uint64_t b = 0x00000005FFFFFFFFull;    /* the next increment carries */
    struct sigaction sa;
    struct sigaction old_segv;
    struct sigaction old_trap;
    long page = sysconf(_SC_PAGESIZE);

    TEST_ASSERT_TRUE(page > 0);
    trap_bytes = (size_t)page;
    trap_page = mmap(NULL, trap_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    TEST_ASSERT_TRUE(trap_page != MAP_FAILED);
    trap_count = (volatile count64_t *)trap_page;
    (void)memset(&sa, 0, sizeof sa);
    sa.sa_flags = SA_SIGINFO;
    (void)sigemptyset(&sa.sa_mask);
    sa.sa_sigaction = trap_segv;
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGSEGV, &sa, &old_segv));
    sa.sa_sigaction = trap_step;
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGTRAP, &sa, &old_trap));

    TEST_ASSERT_EQUAL_UINT64(a, trapped_read(a, 0u, 0u, 0u));      /* quiet */
    assert_load_order();
    TEST_ASSERT_EQUAL_UINT64(a + 1u, trapped_read(a, 0u, 1u, 0u)); /* before lo, no carry */
    assert_load_order();
    TEST_ASSERT_EQUAL_UINT64(a, trapped_read(a, 0u, 0u, 1u));      /* after lo, no carry */
    assert_load_order();
    TEST_ASSERT_EQUAL_UINT64(b + 1u, trapped_read(b, 1u, 0u, 0u)); /* before the first hi */
    assert_load_order();
    TEST_ASSERT_EQUAL_UINT64(b + 1u, trapped_read(b, 0u, 1u, 0u)); /* carry before lo */
    assert_load_order();
    TEST_ASSERT_EQUAL_UINT64(b + 1u, trapped_read(b, 0u, 0u, 1u)); /* carry after lo */
    assert_load_order();
    TEST_ASSERT_EQUAL_UINT64(b + 1u, trapped_read(b, 0u, 3u, 0u)); /* carry and more before lo */
    assert_load_order();
    TEST_ASSERT_EQUAL_UINT64(b + 3u, count64_read(trap_count));    /* the count went on */

    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGSEGV, &old_segv, NULL));
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGTRAP, &old_trap, NULL));
    TEST_ASSERT_EQUAL_INT(0, munmap(trap_page, trap_bytes));
}
#else
/* LLR-LIB-007: needs the Linux x86-64 host (make test runs there). */
static void test_read_between_loads(void)
{
    TEST_IGNORE_MESSAGE("trap test needs a Linux x86-64 host");
}
#endif

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_clear);
    RUN_TEST(test_inc);
    RUN_TEST(test_inc_carry);
    RUN_TEST(test_combine_interleavings);
    RUN_TEST(test_combine_two_carries);
    RUN_TEST(test_read_quiet);
    RUN_TEST(test_read_after_carry);
    RUN_TEST(test_read_between_loads);
    return UNITY_END();
}
