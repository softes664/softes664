/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host program of the table cross-check (make test-tables, es_table_cross.py): runs the start-up
 * check es_config_check() of core/ on test table files with one target, the capacities of its
 * storage included, given on the command line. Not a Unity test: the driver compares the printed
 * results with the manifest of es_table_testdata.py.
 *
 * Usage: es_table_cross --tpm N --speeds B --networks B --t0 N,N,N --tk-num N,N,N
 *                       --tk-den N,N,N --tn N,N,N --tm N,N,N --r0 N,N,N --rf N,N,N
 *                       --rx-ring-total N --rx-dma-bytes N --max-vl N --max-port N
 *                       --max-sched N --max-msg N --max-body N --region-bytes N FILE...
 *   Every option once, in this order, decimal (no leading zero) or 0x hexadecimal, 0 to 2^32 - 1;
 *   --t0 to --tm, --r0 and --rf exactly SPEED_COUNT (3) such values, comma separated without spaces
 *   (speed index 0, 1, 2 = 10, 100, 1000 Mb/s); --max-vl, --max-port, --max-sched, --max-msg and
 *   --max-body, the capacities vl_cap, port_cap, entry_cap, msg_cap and body_cap of the storage, 1
 *   to 65535 (--max-vl 1 to 65534); --region-bytes 1 or more. The target is
 *   es_cfg_target_t with ticks_per_ms, speeds (NETIF_SPEED_* bits), networks, the platform values
 *   (board_platform_t: rx_ring_total and rx_dma_bytes of the command line, the others 0: the pure
 *   check reads only these two; wdog_ms is rule group 0 of the start-up glue), the storage of
 *   tests/core/fake/fake_storage.c (every array of exactly its capacity), and t_ns and r_ns
 *   functions of this program: T(x) at speed index s is t0[s] for x = 0 and ceil(tk-num[s] x x /
 *   tk-den[s]) + tn[s] + tm[s] for x = 64 to 1518 (the form of the board functions: slope, offset n
 *   and margin m; LLR-BOARD-041), BOARD_NS_NONE for any other x, for tk-den 0 (a speed without
 *   values) and for a sum above 2^32 - 1; R(k) at speed index s is r0[s] + rf[s] x k for k = 0 to
 *   rx-ring-total (the form of the board function, LLR-BOARD-043), BOARD_NS_NONE above it and for a
 *   sum above 2^32 - 1. Each FILE (at most region-bytes bytes) is read into a zero-filled heap
 *   buffer of exactly region-bytes bytes at its start (the board clears the configuration region
 *   before it loads a table; under AddressSanitizer a read at or after region-bytes aborts) and
 *   checked with region_bytes = region-bytes.
 * Output: one line per FILE "<basename> <rc> <rule> <detail> <k> <j_a> <j_b>", each value 0x + 8
 *   hex digits (rc 0x00000000 ES_CFG_RC_OK, 0xffffffff ES_CFG_RC_REJECTED; rule and detail 0 after
 *   a pass; k, j_a and j_b the RX frame limit K and the transmit lateness bounds J of networks A
 *   and B in ns of es_config_global() after a pass, 0 after a rejection).
 * Exit: 0 after every file was checked (whatever the results), 2 on a usage error (EXIT_USAGE)
 *   and on an input error (EXIT_INPUT: a file that cannot be read or is larger than the region,
 *   no memory, or a status other than OK or REJECTED).
 *
 * The board and netif functions es_config_init() calls are link-time stubs of this file (only the
 * pure check runs here): each reports the unexpected call and exits with 3.
 */
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "es_config.h"
#include "fake_storage.h"

#define EXIT_USAGE  2       /* bad command line */
#define EXIT_INPUT  2       /* file not readable or too large, unexpected status (same value) */
#define EXIT_STUB   3

