/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Generic network interface API (netif): the only network interface the End System stack uses.
 * Implemented in bsp/ by one binding module per hardware configuration (part files allowed), with
 * direct calls to the network drivers; selected at build time (make CONFIG=<name>).
 * Lengths are frame lengths without the FCS (the MAC appends it).
 * Calls run on core 0. netif_init() only from board_init() (board.h); netif_tx_layout() and
 * netif_start() at the thread level, from the core/ start-up (after the configuration table check,
 * with the link speed of the table) and from bench images, before the first schedule entry is
 * armed. The execution levels of the other calls follow the includes (LLR-NETIF-046); the network
 * state and the check order precede netif_init(), the link and the transmit path netif_tx_submit().
 */
#ifndef CORE_NETIF_H
#define CORE_NETIF_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Execution levels (board.h): netif_tx_start() and netif_tx_left() run at the schedule level (the
 * schedule handler of core/) and may preempt netif_link() and netif_stop() at the thread level on
 * any network; the binding makes each of these calls behave as if the two calls ran one after the
 * other, the preempting one first or the preempted one first, each with the result and the effect
 * it has alone. The piece pointer functions (netif_tx_hdr(), netif_tx_sn(), netif_tx_body()),
 * netif_supported_speeds() and netif_configured() are callable at any level. No other netif call
 * runs at two levels at the same time. netif_fatal_stop() only from the fatal and exit paths of the
 * board (board_fatal(), board.h, and the board support package's exception, bring-up failure and
 * exit paths), which may preempt any of them, also before netif_init().
 */
/* Implements: LLR-NETIF-046 */

/* Network identifier. */
/* Implements: LLR-NETIF-001 */
typedef uint32_t netif_id_t;

#define NETIF_A      ((netif_id_t)0u)
#define NETIF_B      ((netif_id_t)1u)
#define NETIF_COUNT  2u

/* Status codes. The value -6 is retired: do not give it to a new code. */
/* Implements: LLR-NETIF-002 */
#define NETIF_RC_OK                 ((int32_t)0)
#define NETIF_RC_NOT_CONFIGURED     ((int32_t)-1)   /* valid network, no driver bound */
#define NETIF_RC_BAD_NET            ((int32_t)-2)   /* net >= NETIF_COUNT */
#define NETIF_RC_BAD_ARG            ((int32_t)-3)   /* NULL pointer, or speed not in the ES set */
#define NETIF_RC_BAD_LEN            ((int32_t)-4)   /* frame length out of range, not queued */
#define NETIF_RC_QUEUE_FULL         ((int32_t)-5)   /* frame not taken now, not queued: retry */
#define NETIF_RC_NOT_READY          ((int32_t)-7)   /* not started, stopped or halted */
#define NETIF_RC_DELAYED            ((int32_t)-8)   /* queued, hand-over to the MAC delayed */
#define NETIF_RC_INIT_FAILED        ((int32_t)-9)   /* a configured network failed to initialise */
#define NETIF_RC_HW_ERROR           ((int32_t)-10)  /* halted or start failed: not ready */
#define NETIF_RC_LINK_READ_FAILED   ((int32_t)-11)  /* link state could not be read */
#define NETIF_RC_STOP_ABORTED       ((int32_t)-12)  /* stopped, untransmitted frames discarded */
#define NETIF_RC_TX_HELD            ((int32_t)-13)  /* last started frame not released */
#define NETIF_RC_TX_FAILED          ((int32_t)-14)  /* last started frame left with a TX error */
#define NETIF_RC_TX_LATE            ((int32_t)-15)  /* start reference past the deadline */
#define NETIF_RC_TX_NOT_TAKEN       ((int32_t)-16)  /* last started frame not taken: replaced */
#define NETIF_RC_NO_MEMORY          ((int32_t)-17)  /* TX layout does not fit the board memory */

