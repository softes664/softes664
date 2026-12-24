/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Configuration table (es_config): format constants, field values and check result codes of the
 * ES configuration table, the decoded (native) tables, the start-up check es_config_check() and
 * its start-up glue es_config_init() (HLR-CFG).
 *
 * The table is loaded beside the image, not linked into it, and does not depend on the board: its
 * times are microseconds. Whether this board can run it is checked against the platform values and
 * the timing functions of the board; the times become ticks of the board counter after the check.
 *
 * Names: functions es_config_*, types es_cfg_*_t and constants ES_CFG_* (short module prefix, as
 * GIC_ in gic_calc.h and WDOG_ in wdog_calc.h).
 *
 * No size of its own: the counts and the queues of a table are limited by the capacities of the
 * storage (0x140, 0x141, 0x142, 0x19A), its transmit frame memory by the board at start-up
 * (netif_tx_layout(), 0x197).
 */
#ifndef CORE_ES_CONFIG_H
#define CORE_ES_CONFIG_H

#include <stdint.h>
#include "board.h"
#include "es_storage.h"
#include "netif.h"

/* Format constants (HLR-CFG-003, HLR-CFG-004, HLR-CFG-008, HLR-CFG-009, HLR-CFG-037): sizes in
 * bytes. */
/* Implements: LLR-CFG-001 */
#define ES_CFG_MAGIC          0x45534354u /* "ESCT" */
#define ES_CFG_VERSION        5u         /* format_version accepted (exact match) */
#define ES_CFG_HEADER_BYTES   64u
#define ES_CFG_VL_BYTES       16u        /* one VL record */
#define ES_CFG_PORT_BYTES     56u        /* one port record */
#define ES_CFG_ENTRY_BYTES    8u         /* one schedule entry */
#define ES_CFG_PERIOD_US      128000u    /* the schedule period in us */
#define ES_CFG_CRC_START      16u        /* first byte covered by the CRC */
#define ES_CFG_NO_VL          0xFFFFu    /* vl_index of an entry without the TX action */
#define ES_CFG_NETWORKS       2u         /* networks A and B (bits 0, 1; elements of j_ns) */
#define ES_CFG_RX_BUF_BYTES   1536u      /* one receive buffer of the ES core */

/* Field values (HLR-CFG-005, HLR-CFG-008, HLR-CFG-029, HLR-CFG-041, HLR-CFG-042): one enumeration
 * per field; the networks and actions fields are bit masks. */
/* Implements: LLR-CFG-002 */
enum {
    ES_CFG_DIR_TX         = 1,           /* dir of a VL or port: transmit */
    ES_CFG_DIR_RX         = 2            /* receive */
};

/* Implements: LLR-CFG-002 */
enum {
    ES_CFG_MODE_SAMPLING  = 1,           /* port mode */
    ES_CFG_MODE_QUEUING   = 2,
    ES_CFG_MODE_SAP       = 3            /* service access point: checked; transmit SAP
                                            not implemented yet, rejected by 0x199 */
};

/* Implements: LLR-CFG-002 */
enum {
    ES_CFG_DST_MULTICAST  = 1,           /* dst_kind: 224.224.vl_id */
    ES_CFG_DST_UNICAST    = 2            /* dst_kind: 10.x of dst_user_id, dst_partition */
};

/* Implements: LLR-CFG-002 */
enum {
    ES_CFG_LATE_CONTINUE  = 1,           /* late_reaction: continue and report */
    ES_CFG_LATE_ACCIDENT  = 2            /* late_reaction: accident path */
};

/* Bits of the networks and actions fields (every entry has at least one action bit). */
/* Implements: LLR-CFG-002 */
#define ES_CFG_NET_A          1u         /* networks bit: network A */
#define ES_CFG_NET_B          2u         /* networks bit: network B */
#define ES_CFG_NET_ALL        (ES_CFG_NET_A | ES_CFG_NET_B)  /* every networks bit */
#define ES_CFG_ACT_TX         1u         /* actions bit: start a frame of the entry's VL */
#define ES_CFG_ACT_RX         2u         /* actions bit: raise the RX service */
#define ES_CFG_ACT_ALL        (ES_CFG_ACT_TX | ES_CFG_ACT_RX)  /* every actions bit */