/* Command-line options in their order: index into opt_names[] and the parsed values. */
enum opt_index {
    OPT_TPM, OPT_SPEEDS, OPT_NETWORKS, OPT_T0, OPT_TK_NUM, OPT_TK_DEN, OPT_TN, OPT_TM, OPT_R0,
    OPT_RF, OPT_RX_RING_TOTAL, OPT_RX_DMA_BYTES, OPT_MAX_VL, OPT_MAX_PORT, OPT_MAX_SCHED,
    OPT_MAX_MSG, OPT_MAX_BODY, OPT_REGION_BYTES, OPT_COUNT
};

static const char *const opt_names[OPT_COUNT] = {
    [OPT_TPM] = "--tpm", [OPT_SPEEDS] = "--speeds", [OPT_NETWORKS] = "--networks",
    [OPT_T0] = "--t0", [OPT_TK_NUM] = "--tk-num", [OPT_TK_DEN] = "--tk-den", [OPT_TN] = "--tn",
    [OPT_TM] = "--tm", [OPT_R0] = "--r0", [OPT_RF] = "--rf",
    [OPT_RX_RING_TOTAL] = "--rx-ring-total", [OPT_RX_DMA_BYTES] = "--rx-dma-bytes",
    [OPT_MAX_VL] = "--max-vl", [OPT_MAX_PORT] = "--max-port", [OPT_MAX_SCHED] = "--max-sched",
    [OPT_MAX_MSG] = "--max-msg", [OPT_MAX_BODY] = "--max-body",
    [OPT_REGION_BYTES] = "--region-bytes"
};

#define VL_CAP_MAX  65534u  /* largest vl_cap of a storage and largest other capacity */
#define CAP_MAX     65535u  /* (es_storage.h) */
#define SPEED_COUNT 3u      /* link speed indexes 0, 1, 2 = 10, 100, 1000 Mb/s */
#define FRAME_MIN   64u     /* x range of T(x) */
#define FRAME_MAX   1518u

/* The list options (the T form OPT_T0 to OPT_TM and the R form OPT_R0, OPT_RF): values per speed
 * index, by option index. */
static uint32_t lists[OPT_COUNT][SPEED_COUNT];
static uint32_t rx_ring_total;          /* --rx-ring-total: largest k of R(k) */

/* True for an option with a list value. */
static int is_list(unsigned i)
{
    return ((i >= (unsigned)OPT_T0) && (i <= (unsigned)OPT_TM)) || (i == (unsigned)OPT_R0) ||
           (i == (unsigned)OPT_RF);
}

static void stub_called(const char *name)
{
    fprintf(stderr, "es_table_cross: unexpected call of %s\n", name);
    exit(EXIT_STUB);
}

const uint8_t *board_config_area(uint32_t *size)
{
    (void)size;
    stub_called("board_config_area()");
    return NULL;
}

uint32_t board_time_hz(void)
{
    stub_called("board_time_hz()");
    return 0u;
}

const board_platform_t *board_platform(void)
{
    stub_called("board_platform()");
    return NULL;
}

uint32_t netif_supported_speeds(void)
{
    stub_called("netif_supported_speeds()");
    return 0u;
}

uint32_t netif_configured(void)
{
    stub_called("netif_configured()");
    return 0u;
}

void board_idle(int32_t code, uint32_t detail)
{
    (void)code;
    (void)detail;
    stub_called("board_idle()");
}

uint32_t board_tx_time_ns(uint32_t x, uint32_t s)
{
    (void)x;
    (void)s;
    stub_called("board_tx_time_ns()");
    return 0u;
}

uint32_t board_rx_time_ns(uint32_t k, uint32_t s)
{
    (void)k;
    (void)s;
    stub_called("board_rx_time_ns()");
    return 0u;
}

void board_warn_bsp_id(uint32_t table_id, uint32_t board_id)
{
    (void)table_id;
    (void)board_id;
    stub_called("board_warn_bsp_id()");
}

