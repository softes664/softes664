/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Start-up logo of the shared library lib/: the fixed text of the 12 console lines every board
 * prints at start. The board prints each line with a line end and fills the two fields at the line
 * ends: the product version (es_version.h) after line ES_LOGO_LINE_VERSION, its board name after
 * line ES_LOGO_LINE_BOARD. Plain printable 7-bit ASCII, at most 77 columns with a version of 8 and
 * a board name of 10 characters. Pure function: no state, no hardware, no I/O; portable C99,
 * host-tested (tests/lib/test_es_logo.c, readable reference tests/lib/es_logo.txt).
 */
#ifndef LIB_ES_LOGO_H
#define LIB_ES_LOGO_H

#include <stdint.h>

#define ES_LOGO_LINES         12u   /* lines of the logo, index 0 to 11 */
#define ES_LOGO_LINE_VERSION  10u   /* line followed by the product version */
#define ES_LOGO_LINE_BOARD    11u   /* line followed by the board name */

/*
 * Return the fixed text of logo line i (0 to ES_LOGO_LINES - 1) as a NUL-terminated string in
 * static read-only storage, without a line end; lines ES_LOGO_LINE_VERSION and ES_LOGO_LINE_BOARD
 * end where their field begins. Any other i: the empty string.
 * Callable at any level (reentrant). Side effects: none.
 */
const char *es_logo_line(uint32_t i);

#endif /* LIB_ES_LOGO_H */
