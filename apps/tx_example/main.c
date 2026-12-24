/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Transmit example (bench image, not airborne): an End System that sends frames on three virtual
 * links. It needs the example configuration table in memory; the generator writes it:
 * python3 tools/tables/es_table_testdata/es_table_testdata.py OUTDIR --example
 *
 * main() brings up the board, checks the table, starts the End System, finds the three transmit
 * ports in the table by name and enters the main loop. The loop calls the application
 * es_app_entry() again and again, which writes readable text with a counter to the ports:
 *   FAST  sampling port, a short message every 2 ms;
 *   SLOW  sampling port, a short message every 4 ms;
 *   LONG  queuing port, 1200 bytes every 16 ms: two IP fragments, so two frames.
 * It only hands messages over. When a frame leaves is decided by the schedule in the table.
 *
 * The image prints one status line a second and runs until reset, with or without a link. main()
 * returns only when a step of the start failed (TXE_FAIL_*). A rejected table does not return: the
 * board prints the number of the broken rule and stays idle.
 */
#include <stdbool.h>
#include <stdint.h>
#include "board.h"
#include "console.h"
#include "es_config.h"
#include "es_main.h"
#include "es_start.h"
#include "es_txport.h"

/* Exit codes of main(): the step of the start that failed. */
#define TXE_FAIL_BOARD   ((int32_t)1)
#define TXE_FAIL_TABLE   ((int32_t)2)
#define TXE_FAIL_START   ((int32_t)3)

#define TXE_MS_PER_S     1000u
#define TXE_STATUS_MS    1000u      /* time between two status lines */
#define TXE_PORTS        ((uint32_t)(sizeof(txe_port) / sizeof(txe_port[0])))
#define TXE_LONG_BYTES   1200u      /* the longest message */
#define TXE_DIGITS       8u         /* digits of a counter */
#define TXE_COUNT_CHARS  10u        /* a counter as text: its digits, a blank, the end mark */

/* A counter is kept as decimal text: readable in a frame and on the console as it is. */
typedef struct {
    const char *name;               /* name of the port in the table */
    const char *text;               /* start of the message, the counter follows; may be "" */
    uint32_t bytes;                 /* message length, at most TXE_LONG_BYTES; text and counter
                                       repeat up to it */
    uint32_t every_ms;              /* time between two messages */
    uint32_t port;                  /* port index, found by name */
    uint32_t last;                  /* time of the last write, ticks */
    char count[TXE_COUNT_CHARS];    /* number of the next message */
} txe_port_t;

typedef struct {
    char written[TXE_COUNT_CHARS];  /* messages of all ports since the start */
    char refused[TXE_COUNT_CHARS];
} txe_total_t;

static txe_port_t txe_port[] = {
    { "FAST", "softes664 FAST ", 24u, 2u, 0u, 0u, "00000001 " },
    { "SLOW", "softes664 SLOW ", 24u, 4u, 0u, 0u, "00000001 " },
    { "LONG", "softes664 LONG ", TXE_LONG_BYTES, 16u, 0u, 0u, "00000001 " }
};
static txe_total_t txe_total = { "00000000 ", "00000000 " };
static uint32_t txe_status_last;    /* time of the last status line, ticks */

/* Adds 1 to a counter; after 99999999 it goes on with 0. */
static void txe_add_one(char *digits)
{
    uint32_t i = TXE_DIGITS;
    bool carry = true;

    while (carry && (i > 0u)) {
        i--;
        carry = (digits[i] == '9');
        if (carry) {
            digits[i] = '0';
        } else {
            digits[i]++;
        }
    }
}

/* Writes the next message of port p. The call never waits. A refused write is counted and the run
 * goes on: the message is lost, its number is used by the next one. A message longer than the buffer
 * is refused here; an empty text leaves the counter alone in the message. */
static void txe_write(txe_port_t *p)
{
    static uint8_t message[TXE_LONG_BYTES];
    const char *from = p->text;
    uint32_t i = 0u;
    uint32_t k;

    for (k = 0u; (k < p->bytes) && (k < TXE_LONG_BYTES); k++) {
        if (from[i] == '\0') {
            from = ((from == p->text) || (p->text[0] == '\0')) ? p->count : p->text;
            i = 0u;
        }
        message[k] = (uint8_t)from[i];
        i++;
    }
    if ((p->bytes <= TXE_LONG_BYTES)
        && (es_txport_write(p->port, message, p->bytes) == ES_TXPORT_RC_OK)) {
        txe_add_one(p->count);
        txe_add_one(txe_total.written);
    } else {
        txe_add_one(txe_total.refused);
    }
}

/* Finds the ports in the table; messages and status lines are timed from now on. */
static void txe_find_ports(void)
{
    const uint32_t now = board_time_now();
    uint32_t i;

    txe_status_last = now;
    for (i = 0u; i < TXE_PORTS; i++) {
        txe_port[i].last = now;
        if (es_txport_find(txe_port[i].name, &txe_port[i].port) != ES_TXPORT_RC_OK) {
            txe_port[i].port = ES_TXPORT_NONE;      /* no such index: every write is refused */
            console_put("tx_example: no such port in the table: ");
            console_put(txe_port[i].name);
            console_put("\n");
        }
    }
}

/* One step of the application, called by the main loop of the End System. It must return soon: the
 * receive service, which the schedule starts, checks when the main loop last came round. When that is
 * more than 128 ms ago it stops the End System, and the watchdog resets the board. */
void es_app_entry(void)
{
    const uint32_t ticks_per_ms = board_time_hz() / TXE_MS_PER_S;
    const uint32_t now = board_time_now();
    uint32_t i;

    for (i = 0u; i < TXE_PORTS; i++) {
        const uint32_t every = txe_port[i].every_ms * ticks_per_ms;

        if ((now - txe_port[i].last) >= every) {
            txe_port[i].last += every;
            txe_write(&txe_port[i]);
        }
    }
    if ((now - txe_status_last) >= (TXE_STATUS_MS * ticks_per_ms)) {
        txe_status_last += TXE_STATUS_MS * ticks_per_ms;
        console_put("tx_example: ");
        console_put(txe_total.written);
        console_put("messages written, ");
        console_put(txe_total.refused);
        console_put("refused\n");
    }
}

int main(void)
{
    const char *failed = "the board did not start";
    int32_t rc = TXE_FAIL_BOARD;

    if (board_init() == BOARD_RC_OK) {
        console_put("\ntx_example: checking the configuration table\n");
        failed = "no checked configuration table";
        rc = TXE_FAIL_TABLE;
        if (es_config_init() == ES_CFG_RC_OK) {
            failed = "the End System did not start";
            rc = TXE_FAIL_START;
            if (es_start() == ES_START_RC_OK) {
                console_put("tx_example: started, sending until reset\n");
                txe_find_ports();
                es_main();                          /* no return */
            }
        }
    }
    console_put("tx_example: stopped: ");
    console_put(failed);
    console_put("\n");
    console_flush();
    return rc;
}