/* T(x) of the target (es_cfg_target_t t_ns) from the T form of the command line (usage above). */
static uint32_t cross_t_ns(uint32_t x, uint32_t s)
{
    uint64_t t = BOARD_NS_NONE;

    if (s < SPEED_COUNT) {
        const uint64_t num = lists[OPT_TK_NUM][s];
        const uint64_t den = lists[OPT_TK_DEN][s];

        if (x == 0u) {
            t = lists[OPT_T0][s];
        } else if ((x >= FRAME_MIN) && (x <= FRAME_MAX) && (den != 0u)) {
            t = (((num * x) + den - 1u) / den) + lists[OPT_TN][s] + lists[OPT_TM][s];
        }
    }
    return (t > BOARD_NS_NONE) ? BOARD_NS_NONE : (uint32_t)t;
}

/* R(k) of the target (es_cfg_target_t r_ns) from the R form of the command line (usage above). */
static uint32_t cross_r_ns(uint32_t k, uint32_t s)
{
    uint64_t r = BOARD_NS_NONE;

    if ((s < SPEED_COUNT) && (k <= rx_ring_total)) {
        r = (uint64_t)lists[OPT_R0][s] + ((uint64_t)lists[OPT_RF][s] * k);
    }
    return (r > BOARD_NS_NONE) ? BOARD_NS_NONE : (uint32_t)r;
}

static int usage(const char *what)
{
    fprintf(stderr, "es_table_cross: %s\nusage: es_table_cross --tpm N --speeds B --networks B "
            "--t0 N,N,N --tk-num N,N,N --tk-den N,N,N --tn N,N,N --tm N,N,N --r0 N,N,N "
            "--rf N,N,N --rx-ring-total N --rx-dma-bytes N --max-vl N --max-port N "
            "--max-sched N --max-msg N --max-body N --region-bytes N FILE...\n", what);
    return EXIT_USAGE;
}

/* Value 0 to 2^32 - 1, whole text: decimal without a leading zero (a leading zero is refused, not
 * read as octal) or 0x / 0X and hexadecimal digits; 0 on success. */
static int parse_u32(const char *text, uint32_t *value)
{
    char *end = NULL;
    const char *digits = text;
    int base = 10;
    unsigned long long v;

    if ((text[0] == '0') && ((text[1] == 'x') || (text[1] == 'X'))) {
        digits = text + 2;
        base = 16;
        if (isxdigit((unsigned char)digits[0]) == 0) {
            return -1;
        }
    } else if (((text[0] < '0') || (text[0] > '9')) || ((text[0] == '0') && (text[1] != '\0'))) {
        return -1;
    }
    v = strtoull(digits, &end, base);
    if ((*end != '\0') || (v > 0xFFFFFFFFull)) {
        return -1;
    }
    *value = (uint32_t)v;
    return 0;
}

/* SPEED_COUNT values of parse_u32(), comma separated (no empty value, no space); 0 on success. */
static int parse_u32_list(const char *text, uint32_t values[SPEED_COUNT])
{
    char part[24];
    const char *p = text;
    unsigned i;

    for (i = 0u; i < SPEED_COUNT; i++) {
        const char *comma = strchr(p, ',');
        size_t len = (comma == NULL) ? strlen(p) : (size_t)(comma - p);

        if ((len == 0u) || (len >= sizeof part) ||
            ((comma == NULL) != ((i + 1u) == SPEED_COUNT))) {
            return -1;
        }
        memcpy(part, p, len);
        part[len] = '\0';
        if (parse_u32(part, &values[i]) != 0) {
            return -1;
        }
        p += len + 1u;
    }
    return 0;
}

/* Reads the file into a zero-filled buffer of region bytes and checks it; prints the result line.
 * 0 when the file was checked, EXIT_INPUT otherwise. */
