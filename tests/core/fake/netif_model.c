/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host test model of netif and board services for the TX core integration test (see
 * netif_model.h). */
#include <stddef.h>
#include <string.h>
#include "board.h"
#include "netif.h"
#include "netif_model.h"

#define HALF_RANGE  0x80000000u

model_net_t model_net[NETIF_COUNT];
model_frame_t model_wire[MODEL_WIRE_MAX];
uint32_t model_wire_count;
uint32_t model_now;
uint32_t model_start_delay;
uint32_t model_armed;
bool model_armed_valid;
uint32_t model_pends;
uint32_t model_rx_raised;
uint32_t model_kicks;
uint32_t model_wdog_ms;
board_ind_t model_ind;
uint32_t model_ind_calls;
int32_t model_idle_code;
uint32_t model_idle_detail;
int32_t model_report_code;
uint32_t model_report_detail;
int32_t model_layout_rc;
uint32_t model_layout_calls;
uint32_t model_layout_count;
netif_tx_vl_need_t model_needs[MODEL_VLS];
netif_tx_frame_t model_started[NETIF_COUNT];

static bool layout_done;
static uint8_t hdr[MODEL_VLS][NETIF_COUNT][16];
static uint8_t sn[MODEL_VLS][NETIF_COUNT];
static uint8_t body[MODEL_VLS][MODEL_BODIES][MODEL_BODY_BYTES];
/* Pieces of model_started[] as at the start. */
static uint8_t start_hdr[NETIF_COUNT][16];
static uint8_t start_sn[NETIF_COUNT];
static uint8_t start_body[NETIF_COUNT][MODEL_BODY_BYTES];

void model_reset(void)
{
    uint32_t n;

    memset(model_net, 0, sizeof model_net);
    for (n = 0u; n < NETIF_COUNT; n++) {
        model_net[n].mode = MODEL_SEND;
        model_net[n].start_rc = NETIF_RC_OK;
    }
    model_wire_count = 0u;
    model_now = 1000u;
    model_start_delay = 0u;
    model_armed = 0u;
    model_armed_valid = false;
    model_pends = 0u;
    model_rx_raised = 0u;
    model_kicks = 0u;
    model_wdog_ms = 0u;
    model_ind = BOARD_IND_RUNNING;
    model_ind_calls = 0u;
    model_idle_code = -1;
    model_idle_detail = 0u;
    model_report_code = -1;
    model_report_detail = 0u;
    model_layout_rc = NETIF_RC_OK;
    model_layout_calls = 0u;
    model_layout_count = 0u;
    memset(model_needs, 0, sizeof model_needs);
    layout_done = false;
    memset(hdr, 0xEE, sizeof hdr);
    memset(sn, 0xEE, sizeof sn);
    memset(body, 0xEE, sizeof body);
    memset(model_started, 0, sizeof model_started);
}

bool model_pieces_same(uint32_t net)
{
    const netif_tx_frame_t *f = &model_started[net];

    return (memcmp(start_hdr[net], hdr[f->vl][net], sizeof start_hdr[net]) == 0) &&
           (start_sn[net] == sn[f->vl][net]) &&
           (memcmp(start_body[net], body[f->vl][f->body], sizeof start_body[net]) == 0);
}

uint32_t model_wire_n(uint32_t net, uint32_t vl_id)
{
    uint32_t i;
    uint32_t c = 0u;

    for (i = 0u; (i < model_wire_count) && (i < MODEL_WIRE_MAX); i++) {
        if ((model_wire[i].net == net) && ((vl_id == 0xFFFFu) || (model_wire[i].vl_id == vl_id))) {
            c++;
        }
    }
    return c;
}

/* ---- board services ---- */

uint32_t board_time_now(void)
{
    return model_now;
}

uint32_t board_time_hz(void)
{
    return 3000000u;
}

int32_t board_sched_arm(uint32_t t_next)
{
    int32_t rc = BOARD_RC_OK;

    if ((t_next - model_now - 1u) >= (HALF_RANGE - 1u)) {    /* t_next - now <= 0 */
        rc = BOARD_RC_SCHED_LATE;
        model_armed_valid = false;
    } else {
        model_armed = t_next;
        model_armed_valid = true;
    }
    return rc;
}

void board_sched_pend(void)
{
    model_pends++;
}