/*
 * Check rules: code reported with board_idle() for the first failed rule, 0x100 + 16 x group + n
 * (HLR-CFG-013 to HLR-CFG-021, HLR-CFG-023, HLR-CFG-032 to HLR-CFG-037); the detail is
 * (index1 << 16) | index2 as stated per rule. Group 0 (board requirements, detail 0) is checked by
 * es_config_init() before the table; es_config_check() reports groups 1 to 9.
 * The codes of rules that no longer exist are not used again: 0x130, 0x131, 0x150, 0x153 to 0x156,
 * 0x166, 0x169, 0x176, 0x17F to 0x183, 0x187, 0x189, 0x18A, 0x18C to 0x18E, 0x190, 0x191.
 * 0x140, 0x141 and 0x142 compare with the capacities of the storage. 0x198 (transmit VL without a
 * transmit port of any mode), 0x199 (transmit SAP port; only as long as SAP transmission is not
 * implemented) and 0x19A (message and body elements of the storage) are the last rules of group 7,
 * with the next free codes after 0x197.
 */
/* Implements: LLR-CFG-003 */
enum {
    ES_CFG_RULE_BOARD_TIME      = 0x100, /* group 0: board_time_hz() 0 or not a multiple of
                                            1000 */
    ES_CFG_RULE_BOARD_WDOG      = 0x101, /* wdog_ms of board_platform() below 256 */
    ES_CFG_RULE_REGION_SIZE     = 0x110, /* group 1: size */
    ES_CFG_RULE_TOTAL_SIZE      = 0x111,
    ES_CFG_RULE_MAGIC           = 0x120, /* group 2: identity and integrity */
    ES_CFG_RULE_VERSION         = 0x121,
    ES_CFG_RULE_HEADER_SIZE     = 0x122,
    ES_CFG_RULE_CRC             = 0x123,
    ES_CFG_RULE_SPEED           = 0x132, /* group 3: speed not 10, 100 or 1000, or not in the
                                            ES set */
    ES_CFG_RULE_HDR_RESERVED    = 0x133, /* reserved header field (offset 27, 28 or 32) not 0 */
    ES_CFG_RULE_VL_COUNT        = 0x140, /* group 4: counts and layout */
    ES_CFG_RULE_PORT_COUNT      = 0x141,
    ES_CFG_RULE_SCHED_COUNT     = 0x142,
    ES_CFG_RULE_LAYOUT          = 0x143,
    ES_CFG_RULE_VL_COUNT_ZERO   = 0x144, /* vl_count 0: a table without any VL */
    ES_CFG_RULE_MAC_CONST       = 0x151, /* group 5: global values */
    ES_CFG_RULE_IP_TTL          = 0x152,
    ES_CFG_RULE_LATE_REACTION   = 0x157, /* late_reaction not 1 or 2 */
    ES_CFG_RULE_LATE_M          = 0x158, /* late_m 0 */
    ES_CFG_RULE_ACCIDENT_LIMIT  = 0x159, /* accident_limit 0 */
    ES_CFG_RULE_VL_DIR          = 0x160, /* group 6: VL records */
    ES_CFG_RULE_VL_LMAX         = 0x161,
    ES_CFG_RULE_VL_BAG          = 0x162,
    ES_CFG_RULE_VL_NETWORKS     = 0x163, /* not 1, 2 or 3, or a network not configured */
    ES_CFG_RULE_VL_SUB_VL       = 0x164,
    ES_CFG_RULE_VL_PARTITION    = 0x165,
    ES_CFG_RULE_VL_RESERVED     = 0x167,
    ES_CFG_RULE_VL_ID_DUP       = 0x168,
    ES_CFG_RULE_VL_RX_SLOTS     = 0x16B, /* rx_slots: RX not 1 to 4, TX not 0 */
    ES_CFG_RULE_PORT_MODE       = 0x170, /* group 7: port records */
    ES_CFG_RULE_PORT_NAME       = 0x171,
    ES_CFG_RULE_PORT_DIR        = 0x172,
    ES_CFG_RULE_PORT_VL         = 0x173,
    ES_CFG_RULE_PORT_MAX_MSG    = 0x174,
    ES_CFG_RULE_PORT_DEPTH      = 0x175,
    ES_CFG_RULE_PORT_UDP        = 0x177,
    ES_CFG_RULE_PORT_PARTITION  = 0x178,
    ES_CFG_RULE_PORT_SUB_VL     = 0x179,
    ES_CFG_RULE_PORT_DST        = 0x17A,
    ES_CFG_RULE_PORT_RESERVED   = 0x17B, /* reserved port byte (offset 14 or 19 to 23) not 0 */
    ES_CFG_RULE_PORT_NAME_DUP   = 0x17C,
    ES_CFG_RULE_PORT_TX_DUP     = 0x17D,
    ES_CFG_RULE_PORT_RX_DUP     = 0x17E,
    ES_CFG_RULE_ACTIONS         = 0x184, /* group 8: schedule entries */
    ES_CFG_RULE_ENTRY_RESERVED  = 0x185,
    ES_CFG_RULE_ENTRY_VL        = 0x186,
    ES_CFG_RULE_SPACING         = 0x188, /* entry of a VL less than BAG after the previous entry
                                            of that VL, cyclic over the period */
    ES_CFG_RULE_VL_ENTRIES      = 0x18B,
    ES_CFG_RULE_ENTRY_TIME      = 0x18F, /* time above 127999 us or not above the time of the
                                            entry before it */
    ES_CFG_RULE_TX_SPACING      = 0x192, /* group 9: board feasibility; TX entry closer to the
                                            previous TX entry than T(lmax of the VL of that
                                            previous TX entry), cyclic */
    ES_CFG_RULE_ENTRY_SPACING   = 0x193, /* entry closer to the entry before it than T(0),
                                            cyclic */
    ES_CFG_RULE_RX_ROOM         = 0x194, /* no RX entry, or the smallest room between RX entries
                                            not above R(1) (R(0) without a receive VL) */
    ES_CFG_RULE_RX_LOAD         = 0x195, /* receive frames between RX entries above K */
    ES_CFG_RULE_RX_BUFFERS      = 0x196, /* receive buffers above the RX DMA area of the board */
    ES_CFG_RULE_TX_MEM          = 0x197, /* transmit frame memory of the table does not fit the
                                            board's (netif_tx_layout() at start-up, es_start) */
    ES_CFG_RULE_VL_NO_PORT      = 0x198, /* a transmit VL without a transmit port of any mode
                                            (sampling, queuing, SAP; group 7, after 0x17E) */
    ES_CFG_RULE_TX_SAP          = 0x199, /* a transmit SAP port (group 7, after 0x198; SAP
                                            transmission is not implemented yet) */
    ES_CFG_RULE_TX_STORAGE      = 0x19A  /* the transmit ports need more message elements than
                                            msg_cap of the storage (detail 0), or their queuing
                                            ports more body elements than body_cap (detail 1;
                                            group 7, last, after 0x199) */
};

