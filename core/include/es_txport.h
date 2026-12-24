/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Transmit port write and frame memory of the TX core (es_txport; ARINC 664 P7-1 3.2.6.1, 3.3.1,
 * 3.3.3.2, 3.4.1.4, 3.4.1.5). A write builds the message, with its IPv4 and UDP headers and as
 * fragments when it is longer than one frame, in body pieces of the TX layout (netif.h) and
 * publishes it. The schedule level takes the ready frame of a sub-VL, reports its flight and marks
 * it sent. Each port has so many bodies that a write it accepts always finds free ones, whatever
 * the networks still read (LLR-TX-030).
 *
 * Levels: the port API runs at the thread level (L3); es_txport_ready(), es_txport_flight(),
 * es_txport_sent(), es_txport_take() and es_txport_release() run at the schedule level (L1), which
 * may preempt the thread level at any point; es_txport_init(), es_txport_needs() and
 * es_txport_layout_vl() run at the thread level at start-up before the first schedule entry is
 * armed. Every word shared between the levels has one writer level (es_txport.c).
 */
#ifndef CORE_ES_TXPORT_H
#define CORE_ES_TXPORT_H

#include <stdbool.h>
#include <stdint.h>
#include "netif.h"

/* Port API result codes. */
/* Implements: LLR-TX-038 */
enum {
    ES_TXPORT_RC_OK        = 0,
    ES_TXPORT_RC_BAD_PORT  = -1,         /* not a port index, or not a transmit sampling or
                                            queuing port */
    ES_TXPORT_RC_BAD_ARG   = -2,         /* NULL pointer */
    ES_TXPORT_RC_BAD_LEN   = -3,         /* length 0 or above max_msg of the port */
    ES_TXPORT_RC_OVERFLOW  = -4,         /* queuing port holds queue_depth messages not started */
    ES_TXPORT_RC_NOT_FOUND = -5          /* no port of that name */
};

/* No layout VL (es_txport_layout_vl()), no body taken (es_txport_take()). */
#define ES_TXPORT_NONE  0xFFFFFFFFu

/* Ready frame of a sub-VL: the frame to start (layout VL index, body index of that VL, body
 * length) and the body id to give to es_txport_take(). */
typedef struct {
    netif_tx_frame_t frame;
    uint32_t body_id;
} es_txport_frame_t;

/*
 * Port API. Called only by the application at the thread level (from es_app_entry() of the main
 * loop, after start-up), one call at a time; each call does its work at once or returns an error,
 * without waiting on hardware or on another level.
 */
/* Implements: LLR-TX-049 */

/*
 * Find a port of the table by name: writes its index (the port record index) to *port and returns
 * ES_TXPORT_RC_OK when a port's name equals the NUL-terminated string at name; ES_TXPORT_RC_BAD_ARG
 * when name or port is NULL; ES_TXPORT_RC_NOT_FOUND otherwise (also before a passed table check).
 * Reads name no further than its first NUL byte, its first byte that differs from the port name
 * and its 32nd byte. Ports of both directions are found: a receive port gives the application its
 * port index for the later receive port API; es_txport_write() refuses a receive port with
 * ES_TXPORT_RC_BAD_PORT.
 */
int32_t es_txport_find(const char *name, uint32_t *port);

/*
 * Write the message of len bytes at data to the transmit port port. Check order, each with no
 * effect: port not below port_count, or not a transmit sampling or queuing port (a receive or SAP
 * port; SAP transmission is not implemented yet, rule 0x199) (ES_TXPORT_RC_BAD_PORT); data
 * NULL (ES_TXPORT_RC_BAD_ARG); len 0 or above max_msg of the port (ES_TXPORT_RC_BAD_LEN); a queuing
 * port holding queue_depth or more messages not yet started (ES_TXPORT_RC_OVERFLOW). Otherwise the
 * message is built (IPv4 and UDP headers, padding, IP fragments) into free bodies of the port and
 * published for the schedule level: a sampling message replaces the published message of the port
 * not yet marked sent (a frame of it in flight goes on unchanged, es_txport_sent()); all frames of
 * a queuing message become ready together. Returns ES_TXPORT_RC_OK. data is read only during the
 * call. A queuing message does not count any more from the first start of one of its frames on, so
 * a queue_depth of 1 can fill every slot of the VL; it counts again when no network that started
 * that frame took it and no earlier fragment is marked sent (es_txport_flight()). It then keeps its
 * place, and for a while the port may hold queue_depth + 1 messages not started: writes are
 * refused, no message is lost.
 */