void board_rx_raise(void)
{
    model_rx_raised++;
}

int32_t board_wdog_start(uint32_t timeout_ms)
{
    model_wdog_ms = timeout_ms;
    return BOARD_RC_OK;
}

void board_wdog_kick(void)
{
    model_kicks++;
}

const board_platform_t *board_platform(void)
{
    static const board_platform_t p = { 500u, 1u, { 64u, 0u }, 64u, 0x100000u };

    return &p;
}

uint32_t board_tx_frame_ns(uint32_t x, uint32_t s)
{
    (void)s;
    return 10000u + (80u * x);
}

uint32_t board_tx_time_ns(uint32_t x, uint32_t s)
{
    return board_tx_frame_ns(x, s) + MODEL_TX_M_NS;
}

uint32_t board_tx_var_ns(uint32_t s)
{
    (void)s;
    return 1000u;
}

void board_indicate(board_ind_t state, int32_t code, uint32_t detail)
{
    (void)code;
    (void)detail;
    model_ind = state;
    model_ind_calls++;
}

void board_idle(int32_t code, uint32_t detail)
{
    model_idle_code = code;
    model_idle_detail = detail;
}

void board_report(int32_t code, uint32_t detail)
{
    model_report_code = code;
    model_report_detail = detail;
}

/* ---- netif ---- */

int32_t netif_tx_layout(const netif_tx_vl_need_t *vls, uint32_t vl_count)
{
    uint32_t i;
    int32_t rc = NETIF_RC_OK;

    model_layout_calls++;
    if ((vls == NULL) || (vl_count == 0u) || (vl_count > MODEL_VLS)) {
        rc = NETIF_RC_BAD_ARG;
    } else if (layout_done) {
        rc = NETIF_RC_NOT_READY;
    } else if (model_layout_rc != NETIF_RC_OK) {
        rc = model_layout_rc;
    } else {
        /* No bodies-0 check: rule 0x198 gives every transmit VL a port, so core/ never asks for
         * a VL without bodies (the binding's BAD_ARG is tested in test_netif_1port_enet). */
        for (i = 0u; (i < vl_count) && (rc == NETIF_RC_OK); i++) {
            if ((vls[i].bodies > MODEL_BODIES) || (vls[i].body_bytes > MODEL_BODY_BYTES)) {
                rc = NETIF_RC_NO_MEMORY;
            }
            model_needs[i] = vls[i];
        }
        if (rc == NETIF_RC_OK) {
            model_layout_count = vl_count;
            layout_done = true;
        }
    }
    return rc;
}

static bool on_net(uint32_t vl, netif_id_t net)
{
    return layout_done && (vl < model_layout_count) && (net < NETIF_COUNT) &&
           (((model_needs[vl].networks >> net) & 1u) != 0u);
}

uint8_t *netif_tx_hdr(uint32_t vl, netif_id_t net)
{
    return on_net(vl, net) ? hdr[vl][net] : NULL;
}

uint8_t *netif_tx_sn(uint32_t vl, netif_id_t net)
{
    return on_net(vl, net) ? &sn[vl][net] : NULL;
}

uint8_t *netif_tx_body(uint32_t vl, uint32_t b)
{
    return (layout_done && (vl < model_layout_count) && (b < model_needs[vl].bodies)) ?
           body[vl][b] : NULL;
}

int32_t netif_start(netif_id_t net, uint32_t mbps)
{
    int32_t rc = NETIF_RC_BAD_NET;

    if (net < NETIF_COUNT) {
        model_net[net].speed = mbps;
        rc = model_net[net].start_rc;
        model_net[net].ready = (rc == NETIF_RC_OK);
    }
    return rc;
}

int32_t netif_stop(netif_id_t net)
{
    int32_t rc = NETIF_RC_BAD_NET;

    if (net < NETIF_COUNT) {
        model_net[net].stops++;
        rc = (model_net[net].pending != MODEL_PENDING_NONE) ? NETIF_RC_STOP_ABORTED : NETIF_RC_OK;
        model_net[net].ready = false;
        model_in_stop(net);
        model_net[net].pending = MODEL_PENDING_NONE;
    }
    return rc;
}