/* Status codes of es_config_check(). */
/* Implements: LLR-CFG-003 */
enum {
    ES_CFG_RC_OK          = 0,           /* every rule passed: tables valid */
    ES_CFG_RC_REJECTED    = -1,          /* a rule failed: rule and detail in the result */
    ES_CFG_RC_BAD_ARG     = -2           /* target, result, target t_ns, target r_ns or target
                                            storage NULL, a NULL pointer in that storage, or
                                            target ticks_per_ms not 1 to 4294967: nothing
                                            checked or written */
};

/*
 * Decoded header (HLR-CFG-004, HLR-CFG-029, HLR-CFG-030, HLR-CFG-038); speed in Mb/s;
 * ticks_per_ms is the factor of the conversion of the table times into ticks (HLR-CFG-024).
 * Values the ES derives from the checked table: j_ns[n], the transmit lateness bound J of network
 * n in ns (n 0 network A, 1 network B; HLR-CFG-027), and k, the RX frame limit K (HLR-CFG-028).
 * The decoded VL, port and schedule entry records: es_storage.h.
 */
/* Implements: LLR-CFG-005 */
typedef struct {
    uint32_t config_id;
    uint32_t crc32;
    uint32_t bsp_id;                     /* BSP ID of the BSP file the table was built with */
    uint32_t ticks_per_ms;               /* ticks per millisecond used for the conversion */
    uint32_t mac_const;
    uint32_t speed_mbps;                 /* link speed of networks A and B: 10, 100 or 1000 */
    uint32_t k;                          /* RX frame limit K */
    uint32_t j_ns[ES_CFG_NETWORKS];      /* transmit lateness bound J per network, ns */
    uint16_t user_id;
    uint8_t late_reaction;               /* ES_CFG_LATE_CONTINUE or ES_CFG_LATE_ACCIDENT */
    uint8_t late_m;                      /* consecutive late entries that trigger the reaction */
    uint8_t accident_limit;              /* accident reset limit */
    uint8_t ip_ttl;
    uint8_t ip_tos;
    uint32_t vl_count;
    uint32_t port_count;
    uint32_t sched_count;
} es_cfg_global_t;