/* Accepted frame lengths without FCS (64..1518 bytes on the wire). */
/* Implements: LLR-NETIF-003 */
#define NETIF_FRAME_MIN_BYTES  60u
#define NETIF_FRAME_MAX_BYTES  1514u

/* Link speed bits: the ES set of link speeds (netif_supported_speeds()) is a combination. */
/* Implements: LLR-NETIF-029 */
#define NETIF_SPEED_10    0x1u   /* 10 Mb/s full duplex */
#define NETIF_SPEED_100   0x2u   /* 100 Mb/s full duplex */
#define NETIF_SPEED_1000  0x4u   /* 1000 Mb/s full duplex */

/* Transmit error flags in netif_tx_status_t.errors. */
/* Implements: LLR-NETIF-004 */
#define NETIF_TXERR_UNDERRUN        0x1u
#define NETIF_TXERR_LATE_COLLISION  0x2u
#define NETIF_TXERR_RETRY_LIMIT     0x4u
#define NETIF_TXERR_BUS_ERROR       0x8u

/* Frame of the start path in three pieces, named by indices of the TX layout (netif_tx_layout()):
 * the frame on network net is the NETIF_HDR_BYTES bytes of the header piece of (vl, net), the first
 * body_len bytes of body piece body of vl and the one byte of the sequence number piece of
 * (vl, net), in this order (the controller appends the FCS); 15 + body_len bytes without the FCS.
 * core/ writes the bytes through the piece pointers (netif_tx_hdr(), netif_tx_body(),
 * netif_tx_sn()) and knows no address, offset or alignment: the board places the pieces. */
/* Implements: LLR-NETIF-032 */
#define NETIF_HDR_BYTES  14u

/* Implements: LLR-NETIF-032 */
typedef struct {
    uint32_t vl;            /* VL index of the TX layout (below its vl_count) */
    uint32_t body;          /* body piece index of that VL (below its bodies) */
    uint32_t body_len;      /* number of body bytes sent (at most body_bytes of the VL) */
} netif_tx_frame_t;

/* Size limits of a body piece: NETIF_FRAME_MIN_BYTES and NETIF_FRAME_MAX_BYTES minus the header
 * and the sequence number byte. */
/* Implements: LLR-NETIF-042 */
#define NETIF_BODY_MIN_BYTES  45u
#define NETIF_BODY_MAX_BYTES  1499u

/* Need of one VL of the TX layout: core/ says what it needs, the board places it. */
/* Implements: LLR-NETIF-042 */
typedef struct {
    uint32_t networks;      /* bit n set for each network n the VL is sent on */
    uint32_t bodies;        /* number of body pieces of the VL (1 or more) */
    uint32_t body_bytes;    /* size of each body piece in bytes */
} netif_tx_vl_need_t;

/* Result of netif_tx_poll(). */
typedef struct {
    uint32_t completed;  /* frames completed in the reporting period */
    uint32_t pending;    /* frames queued and not yet completed */
    uint32_t errors;     /* NETIF_TXERR_* flags seen in the reporting period */
} netif_tx_status_t;

