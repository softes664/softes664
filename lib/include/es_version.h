/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Product version of the shared library lib/: the version of the whole product (core/, bsp/ and
 * lib/ of every board), shown at start with the start-up logo (es_logo.h). The one place of the
 * number is the file VERSION in the root folder, read by the build. Pure function: no state, no
 * hardware, no I/O; portable C99, host-tested (tests/lib/test_es_version.c).
 */
#ifndef LIB_ES_VERSION_H
#define LIB_ES_VERSION_H

/*
 * Return the product version, the text X.Y.Z of the file VERSION as a NUL-terminated string in
 * static read-only storage.
 * Callable at any level (reentrant). Side effects: none.
 */
const char *es_version(void);

#endif /* LIB_ES_VERSION_H */