/*
 * Values of this executable and board the check compares the table against (platform values of
 * HLR-CFG): the ticks of board_time_now() per millisecond (board_time_hz() / 1000, 1 to 4294967),
 * the ES set of link speeds as NETIF_SPEED_* bits (netif_supported_speeds()), the configured
 * networks, bit n for network n as in the networks field of a VL record (netif_configured()), the
 * platform characterization (board_platform()), the storage of core/ (board_storage(): the arrays
 * the check decodes into, and the capacities, which limit the counts of the table and the message
 * and body elements its transmit ports need; neither it nor a pointer in it may be NULL) and the
 * board timing functions: t_ns(x, s) = T(x) in ns at link speed index s for x = 0 or 64 to 1518
 * (board_tx_time_ns()) and r_ns(k, s) = R(k) in ns at link speed index s for k = 0 to platform
 * rx_ring_total (board_rx_time_ns()); s 0, 1 or 2 for 10, 100 or 1000 Mb/s. Function pointers keep
 * the check a pure function (a host test gives its own T and R); neither may be NULL.
 */
/* Implements: LLR-CFG-006, LLR-CFG-035 */
typedef struct {
    uint32_t ticks_per_ms;
    uint32_t speeds;
    uint32_t networks;
    board_platform_t platform;
    const es_storage_t *storage;
    uint32_t (*t_ns)(uint32_t x, uint32_t s);
    uint32_t (*r_ns)(uint32_t k, uint32_t s);
} es_cfg_target_t;

/* Result of a rejected check: rule code (ES_CFG_RULE_*) and detail (index1 << 16) | index2. */
/* Implements: LLR-CFG-006 */
typedef struct {
    int32_t rule;
    uint32_t detail;
} es_cfg_result_t;

/*
 * Check the configuration table of region_bytes bytes at table against the rules of HLR-CFG-013 to
 * HLR-CFG-021 and HLR-CFG-032 to HLR-CFG-037, in their order, with the values of target; decode it
 * while checking (times in us); after the last rule passed, convert every entry time into ticks
 * with m = target ticks_per_ms: the time t in us of each entry (0 to 127999) becomes C = floor(t x
 * m / 1000) = (t / 1000) x m + ((t % 1000) x m) / 1000 ticks (rounded down, at most one tick early,
 * no accumulation: each time is from the period start; exact when m is a multiple of 1000). The
 * decoded tables are invalid from the call on and valid after it only when ES_CFG_RC_OK is
 * returned. They lie in the arrays vl, port and entry of target storage; vl_work, vl_sort and
 * port_sort hold working values. Written are only elements below the counts of the table (vl_sort
 * and port_sort: below twice the VL and the port count), after rule group 4 passed. Reads
 * at most region_bytes bytes at table, and none beyond byte 63 before the size rule passed; table
 * NULL is checked as a region of 0 bytes.
 * Precondition: table is NULL or points to region_bytes readable bytes (any alignment) that do not
 * change during the call (written before it, e.g. by the loader before the start-up): the rules
 * and the decoded tables are of the bytes read, a byte changed during the call can be decoded
 * other than the CRC covered it. total_size is read once, so the CRC and the layout rule never
 * use a value above the one the size rule bounded. The object target storage points to stays
 * unchanged, and its arrays vl, port and entry are written by no one else, as long as the decoded
 * tables are used.
 * Time bounded by the limits of the counts and by region_bytes (HLR-CFG-022): the CRC rule covers
 * up to total_size <= region_bytes bytes before the counts are compared with their limits.
 * Returns ES_CFG_RC_OK (every rule passed; *result not written), ES_CFG_RC_REJECTED (*result =
 * the first failed rule and its detail) or ES_CFG_RC_BAD_ARG (target, result, target t_ns, target
 * r_ns, target storage or a pointer in that storage NULL; nothing checked, nothing written into the
 * storage, the decoded tables invalid), also when target ticks_per_ms is 0 or above 4294967 (no
 * board counter of 32 bits gives such a value; nothing read).
 * Called at the thread level, while the schedule is not running.
 */