/*
 * Network state: a configured network is initialised (not ready, startable) from a netif_init()
 * that initialises it successfully until the first of: a netif_start() on it that returns
 * NETIF_RC_OK or NETIF_RC_HW_ERROR, a later netif_init() that does not initialise it successfully,
 * a netif_stop() on it. It is ready (started) from a netif_start() on it that returns NETIF_RC_OK
 * until the first of: a later netif_init() (which leaves it initialised or, on failure, not ready),
 * a netif_stop() on it, a netif_tx_poll(), netif_tx_start() or netif_tx_left() on it that returns
 * NETIF_RC_HW_ERROR. In any other case it is not ready and not startable: before its first
 * successful initialisation, after a failed initialisation, a failed start (NETIF_RC_HW_ERROR), a
 * stop or a reported halt; only a successful netif_init() makes it startable again. A bus error
 * halt of the interface does not by itself end the ready state: it ends when a call reports it
 * (netif_tx_poll() in the queue path, netif_tx_start() or netif_tx_left() in the start path). The
 * link speed of a network is the one of the last netif_start() on it that returned NETIF_RC_OK;
 * netif_init() sets no link speed. The reporting period of a network, over which netif_tx_poll()
 * counts completed frames and collects error flags, starts at each netif_init() that initialises it
 * successfully and at each netif_tx_poll() on it that writes *status: frames completed and flags
 * seen before a netif_stop() or netif_init() on it and not yet reported by a poll are not reported
 * by any later call (and are not counted as discarded).
 * Check order: when several conditions hold, a function returns the code of the first one in the
 * check order given in its comment, with no effect other than the one its comment defines for that
 * code; in addition, a netif_tx_submit() that passes its network, length, pointer and ready checks
 * completes an earlier DELAYED hand-over, also when it then returns NETIF_RC_QUEUE_FULL.
 */

/*
 * Initialise every configured network, in the order A, B; each one is attempted even when an
 * earlier one failed. A network that was ready is stopped first as by netif_stop() (the frame being
 * sent ends whole within a bounded wait, frames not sent by then are discarded); completed frames
 * and error flags not yet reported by a poll are not reported (a new reporting period starts, see
 * above). Transmission is not enabled: each successfully initialised network is left initialised,
 * not ready until netif_start(). No link speed is set: netif_start() applies it.
 * A network whose initialisation fails is not ready and not startable afterwards, also when it
 * was ready before. No argument and no check: each configured network is initialised whatever its
 * state. Waits on hardware (bounded); called only by board_init(), before any interrupt is unmasked
 * and while the schedule is stopped: core/ never calls it at run time (no re-initialisation while
 * the schedule runs).
 * Returns NETIF_RC_OK when all configured networks are initialised, else NETIF_RC_INIT_FAILED.
 */
int32_t netif_init(void);

/*
 * Link: no transmit call looks at the link and none is refused, delayed or held back for it. A
 * frame that the controller sends while there is no link is taken, released and reported as with a
 * link, and is not on the wire; no call is needed when the link comes back. The moment of sending
 * decides, not that of the call: a frame queued without a link that the controller sends only after
 * the link is back, because other frames are sent before it or its hand-over was delayed
 * (NETIF_RC_DELAYED, completed by a later netif_tx_submit() or netif_tx_poll()), is on the wire.
 * netif_link() reads the link at the call, for diagnosis only; the interface keeps no link state.
 * Transmit path: a ready network keeps, until it is no longer ready, the transmit path of the first
 * call on it of netif_tx_submit() or netif_tx_start() that passed the checks before the ready check
 * of its order: the queue path (netif_tx_submit(), netif_tx_poll(): frames copied and queued,
 * completion reported by poll) or the start path (netif_tx_start(), netif_tx_left(): one frame of
 * three pieces at a time, sent from the TX layout, left state per network). The functions of the
 * other path treat the network as not ready (NETIF_RC_NOT_READY). A netif_init() and netif_start()
 * set the path again.
 */

/*
 * Queue a frame of len bytes for transmission on network net, after the frames already queued.
 * The frame is copied: the caller's memory is free on return. Returns at once (no wait for
 * transmission; at most the driver's bounded cache sync waits).
 * Returns NETIF_RC_OK (queued and handed to the MAC), NETIF_RC_DELAYED (queued, hand-over
 * completed by a later submit or poll), NETIF_RC_BAD_LEN, NETIF_RC_QUEUE_FULL (no free transmit
 * entry, or the driver could not take the frame within its bounded wait; retry after a poll),
 * NETIF_RC_NOT_READY, NETIF_RC_BAD_ARG, NETIF_RC_BAD_NET or NETIF_RC_NOT_CONFIGURED; nothing is
 * queued for any code other than OK and DELAYED. Check order: net not lower than NETIF_COUNT
 * (BAD_NET), network not configured (NOT_CONFIGURED), len out of
 * NETIF_FRAME_MIN_BYTES..NETIF_FRAME_MAX_BYTES (BAD_LEN, whatever frame and the network state),
 * frame NULL (BAD_ARG, whatever the network state), network not ready (NOT_READY), no free entry
 * (QUEUE_FULL). A call rejected by one of the first five checks does not complete an earlier
 * DELAYED hand-over; a call that passes them completes it (also when it then returns QUEUE_FULL)
 * unless the driver's bounded cache sync does not complete either, which leaves it to the next
 * such call.
 */
