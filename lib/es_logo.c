/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Start-up logo lines of the shared library lib/ (es_logo.h; host-tested by
 * tests/lib/test_es_logo.c against the readable copy tests/lib/es_logo.txt).
 */
#include <stdint.h>
#include "es_logo.h"

/* The 12 lines, one string per line ('\\' is one backslash); a line above 100 source columns
 * is two adjacent literals: columns 1 to 40, then the rest on the next line. */
/* Implements: LLR-LIB-009, LLR-LIB-010, LLR-LIB-011 */
const char *es_logo_line(uint32_t i)
{
    static const char *const logo_lines[ES_LOGO_LINES] = {
        "                      ___  __                    ____    ____  __ __",
        "                    /'___\\/\\ \\__                /'___\\  /'___\\/\\ \\\\ \\",
        "       ____    ___ /\\ \\__/\\ \\ ,_\\    __    ____/\\ \\__/ /\\ \\__/\\ \\ \\\\ \\",
        "      /',__\\  / __`\\ \\ ,__\\\\ \\ \\/  /'__`\\ /',__\\ \\  _``\\ \\  _``\\ \\ \\\\ \\_",
        "     /\\__, `\\/\\ \\L\\ \\ \\ \\_/ \\ \\ \\_/\\  __"    /* columns 1 to 40 */
        "//\\__, `\\ \\ \\L\\ \\ \\ \\L\\ \\ \\__ ,__\\",
        "     \\/\\____/\\ \\____/\\ \\_\\   \\ \\__\\ \\___"    /* columns 1 to 40 */
        "_\\/\\____/\\ \\____/\\ \\____/\\/_/\\_\\_/",
        "      \\/___/  \\/___/  \\/_/    \\/__/\\/____/\\/___/  \\/___/  \\/___/    \\/_/",
        "  =A=___---_____---_____-_______--___----___---_____---_____---_______-____=>",
        "  =B=____---_____---_____-_______--___----___---_____---_____---_______-___=>",
        "",
        "     softes664 - ARINC 664 Part 7 End System, version ",
        "     board "
    };
    const char *line = "";

    if (i < ES_LOGO_LINES) {
        line = logo_lines[i];
    }
    return line;
}
