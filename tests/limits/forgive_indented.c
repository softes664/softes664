/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Code limits fixture, never compiled: make code-limits runs its check on this file
 * and expects: a lizard comment finding (the forgives comment indented inside the body, not in column 1).
 */
int fixture_six(int a, int b, int c, int d, int e, int f)
{
    /* #lizard forgives: an exception inside the body is refused */
    return a + b + c + d + e + f;
}