int32_t netif_tx_submit(netif_id_t net, const uint8_t *frame, uint32_t len);

/*
 * Report transmit progress of network net in *status: frames completed and error flags seen in the
 * reporting period (since the later of the last successful netif_init() of the network and the
 * previous poll on it that wrote *status), frames still pending. Returns at once.
 * Returns NETIF_RC_OK, NETIF_RC_HW_ERROR (first poll after the interface halted on a bus error:
 * NETIF_TXERR_BUS_ERROR set; the frames still pending, also those submitted after the halt, are
 * not transmitted; later calls return NETIF_RC_NOT_READY until netif_init() and netif_start(),
 * which core/ does not call at run time: for core/ the network stays halted until the next board
 * reset), NETIF_RC_NOT_READY,
 * NETIF_RC_BAD_ARG, NETIF_RC_BAD_NET or NETIF_RC_NOT_CONFIGURED; status is written only for OK
 * and HW_ERROR.
 * Check order: net not lower than NETIF_COUNT (BAD_NET), network not configured
 * (NOT_CONFIGURED), status NULL (BAD_ARG, whatever the network state), network not ready
 * (NOT_READY), bus error halt not yet reported (HW_ERROR). A poll rejected by one of the first
 * four checks leaves the halt report to a later poll; a netif_stop() or netif_init() before that
 * poll ends the halt without the report. A poll rejected by one of those checks or returning
 * HW_ERROR does not complete a DELAYED hand-over.
 */
int32_t netif_tx_poll(netif_id_t net, netif_tx_status_t *status);

