/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Configuration table check, module es_config, port part (es_config_priv.h): rule group 7 without
 * the transmit storage rule (es_config_board.c): the port records (decoding into the storage, the
 * field and record rules 0x170 to 0x17B), the duplicate rules 0x17C to 0x17E, a transmit VL
 * without a transmit port 0x198 and a transmit SAP port 0x199. Thread level, start-up only. Every
 * loop is bounded by a count checked in rule group 4 or by a fixed count.
 */
#include <stdbool.h>
#include <stdint.h>
#include "es_config.h"
#include "es_config_priv.h"
#include "es_byteorder.h"

/* Port record field offsets, relative to the record (HLR-CFG-006, HLR-CFG-041 to HLR-CFG-043). */
#define PORT_MAX_MSG        0u
#define PORT_DEPTH          2u
#define PORT_VL_INDEX       4u
#define PORT_SRC_UDP        6u
#define PORT_DST_UDP        8u
#define PORT_DST_USER_ID    10u
#define PORT_MODE           12u
#define PORT_DIR            13u
#define PORT_RESERVED14     14u     /* reserved byte, 0 */
#define PORT_PARTITION      15u
#define PORT_SUB_VL         16u
#define PORT_DST_KIND       17u
#define PORT_DST_PART       18u
#define PORT_RESERVED       19u     /* reserved bytes 19 to 23 */
#define PORT_RESERVED_BYTES 5u
#define PORT_NAME           24u     /* name bytes 24 to 55 */

/* Ranges (HLR-CFG-006, HLR-CFG-016, HLR-CFG-017). */
#define MSG_MAX_BYTES       8192u   /* max_msg of a queuing or SAP port */
#define NAME_CHAR_MIN       0x21u   /* port name characters: printable ASCII without space */
#define NAME_CHAR_MAX       0x7Eu

/* Decode the port record at rec into port (the name as its 32 bytes). */
/* Implements: LLR-CFG-025 */
static void decode_port(const uint8_t *rec, es_cfg_port_t *port)
{
    uint32_t k;

    port->max_msg = es_be_u16(&rec[PORT_MAX_MSG]);
    port->queue_depth = es_be_u16(&rec[PORT_DEPTH]);
    port->vl_index = es_be_u16(&rec[PORT_VL_INDEX]);
    port->src_udp = es_be_u16(&rec[PORT_SRC_UDP]);
    port->dst_udp = es_be_u16(&rec[PORT_DST_UDP]);
    port->dst_user_id = es_be_u16(&rec[PORT_DST_USER_ID]);
    port->mode = es_be_u8(&rec[PORT_MODE]);
    port->dir = es_be_u8(&rec[PORT_DIR]);
    port->partition = es_be_u8(&rec[PORT_PARTITION]);
    port->sub_vl = es_be_u8(&rec[PORT_SUB_VL]);
    port->dst_kind = es_be_u8(&rec[PORT_DST_KIND]);
    port->dst_partition = es_be_u8(&rec[PORT_DST_PART]);
    for (k = 0u; k < ES_CFG_NAME_BYTES; k++) {
        port->name[k] = (char)es_be_u8(&rec[PORT_NAME + k]);
    }
}

/* Returns true when the 32 name bytes at name are 1 to 31 bytes of 0x21 to 0x7E followed by bytes
 * 0 only (at least one 0 byte). */
/* Implements: LLR-CFG-021.2 */
static bool name_ok(const uint8_t *name)
{
    bool ok = (es_be_u8(&name[0]) != 0u);
    bool ended = false;     /* first 0 byte seen */
    uint32_t k;

    for (k = 0u; k < ES_CFG_NAME_BYTES; k++) {
        uint32_t c = es_be_u8(&name[k]);
        if (ended) {
            if (c != 0u) {
                ok = false;
            }
        } else if (c == 0u) {
            ended = true;
        } else if ((c < NAME_CHAR_MIN) || (c > NAME_CHAR_MAX)) {
            ok = false;
        } else {
            /* a name character */
        }
    }
    return ok && ended;
}

