/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host test model of the netif and board services for the TX core integration test
 * (tests/core/test_es_tx_core.c): one controller per network with a mode (frame taken and sent,
 * not taken, taken and held, transmit error, not ready, bus error halt) and a link up or down
 * (down: a frame is taken and released as with a link, but is not on the wire), the start path of
 * netif.h (gate (B) at the start reference, replace of a frame not taken with the dropped report,
 * the previous frame check), the TX layout and its pieces, and the board services the TX core
 * calls (counter, schedule arm and pend, RX raise, watchdog, indication, idle, report, platform and
 * timing functions). Kept reset information and the publication barrier come from fake_board.c.
 * Every frame that leaves a controller is logged as on the wire, assembled from its three pieces at
 * the start.
 */
#ifndef TESTS_CORE_NETIF_MODEL_H
#define TESTS_CORE_NETIF_MODEL_H

#include <stdbool.h>
#include <stdint.h>
#include "board.h"
#include "netif.h"

#define MODEL_VLS          4u
#define MODEL_BODIES       64u
#define MODEL_BODY_BYTES   1504u
#define MODEL_WIRE_MAX     512u
#define MODEL_TX_M_NS      7000u         /* m of T(x) = f(x) + m, f(x) = 10000 + 80 x x ns */

/* Controller mode of a network: what happens to a frame it starts. */
typedef enum {
    MODEL_SEND = 0,                      /* taken and sent at once: left OK */
    MODEL_NOT_TAKEN,                     /* not taken: left NOT_TAKEN, replaced by the next start */
    MODEL_HELD,                          /* taken, not released: left TX_HELD, next start TX_HELD */
    MODEL_TX_ERROR,                      /* released with a transmit error (the model puts it on the
                                            wire): left TX_FAILED */
    MODEL_REFUSE,                        /* start NOT_READY, nothing changed: the frame started
                                            before keeps its left state */
    MODEL_BUS_ERROR                      /* start and left HW_ERROR (halted), then
                                            NOT_READY */
} model_mode_t;

/* Frame of the last start in the controller. */
typedef enum {
    MODEL_PENDING_NONE = 0,              /* none, or left */
    MODEL_PENDING_HELD,                  /* taken, not released */
    MODEL_PENDING_NOT_TAKEN,
    MODEL_PENDING_FAILED                 /* released with a transmit error */
} model_pending_t;

/* A frame on the wire. */
typedef struct {
    uint32_t net;
    uint32_t vl;                         /* layout VL index */
    uint32_t t_ref;                      /* start reference */
    uint16_t vl_id;                      /* destination MAC bytes 4, 5 */
    uint8_t iface;                       /* source MAC byte 5 */
    uint8_t sn;                          /* sequence number byte */
    uint32_t body_len;
    uint8_t body[32];                    /* first body bytes (IPv4 header, UDP header, data) */
} model_frame_t;

typedef struct {
    model_mode_t mode;
    int32_t start_rc;                    /* netif_start() result */
    bool ready;                          /* started, not stopped */
    bool no_link;                        /* link down: link read down, frames not on the wire */
    model_pending_t pending;
    uint32_t starts;                     /* netif_tx_start() calls */
    uint32_t accepted;                   /* starts that returned OK */
    uint32_t dropped;                    /* frames reported dropped */
    uint32_t late;                       /* starts refused TX_LATE */
    uint32_t no_wire;                    /* frames released without a link, not on the wire */
    uint32_t link_reads;
    uint32_t stops;
    uint32_t speed;                      /* speed of netif_start() */
} model_net_t;

extern model_net_t model_net[NETIF_COUNT];
extern model_frame_t model_wire[MODEL_WIRE_MAX];
extern uint32_t model_wire_count;

extern uint32_t model_now;               /* counter value */
extern uint32_t model_start_delay;       /* start reference = model_now + this */
extern uint32_t model_armed;             /* last armed value */
extern bool model_armed_valid;
extern uint32_t model_pends;             /* pends not yet run */
extern uint32_t model_rx_raised;         /* RX raises not yet run */
extern uint32_t model_kicks;
extern uint32_t model_wdog_ms;           /* 0: not started */
extern board_ind_t model_ind;
extern uint32_t model_ind_calls;
extern int32_t model_idle_code;          /* -1: not idle */
extern uint32_t model_idle_detail;
extern int32_t model_report_code;        /* -1: no report */
extern uint32_t model_report_detail;
extern int32_t model_layout_rc;
extern uint32_t model_layout_calls;
extern uint32_t model_layout_count;
extern netif_tx_vl_need_t model_needs[MODEL_VLS];

/* Defined by the test: called inside netif_stop(net), network not ready any more, its frame not yet
 * given up (the schedule level may preempt the stop here). */
void model_in_stop(netif_id_t net);

/* Reset to: every network in MODEL_SEND, starts OK, counter 1000, nothing armed or logged. */
void model_reset(void);

/* Frame last started on network net (netif_tx_start() returned OK). */
extern netif_tx_frame_t model_started[NETIF_COUNT];

/* The three pieces of that frame (the whole header and body piece, the sequence number byte) have
 * every byte they had at its start. */
bool model_pieces_same(uint32_t net);

/* Frames on the wire of network net from VL id vl_id (0xFFFF: any). */
uint32_t model_wire_n(uint32_t net, uint32_t vl_id);

#endif /* TESTS_CORE_NETIF_MODEL_H */