/*
 * Start the frame of the three pieces of *frame on network net at once (start path, see the
 * transmit path above), unless it is late: right before the start command to the controller of
 * network net the function reads the counter of board_time_now() (the start reference); when that
 * value minus deadline (signed, modulo 2^32) is 0 or less, the frame is handed to the controller
 * for transmission now and *t_ref gets the start reference; else nothing is started
 * (NETIF_RC_TX_LATE: gate (B) at the start reference). A frame is never queued for later: for any
 * code other than NETIF_RC_OK no transmission of the frame is started, nothing is left queued and
 * *t_ref is not changed.
 * Frame not taken: when the interface can tell that the controller has not taken the frame last
 * started on net (netif_tx_left() NETIF_RC_TX_NOT_TAKEN) and the checks up to the previous frame
 * check pass, that frame is removed so that the controller never transmits it, the new frame taking
 * its place (also when the call then returns NETIF_RC_QUEUE_FULL or NETIF_RC_TX_LATE);
 * netif_tx_left() then treats the removed frame as never started. *dropped gets 1 when the call
 * removed such a frame, else 0, at every return after the argument checks (not written for BAD_NET,
 * NOT_CONFIGURED and BAD_ARG). An interface that cannot tell never returns NETIF_RC_TX_NOT_TAKEN
 * and writes 0 whenever it writes *dropped.
 * Content: when netif_tx_left() on that network returns NETIF_RC_OK for a started frame, the
 * controller completed the frame with the bytes the pieces held at the call, followed by a valid
 * FCS, provided the caller did not write them meanwhile. OK says nothing about the arrival of the
 * frame on the link or at a receiver. NETIF_RC_TX_NOT_TAKEN says that no part of the frame was or
 * will be sent. After any other result the frame may have been sent whole, in part or not at all (a
 * receiver drops a partial frame by its FCS).
 * Pieces: the caller's writes to the pieces made before the call are ordered before the controller
 * reads the pieces; the caller needs no barrier of its own. No piece memory of a started frame is
 * read after netif_tx_left() on that network returned NETIF_RC_OK or NETIF_RC_TX_FAILED or a later
 * netif_tx_start() reported the frame dropped, while netif_tx_left() returns NETIF_RC_TX_NOT_TAKEN
 * for it, or after a netif_stop() or netif_init() call.
 * Returns NETIF_RC_OK (started, *t_ref written), NETIF_RC_BAD_NET, NETIF_RC_NOT_CONFIGURED,
 * NETIF_RC_BAD_ARG, NETIF_RC_BAD_LEN, NETIF_RC_NOT_READY (also a network in the queue path),
 * NETIF_RC_HW_ERROR (the interface halted on a bus error: the network is not ready afterwards, see
 * netif_tx_poll() for the recovery), NETIF_RC_TX_HELD (the previous frame not released and not
 * known to be not taken, see netif_tx_left()), NETIF_RC_QUEUE_FULL (frame not taken at once within
 * the driver's bounded wait, nothing started) or NETIF_RC_TX_LATE (late at the start reference,
 * nothing started). Check order, each without any other effect (HW_ERROR: the network state change
 * above; *dropped and the removal above): net not lower than NETIF_COUNT (BAD_NET), network not
 * configured (NOT_CONFIGURED), frame, t_ref or dropped NULL, no TX layout, vl or body not in the
 * layout, net not a network of vl, or body_len above its body_bytes (BAD_ARG), 15 + body_len lower
 * than NETIF_FRAME_MIN_BYTES or greater than NETIF_FRAME_MAX_BYTES (BAD_LEN), network not ready
 * (NOT_READY), interface halted on a bus error (HW_ERROR), previous frame not released and not
 * known to be not taken (TX_HELD), frame not taken at once (QUEUE_FULL), late (TX_LATE). A transmit
 * error of the previous frame does not refuse the start, nor does a previous frame reported
 * NETIF_RC_TX_NOT_TAKEN (it is replaced).
 * Constant time: bounded independently of the frames transmitted before, no loop over frames or
 * descriptors; the only waits on hardware are the bounded memory syncs of the driver.
 */
int32_t netif_tx_start(netif_id_t net, const netif_tx_frame_t *frame, uint32_t deadline,
                       uint32_t *t_ref, uint32_t *dropped);

/*
 * State of the frame last started by netif_tx_start() on network net since its last netif_start()
 * and not dropped (start path): NETIF_RC_OK when there is none or it left the controller without a
 * transmit error (with or without a link); NETIF_RC_TX_NOT_TAKEN when the interface can tell that
 * the controller has not taken it (the next netif_tx_start() that passes its checks up to the
 * previous frame check replaces it unsent and reports it dropped); NETIF_RC_TX_HELD when it is not
 * released and not known to be not taken; NETIF_RC_TX_FAILED when it left with a transmit error.
 * "Left" = released by the controller, which reads none of its pieces any more. TX_HELD is a
 * hardware fault when asked at or after the time board_tx_frame_ns() (board.h) gives for the frame
 * (gates (A) and (C)); before that a frame in flight reads so too. OK and TX_FAILED stay until the
 * next accepted netif_tx_start() on that network. The answer is of a moment not before the call,
 * also against a value of the counter (board_time_now()) the caller read before the call.
 * Changes no state but that of HW_ERROR.
 * Returns also NETIF_RC_BAD_NET, NETIF_RC_NOT_CONFIGURED, NETIF_RC_NOT_READY (also a network in
 * the queue path) or NETIF_RC_HW_ERROR (the interface halted on a bus error: the network is not
 * ready afterwards, see netif_tx_poll() for the recovery).
 * Check order, each without any other effect (HW_ERROR: the network state change above): net not
 * lower than NETIF_COUNT (BAD_NET), network not configured (NOT_CONFIGURED), network not ready
 * (NOT_READY), interface halted on a bus error (HW_ERROR), then the state above.
 * Constant time: bounded independently of the frames transmitted before, no loop over frames or
 * descriptors, no wait on hardware.
 */