int32_t netif_link(netif_id_t net, bool *up)
{
    int32_t rc = NETIF_RC_BAD_NET;

    if (net < NETIF_COUNT) {
        model_net[net].link_reads++;
        rc = model_net[net].ready ? NETIF_RC_OK : NETIF_RC_NOT_READY;
        if (rc == NETIF_RC_OK) {
            *up = !model_net[net].no_link;
        }
    }
    return rc;
}

int32_t netif_tx_left(netif_id_t net)
{
    int32_t rc = NETIF_RC_BAD_NET;

    if (net < NETIF_COUNT) {
        const model_pending_t p = model_net[net].pending;

        if (!model_net[net].ready) {
            return NETIF_RC_NOT_READY;
        }
        if (model_net[net].mode == MODEL_BUS_ERROR) {
            model_net[net].ready = false;
            return NETIF_RC_HW_ERROR;
        }
        rc = (p == MODEL_PENDING_HELD) ? NETIF_RC_TX_HELD :
             ((p == MODEL_PENDING_NOT_TAKEN) ? NETIF_RC_TX_NOT_TAKEN :
             ((p == MODEL_PENDING_FAILED) ? NETIF_RC_TX_FAILED : NETIF_RC_OK));
    }
    return rc;
}

static void wire(netif_id_t net, const netif_tx_frame_t *f, uint32_t t_ref)
{
    if (model_net[net].no_link) {
        model_net[net].no_wire++;        /* released by the controller, lost at the PHY */
        return;
    }
    if (model_wire_count < MODEL_WIRE_MAX) {
        model_frame_t *w = &model_wire[model_wire_count];
        const uint8_t *h = hdr[f->vl][net];

        w->net = net;
        w->vl = f->vl;
        w->t_ref = t_ref;
        w->vl_id = (uint16_t)(((uint32_t)h[4] << 8) | h[5]);
        w->iface = h[11];
        w->sn = sn[f->vl][net];
        w->body_len = f->body_len;
        memcpy(w->body, body[f->vl][f->body], sizeof w->body);
    }
    model_wire_count++;
}

int32_t netif_tx_start(netif_id_t net, const netif_tx_frame_t *frame, uint32_t deadline,
                       uint32_t *t_ref, uint32_t *dropped)
{
    int32_t rc = NETIF_RC_OK;
    model_net_t *m;
    uint32_t ref;

    if (net >= NETIF_COUNT) {
        return NETIF_RC_BAD_NET;
    }
    if ((frame == NULL) || (t_ref == NULL) || (dropped == NULL) || !on_net(frame->vl, net) ||
        (frame->body >= model_needs[frame->vl].bodies) ||
        (frame->body_len > model_needs[frame->vl].body_bytes)) {
        return NETIF_RC_BAD_ARG;
    }
    m = &model_net[net];
    m->starts++;
    *dropped = 0u;
    if (!m->ready) {
        return NETIF_RC_NOT_READY;
    }
    if (m->mode == MODEL_BUS_ERROR) {
        m->ready = false;
        return NETIF_RC_HW_ERROR;
    }
    if (m->mode == MODEL_REFUSE) {
        return NETIF_RC_NOT_READY;
    }
    if (m->pending == MODEL_PENDING_HELD) {
        return NETIF_RC_TX_HELD;
    }
    if (m->pending == MODEL_PENDING_NOT_TAKEN) {
        *dropped = 1u;
        m->dropped++;
        m->pending = MODEL_PENDING_NONE;
    }
    ref = model_now + model_start_delay;
    if ((ref - deadline - 1u) < (HALF_RANGE - 1u)) {         /* ref - deadline > 0 */
        m->late++;
        return NETIF_RC_TX_LATE;
    }
    *t_ref = ref;
    m->accepted++;
    model_started[net] = *frame;
    memcpy(start_hdr[net], hdr[frame->vl][net], sizeof start_hdr[net]);
    start_sn[net] = sn[frame->vl][net];
    memcpy(start_body[net], body[frame->vl][frame->body], sizeof start_body[net]);
    if (m->mode == MODEL_SEND) {
        m->pending = MODEL_PENDING_NONE;
        wire(net, frame, ref);
    } else if (m->mode == MODEL_TX_ERROR) {
        m->pending = MODEL_PENDING_FAILED;
        wire(net, frame, ref);
    } else if (m->mode == MODEL_HELD) {
        m->pending = MODEL_PENDING_HELD;
    } else {
        m->pending = MODEL_PENDING_NOT_TAKEN;
    }
    return rc;
}
