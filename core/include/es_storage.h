/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Storage of core/ (es_storage): the type of every array of core/ whose number of elements follows
 * the configuration table, and es_storage_t, one typed pointer to each array and the capacities.
 * The board defines the arrays as static objects of its own and gives them by board_storage():
 * core/ has no size of its own, and nothing is allocated.
 *
 * Levels. Each member and array has one writer level, named at its declaration:
 * - start-up: the thread level before the first schedule entry is armed, constant afterwards;
 * - L3: the thread level (port API);
 * - L1: the schedule level, which may preempt L3 at any point.
 * Members of L3 and L1 get their first value at start-up. A member read by the other level is
 * volatile. Each member of a struct and each element of a ring is an object of its own, aligned for
 * its type and at most 32 bits wide: one load or store, so a struct may hold members of both levels
 * (the 64-bit counts: count64.h).
 *
 * Number of elements, ranges and use of the arrays: at es_storage_t below (LLR-CFG-052).
 */
#ifndef CORE_ES_STORAGE_H
#define CORE_ES_STORAGE_H

#include <stdbool.h>
#include <stdint.h>
#include "count64.h"
#include "netif.h"

/* Constants of the configuration table that size the types below (HLR-CFG-006, HLR-CFG-031). */
/* Implements: LLR-CFG-051 */
#define ES_CFG_NAME_BYTES     32u        /* port name field: 1 to 31 characters, NUL-padded */
#define ES_CFG_SUB_VL_MAX     4u         /* sub-VLs of a transmit VL at most (sub_vl_count) */

/* ----------------------------------------------- es_config: decoded tables, written at start-up */

/* Decoded VL record (HLR-CFG-005, HLR-CFG-031). */
/* Implements: LLR-CFG-034, LLR-CFG-051 */
typedef struct {
    uint16_t vl_id;
    uint16_t lmax;
    uint8_t dir;
    uint8_t bag_ms;
    uint8_t networks;
    uint8_t sub_vl_count;
    uint8_t src_partition;
    uint8_t rx_slots;                    /* reassembly slots of a receive VL (1 to 4), TX 0 */
} es_cfg_vl_t;

/* Decoded port record (HLR-CFG-006, HLR-CFG-041 to HLR-CFG-043). */
/* Implements: LLR-CFG-034, LLR-CFG-051 */
typedef struct {
    uint16_t max_msg;
    uint16_t queue_depth;
    uint16_t vl_index;
    uint16_t src_udp;
    uint16_t dst_udp;
    uint16_t dst_user_id;
    uint8_t mode;
    uint8_t dir;
    uint8_t partition;
    uint8_t sub_vl;
    uint8_t dst_kind;
    uint8_t dst_partition;
    char name[ES_CFG_NAME_BYTES];        /* 1 to 31 characters, NUL-terminated and NUL-padded */
} es_cfg_port_t;

/*
 * Decoded schedule entry (HLR-CFG-008); time_ticks: the time of the entry from the period start
 * in ticks, floor(time in us x ticks_per_ms / 1000) (HLR-CFG-024), below 128 x ticks_per_ms.
 */
/* Implements: LLR-CFG-034, LLR-CFG-051 */
typedef struct {
    uint32_t time_ticks;                 /* converted time from the period start */
    uint16_t vl_index;
    uint8_t actions;
} es_cfg_entry_t;

/* Working values of the table check per VL, used only during the check. */
/* Implements: LLR-CFG-051 */
typedef struct {
    uint32_t entries;                    /* TX entries of the VL (rule group 8) */
    uint32_t time_us;                    /* time of the previous entry of the VL (rule group 8) */
    uint16_t rx_msg;                     /* largest max_msg of its receive ports (rule group 9) */
    bool tx_port;                        /* the VL has a transmit port (rule group 7) */
} es_cfg_vl_work_t;

/* ------------------------------------------------------------- es_tx: frame start of a TX entry */

/* State of one transmit VL: frame in flight, sequence number and round robin. All members L1. */
/* Implements: LLR-CFG-051 */
typedef struct {
    uint32_t body_id;                    /* frame in flight: its body id */
    uint8_t nets;                        /* bit n: result on network n open; 0: none in flight */
    uint8_t sub;                         /* frame in flight: its sub-VL */
    uint8_t sn;                          /* sequence number of the next frame of the VL */
    uint8_t rr;                          /* sub-VL of the last finished frame */
} es_tx_vl_state_t;

/* Counts of one transmit VL (index = table VL index; 64 bits, read through count64_read()). All
 * members L1. */
/* Implements: LLR-CFG-051 */
typedef struct {
    count64_t not_started;               /* entries whose frame no network started (the
                                            message stays in its port) */
    count64_t uncertain;                 /* frames finished without a certain result (held, bus
                                            error, not ready, another code, network lost): perhaps
                                            not sent and not sent again; once per frame */
    count64_t not_sent[NETIF_COUNT];     /* frames started on the network and dropped unsent */
    count64_t skipped[NETIF_COUNT];      /* entries with a frame whose start on the network was
                                            skipped or refused (a lost network included) */
} es_tx_vl_counts_t;

/* -------------------------------------------------------- es_txport: transmit ports and sub-VLs */