int32_t netif_tx_left(netif_id_t net);

/*
 * Place the TX layout: for each VL v below vl_count, for each network n of vls[v].networks, one
 * header piece of NETIF_HDR_BYTES bytes and one sequence number piece of 1 byte, and vls[v].bodies
 * body pieces of vls[v].body_bytes bytes, in memory every configured network can transmit from, no
 * two pieces overlapping. The layout VL index is v. The piece memory is not cleared: the caller
 * writes every piece before it is transmitted.
 * Returns NETIF_RC_OK (placed), NETIF_RC_BAD_ARG, NETIF_RC_NOT_READY or NETIF_RC_NO_MEMORY (the
 * pieces do not fit the board memory: nothing placed).
 * Check order, each without any effect: vls NULL, vl_count 0, or for some VL below vl_count and N
 * networks 0 or with a bit of a network that is not configured (netif_configured()), bodies 0, or
 * body_bytes outside NETIF_BODY_MIN_BYTES..NETIF_BODY_MAX_BYTES (BAD_ARG); a call that returned
 * NETIF_RC_OK since the last board reset (NOT_READY: one layout per board reset); vl_count above N
 * or the pieces do not fit (NO_MEMORY). N is the number of smallest needs (one network, one body of
 * NETIF_BODY_MIN_BYTES) whose pieces fit the board memory, at least 1: more VLs never fit, so no
 * need from vls[N] on is read.
 * Called once at the thread level at start-up, after the configuration table check and before the
 * first netif_start().
 */
int32_t netif_tx_layout(const netif_tx_vl_need_t *vls, uint32_t vl_count);

/*
 * Piece pointers of the TX layout: the first byte of the header piece of (vl, net), of the
 * sequence number piece of (vl, net) and of body piece body of vl; NULL when there is no TX layout,
 * vl is not below its vl_count, net is not a network of vl, or body is not below the bodies of vl.
 * No hardware access, constant time, callable at any level.
 */
uint8_t *netif_tx_hdr(uint32_t vl, netif_id_t net);
uint8_t *netif_tx_sn(uint32_t vl, netif_id_t net);
uint8_t *netif_tx_body(uint32_t vl, uint32_t body);

/*
 * Read the link state of network net from the PHY at the call (bounded MDIO accesses; call at a low
 * rate). *up is true only for a full-duplex link at the link speed of the last netif_start() on
 * network net that returned NETIF_RC_OK. For diagnosis only: the state is not kept and no other
 * call depends on it.
 * Returns NETIF_RC_OK, NETIF_RC_LINK_READ_FAILED (*up false), NETIF_RC_NOT_READY, NETIF_RC_BAD_ARG,
 * NETIF_RC_BAD_NET or NETIF_RC_NOT_CONFIGURED; *up is not changed for the last four.
 * Check order: net not lower than NETIF_COUNT (BAD_NET), network not configured
 * (NOT_CONFIGURED), up NULL (BAD_ARG, whatever the network state), network not ready
 * (NOT_READY), link state not readable (LINK_READ_FAILED).
 */
int32_t netif_link(netif_id_t net, bool *up);

