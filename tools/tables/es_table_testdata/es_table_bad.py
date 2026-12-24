# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""The bad tables made from good.bin that break one rule of the start-up check after the others.

Part of the test table generator es_table_testdata.py (test data, host only): the
count tables (rules 0x140 to 0x142), the duplicate tables (0x168, 0x17C, 0x17D, 0x17E), the
element tables (0x19A), the schedule tables (0x18F, 0x192, 0x193), the limit tables on both sides
of T(x) and the receive tables (0x194 to 0x196). Each is built by checked() of es_table_good.py,
so the rules before its own pass. The file catalogue is in the comments above each function.
"""

from __future__ import annotations

from collections.abc import Sequence
from typing import Final

from es_table_format import ACT_RX, ACT_TX, NET_A, NO_VL, PERIOD_US, ROW, RX, TIME_MAX_US, Entry
from es_table_format import DETAIL_SHIFT, MaximaError, Port, Table, Vl, build, header, require
from es_table_good import GOOD_CONFIG_ID, GOOD_SPEED, GOOD_TX2, Event, checked, good_parts
from es_table_good import timeline, tx_queuing, tx_sampling
from es_table_rules import RULE_DUP_NAME, RULE_DUP_RX_PORT, RULE_DUP_TX_PORT, RULE_DUP_VL_ID
from es_table_rules import RULE_PORT_COUNT, RULE_RX_LOAD, RULE_RX_ROOM
from es_table_rules import RULE_SCHED_COUNT, RULE_TX_ELEMENTS, RULE_TX_SPACING, RULE_VL_COUNT
from es_table_rules import entry_time, tx_elements
from es_table_target import FRAME_MIN, MSG_MAX, SABRELITE, US_PER_MS, BoardTarget, gap_us, t_ns
from es_table_target import up

COUNT_MAX: Final = 0xFFFF  # the 16-bit VL and port counts of the header (HLR-CFG-004)
FILL_START_US: Final = 100  # first time of the RX entries of bad_sched_count.bin
FILL_STEP_US: Final = 4  # their distance, then the odd us between them
FILL_VL_ID: Final = 1000  # first vl_id of the receive VLs of bad_vl_count.bin
FILL_BAG_MS: Final = 128  # their BAG
# src_udp and dst_udp of the first queuing port of bad_tx_storage(), one more of the second
TXQ_UDP: Final = 4000
# The tables on both sides of T(x), one us apart: (speed in Mb/s, frame bytes x, gap in us).
LIMITS: Final = (
    (100, 64, 28),
    (100, 64, 29),
    (10, 64, 91),
    (10, 64, 92),
    (100, 1518, 145),
    (100, 1518, 146),
    (10, 1518, 1255),
    (10, 1518, 1256),
)
LIMIT_RX: Final = 500  # us: RX entries after every whole ms
MIN_HELD: Final = 4  # bad_tx_storage(): two queuing ports of depth 1 hold 2 messages each


def count_above(
    name: str, vls: Sequence[Vl], ports: Sequence[Port], events: Sequence[Event]
) -> bytes:
    """Return the table bytes of one count above a capacity (rules 0x140 to 0x142, detail 0).

    At 100 Mb/s with the layout and CRC of its counts; the rules after group 4 are not checked.
    """
    if len(vls) > COUNT_MAX or len(ports) > COUNT_MAX:
        raise MaximaError(f"{name}: the 16-bit count of the header cannot be above the capacity")
    entries = timeline(events)
    return build(header(GOOD_CONFIG_ID, GOOD_SPEED, vls, ports, entries), vls, ports, entries)


def filled_vls(vls: list[Vl], count: int) -> list[Vl]:
    """Return vls with receive VLs without a port added, count in all."""
    added = range(count - len(vls))
    return vls + [Vl(FILL_VL_ID + i, FRAME_MIN, RX, FILL_BAG_MS, NET_A, 0, 0, 1) for i in added]


def filled_ports(ports: list[Port], count: int) -> list[Port]:
    """Return ports with transmit sampling ports on VL GOOD_TX2 added, count in all."""
    return ports + [tx_sampling(i) for i in range(count - len(ports))]


# bad_vl_count.bin: good.bin with receive VLs without a port added, one VL above --max-vl: rule
# 0x140, detail 0 (the RX load of the added VLs would break rule 0x195 later). bad_port_count.bin:
# good.bin with transmit sampling ports on VL 2 added, one port above --max-port: rule 0x141,
# detail 0. bad_sched_count.bin: good.bin with RX entries every 4 us from 100 us on added, one
# entry above --max-sched: rule 0x142, detail 0 (they would break rule 0x193 later).
def count_tables(max_vl: int, max_port: int, max_sched: int) -> list[Table]:
    """Return good.bin with receive VLs, ports or RX entries added: one above each capacity."""
    vls, ports, events = good_parts(GOOD_SPEED)
    more_vls = filled_vls(vls, max_vl + 1)
    more_ports = filled_ports(ports, max_port + 1)
    used = {event[0] for event in events}
    free = [t for t in range(FILL_START_US, TIME_MAX_US, FILL_STEP_US) if t not in used]
    free += [t for t in range(FILL_START_US + 1, TIME_MAX_US, 2) if t not in used]
    count = max_sched + 1 - len(events)
    if count > len(free):
        raise MaximaError(
            f"max-sched {max_sched}: bad_sched_count.bin has no time for {max_sched + 1} entries"
        )
    more_events = events + [(t, NO_VL, ACT_RX) for t in free[:count]]
    vl_count = count_above("bad_vl_count.bin", more_vls, ports, events)
    port_count = count_above("bad_port_count.bin", vls, more_ports, events)
    sched_count = count_above("bad_sched_count.bin", vls, ports, more_events)
    return [
        Table("bad_vl_count.bin", vl_count, "idle", RULE_VL_COUNT, 0),
        Table("bad_port_count.bin", port_count, "idle", RULE_PORT_COUNT, 0),
        Table("bad_sched_count.bin", sched_count, "idle", RULE_SCHED_COUNT, 0),
    ]


# bad_dup_vl_id.bin: good.bin with receive VLs without a port added up to --max-vl VLs, the vl_id
# of the last one that of VL record 0: rule 0x168, detail (last, 0), default 0x0fff0000 (their RX
# load would break rule 0x195 later). bad_dup_name.bin: good.bin with transmit sampling ports on VL
# 2 added up to --max-port ports, the name of the last one that of port record 0: rule 0x17C,
# detail (last, 0). bad_dup_tx_port.bin: the same, the last port a copy of port record 0, a
# transmit port, with a name of its own: rule 0x17D, detail (last, 0). bad_dup_rx_port.bin: the
# same with the receive port of good.bin as port record 0: rule 0x17E, detail (last, 0).
def dup_tables(max_vl: int, max_port: int) -> list[Table]:
    """Return good.bin filled up to max_vl VLs (0x168) or max_port ports (0x17C, 0x17D, 0x17E).

    The last record equal to record 0 in the compared fields and no other two equal, so the sort
    has to bring the two ends of the list together. Record 0 is a transmit port, for 0x17E the
    receive port. With 3 ports the last one of 0x17D and 0x17E takes the place of the port of VL
    GOOD_TX2, which rule 0x198 would report later.
    """
    vls, ports, events = good_parts(GOOD_SPEED)
    more_vls = filled_vls(vls, max_vl)
    tx_first = filled_ports(ports, max_port)
    rx_first = filled_ports([ports[1], ports[0], ports[2]], max_port)
    dup_id = [*more_vls[:-1], more_vls[-1]._replace(vl_id=more_vls[0].vl_id)]
    dup_name = [*tx_first[:-1], tx_first[-1]._replace(name=tx_first[0].name)]
    cases = [
        ("bad_dup_vl_id.bin", RULE_DUP_VL_ID, dup_id, ports),
        ("bad_dup_name.bin", RULE_DUP_NAME, vls, dup_name),
    ]
    for file, code, first in (
        ("bad_dup_tx_port.bin", RULE_DUP_TX_PORT, tx_first),
        ("bad_dup_rx_port.bin", RULE_DUP_RX_PORT, rx_first),
    ):
        cases.append((file, code, vls, [*first[:-1], first[0]._replace(name=first[-1].name)]))
    tabs = []
    for file, code, case_vls, case_ports in cases:
        data, result = checked(file, (case_vls, case_ports, events), GOOD_SPEED, code)
        last = len(case_vls if code == RULE_DUP_VL_ID else case_ports) - 1
        require(result == (last, 0), f"{file}: first and last record")
        tabs.append(Table(file, data, "idle", code, last << DETAIL_SHIFT))
    return tabs


# bad_tx_messages.bin: good.bin with two transmit queuing ports (max_msg 1, on VL 0 and VL 2) in
# place of its transmit sampling ports, queue_depth + 1 messages each, together one above
# --max-msg (default 16385 of 16384): rule 0x19A, detail 0; the bodies are above --max-body too
# (the messages are reported first). bad_tx_bodies.bin: the same with the bodies (one frame a
# message: queue_depth + 2 a port) one above --max-body (default 16385 of 16384) and the messages
# within --max-msg: rule 0x19A, detail 1.
def bad_tx_storage(name: str, detail: int, target: BoardTarget) -> tuple[bytes, int]:
    """Return a table that breaks rule 0x19A with (0, detail), and detail.

    Two transmit queuing ports of max_msg 1 (one frame a message), on VL 0 and VL GOOD_TX2, in
    place of the transmit sampling ports of good.bin, their depths equal or one apart: detail 0 the
    messages (queue_depth + 1 a port) one above msg_cap of target; detail 1 the bodies
    (queue_depth + 2 a port, network A) one above body_cap, the messages within msg_cap.
    """
    vls, ports, events = good_parts(GOOD_SPEED)
    want = target["msg_cap" if detail == 0 else "body_cap"] + 1
    held = want - 2 * detail  # messages of both ports, at least 2 a port (depth 1)
    if held < MIN_HELD or (detail == 1 and held > target["msg_cap"]):
        raise MaximaError(
            f"max-msg {target['msg_cap']}, max-body {target['body_cap']}: {name} "
            f"needs 2 queuing ports that hold {held} messages"
        )
    ports = [
        ports[1],
        tx_queuing(1, held - held // 2 - 1, 0, TXQ_UDP, "TXQ_0"),
        tx_queuing(1, held // 2 - 1, GOOD_TX2, TXQ_UDP + 1, "TXQ_1"),
    ]
    require(tx_elements(vls, ports)[detail] == want, f"{name}: one above the capacity")
    data, result = checked(name, (vls, ports, events), GOOD_SPEED, RULE_TX_ELEMENTS, target)
    require(result == (0, detail), f"{name}: detail {detail}")
    return data, detail


def bad_tx_storage_tables(target: BoardTarget) -> list[Table]:
    """Return the two tables above msg_cap and body_cap of target (rule 0x19A)."""
    tabs = []
    for which, file in enumerate(("bad_tx_messages.bin", "bad_tx_bodies.bin")):
        data, detail = bad_tx_storage(file, which, target)
        tabs.append(Table(file, data, "idle", RULE_TX_ELEMENTS, detail))
    return tabs


# entry_spacing.bin: good.bin with the TX entry of VL 2 at 37 us, 18 us (one us below g0) after the
# first RX entry: rule 0x193, detail 0x00020001 (2, 1). tx_spacing.bin: good.bin with the TX entry
# of VL 2 130 us before the period end (entry 129): the wrap to VL 0 is above the wire time (123.04
# us), but below T(1518) of the SABRE Lite at 100 Mb/s (145140 ns = 436 ticks = 145.33 us): rule
# 0x192, detail 0x00000081 (0, 129).
def bad_schedule(name: str, rule: int, tx2_start: int) -> tuple[bytes, int]:
    """Return good.bin with the TX entry of VL GOOD_TX2 at tx2_start (us) and its detail.

    rule (0x192 or 0x193) fails, the rules before it pass; detail (i << 16) | j.
    """
    vls, ports, events = good_parts(GOOD_SPEED)
    moved = [
        (tx2_start if vl_index == GOOD_TX2 else time_us, vl_index, actions)
        for time_us, vl_index, actions in events
    ]
    data, result = checked(name, (vls, ports, moved), GOOD_SPEED, rule)
    assert result is not None  # checked() requires the rule to fail
    return data, (result[0] << DETAIL_SHIFT) | result[1]


# bad_entry_time.bin: good.bin with the time of the last entry (129, an RX entry) 128000 us, one
# above the largest time (CRC recomputed): rule 0x18F, detail 0x00810000 (129).
def bad_entry_time() -> tuple[bytes, int]:
    """Return good.bin with its last entry at 128000 us and the detail (i << 16) of rule 0x18F."""
    vls, ports, events = good_parts(GOOD_SPEED)
    entries: list[Entry] = timeline(events)
    last = len(entries) - 1
    require(entry_time(entries) is None, "bad_entry_time.bin: good.bin entry times")
    entries[last] = entries[last]._replace(time_us=PERIOD_US)
    require(entry_time(entries) == (last, 0), "bad_entry_time.bin passes rule 0x18f")
    fields = header(GOOD_CONFIG_ID, GOOD_SPEED, vls, ports, entries)
    return build(fields, vls, ports, entries), last << DETAIL_SHIFT


# limit_SPEED_X_GAP.bin: good.bin at SPEED Mb/s with GAP us between the TX entries after a frame of
# X bytes, pairs on both sides of T(X) (LIMITS): ok or idle 0x192.
def limit_table(speed: int, frame_bytes: int, gap: int) -> tuple[bytes, int | None]:
    """Return good.bin at speed with gap us between the two TX entries after the frame_bytes frame.

    The TX entry of VL GOOD_TX2 (Lmax 1518) is placed for the gap: frame_bytes 64, so long after
    VL 0 (Lmax 64); 1518, so long before the period end and VL 0. RX entries LIMIT_RX after every
    ms, away from both. The detail is None when gap is at least up(T(x)) of the SABRE Lite, else
    the detail of rule 0x192, (i << 16) | p.
    """
    vls, ports, events = good_parts(speed)
    at_us = gap if frame_bytes == FRAME_MIN else PERIOD_US - gap
    tx = [
        (at_us if vl_index == GOOD_TX2 else 0, vl_index, actions)
        for _, vl_index, actions in events
        if actions & ACT_TX
    ]
    rx_events = (event for event in events if not event[2] & ACT_TX)
    rx = [(i * ROW + LIMIT_RX, event[1], event[2]) for i, event in enumerate(rx_events)]
    tpm = SABRELITE["ticks_per_ms"]
    fits = gap * tpm // US_PER_MS >= up(t_ns(frame_bytes, speed, SABRELITE), tpm)
    name = f"limit_{speed}_{frame_bytes}_{gap}.bin"
    rule = None if fits else RULE_TX_SPACING
    data, result = checked(name, (vls, ports, sorted(tx + rx)), speed, rule)
    return data, None if result is None else (result[0] << DETAIL_SHIFT) | result[1]


def limit_tables() -> list[Table]:
    """Return the tables on both sides of T(x), one us apart (LIMITS)."""
    out = []
    for speed, frame_bytes, gap in LIMITS:
        data, detail = limit_table(speed, frame_bytes, gap)
        expect, code = ("ok", None) if detail is None else ("idle", RULE_TX_SPACING)
        out.append(Table(f"limit_{speed}_{frame_bytes}_{gap}.bin", data, expect, code, detail))
    return out


# bad_rx_room.bin: good.bin with the TX entry of VL 2 (38 us, g0 after the first RX entry) with the
# RX action as well: the room of the first RX entry is 57 - 57 = 0 ticks, not above R(1) (28901 ns =
# 87 ticks): rule 0x194, detail 0x00010000 (entry 1). bad_rx_load.bin: good.bin with only its first
# RX entry (19 us; 3 entries) and the receive VL of BAG 1 ms: G = 128000 us, 128 frames above K =
# 64: rule 0x195, detail 0. bad_rx_buffers.bin: good.bin with the receive VL of Lmax 64 and its
# receive port of max_msg 8192 (F 24: 342 frames a message): 64 + 4 x 342 + 342 = 1774 receive
# buffers, 2724864 bytes above the 1 MB RX DMA area: rule 0x196, detail 0.
def bad_rx(name: str, rule: int) -> tuple[bytes, int]:
    """Return good.bin changed to break one receive rule of rule group 9, and its detail.

    The rules before it pass: 0x194 the TX entry of VL GOOD_TX2 with the RX action as well;
    0x195 only the first RX entry left and the receive VL BAG 1; 0x196 the receive VL Lmax 64 and
    its port max_msg 8192. The detail is (i << 16) | j.
    """
    vls, ports, events = good_parts(GOOD_SPEED)
    g0 = gap_us(t_ns(0, GOOD_SPEED, SABRELITE), SABRELITE)
    if rule == RULE_RX_ROOM:
        events = [
            (time_us, vl_index, actions | ACT_RX if vl_index == GOOD_TX2 else actions)
            for time_us, vl_index, actions in events
        ]
    elif rule == RULE_RX_LOAD:
        events = [event for event in events if event[2] & ACT_TX or event[0] == g0]
        vls[1] = vls[1]._replace(bag_ms=1)
    else:
        vls[1] = vls[1]._replace(lmax=FRAME_MIN)
        ports[1] = ports[1]._replace(max_msg=MSG_MAX)
    data, result = checked(name, (vls, ports, events), GOOD_SPEED, rule)
    assert result is not None  # checked() requires the rule to fail
    return data, (result[0] << DETAIL_SHIFT) | result[1]