int32_t es_txport_write(uint32_t port, const uint8_t *data, uint32_t len);

/*
 * Start-up (thread level, after the table check, before the TX layout): sets the initial state
 * of es_txport from the checked table: no port has a ready frame, every sub-VL FIFO empty, no body
 * taken, IP identification 0; numbers the transmit VLs in table order (layout VL index) and
 * computes the body pieces of each transmit VL (es_txport_needs()). With invalid tables: no VL and
 * no port.
 */
void es_txport_init(void);

/*
 * Needs of the TX layout: writes the number of transmit VLs to *count (not when count is NULL) and
 * returns the array of their needs in layout VL order (networks of the VL, body pieces, lmax - 19
 * bytes each), for netif_tx_layout(); with a count of 0 the returned pointer is not valid. Valid
 * after es_txport_init(). Side effects: none.
 */
const netif_tx_vl_need_t *es_txport_needs(uint32_t *count);

/*
 * Layout VL index of table VL vl_index (transmit VLs counted in table order), or ES_TXPORT_NONE for
 * a receive VL or an index at or above vl_count. Side effects: none.
 */
uint32_t es_txport_layout_vl(uint32_t vl_index);

/*
 * Schedule level. Ready frame of sub-VL sub_vl of table VL vl_index: the frame of its ports first
 * in publication order not marked sent (a replaced sampling message keeps the place of the one it
 * replaced; the places given by es_txport_sent() count from that call). It keeps its place until
 * es_txport_sent(), whatever is written meanwhile. Writes it to *frame and returns true; returns
 * false, writing nothing, when the sub-VL has none or frame is NULL. Constant time. Side effects:
 * none.
 */
bool es_txport_ready(uint32_t vl_index, uint32_t sub_vl, es_txport_frame_t *frame);

/*
 * Schedule level. Report the flight of the ready frame of sub-VL sub_vl of table VL vl_index
 * (es_txport_ready()): in_flight true when it was started on at least one network, false when every
 * network that started it reported it not taken (no es_txport_sent() then). A queuing message
 * counts as started, and no longer against the queue_depth of its port (es_txport_write()), from
 * true on; false takes that back unless an earlier fragment of the message is marked sent. The
 * ready frame does not change. Nothing for a sampling port, without a ready frame and out of range.
 * Constant time.
 */
void es_txport_flight(uint32_t vl_index, uint32_t sub_vl, bool in_flight);

/*
 * Schedule level. Mark the frame with body id body_id, presented by es_txport_ready() of this
 * sub-VL and reported in flight (es_txport_flight()), sent: a network that started it gave a result
 * other than not taken, so it was sent or possibly sent. Call it before es_txport_release() of that
 * body, with no other sent mark in the sub-VL in between. The body stays taken until that release,
 * which may come much later when the result is not certain. The frame leaves the sub-VL; a queuing
 * message leaves its port with its last frame. A sampling port gets a new place behind the messages
 * published until now when it was written after the frame was presented (the newer message, once);
 * else it has no ready frame until its next write. A frame that no network that started it took is
 * not marked: its place then presents the same, or the newer, message. Nothing when the sub-VL has
 * no ready frame. Constant time.
 *
 * es_txport_sent() is called only at the schedule level (es_tx), for a frame that es_txport_ready()
 * of the same sub-VL presented and that was sent or possibly sent, once per frame, and no other
 * frame of the sub-VL is marked sent in between; so the port it marks is the head that presented
 * the frame.
 */
void es_txport_sent(uint32_t vl_index, uint32_t sub_vl, uint32_t body_id);

/*
 * Schedule level. Mark body body_id (es_txport_frame_t) taken by network net, until
 * es_txport_release(net), also after its sent mark: the thread level writes no message into a body
 * taken by any network. Nothing for net not below NETIF_COUNT. Constant time.
 */
void es_txport_take(netif_id_t net, uint32_t body_id);

/*
 * Schedule level. Release the body taken by network net (none taken afterwards): only when net
 * reads it no more (frame released or removed unsent, or the lost network stopped). Nothing for net
 * not below NETIF_COUNT. Constant time.
 */
void es_txport_release(netif_id_t net);

#endif /* CORE_ES_TXPORT_H */