/*
 * Start network net at the link speed mbps in Mb/s (10, 100 or 1000, full duplex), which must be
 * in the ES set of link speeds (netif_supported_speeds()); the network must be initialised and not
 * started (see the network state above). The speed is applied first (PHY at that fixed speed
 * without auto-negotiation, then the MAC speed), then transmission is enabled; the network is ready
 * afterwards, at that speed until the next netif_init(), also after a link loss (no further call is
 * needed for the link to return). The link partner needs the same fixed speed in full duplex. The
 * link is not waited for (netif_link() reads it).
 * Waits on hardware (bounded PHY management accesses and a PHY settle time). Called at the thread
 * level, before the first board_sched_arm() of a schedule that uses network net, so that no
 * schedule handler using it runs during the waits (core/: once per network at start-up, after the
 * configuration table check, with the link speed of the table).
 * Returns NETIF_RC_OK, NETIF_RC_BAD_ARG (mbps not in the ES set: no hardware access, nothing
 * changed, a startable network stays startable), NETIF_RC_NOT_READY (network not initialised,
 * already started, stopped, halted, failed to initialise or failed to start: nothing changed,
 * netif_init() needed unless already started), NETIF_RC_HW_ERROR (the speed could not be applied:
 * transmission not enabled, the network not ready and not startable, netif_init() needed),
 * NETIF_RC_BAD_NET or NETIF_RC_NOT_CONFIGURED.
 * Check order: net not lower than NETIF_COUNT (BAD_NET), network not configured
 * (NOT_CONFIGURED), mbps not in the ES set (BAD_ARG, whatever the network state), network not
 * startable (NOT_READY), speed not applied (HW_ERROR).
 */
int32_t netif_start(netif_id_t net, uint32_t mbps);

/*
 * Stop transmission on network net: no further frame is accepted, the frame being sent ends whole
 * within a bounded wait (frames queued behind it may be sent in it), the frames not transmitted by
 * then are discarded (one not known to have ended has failed; still being sent, it is cut). Frames
 * completed and error flags seen before the stop and not yet reported by a poll are not reported (a
 * frame known to have ended in the wait is not counted as discarded). The network is not ready and
 * not startable afterwards until netif_init().
 * Check order: net not lower than NETIF_COUNT (BAD_NET), network not configured
 * (NOT_CONFIGURED); no other check: a configured network is stopped in any state: never
 * initialised, initialised, ready, halted or not ready; a network not started returns NETIF_RC_OK
 * (nothing to discard).
 * Returns NETIF_RC_OK (nothing discarded), NETIF_RC_STOP_ABORTED (frames discarded),
 * NETIF_RC_BAD_NET or NETIF_RC_NOT_CONFIGURED.
 */
int32_t netif_stop(netif_id_t net);

/*
 * ES set of link speeds: the link speeds at which every configured network can be started, one
 * set for the whole End System (networks A and B run at one speed), as a non-zero combination of
 * NETIF_SPEED_10, NETIF_SPEED_100 and NETIF_SPEED_1000. A constant of the hardware configuration:
 * no hardware access, no state read or changed, callable at any level, in any network state, also
 * before netif_init().
 */
uint32_t netif_supported_speeds(void);

/*
 * Configured networks: bit n (1u << n) set for each configured network n (bit 0 NETIF_A, bit 1
 * NETIF_B), at least one bit set. A constant of the hardware configuration: no hardware access, no
 * state read or changed, callable at any level, in any network state, also before netif_init().
 */
uint32_t netif_configured(void);

/*
 * Fatal-error transmit stop, for the fatal and exit paths of the board only (board_fatal(),
 * board.h, and the board support package's exception, bring-up failure and exit paths): on every
 * configured network, frames whose reading by the controller began before the stop took effect (the
 * one being sent among them, if any) may still be sent, each whole, none cut; no other frame is
 * started until the next netif_init(). The other queued frames, and frames submitted later, are not
 * transmitted and not reported. No wait on hardware, no change of the network state (see above) and
 * no result. Callable at any level, also when it preempts another netif call (the fatal and exit
 * paths do not return to it), and also before netif_init(): then it has no effect (no network
 * transmits before it).
 */
void netif_fatal_stop(void);

#endif /* CORE_NETIF_H */