static int check_file(const char *path, uint32_t region, const es_cfg_target_t *target)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    size_t n;
    int extra;
    const char *base = strrchr(path, '/');
    es_cfg_result_t result = { 0, 0u };
    const es_cfg_global_t *g;
    uint32_t derived[3] = { 0u, 0u, 0u };   /* K, J of network A, J of network B */
    int32_t rc;

    if (f == NULL) {
        fprintf(stderr, "es_table_cross: %s: cannot open\n", path);
        return EXIT_INPUT;
    }
    buf = calloc(region, 1u);
    if (buf == NULL) {
        fclose(f);
        fprintf(stderr, "es_table_cross: no memory for %u bytes\n", (unsigned)region);
        return EXIT_INPUT;
    }
    n = fread(buf, 1u, region, f);      /* a shorter file leaves the rest 0 */
    extra = (n == region) ? fgetc(f) : EOF;
    if (ferror(f) || (extra != EOF)) {
        fprintf(stderr, "es_table_cross: %s: read error or larger than %u bytes\n", path,
                (unsigned)region);
        fclose(f);
        free(buf);
        return EXIT_INPUT;
    }
    fclose(f);
    rc = es_config_check(buf, region, target, &result);
    free(buf);
    if ((rc != ES_CFG_RC_OK) && (rc != ES_CFG_RC_REJECTED)) {
        fprintf(stderr, "es_table_cross: %s: status %d\n", path, (int)rc);
        return EXIT_INPUT;
    }
    g = es_config_global();
    if ((rc == ES_CFG_RC_OK) && (g != NULL)) {
        derived[0] = g->k;
        derived[1] = g->j_ns[0];
        derived[2] = g->j_ns[1];
    }
    printf("%s 0x%08x 0x%08x 0x%08x 0x%08x 0x%08x 0x%08x\n", (base == NULL) ? path : base + 1,
           (unsigned)(uint32_t)rc, (unsigned)(uint32_t)result.rule, (unsigned)result.detail,
           (unsigned)derived[0], (unsigned)derived[1], (unsigned)derived[2]);
    return 0;
}

int main(int argc, char **argv)
{
    uint32_t v[OPT_COUNT];
    es_cfg_target_t target;
    unsigned i;
    int a;

    if (argc < (2 * (int)OPT_COUNT) + 2) {
        return usage("too few arguments");
    }
    memset(&target, 0, sizeof target);
    for (i = 0u; i < (unsigned)OPT_COUNT; i++) {
        if (strcmp(argv[1u + 2u * i], opt_names[i]) != 0) {
            return usage("options not in the stated order");
        }
        if (is_list(i)) {
            if (parse_u32_list(argv[2u + 2u * i], lists[i]) != 0) {
                char msg[80];

                (void)snprintf(msg, sizeof msg, "option value not %u numbers 0 to 2^32 - 1, "
                               "comma separated", (unsigned)SPEED_COUNT);
                return usage(msg);
            }
        } else if (parse_u32(argv[2u + 2u * i], &v[i]) != 0) {
            return usage("option value not a number 0 to 2^32 - 1");
        }
    }
    if (v[OPT_REGION_BYTES] == 0u) {
        return usage("--region-bytes 0");
    }
    for (i = (unsigned)OPT_MAX_VL; i <= (unsigned)OPT_MAX_BODY; i++) {
        if ((v[i] == 0u) || (v[i] > ((i == (unsigned)OPT_MAX_VL) ? VL_CAP_MAX : CAP_MAX))) {
            return usage("a capacity not 1 to 65535 (--max-vl 1 to 65534)");
        }
    }
    target.ticks_per_ms = v[OPT_TPM];
    target.speeds = v[OPT_SPEEDS];
    target.networks = v[OPT_NETWORKS];
    target.platform.rx_ring_total = v[OPT_RX_RING_TOTAL];
    target.platform.rx_dma_bytes = v[OPT_RX_DMA_BYTES];
    rx_ring_total = v[OPT_RX_RING_TOTAL];
    /* one storage for every file: a check follows another one */
    fake_storage_init(v[OPT_MAX_VL], v[OPT_MAX_PORT], v[OPT_MAX_SCHED], v[OPT_MAX_MSG],
                      v[OPT_MAX_BODY]);
    target.storage = &fake_storage;
    target.t_ns = &cross_t_ns;
    target.r_ns = &cross_r_ns;
    for (a = (2 * (int)OPT_COUNT) + 1; a < argc; a++) {
        if (check_file(argv[a], v[OPT_REGION_BYTES], &target) != 0) {
            return EXIT_INPUT;
        }
    }
    return 0;
}
