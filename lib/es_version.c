/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Product version of the shared library lib/ (es_version.h; host-tested by
 * tests/lib/test_es_version.c). ES_VERSION_TEXT is the content of the file VERSION as a string
 * literal, defined by the Makefile on the compiler command line of this file.
 */
#include "es_version.h"

/* Implements: LLR-LIB-008 */
const char *es_version(void)
{
    return ES_VERSION_TEXT;
}