/* Words of one port record (handoff between the levels: es_txport.c). */
/* Implements: LLR-CFG-051 */
typedef struct {
    /* start-up */
    uint8_t kind;                        /* transmit sampling port, transmit queuing port, none */
    uint16_t lv;                         /* layout VL index */
    uint32_t slot;                       /* sub-VL slot; 32 bits: above 65535 from VL 16384 on */
    uint32_t body0;                      /* first body of the port in its VL */
    uint32_t nb;                         /* bodies of the port */
    uint32_t use0;                       /* first element of its part of the use ring */
    /* L3 */
    volatile uint32_t pub;               /* published sampling message */
    uint32_t appended;                   /* order elements appended */
    uint32_t wi;                         /* write position in its part of the use ring */
    uint32_t wframes;                    /* frames written */
    uint32_t gen;                        /* generation of the last published message */
    /* L1 */
    volatile uint32_t sent;              /* published word marked sent */
    volatile uint32_t consumed;          /* order elements consumed */
    volatile uint32_t begun;             /* consumed, or one more while a message is started */
    uint32_t ri;                         /* read position in its part of the use ring */
    volatile uint32_t rframes;           /* frames marked sent */
    uint32_t stamp;                      /* order elements published before its place */
} es_txport_port_t;

/* Words of one sub-VL slot: its parts of the order ring and of the place ring. */
/* Implements: LLR-CFG-051 */
typedef struct {
    /* start-up */
    uint32_t obase;                      /* order ring: first element, number of elements */
    uint32_t ocap;
    uint32_t pbase;                      /* place ring: first element, number of elements */
    uint32_t pcap;
    /* L3 */
    uint32_t twi;                        /* order ring: write position */
    volatile uint32_t twc;               /* order elements published */
    /* L1 */
    uint32_t tri;                        /* order ring: read position */
    volatile uint32_t trc;               /* order elements taken */
    uint32_t phead;                      /* place ring: read position, elements used */
    uint32_t pcount;
} es_txport_sub_t;

/* ---------------------------------------------------------------------------------- the storage */

/*
 * The storage of core/: each pointer is the first element of an array of its own, never NULL, with
 * the number of elements of its capacity (below).
 *
 * Number of elements, by the index of an array:
 * - VL record index, or layout VL index (transmit VLs counted in table order): vl_cap;
 * - sub-VL slot, vl_index x ES_CFG_SUB_VL_MAX + sub_vl: ES_CFG_SUB_VL_MAX x vl_cap;
 * - port record index, and the places of the place ring: port_cap;
 * - working arrays of the duplicate rules of the table check: 2 x vl_cap (VL record indices) and
 *   2 x port_cap (port record indices), two halves of one element per record;
 * - schedule entry index: entry_cap;
 * - elements of the order ring of all sub-VLs: msg_cap;
 * - elements of the use ring of all transmit queuing ports: body_cap.
 * Ranges: vl_cap 1 to 65534 (0xFFFF is "no VL"), the other capacities 1 to 65535 (index fields of
 * 16 bits).
 *
 * Use. core/ alone writes the arrays and uses them only below the counts of the loaded table, which
 * the table check holds within the capacities; vl_sort and port_sort, which have two elements per
 * record, below twice the VL and the port count. It writes each element before it reads it and does
 * not rely on the content at start-up (a table check can run twice). The board only reads the array
 * needs, when core/ passes it to netif_tx_layout().
 */
/* Implements: LLR-CFG-051, LLR-CFG-052 */
typedef struct {
    /* vl_cap elements, index VL record */
    es_cfg_vl_t *vl;                     /* start-up */
    es_cfg_vl_work_t *vl_work;           /* start-up */
    uint32_t *span;                      /* start-up; es_sched: up(f(lmax)), kept after a start */
    es_tx_vl_state_t *tx_vl;             /* L1 */
    volatile es_tx_vl_counts_t *tx_vl_counts;  /* L1 */
    uint16_t *layout_vl;                 /* start-up; es_txport: layout VL index of the VL */
    /* vl_cap elements, index layout VL */
    netif_tx_vl_need_t *needs;           /* start-up; given to netif_tx_layout() as one array */
    uint32_t *body_id0;                  /* start-up; es_txport: body id of body 0 of the VL */
    /* ES_CFG_SUB_VL_MAX x vl_cap elements, index sub-VL slot */
    es_txport_sub_t *tx_sub;             /* per member */
    /* port_cap elements, index port record */
    es_cfg_port_t *port;                 /* start-up */
    es_txport_port_t *tx_port;           /* per member */
    /* entry_cap elements, index schedule entry */
    es_cfg_entry_t *entry;               /* start-up */
    /* working arrays of the duplicate rules of the table check, used only during the check */
    uint16_t *vl_sort;                   /* 2 x vl_cap elements, start-up: VL record indices */
    uint16_t *port_sort;                 /* 2 x port_cap elements, start-up: port record indices */
    /* rings, one part per sub-VL or port */
    volatile uint16_t *order_ring;       /* msg_cap elements, L3: port record indices */
    uint16_t *place_ring;                /* port_cap elements, L1: port record indices */
    volatile uint16_t *use_ring;         /* body_cap elements, L3: bodies of the queuing ports */
    /* capacities */
    uint32_t vl_cap;                     /* 1 to 65534 */
    uint32_t port_cap;                   /* 1 to 65535 */
    uint32_t entry_cap;                  /* 1 to 65535 */
    uint32_t msg_cap;                    /* 1 to 65535 */
    uint32_t body_cap;                   /* 1 to 65535 */
} es_storage_t;

/*
 * Returns the storage the board gives to core/: a constant object, the same on every call, not
 * NULL, with no pointer NULL. Its arrays are static objects of the board in read/write normal
 * memory that no DMA controller uses and no function of the board writes; the board only reads
 * needs, in netif_tx_layout(). Implemented by the board.
 * Callable at any level. Side effects: none.
 */
/* Implements: LLR-CFG-051 */
const es_storage_t *board_storage(void);

#endif /* CORE_ES_STORAGE_H */