/* First failed rule of a port record among mode, name, dir and vl_index, or ES_CONFIG_RULE_PASS. */
/* Implements: LLR-CFG-021.1, LLR-CFG-021.2, LLR-CFG-021.3, LLR-CFG-021.4 */
static int32_t port_rule_kind(const es_cfg_port_t *port, const uint8_t *rec)
{
    int32_t rule = ES_CONFIG_RULE_PASS;

    if ((port->mode < (uint8_t)ES_CFG_MODE_SAMPLING) || (port->mode > (uint8_t)ES_CFG_MODE_SAP)) {
        rule = ES_CFG_RULE_PORT_MODE;
    } else if (!name_ok(&rec[PORT_NAME])) {
        rule = ES_CFG_RULE_PORT_NAME;
    } else if ((port->dir != (uint8_t)ES_CFG_DIR_TX) && (port->dir != (uint8_t)ES_CFG_DIR_RX)) {
        rule = ES_CFG_RULE_PORT_DIR;
    } else if ((port->vl_index >= es_config_cfg_global.vl_count) ||
               (es_config_cfg_store->vl[port->vl_index].dir != port->dir)) {
        rule = ES_CFG_RULE_PORT_VL;
    } else {
        /* every rule passed: rule stays ES_CONFIG_RULE_PASS */
    }
    return rule;
}

/* src_udp: transmit not 0, receive 0; dst_udp: transmit SAP 0 (given per message), else not 0. */
/* Implements: LLR-CFG-021.7 */
static bool udp_ok(const es_cfg_port_t *port)
{
    bool tx = (port->dir == (uint8_t)ES_CFG_DIR_TX);
    bool tx_sap = tx && (port->mode == (uint8_t)ES_CFG_MODE_SAP);
    bool src_ok = tx ? (port->src_udp != 0u) : (port->src_udp == 0u);
    bool dst_ok = tx_sap ? (port->dst_udp == 0u) : (port->dst_udp != 0u);

    return src_ok && dst_ok;
}

/* First failed rule of a port record among max_msg, queue_depth (sampling 0, queuing and SAP 1 to
 * 65535, the end of its u16 field) and the UDP ports, or ES_CONFIG_RULE_PASS (vl_index valid). */
/* Implements: LLR-CFG-021.5, LLR-CFG-021.6, LLR-CFG-021.7 */
static int32_t port_rule_size(const es_cfg_port_t *port)
{
    const bool sampling = (port->mode == (uint8_t)ES_CFG_MODE_SAMPLING);
    const bool no_queue = (port->queue_depth == 0u);
    uint32_t msg_max = MSG_MAX_BYTES;
    int32_t rule = ES_CONFIG_RULE_PASS;

    if (sampling) {
        msg_max =
            (uint32_t)es_config_cfg_store->vl[port->vl_index].lmax - ES_CONFIG_UDP_OVERHEAD_BYTES;
    }
    if (!es_config_in_range(port->max_msg, 1u, msg_max)) {
        rule = ES_CFG_RULE_PORT_MAX_MSG;
    } else if (no_queue != sampling) {
        rule = ES_CFG_RULE_PORT_DEPTH;
    } else if (!udp_ok(port)) {
        rule = ES_CFG_RULE_PORT_UDP;
    } else {
        /* every rule passed: rule stays ES_CONFIG_RULE_PASS */
    }
    return rule;
}

/* Destination fields: transmit SAP all 0; multicast dst_user_id and dst_partition 0; unicast
 * dst_partition 0 to 31, receive unicast addressed to this ES (user_id, partition of the port). */