int32_t es_config_check(const uint8_t *table, uint32_t region_bytes,
                        const es_cfg_target_t *target, es_cfg_result_t *result);

/*
 * Start-up glue. First the board requirements (rule group 0, HLR-CFG-023), before any byte of the
 * table is read: board_time_hz() a multiple of 1000 and not 0, else board_idle() with
 * ES_CFG_RULE_BOARD_TIME and detail 0; then wdog_ms of board_platform() 256 or more, else
 * board_idle() with ES_CFG_RULE_BOARD_WDOG and detail 0. Then take the configuration region
 * (board_config_area()), the ES set of link speeds (netif_supported_speeds()), the configured
 * networks (netif_configured()) and the storage of core/ (board_storage()) and apply the check of
 * es_config_check() to the table, with target ticks_per_ms = board_time_hz() / 1000, the platform
 * values of board_platform() and the board timing functions board_tx_time_ns() and
 * board_rx_time_ns() as t_ns and r_ns.
 * Returns ES_CFG_RC_OK when every rule passed (tables valid, times in ticks; no netif call other
 * than the two queries, the caller then starts the networks with the link speed of the table,
 * netif_start(), and the watchdog with wdog_ms, board_wdog_start()), after calling
 * board_warn_bsp_id(table bsp_id, platform bsp_id) once when the BSP ID of the table differs from
 * bsp_id of board_platform() (a warning only, never for a rejected table).
 * Otherwise calls board_idle() with the rule code and detail of the first failed rule, which does
 * not return on a board: the safe idle state without reset (console report, board indication
 * BOARD_IND_CONFIG_ERROR), no network started (netif_start() is not called), the watchdog not
 * started (board_wdog_start() is not called). Should board_idle() return, es_config_init() returns
 * ES_CFG_RC_REJECTED (tables invalid): the caller must then start no network, no watchdog and no
 * schedule. The same when the board gives no usable storage (board_storage() NULL or a pointer in
 * it NULL, against es_storage.h: the check answers ES_CFG_RC_BAD_ARG and reads no table byte):
 * board_idle(0, 0), code 0 because no rule failed, then ES_CFG_RC_REJECTED. Called once at the
 * thread level after board_init() and before any netif_start(), the board_wdog_start() and the
 * first board_sched_arm().
 */
int32_t es_config_init(void);

/*
 * Decoded tables (valid only after a check that returned ES_CFG_RC_OK, see es_config_check()).
 * es_config_global(): the header values, or NULL while the tables are invalid.
 * es_config_vl(i), es_config_port(i), es_config_entry(i): record i, or NULL while the tables are
 * invalid or when i is not lower than vl_count, port_count or sched_count.
 * Callable at any level. Side effects: none.
 */
const es_cfg_global_t *es_config_global(void);
const es_cfg_vl_t *es_config_vl(uint32_t index);
const es_cfg_port_t *es_config_port(uint32_t index);
const es_cfg_entry_t *es_config_entry(uint32_t index);

#endif /* CORE_ES_CONFIG_H */
