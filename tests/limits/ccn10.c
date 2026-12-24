/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Code limits fixture, never compiled: make code-limits runs its check on this file
 * and expects: no finding (fixture_ccn10: 9 if, CCN 10, the limit).
 */
int fixture_ccn10(int a)
{
    int r = 0;

    if (a == 0) {
        r = 1;
    }
    if (a == 1) {
        r = 2;
    }
    if (a == 2) {
        r = 3;
    }
    if (a == 3) {
        r = 4;
    }
    if (a == 4) {
        r = 5;
    }
    if (a == 5) {
        r = 6;
    }
    if (a == 6) {
        r = 7;
    }
    if (a == 7) {
        r = 8;
    }
    if (a == 8) {
        r = 9;
    }
    return r;
}