/* Implements: LLR-CFG-021.10 */
static bool dst_fields_ok(const es_cfg_port_t *port)
{
    uint32_t kind = port->dst_kind;
    bool no_dst = (port->dst_user_id == 0u) && (port->dst_partition == 0u);
    bool ok;

    if ((port->dir == (uint8_t)ES_CFG_DIR_TX) && (port->mode == (uint8_t)ES_CFG_MODE_SAP)) {
        ok = (kind == 0u) && no_dst;
    } else if (kind == (uint32_t)ES_CFG_DST_MULTICAST) {
        ok = no_dst;
    } else if (kind != (uint32_t)ES_CFG_DST_UNICAST) {
        ok = false;
    } else if (port->dir == (uint8_t)ES_CFG_DIR_RX) {
        ok = (port->dst_user_id == es_config_cfg_global.user_id) &&
             (port->dst_partition == port->partition);
    } else {
        ok = (port->dst_partition <= ES_CONFIG_PARTITION_MAX);
    }
    return ok;
}

/* First failed rule of a port record among partition, sub_vl, the destination fields and the
 * reserved bytes, or ES_CONFIG_RULE_PASS (vl_index valid). */
/* Implements: LLR-CFG-021.8, LLR-CFG-021.9, LLR-CFG-021.10, LLR-CFG-021.11 */
static int32_t port_rule_dst(const es_cfg_port_t *port, const uint8_t *rec)
{
    const es_cfg_vl_t *vl = &es_config_cfg_store->vl[port->vl_index];
    bool tx = (port->dir == (uint8_t)ES_CFG_DIR_TX);
    uint32_t sub_max = 0u;                  /* receive: sub_vl 0 */
    int32_t rule = ES_CONFIG_RULE_PASS;

    if (tx) {
        sub_max = (uint32_t)vl->sub_vl_count - 1u;  /* sub_vl_count of a transmit VL is 1 to 4 */
    }
    if ((port->partition > ES_CONFIG_PARTITION_MAX) ||
        (tx && (port->partition != vl->src_partition))) {
        rule = ES_CFG_RULE_PORT_PARTITION;
    } else if (!es_config_in_range(port->sub_vl, 0u, sub_max)) {
        rule = ES_CFG_RULE_PORT_SUB_VL;
    } else if (!dst_fields_ok(port)) {
        rule = ES_CFG_RULE_PORT_DST;
    } else if (!es_config_all_zero(&rec[PORT_RESERVED14], 1u) ||
               !es_config_all_zero(&rec[PORT_RESERVED], PORT_RESERVED_BYTES)) {
        rule = ES_CFG_RULE_PORT_RESERVED;
    } else {
        /* every rule passed: rule stays ES_CONFIG_RULE_PASS */
    }
    return rule;
}

/* Rule group 7, records: decode and check every port record in index order. */
/* Implements: LLR-CFG-021.1, LLR-CFG-021.2, LLR-CFG-021.3, LLR-CFG-021.4, LLR-CFG-021.5,
 * LLR-CFG-021.6, LLR-CFG-021.7, LLR-CFG-021.8, LLR-CFG-021.9, LLR-CFG-021.10, LLR-CFG-021.11 */
bool es_config_check_port_records(const uint8_t *table, es_cfg_result_t *res)
{
    bool ok = true;
    uint32_t i;

    for (i = 0u; (i < es_config_cfg_global.port_count) && ok; i++) {
        const uint8_t *rec =
            &table[es_config_cfg_layout.port_off + (ES_CFG_PORT_BYTES * i)];
        es_cfg_port_t *port = &es_config_cfg_store->port[i];
        int32_t rule;

        decode_port(rec, port);
        rule = port_rule_kind(port, rec);
        if (rule == ES_CONFIG_RULE_PASS) {
            rule = port_rule_size(port);
        }
        if (rule == ES_CONFIG_RULE_PASS) {
            rule = port_rule_dst(port, rec);
        }
        if (rule != ES_CONFIG_RULE_PASS) {
            es_config_reject(res, rule, i, 0u);
            ok = false;
        }
    }
    return ok;
}

