# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""The good tables for the SABRE Lite and the checks every built table goes through.

Part of the test table generator es_table_testdata.py (test data, host only):
good_parts() (the records of good.bin), checked() (a table built from events after the rules of
es_table_rules.py: every rule passes, or the rules before one rule pass and that one fails), the
tables that pass (good.bin, good_10.bin, good_k.bin, good_depth.bin, good_elements.bin) and the
two tables of the transmit port rules shared with the --tx set (tx_no_port.bin, tx_sap.bin). The
file catalogue is in the comments above each function.
"""

from __future__ import annotations

from collections.abc import Iterable, Sequence
from typing import Final

from es_table_format import ACT_RX, ACT_TX, MULTICAST, NET_A, NO_VL, QUEUING, ROW, ROWS, RX
from es_table_format import SAMPLING, SAP, TIME_MAX_US, TX, Entry, MaximaError, Port, Vl, build
from es_table_format import DETAIL_SHIFT, header, require
from es_table_rules import CHECK_ORDER, RULE_DUP_NAME, RULE_DUP_RX_PORT, RULE_DUP_TX_PORT
from es_table_rules import RULE_DUP_VL_ID, RULE_ENTRY_COUNT, RULE_BAG_SPACING, RULE_ENTRY_TIME
from es_table_rules import RULE_TX_ELEMENTS, RULE_TX_NO_PORT, RULE_TX_SAP, Pair, entry_time
from es_table_rules import group9, port_dup, tx_elements, tx_sap_port, tx_storage, vl_entries
from es_table_rules import vl_id_dup, vl_no_port, vl_spacing
from es_table_target import SABRELITE, TX_POOL_BYTES, UDP_OVERHEAD, BoardTarget, ElementCaps
from es_table_target import gap_us, t_ns, tx_need_bytes

GOOD_DEPTH: Final = 4  # receive queuing port of good.bin
GOOD_MSG: Final = 100
GOOD_VLS: Final = 3
GOOD_PORTS: Final = 3
GOOD_ENTRIES: Final = ROWS + 2
GOOD_TX2: Final = 2  # VL index of the second transmit VL of good.bin
GOOD_TX2_LMAX: Final = 1518
GOOD_TX2_MSG: Final = 100  # transmit sampling port of VL GOOD_TX2 (rule 0x198 needs one)
GOOD_K_DIST_US: Final = 100  # good_k.bin: RX + TX entry of VL GOOD_TX2 100 us after g0
DEEP: Final = 1024  # queue depth of good_depth.bin
MIN_HELD: Final = 2  # good_elements.bin: its queuing port holds at least 2 messages (depth 1)
GOOD_SPEED: Final = 100  # link speed of good.bin, Mb/s
GOOD_CONFIG_ID: Final = 0x20261123  # config_id of good.bin and the tables made from it
SAMPLING_UDP_BASE: Final = 4000  # first src_udp of the added transmit sampling ports
UDP_SPAN: Final = 60000  # src_udp values of the added ports before dst_udp counts on
GOOD_TX2_UDP: Final = 1001  # src_udp of the transmit ports of VL GOOD_TX2 (tx_sap.bin too)
DEEP_UDP: Final = 4000  # src_udp and dst_udp of the queuing port of good_depth.bin
ELEMENTS_UDP: Final = 3999  # src_udp and dst_udp of the queuing port of good_elements.bin
# The records of good.bin: transmit VL 0 (VL ID 10, Lmax 64, BAG 128 ms), receive VL 1 (VL ID 20,
# Lmax 1518, BAG 2 ms), transmit VL GOOD_TX2; the transmit sampling port of VL 0, the receive
# queuing port of VL 1 and the transmit sampling port of VL GOOD_TX2.
GOOD_VL_RECORDS: Final = (
    Vl(10, 64, TX, 128, NET_A, 1, 1, 0),
    Vl(20, 1518, RX, 2, NET_A, 0, 0, 1),
    Vl(30, GOOD_TX2_LMAX, TX, 128, NET_A, 1, 1, 0),
)
GOOD_PORT_RECORDS: Final = (
    Port(17, 0, 0, 1000, 2000, 0, SAMPLING, TX, 1, 0, MULTICAST, 0, "TX_PORT"),
    Port(GOOD_MSG, GOOD_DEPTH, 1, 0, 3000, 0, QUEUING, RX, 2, 0, MULTICAST, 0, "RX_PORT"),
    Port(
        GOOD_TX2_MSG,
        0,
        GOOD_TX2,
        GOOD_TX2_UDP,
        2001,
        0,
        SAMPLING,
        TX,
        1,
        0,
        MULTICAST,
        0,
        "TX_PORT2",
    ),
)

# An event of a table under construction: time in us, vl_index, actions.
Event = tuple[int, int, int]
# The VLs, ports and events of a table under construction.
Parts = tuple[list[Vl], list[Port], list[Event]]


def good_fits(max_vl: int, max_port: int, max_sched: int) -> None:
    """Raise MaximaError for capacities good.bin does not fit."""
    if max_vl < GOOD_VLS:
        raise MaximaError(f"max-vl {max_vl}: good.bin needs {GOOD_VLS} VLs")
    if max_port < GOOD_PORTS:
        raise MaximaError(f"max-port {max_port}: good.bin needs {GOOD_PORTS} ports")
    if max_sched < GOOD_ENTRIES:
        raise MaximaError(f"max-sched {max_sched}: good.bin needs {GOOD_ENTRIES} entries")


def elements_fit(name: str, vls: Sequence[Vl], ports: Sequence[Port], target: ElementCaps) -> None:
    """Raise MaximaError when the transmit ports of table name need too many elements.

    More message or body elements than msg_cap or body_cap of target.
    """
    msgs, bodies = tx_elements(vls, ports)
    for opt, need, have in (
        ("max-msg", msgs, target["msg_cap"]),
        ("max-body", bodies, target["body_cap"]),
    ):
        if need > have:
            raise MaximaError(f"{opt} {have}: {name} needs {need}")


def timeline(events: Iterable[Event]) -> list[Entry]:
    """Return the entries of events, sorted by time (all times different, 0 to 127999)."""
    ordered = sorted(events)
    require(
        len({event[0] for event in ordered}) == len(ordered)
        and ordered[0][0] >= 0
        and ordered[-1][0] <= TIME_MAX_US,
        "timeline: times different, 0 to 127999",
    )
    return [Entry(*event) for event in ordered]


# good.bin: a valid table for the SABRE Lite (3000 ticks per ms, ES set of link speeds 10 and 100
# Mb/s, network A only) and its provisional platform values, link speed 100 Mb/s: a transmit VL 0
# (Lmax 64) with a transmit sampling port, a receive VL 1 (Lmax 1518) with a receive queuing port
# (queue depth 4, max_msg 100) and a transmit VL 2 (Lmax 1518) with a transmit sampling port
# (max_msg 100; rule 0x198 needs a transmit port on every transmit VL), all on network A, BAG 128 ms
# for the transmit VLs; placed with the SABRE Lite board timing function T(x) (LLR-BOARD-112) in
# whole us: g0 = T(0) in ticks rounded up (19000 ns = 57 ticks = 19 us at 100 Mb/s): the TX entry of
# VL 0 at 0, an RX entry g0 after every whole ms (19, 1019, .. 127019 us), the TX entry of VL 2 at
# the larger of g0 after the first RX entry (38 us) and T(64) after VL 0 (29 us at 100 Mb/s) (130
# entries). Rule group 9 receive rules with the provisional R(k) (LLR-BOARD-114): smallest room 2886
# ticks (the first RX entry, with the TX entry of VL 2 before the next one), K = 64 (the RX ring),
# load 1 frame, 69 receive buffers (64 ring, 4 queue, 1 slot) of the 1 MB area. good_10.bin:
# good.bin at 10 Mb/s (VL 2 at 92 us: T(64) = 92000 ns = 276 ticks).
def good_parts(speed: int = GOOD_SPEED) -> Parts:
    """Return the VLs, ports and events of good.bin at link speed speed (Mb/s).

    Placed with the SABRE Lite T(x) in whole us (gap_us()): the TX entry of VL 0 at 0, an RX
    entry g0 = gap_us(T(0)) after every whole ms, the TX entry of VL 2 at the larger of g0 after
    the first RX entry and gap_us(T(64)) after VL 0.
    """
    vls = list(GOOD_VL_RECORDS)
    ports = list(GOOD_PORT_RECORDS)
    g0 = gap_us(t_ns(0, speed, SABRELITE), SABRELITE)
    tx2_us = max(2 * g0, gap_us(t_ns(vls[0].lmax, speed, SABRELITE), SABRELITE))
    events = [(0, 0, ACT_TX), (tx2_us, GOOD_TX2, ACT_TX)]
    events += [(row * ROW + g0, NO_VL, ACT_RX) for row in range(ROWS)]
    return vls, ports, events


def rule_results(
    vls: Sequence[Vl],
    ports: Sequence[Port],
    entries: Sequence[Entry],
    speed: int,
    target: BoardTarget,
) -> dict[int, Pair | None]:
    """Return {code: None or (i, j)} of every rule of CHECK_ORDER for a table of these records."""
    results = {
        RULE_DUP_VL_ID: vl_id_dup(vls),
        RULE_DUP_NAME: None,
        RULE_DUP_TX_PORT: None,
        RULE_DUP_RX_PORT: None,
        RULE_TX_NO_PORT: vl_no_port(vls, ports),
        RULE_TX_SAP: tx_sap_port(ports),
        RULE_TX_ELEMENTS: tx_storage(vls, ports, target),
        RULE_ENTRY_TIME: entry_time(entries),
        RULE_BAG_SPACING: vl_spacing(vls, entries),
        RULE_ENTRY_COUNT: vl_entries(vls, entries),
    }
    results.update(port_dup(ports))
    results.update(group9(vls, ports, entries, speed, target)[0])
    return results


def checked(
    name: str,
    parts: tuple[Sequence[Vl], Sequence[Port], Iterable[Event]],
    speed: int,
    rule: int | None = None,
    target: BoardTarget = SABRELITE,
) -> tuple[bytes, Pair | None]:
    """Return the table bytes of parts (VLs, ports, events) and the result (i, j) of rule.

    The table is checked against the rules of CHECK_ORDER with the values of target: every rule
    passes (rule None, result None), or the rules before rule pass and rule fails.
    """
    vls, ports, events = parts
    entries = timeline(events)
    results = rule_results(vls, ports, entries, speed, target)
    for code in CHECK_ORDER:
        if code == rule:
            require(results[code] is not None, f"{name} passes rule 0x{code:03x}")
            break
        require(results[code] is None, f"{name} fails rule 0x{code:03x} at {speed} Mb/s")
    data = build(header(GOOD_CONFIG_ID, speed, vls, ports, entries), vls, ports, entries)
    return data, (results[rule] if rule is not None else None)


def good(speed: int = GOOD_SPEED) -> bytes:
    """Return good.bin, valid for the SABRE Lite at link speed speed (VLs on network A)."""
    vls, ports, events = good_parts(speed)
    return checked("good.bin", (vls, ports, events), speed)[0]


def no_port_parts() -> Parts:
    """Return good_parts(100) without the transmit port of VL GOOD_TX2.

    The base of tx_no_port.bin and tx_sap.bin.
    """
    vls, ports, events = good_parts(GOOD_SPEED)
    return vls, [port for port in ports if port.vl_index != GOOD_TX2], events


# tx_no_port.bin: good.bin without the transmit port of VL 2 (2 ports): the transmit VL 2 has
# no transmit port: rule 0x198, detail 0x00020000. Also in the --tx set (idle from
# es_config_init()); one of the two tables of this set with the tx_ prefix (not bad_), as they
# serve both sets.
def tx_no_port() -> tuple[bytes, int]:
    """Return tx_no_port.bin and its detail (v << 16): rule 0x198 fails at VL GOOD_TX2."""
    vls, ports, events = no_port_parts()
    data, result = checked("tx_no_port.bin", (vls, ports, events), GOOD_SPEED, RULE_TX_NO_PORT)
    assert result is not None  # checked() requires the rule to fail
    return data, result[0] << DETAIL_SHIFT


# tx_sap.bin: tx_no_port.bin with a transmit SAP port added on VL 2 (port record 2, max_msg 100,
# depth 1): VL 2 has a transmit port (rule 0x198 passes), the rule 0x199 (no transmit SAP port,
# temporary: the ES does not send from SAP ports yet) fails at port 2: detail 0x00020000. Also in
# the --tx set.
def tx_sap() -> tuple[bytes, int]:
    """Return tx_sap.bin and its detail (p << 16): the temporary rule 0x199 fails at that port."""
    vls, ports, events = no_port_parts()
    ports.append(Port(GOOD_TX2_MSG, 1, GOOD_TX2, GOOD_TX2_UDP, 0, 0, SAP, TX, 1, 0, 0, 0, "TX_SAP"))
    data, result = checked("tx_sap.bin", (vls, ports, events), GOOD_SPEED, RULE_TX_SAP)
    assert result is not None  # checked() requires the rule to fail
    return data, result[0] << DETAIL_SHIFT


def tx_queuing(max_msg: int, depth: int, vl_index: int, udp: int, port_name: str) -> Port:
    """Return a transmit queuing port, multicast, with src_udp and dst_udp udp."""
    return Port(max_msg, depth, vl_index, udp, udp, 0, QUEUING, TX, 1, 0, MULTICAST, 0, port_name)


def tx_sampling(index: int) -> Port:
    """Return the transmit sampling port index (from 0) added on VL GOOD_TX2 of good.bin."""
    src_udp = SAMPLING_UDP_BASE + index % UDP_SPAN
    dst_udp = SAMPLING_UDP_BASE + index // UDP_SPAN
    return Port(
        1, 0, GOOD_TX2, src_udp, dst_udp, 0, SAMPLING, TX, 1, 0, MULTICAST, 0, f"TXS_{index:05d}"
    )


# good_depth.bin: good.bin with the transmit port of VL 0 a queuing port of depth 1024 (max_msg 17,
# one frame): 1026 message and 1026 body elements; the frame memory it needs fits the TX pool of
# the SABRE Lite too.
def good_depth(target: BoardTarget) -> bytes:
    """Return good_depth.bin; MaximaError when msg_cap or body_cap of target is too small."""
    vls, ports, events = good_parts(GOOD_SPEED)
    ports[0] = tx_queuing(vls[0].lmax - UDP_OVERHEAD, DEEP, 0, DEEP_UDP, "TXQ_DEEP")
    elements_fit("good_depth.bin", vls, ports, target)
    require(tx_need_bytes(vls, ports) <= TX_POOL_BYTES, "good_depth.bin: above the TX pool")
    return checked("good_depth.bin", (vls, ports, events), GOOD_SPEED, target=target)[0]


# good_elements.bin: good.bin with the transmit port of VL 0 a queuing port and as many transmit
# sampling ports on VL 2 that the transmit ports need exactly --max-msg message elements and, with
# --max-body not above --max-msg, exactly --max-body body elements (default: depth 16382, 16383
# messages and 16384 bodies, and one sampling port).
def good_elements(max_port: int, target: BoardTarget) -> bytes:
    """Return good_elements.bin for the element capacities of target.

    A queuing port (max_msg 1, one frame) on VL 0 that holds one message less than the smaller
    capacity (its bodies: one more than its messages) and transmit sampling ports on VL GOOD_TX2
    for the other messages (no body element).
    """
    vls, ports, events = good_parts(GOOD_SPEED)
    held = min(target["msg_cap"], target["body_cap"]) - 1
    count = target["msg_cap"] - held
    if held < MIN_HELD or count + 2 > max_port:
        raise MaximaError(
            f"max-msg {target['msg_cap']}, max-body {target['body_cap']}, max-port "
            f"{max_port}: good_elements.bin needs {count + 2} ports and a queuing port "
            f"that holds {held} messages"
        )
    ports = [tx_queuing(1, held - 1, 0, ELEMENTS_UDP, "TXQ"), ports[1]]
    ports += [tx_sampling(i) for i in range(count)]
    elements = tx_elements(vls, ports)
    require(elements == (target["msg_cap"], held + 1), "good_elements.bin: elements")
    return checked("good_elements.bin", (vls, ports, events), GOOD_SPEED, target=target)[0]


# good_k.bin: good.bin with the TX entry of VL 2 at 119 us, 100 us after the first RX entry, with
# the RX action as well: room of the first RX entry 300 - 57 = 243 ticks, K = 20 (R(20) = 79574 ns
# = 239 ticks, R(21) 247 ticks), below the RX ring of 64: K is limited by the room; passes (load 1
# frame).
def good_k() -> tuple[bytes, int]:
    """Return good_k.bin and its K (R(k) of the SABRE Lite) below the RX ring; every rule passes."""
    vls, ports, events = good_parts(GOOD_SPEED)
    g0 = gap_us(t_ns(0, GOOD_SPEED, SABRELITE), SABRELITE)
    events = [
        (g0 + GOOD_K_DIST_US, vl_index, ACT_TX | ACT_RX)
        if vl_index == GOOD_TX2
        else (time_us, vl_index, actions)
        for time_us, vl_index, actions in events
    ]
    data, _ = checked("good_k.bin", (vls, ports, events), GOOD_SPEED)
    k_frames = group9(vls, ports, timeline(events), GOOD_SPEED, SABRELITE)[1]
    require(0 < k_frames < SABRELITE["rx_ring_total"], "good_k.bin: K below the RX ring")
    return data, k_frames
