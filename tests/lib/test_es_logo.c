/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host unit tests: start-up logo lines (es_logo) of the shared library (LLR-LIB-009..011), with the
 * product version of es_version as the field of line 11. The reference is the readable text file
 * ES_LOGO_REF (tests/lib/es_logo.txt: three '#' header lines, then the 12 lines as the SABRE Lite
 * prints them, LF ends, the field @VERSION@ in place of the version); with the content of the file
 * VERSION in that field it is compared byte for byte with the lines of es_logo_line(), es_version()
 * and the board name of the reference. The text rules keep the lines away from the prefixes by
 * which test scripts find their own lines in the console output. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "unity.h"
#include "es_logo.h"
#include "es_version.h"
#include "version_file.h"

#ifndef ES_LOGO_REF
#error "ES_LOGO_REF (path of the reference file) is set by the Makefile"
#endif

#define REF_HEADER_LINES 3u
#define REF_MAX_BYTES    4096u
#define LINE_MAX_COLS    79u
#define FIELD_VERSION_MAX 8u            /* field widths the layout allows */
#define FIELD_BOARD_MAX  16u
#define BOARD_LABEL      "     board "
#define REF_VERSION      "@VERSION@"    /* field of the reference for the version */
#define VERSION_MAX_BYTES 64u

static char ref[REF_MAX_BYTES];         /* reference below its header, with the version */
static size_t ref_len;

void setUp(void)
{
}

void tearDown(void)
{
}

/* Reads the reference file, drops its header lines and puts the content of VERSION in place of
 * REF_VERSION; fails the test on a read error or a reference without that field. */
static void ref_load(void)
{
    char buf[REF_MAX_BYTES];
    char version[VERSION_MAX_BYTES];
    const char *field;
    FILE *f = fopen(ES_LOGO_REF, "rb");
    size_t n;
    size_t pos = 0u;
    uint32_t skipped = 0u;

    TEST_ASSERT_NOT_NULL_MESSAGE(f, "reference file " ES_LOGO_REF);
    n = fread(buf, 1u, sizeof(buf), f);
    (void)fclose(f);
    TEST_ASSERT_TRUE(n < sizeof(buf));
    while (skipped < REF_HEADER_LINES) {
        TEST_ASSERT_TRUE(pos < n);
        TEST_ASSERT_EQUAL_CHAR('#', buf[pos]);
        while ((pos < n) && (buf[pos] != '\n')) {
            pos++;
        }
        TEST_ASSERT_TRUE_MESSAGE(pos < n, "header line without LF");
        pos++;
        skipped++;
    }
    buf[n] = '\0';
    TEST_ASSERT_EQUAL_size_t_MESSAGE(n - pos, strlen(&buf[pos]), "NUL byte in the reference");
    field = strstr(&buf[pos], REF_VERSION);
    TEST_ASSERT_NOT_NULL_MESSAGE(field, "reference without " REF_VERSION);
    version_file_read(version, sizeof(version));
    ref_len = (size_t)snprintf(ref, sizeof(ref), "%.*s%s%s", (int)(field - &buf[pos]), &buf[pos],
                               version, field + strlen(REF_VERSION));
    TEST_ASSERT_TRUE(ref_len < sizeof(ref));
}

/* Board name of the reference: the rest of its last line after BOARD_LABEL, without the LF. */
static void ref_board(char *out, size_t size)
{
    const char *last;
    size_t len;

    TEST_ASSERT_TRUE(ref_len > 1u);
    TEST_ASSERT_EQUAL_CHAR('\n', ref[ref_len - 1u]);
    ref[ref_len - 1u] = '\0';
    last = strrchr(ref, '\n');
    ref[ref_len - 1u] = '\n';
    TEST_ASSERT_NOT_NULL(last);
    last++;
    TEST_ASSERT_EQUAL_INT(0, strncmp(last, BOARD_LABEL, strlen(BOARD_LABEL)));
    last += strlen(BOARD_LABEL);
    len = (size_t)(&ref[ref_len - 1u] - last);
    TEST_ASSERT_TRUE((len > 0u) && (len < size));
    memcpy(out, last, len);
    out[len] = '\0';
}