/* Rule group 7, duplicates: the first duplicate name and the first duplicate address, found one
 * after the other in the same array; rejects with the lower i of both, at the same i with the name.
 * The direction of port i gives the address rule. */
/* Implements: LLR-CFG-021.12, LLR-CFG-021.13, LLR-CFG-021.14 */
bool es_config_check_port_dups(es_cfg_result_t *res)
{
    const uint32_t n = es_config_cfg_global.port_count;
    uint16_t *const work = es_config_cfg_store->port_sort;
    uint32_t name_j;
    uint32_t addr_j;
    const uint32_t name_i = es_config_first_duplicate(ES_CFG_RULE_PORT_NAME_DUP, work, n, &name_j);
    const uint32_t addr_i = es_config_first_duplicate(ES_CFG_RULE_PORT_TX_DUP, work, n, &addr_j);
    bool ok = false;

    if ((name_i == n) && (addr_i == n)) {
        ok = true;
    } else if (name_i <= addr_i) {
        es_config_reject(res, ES_CFG_RULE_PORT_NAME_DUP, name_i, name_j);
    } else if (es_config_cfg_store->port[addr_i].dir == (uint8_t)ES_CFG_DIR_TX) {
        es_config_reject(res, ES_CFG_RULE_PORT_TX_DUP, addr_i, addr_j);
    } else {
        es_config_reject(res, ES_CFG_RULE_PORT_RX_DUP, addr_i, addr_j);
    }
    return ok;
}

/* Rule group 7, transmit VL without port: reject (v, 0) for the transmit VL v with the lowest
 * index to which no transmit port of any mode (sampling, queuing, SAP) is bound.
 * vl_work[v].tx_port: VL v has a transmit port. One loop of vl_count iterations to clear it, one of
 * port_count iterations (vl_index below vl_count after the port record checks, LLR-CFG-021.4) and
 * one of vl_count iterations to find the first VL without one. */
/* Implements: LLR-CFG-043 */
bool es_config_check_vl_ports(es_cfg_result_t *res)
{
    bool ok = true;
    uint32_t i;

    for (i = 0u; i < es_config_cfg_global.vl_count; i++) {
        es_config_cfg_store->vl_work[i].tx_port = false;
    }
    for (i = 0u; i < es_config_cfg_global.port_count; i++) {
        if (es_config_cfg_store->port[i].dir == (uint8_t)ES_CFG_DIR_TX) {
            es_config_cfg_store->vl_work[es_config_cfg_store->port[i].vl_index].tx_port = true;
        }
    }
    for (i = 0u; (i < es_config_cfg_global.vl_count) && ok; i++) {
        if ((es_config_cfg_store->vl[i].dir == (uint8_t)ES_CFG_DIR_TX) &&
            !es_config_cfg_store->vl_work[i].tx_port) {
            es_config_reject(res, ES_CFG_RULE_VL_NO_PORT, i, 0u);
            ok = false;
        }
    }
    return ok;
}

/* Rule group 7, transmit SAP port (temporary, until transmission through SAP ports is implemented):
 * reject (p, 0) for the port record p with the lowest index of a transmit SAP port. One loop of
 * port_count iterations. */
/* Implements: LLR-CFG-044 */
bool es_config_check_tx_sap(es_cfg_result_t *res)
{
    bool ok = true;
    uint32_t i;

    for (i = 0u; (i < es_config_cfg_global.port_count) && ok; i++) {
        if ((es_config_cfg_store->port[i].dir == (uint8_t)ES_CFG_DIR_TX) &&
            (es_config_cfg_store->port[i].mode == (uint8_t)ES_CFG_MODE_SAP)) {
            es_config_reject(res, ES_CFG_RULE_TX_SAP, i, 0u);
            ok = false;
        }
    }
    return ok;
}
