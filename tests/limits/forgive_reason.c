/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Code limits fixture, never compiled: make code-limits runs its
 * check on this file and expects: no finding, the exception printed (forgives with a reason).
 */
/* #lizard forgives: fixture of an accepted exception with its reason */
int fixture_six(int a, int b, int c, int d, int e, int f)
{
    return a + b + c + d + e + f;
}
