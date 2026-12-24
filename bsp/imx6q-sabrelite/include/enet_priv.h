/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
#ifndef BSP_ENET_PRIV_H
#define BSP_ENET_PRIV_H

/*
 * Internal header of the ENET driver (module enet, split over enet.c, enet_phy.c, enet_tx_queue.c
 * and enet_tx_start.c): register addresses, driver state and the functions the files share. Not
 * included outside these files. Public interface: enet.h.
 */
#include <stdbool.h>
#include <stdint.h>
#include "enet_ring.h"

/* ENET registers (RM 23.5). RDAR (receive) is deliberately not defined: never written. */
/* Implements: LLR-ENET-018 */
#define ENET_BASE           0x02188000u
#define ENET_EIR            (ENET_BASE + 0x004u)
#define ENET_EIMR           (ENET_BASE + 0x008u)
#define ENET_TDAR           (ENET_BASE + 0x014u)
#define ENET_ECR            (ENET_BASE + 0x024u)
#define ENET_MMFR           (ENET_BASE + 0x040u)
#define ENET_MSCR           (ENET_BASE + 0x044u)
#define ENET_RCR            (ENET_BASE + 0x084u)
#define ENET_TCR            (ENET_BASE + 0x0C4u)
#define ENET_PALR           (ENET_BASE + 0x0E4u)
#define ENET_PAUR           (ENET_BASE + 0x0E8u)
#define ENET_TFWR           (ENET_BASE + 0x144u)
#define ENET_TDSR           (ENET_BASE + 0x184u)

/* Driver lifecycle: one state, so "ready" and "startable" can never both hold. */
typedef enum {
    ENET_ST_IDLE = 0,       /* never initialised, failed init, stopped or halted: enet_init() */
    ENET_ST_STARTABLE,      /* initialised successfully, not yet started, stopped or halted */
    ENET_ST_READY           /* started and not stopped, halted or initialised again */
} enet_lifecycle_t;

/* Transmit path of the current start (LLR-ENET-077): open until the first enet_tx_submit() or
 * enet_tx_start() that reaches its ready check with the driver ready. */
typedef enum {
    ENET_PATH_OPEN = 0,     /* set by enet_init() and enet_start() */
    ENET_PATH_SUBMIT,       /* enet_tx_submit(), enet_tx_poll() */
    ENET_PATH_START         /* enet_tx_start(), enet_tx_left() */
} enet_path_t;

/* Driver state. state is shared between the thread level (enet_link() reads it, enet_stop() writes
 * it) and the schedule level (enet_tx_start(), enet_tx_left() read it, the bus error halt writes
 * it), so it is volatile: it is written at run time only to ENET_ST_IDLE, at the schedule
 * level only by the bus error halt, and the binding's stop mark keeps the start path off before
 * enet_stop() writes it. enet_link() writes no member: the link state is not kept (LLR-ENET-062).
 * The other members change at the schedule level only while the driver is ready, or at the thread
 * level only behind the stop mark. */
typedef struct {
    enet_ring_t ring;
    uint32_t speed_mbps;    /* link speed of the last successful enet_start() */
    uint32_t start_pos;     /* start path: ring position of the next started frame */
    uint32_t last_pos;      /* start path: ring position of the last started frame */
    volatile enet_lifecycle_t state; /* ENET_ST_IDLE in .bss: never initialised */
    enet_path_t path;       /* transmit path of this start */
    bool started;           /* start path: a last started frame is recorded (last_pos valid) */
    bool tdar_outstanding;  /* a published descriptor still needs its TDAR write */
    bool ring_valid;        /* ring set up by the last init: MAC to stop */
} enet_state_t;

extern enet_state_t enet_drv;

/* DSB, then L2 Cache Sync bounded by ENET_SYNC_TIMEOUT_US: earlier writes visible to the DMA.
 * True when the sync completed (enet.c). */
bool enet_sync_writes(void);

/* PHY board wiring (enet_phy.c), steps of enet_init() (and of the failure paths of enet_init()
 * and enet_start() for the reset line): ENET clock gate on; ENET pin multiplexing and pads; cold
 * PHY reset with the strap levels (bounded waits); PHY reset line driven low (no wait); interrupts
 * off, events cleared and MDC set from the IPG clock (ENET_RC_OK, or ENET_RC_MDIO_TIMEOUT when no
 * MDC divider fits). Register writes only, no driver state. */
void enet_phy_clock_gate(void);
void enet_phy_pin_mux(void);
void enet_phy_reset(void);
void enet_phy_hold_reset(void);
int32_t enet_phy_mdc_setup(void);

/* True when a frame is recorded as the last started one since the last enet_start() and its third
 * descriptor shows it not released (R set or BDU clear: held, or not taken) (enet_tx_start.c);
 * reads descriptor memory only. */
bool enet_tx_start_unreleased(void);

#endif /* BSP_ENET_PRIV_H */