/* The logo as the board prints it: each line, its field, a line end. */
static size_t compose(char *out, size_t size, const char *board)
{
    size_t len = 0u;
    uint32_t i;

    out[0] = '\0';
    for (i = 0u; i < ES_LOGO_LINES; i++) {
        const char *field = "";

        if (i == ES_LOGO_LINE_VERSION) {
            field = es_version();
        } else if (i == ES_LOGO_LINE_BOARD) {
            field = board;
        } else {
            /* no field */
        }
        len += (size_t)snprintf(&out[len], size - len, "%s%s\n", es_logo_line(i), field);
        TEST_ASSERT_TRUE(len < size);
    }
    return len;
}

/* LLR-LIB-009..011: the 12 lines with the version and the board name equal the reference byte for
 * byte. */
static void test_lines_equal_reference(void)
{
    char board[FIELD_BOARD_MAX + 1u];
    char text[REF_MAX_BYTES];
    size_t len;

    ref_load();
    ref_board(board, sizeof(board));
    len = compose(text, sizeof(text), board);
    TEST_ASSERT_EQUAL_size_t(ref_len, len);
    TEST_ASSERT_EQUAL_MEMORY(ref, text, ref_len);
}

/* LLR-LIB-009: an index outside the logo gives the empty string. */
static void test_out_of_range(void)
{
    TEST_ASSERT_EQUAL_STRING("", es_logo_line(ES_LOGO_LINES));
    TEST_ASSERT_EQUAL_STRING("", es_logo_line(0xFFFFFFFFu));
}

/* True if line starts with prefix. */
static int starts(const char *line, const char *prefix)
{
    return strncmp(line, prefix, strlen(prefix)) == 0;
}

/* The rules of one printed line of len characters (no line end): printable 7-bit ASCII, no trailing
 * blank, no prefix read by a test script, no FAIL or PASS. */
static void check_printed_line(const char *line, size_t len)
{
    static const char *const prefixes[] = {
        "### ", "es_tx_run:", "#", "U-Boot ", "board-run: ", "FAIL", "PASS"
    };
    char buf[LINE_MAX_COLS + 1u];
    size_t k;

    TEST_ASSERT_TRUE(len <= LINE_MAX_COLS);
    memcpy(buf, line, len);
    buf[len] = '\0';
    TEST_ASSERT_TRUE((len == 0u) || (buf[len - 1u] != ' '));
    for (k = 0u; k < len; k++) {
        TEST_ASSERT_TRUE((buf[k] >= ' ') && (buf[k] <= '~'));
    }
    for (k = 0u; k < (sizeof(prefixes) / sizeof(prefixes[0])); k++) {
        TEST_ASSERT_FALSE(starts(buf, prefixes[k]));
    }
    TEST_ASSERT_FALSE((buf[0] == 'T') && (buf[1] == '-') && (buf[2] >= '0') && (buf[2] <= '9'));
    TEST_ASSERT_NULL(strstr(buf, "FAIL"));
    TEST_ASSERT_NULL(strstr(buf, "PASS"));
}

/* LLR-LIB-009 rationale: the fixed texts leave room for the widest fields (79 columns), and every
 * line as printed with the fields of the reference keeps the rules of check_printed_line(). */
static void test_text_rules(void)
{
    char board[FIELD_BOARD_MAX + 1u];
    char text[REF_MAX_BYTES];
    const char *line = text;
    const char *end;
    uint32_t i;
    uint32_t lines = 0u;

    for (i = 0u; i < ES_LOGO_LINES; i++) {
        size_t field = 0u;

        if (i == ES_LOGO_LINE_VERSION) {
            field = FIELD_VERSION_MAX;
        } else if (i == ES_LOGO_LINE_BOARD) {
            field = FIELD_BOARD_MAX;
        } else {
            /* no field */
        }
        TEST_ASSERT_TRUE(strlen(es_logo_line(i)) + field <= LINE_MAX_COLS);
    }
    ref_load();
    ref_board(board, sizeof(board));
    (void)compose(text, sizeof(text), board);
    end = strchr(line, '\n');
    while (end != NULL) {
        check_printed_line(line, (size_t)(end - line));
        lines++;
        line = end + 1;
        end = strchr(line, '\n');
    }
    TEST_ASSERT_EQUAL_UINT32(ES_LOGO_LINES, lines);
    TEST_ASSERT_EQUAL_CHAR('\0', *line);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_lines_equal_reference);
    RUN_TEST(test_out_of_range);
    RUN_TEST(test_text_rules);
    return UNITY_END();
}
