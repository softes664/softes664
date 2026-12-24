/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Code limits fixture, never compiled: make code-limits runs its
 * check on this file and expects: refused: the form forgives(metric).
 */
int fixture_six(int a, int b, int c, int d, int e, int f)
{
    /* #lizard forgives(parameter_count) a reason */
    return a + b + c + d + e + f;
}
