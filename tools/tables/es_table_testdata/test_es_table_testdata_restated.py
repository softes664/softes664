# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Restated check rules of the tests of es_table_testdata.py, computed on table bytes.

Shared part of the tests test_es_table_testdata*.py (no test in it), written from the rules and not
from the generator or from core/: the duplicate rules of group 4 (0x168, 0x17C to 0x17E,
HLR-CFG-032, HLR-CFG-034), the transmit port rules 0x198, 0x199 and the elements of 0x19A
(HLR-CFG-040, 044, 048), the schedule rules of group 8 (0x18F, 0x188, 0x18B, HLR-CFG-019,
HLR-CFG-020), the rules of group 9 (0x192 to 0x196 and K, HLR-CFG-021, HLR-CFG-035 to 037) on the
converted times against T and R in ticks rounded up, the SABRE Lite T(x) and R(k) restated from
LLR-BOARD-112 and LLR-BOARD-114 (provisional values), the T and R of a generator target dictionary
from its form, and the merge sort of the duplicate checks (LLR-CFG-054).
"""

from __future__ import annotations

from collections import Counter
from collections.abc import Callable, Mapping, Sequence
from types import MappingProxyType
from typing import Any, Final, NamedTuple

from test_es_table_testdata_format import (
    ACT_RX,
    ACT_TX,
    DIR_RX,
    DIR_TX,
    MODE_QUEUING,
    MODE_SAMPLING,
    MODE_SAP,
    NET_A,
    NET_B,
    NO_VL,
    PERIOD_MS,
    PERIOD_US,
    US_PER_MS,
    entries,
    port_addresses,
    port_names,
    ports,
    times,
    vls,
)

# Rule codes (HLR-CFG-032, 034, 021, 035 to 037).
RULE_DUP_VL_ID: Final = 0x168
RULE_DUP_NAME: Final = 0x17C
RULE_DUP_TX_PORT: Final = 0x17D
RULE_DUP_RX_PORT: Final = 0x17E
RULE_RX_ROOM: Final = 0x194
RULE_RX_LOAD: Final = 0x195
RULE_RX_BUFFERS: Final = 0x196
NS_NONE: Final = 0xFFFFFFFF  # BOARD_NS_NONE: no time value
NS_PER_MS: Final = 1000000
SPEED_INDEX: Final = MappingProxyType({10: 0, 100: 1, 1000: 2})  # NETIF_SPEED_* bit
FRAME_MIN_BYTES: Final = 64  # frame lengths x of T(x): 64 to 1518 bytes, and 0
FRAME_MAX_BYTES: Final = 1518
# Frame of a message (ARINC 664 P7): Ethernet 14 + IPv4 20 + UDP 8 + SN 1 + FCS 4 bytes around a
# message of one frame, Ethernet + IPv4 + SN + FCS around a fragment of a multiple of 8 bytes
# (the UDP header of 8 bytes in the first fragment).
FRAME_OVERHEAD_BYTES: Final = 47
FRAGMENT_OVERHEAD_BYTES: Final = 39
FRAGMENT_UNIT_BYTES: Final = 8
UDP_HEADER_BYTES: Final = 8
RX_BUF_BYTES: Final = 1536  # ES_CFG_RX_BUF_BYTES (HLR-CFG-037)
SAMPLING_RX_BUFFERS: Final = 2  # receive buffers of a sampling port per frame of its message
# SABRE Lite (LLR-BOARD-112, LLR-BOARD-114, LLR-BOARD-107, LLR-BSP-222; provisional values): ticks
# per ms (3 MHz counter); T(0), and for x = 64 to 1518 slope (ns x num / den per byte, rounded up) +
# n + M, per speed index 0, 1 (10, 100 Mb/s; none at 1000); R(k) = R_0 + R_C + R_F x k up to the RX
# ring of 64 frames; RX DMA area bytes.
TICKS_PER_MS: Final = 3000
SABRELITE_T0_NS: Final = (18667, 19000)
SABRELITE_NUM: Final = (800, 80)
SABRELITE_DEN: Final = (1, 1)
SABRELITE_N_NS: Final = (28400, 11700)
SABRELITE_M_NS: Final = (12400, 12000)
SABRELITE_R0_NS: Final = 3334
SABRELITE_CONSOLE_NS: Final = 22900
SABRELITE_RF_NS: Final = 2667
SABRELITE_RX_RING: Final = 64
SABRELITE_RX_DMA_BYTES: Final = 0x100000

# A board time function: (frame bytes or frame count, link speed in Mb/s) -> ns.
TimeFunction = Callable[[int, int], int]


class Detail(NamedTuple):
    """The two indices a rule reports (detail (index1 << 16) | index2)."""

    index1: int
    index2: int


class Elements(NamedTuple):
    """Message and body elements the transmit ports need (HLR-CFG-048)."""

    messages: int
    bodies: int


class Platform(NamedTuple):
    """Board values of the rules of group 9: T, R, RX ring frames, RX DMA bytes, ticks per ms."""

    t_ns: TimeFunction
    r_ns: TimeFunction
    ring_frames: int
    dma_bytes: int
    ticks_per_ms: int = TICKS_PER_MS


class RxRules(NamedTuple):
    """Results of rules 0x194 to 0x196 (None or the detail each) and K."""

    results: dict[int, Detail | None]
    k: int


class RxRoom(NamedTuple):
    """The smallest RX room in ticks, its RX entry and the largest gap of RX entries in us."""

    room_ticks: int
    entry: int
    gap_us: int


def ceil_div(numerator: int, denominator: int) -> int:
    """Return numerator / denominator rounded up."""
    return -(-numerator // denominator)


def message_frames(max_msg: int, lmax: int) -> int:
    """Return the frames of a message of max_msg bytes on a VL of Lmax lmax."""
    if max_msg <= lmax - FRAME_OVERHEAD_BYTES:
        return 1
    fragment = (lmax - FRAGMENT_OVERHEAD_BYTES) // FRAGMENT_UNIT_BYTES * FRAGMENT_UNIT_BYTES
    return ceil_div(max_msg + UDP_HEADER_BYTES, fragment)


def network_count(networks: int) -> int:
    """Return the number of networks (A, B) of a networks field."""
    return int(networks & NET_A != 0) + int(networks & NET_B != 0)


def first_equal(keys: Sequence[object]) -> Detail | None:
    """Return the lowest index with an equal key at a lower one and the lowest such, or None."""
    seen: dict[object, int] = {}
    for i, key in enumerate(keys):
        if key in seen:
            return Detail(i, seen[key])
        seen[key] = i
    return None


def duplicate(table: bytes) -> tuple[int, int, int] | None:
    """Return the duplicate rule 0x168, 0x17C, 0x17D or 0x17E that fails as (rule, i, j), or None.

    The VL IDs first, then the port name before the address at the same i (HLR-CFG-032, 034).
    """
    vl = first_equal([record.vl_id for record in vls(table)])
    if vl is not None:
        return (RULE_DUP_VL_ID, *vl)
    name, address = first_equal(port_names(table)), first_equal(port_addresses(table))
    if name is not None and (address is None or name.index1 <= address.index1):
        return (RULE_DUP_NAME, *name)
    if address is None:
        return None
    by_direction = {DIR_TX: RULE_DUP_TX_PORT, DIR_RX: RULE_DUP_RX_PORT}
    return (by_direction[ports(table)[address.index1].direction], *address)


def vl_no_port(table: bytes) -> Detail | None:
    """Return the transmit port rule 0x198 as reported (v, 0), or None (HLR-CFG-040)."""
    bound = {port.vl_index for port in ports(table) if port.direction == DIR_TX}
    for v, record in enumerate(vls(table)):
        if record.direction == DIR_TX and v not in bound:
            return Detail(v, 0)
    return None


def tx_sap_port(table: bytes) -> Detail | None:
    """Return the temporary transmit SAP rule 0x199 as reported (p, 0), or None (HLR-CFG-044)."""
    for i, port in enumerate(ports(table)):
        if port.direction == DIR_TX and port.mode == MODE_SAP:
            return Detail(i, 0)
    return None


def tx_elements(table: bytes) -> Elements:
    """Return the message and body elements of the transmit ports (LLR-TX-030, HLR-CFG-048)."""
    records, messages, bodies = vls(table), 0, 0
    for port in ports(table):
        if port.direction != DIR_TX or port.mode == MODE_SAP:
            continue
        messages += port.queue_depth + 1  # queue_depth 0 of a sampling port
        if port.mode == MODE_QUEUING:
            vl = records[port.vl_index]
            frames = message_frames(port.max_msg, vl.lmax)
            bodies += (port.queue_depth + 1) * frames + network_count(vl.networks)
    return Elements(messages, bodies)


def entry_time(table: bytes) -> Detail | None:
    """Return the entry time rule 0x18F as reported (i, 0), or None (LLR-CFG-022.1)."""
    entry_times_us = times(table)
    for i, time_us in enumerate(entry_times_us):
        if time_us >= PERIOD_US or (i > 0 and time_us <= entry_times_us[i - 1]):
            return Detail(i, 0)
    return None


def spacing(table: bytes) -> Detail | None:
    """Return the spacing rule 0x188 (at least BAG, cyclic) as reported (i, v), or None.

    LLR-CFG-023.1: the first failing TX entry, lowest i.
    """
    records = vls(table)
    of_vl: dict[int, list[tuple[int, int]]] = {}  # VL: [(entry index, time)]
    for i, entry in enumerate(entries(table)):
        if entry.actions & ACT_TX:
            of_vl.setdefault(entry.vl_index, []).append((i, entry.time_us))
    fails = [
        Detail(i, vl)
        for vl, of_this in of_vl.items()
        for k, (i, time_us) in enumerate(of_this)
        if time_us - (of_this[k - 1][1] if k else of_this[-1][1] - PERIOD_US)
        < records[vl].bag_ms * US_PER_MS
    ]
    return min(fails, default=None)


def vl_count_rule(table: bytes) -> Detail | None:
    """Return the entry count rule 0x18B as reported (v, 0), or None (LLR-CFG-023.2)."""
    count = Counter(entry.vl_index for entry in entries(table) if entry.actions & ACT_TX)
    for i, record in enumerate(vls(table)):
        if record.direction == DIR_TX and count[i] * record.bag_ms != PERIOD_MS:
            return Detail(i, 0)
    return None


def sabrelite_t(frame_bytes: int, speed: int) -> int:
    """Return T(x) in ns of the SABRE Lite (LLR-BOARD-112), NS_NONE without one."""
    index = SPEED_INDEX[speed]
    if index > 1 or (frame_bytes != 0 and not FRAME_MIN_BYTES <= frame_bytes <= FRAME_MAX_BYTES):
        return NS_NONE
    if frame_bytes == 0:
        return SABRELITE_T0_NS[index]
    sent = ceil_div(SABRELITE_NUM[index] * frame_bytes, SABRELITE_DEN[index])
    return sent + SABRELITE_N_NS[index] + SABRELITE_M_NS[index]


def sabrelite_r(frame_count: int, speed: int) -> int:
    """Return R(k) in ns of the SABRE Lite (LLR-BOARD-114), NS_NONE without one."""
    if SPEED_INDEX[speed] > 1 or frame_count > SABRELITE_RX_RING:
        return NS_NONE
    return SABRELITE_R0_NS + SABRELITE_CONSOLE_NS + SABRELITE_RF_NS * frame_count


def target_t(target: Mapping[str, Any]) -> TimeFunction:
    """Return the T function of a generator target (t0, tk_num, tk_den, tn, tm; tk_den 0: none)."""

    def t_ns(frame_bytes: int, speed: int) -> int:
        """Return T(frame_bytes) in ns at speed by the form of the target."""
        index = SPEED_INDEX[speed]
        if frame_bytes == 0:
            return int(target["t0"][index])
        if FRAME_MIN_BYTES <= frame_bytes <= FRAME_MAX_BYTES and target["tk_den"][index]:
            sent = ceil_div(target["tk_num"][index] * frame_bytes, target["tk_den"][index])
            return min(NS_NONE, sent + int(target["tn"][index]) + int(target["tm"][index]))
        return NS_NONE

    return t_ns


def target_r(target: Mapping[str, Any]) -> TimeFunction:
    """Return the R function of a generator target (r0, rf for k up to rx_ring_total)."""

    def r_ns(frame_count: int, speed: int) -> int:
        """Return R(frame_count) in ns at speed by the form of the target."""
        index = SPEED_INDEX[speed]
        if frame_count > target["rx_ring_total"]:
            return NS_NONE
        return min(NS_NONE, int(target["r0"][index]) + int(target["rf"][index]) * frame_count)

    return r_ns


SABRELITE_PLATFORM: Final = Platform(
    sabrelite_t, sabrelite_r, SABRELITE_RX_RING, SABRELITE_RX_DMA_BYTES, TICKS_PER_MS
)


def ticks_up(time_ns: int, ticks_per_ms: int) -> int:
    """Return up(t): time_ns in ticks rounded up."""
    return ceil_div(time_ns * ticks_per_ms, NS_PER_MS)


def dist(entry_times_us: Sequence[int], later: int, earlier: int, ticks_per_ms: int) -> int:
    """Return D(later, earlier) on the converted times floor(time x tpm / 1000), cyclic."""
    later_ticks = entry_times_us[later] * ticks_per_ms // US_PER_MS
    earlier_ticks = entry_times_us[earlier] * ticks_per_ms // US_PER_MS
    if earlier < later:
        return later_ticks - earlier_ticks
    return later_ticks + PERIOD_MS * ticks_per_ms - earlier_ticks


def tx_spacing(
    table: bytes, speed: int, t_ns: TimeFunction, ticks_per_ms: int = TICKS_PER_MS
) -> Detail | None:
    """Return the TX spacing rule 0x192 as reported (i, q), or None (LLR-CFG-024.1).

    Each TX entry against its cyclic previous TX entry q: D at least up(T(Lmax of the VL of q)).
    """
    records = vls(table)
    all_entries = entries(table)
    entry_times_us = [entry.time_us for entry in all_entries]
    tx = [i for i, entry in enumerate(all_entries) if entry.actions & ACT_TX]
    if not tx:
        return None
    previous = tx[-1]
    for i in tx:
        need = ticks_up(t_ns(records[all_entries[previous].vl_index].lmax, speed), ticks_per_ms)
        if dist(entry_times_us, i, previous, ticks_per_ms) < need:
            return Detail(i, previous)
        previous = i
    return None


def entry_spacing(
    table: bytes, speed: int, t_ns: TimeFunction, ticks_per_ms: int = TICKS_PER_MS
) -> Detail | None:
    """Return the entry spacing rule 0x193 as reported (i, pe), or None (LLR-CFG-024.2)."""
    entry_times_us = times(table)
    need = ticks_up(t_ns(0, speed), ticks_per_ms)
    for i in range(len(entry_times_us)):
        previous = i - 1 if i else len(entry_times_us) - 1
        if dist(entry_times_us, i, previous, ticks_per_ms) < need:
            return Detail(i, previous)
    return None


def smallest_rx_room(table: bytes, speed: int, platform: Platform, rx: Sequence[int]) -> RxRoom:
    """Return the smallest room between the RX entries rx, cyclic, and their largest gap in us.

    The room of an RX entry: D to the next RX entry less up(T(0)) per entry up to it.
    """
    entry_times_us = times(table)
    count = len(entry_times_us)
    t0_ticks = ticks_up(platform.t_ns(0, speed), platform.ticks_per_ms)
    rooms: list[RxRoom] = []
    gap_us = 0
    for j, i in enumerate(rx):
        following = rx[(j + 1) % len(rx)]
        between = (following - i) if following > i else (following + count - i)
        room = dist(entry_times_us, following, i, platform.ticks_per_ms) - between * t0_ticks
        rooms.append(RxRoom(room, i, 0))
        wrap_us = 0 if following > i else PERIOD_US
        gap_us = max(gap_us, entry_times_us[following] + wrap_us - entry_times_us[i])
    # min() keeps the first of equal rooms, as the lowest RX entry is reported.
    return min(rooms, key=lambda candidate: candidate.room_ticks)._replace(gap_us=gap_us)


def rx_k(table: bytes, speed: int, platform: Platform, room_ticks: int) -> tuple[int, bool]:
    """Return K (largest k of the ring with up(R(k)) below the room) and whether 0x194 passes."""
    ticks_per_ms = platform.ticks_per_ms
    if not any(record.direction == DIR_RX for record in vls(table)):
        return 0, ticks_up(platform.r_ns(0, speed), ticks_per_ms) < room_ticks
    k = 0
    for frames in range(1, platform.ring_frames + 1):
        if ticks_up(platform.r_ns(frames, speed), ticks_per_ms) < room_ticks:
            k = frames
    passes = platform.ring_frames > 0 and (
        ticks_up(platform.r_ns(1, speed), ticks_per_ms) < room_ticks
    )
    return k, passes


def rx_load(table: bytes, gap_us: int) -> int:
    """Return the RX load: frames of the receive VLs per network within the largest gap."""
    return sum(
        network_count(record.networks) * ceil_div(gap_us, record.bag_ms * US_PER_MS)
        for record in vls(table)
        if record.direction == DIR_RX
    )


def rx_buffers(table: bytes, ring_frames: int) -> int:
    """Return the receive buffers B: the ring, the ports' messages and the VLs' reassembly slots."""
    records = vls(table)
    buffers = ring_frames
    largest: dict[int, int] = {}  # receive VL: largest max_msg of its ports
    for port in ports(table):
        if port.direction == DIR_RX:
            lmax = records[port.vl_index].lmax
            held = SAMPLING_RX_BUFFERS if port.mode == MODE_SAMPLING else port.queue_depth
            buffers += held * message_frames(port.max_msg, lmax)
            largest[port.vl_index] = max(largest.get(port.vl_index, 0), port.max_msg)
    buffers += sum(
        records[v].rx_slots * message_frames(max_msg, records[v].lmax)
        for v, max_msg in largest.items()
    )
    return buffers


def rx_rules(table: bytes, speed: int, platform: Platform) -> RxRules:
    """Return rules 0x194 to 0x196 and K (LLR-CFG-037 to 039); 0x195 None when 0x194 fails."""
    rx = [i for i, entry in enumerate(entries(table)) if entry.actions & ACT_RX]
    if not rx:
        return RxRules(
            {RULE_RX_ROOM: Detail(NO_VL, 0), RULE_RX_LOAD: None, RULE_RX_BUFFERS: None}, 0
        )
    room = smallest_rx_room(table, speed, platform, rx)
    k, passes = rx_k(table, speed, platform, room.room_ticks)
    load = rx_load(table, room.gap_us)
    buffers = rx_buffers(table, platform.ring_frames)
    results: dict[int, Detail | None] = {
        RULE_RX_ROOM: None if passes else Detail(room.entry, 0),
        RULE_RX_LOAD: Detail(0, 0) if passes and load > k else None,
        RULE_RX_BUFFERS: Detail(0, 0) if RX_BUF_BYTES * buffers > platform.dma_bytes else None,
    }
    return RxRules(results, k)


class SortResult(NamedTuple):
    """Record indices in sorted order, comparisons, sum of m - 1 over the merges of m records."""

    order: list[int]
    comparisons: int
    most: int


def merge_runs(keys: Sequence[Any], left: list[int], right: list[int]) -> tuple[list[int], int]:
    """Return the merge of the runs left and right (record indices) and its comparisons."""
    merged: list[int] = []
    count = 0
    while left or right:
        take_left = not right
        if left and right:
            count += 1
            take_left = keys[left[0]] <= keys[right[0]]
        merged.append((left if take_left else right).pop(0))
    return merged, count


def merge_sort(keys: Sequence[Any]) -> SortResult:
    """Sort by the merge sort of the duplicate checks (LLR-CFG-054), written from the rule."""
    order, count, most, width = list(range(len(keys))), 0, 0, 1
    while width < len(keys):
        merged: list[int] = []
        for low in range(0, len(keys), 2 * width):
            left = order[low : low + width]
            right = order[low + width : low + 2 * width]
            most += len(left) + len(right) - 1 if right else 0
            run, comparisons = merge_runs(keys, left, right)
            merged += run
            count += comparisons
        order, width = merged, 2 * width
    return SortResult(order, count, most)


def compared_pairs(keys: Sequence[Sequence[Any]]) -> list[tuple[tuple[Any, ...], tuple[Any, ...]]]:
    """Return the pairs of keys merge_sort() compares, in turn."""
    pairs: list[tuple[tuple[Any, ...], tuple[Any, ...]]] = []

    class Key(tuple[Any, ...]):
        """A key (a sequence) that notes each comparison."""

        __slots__ = ()

        def __le__(self, other: tuple[Any, ...]) -> bool:
            """Note the pair, then compare as tuples."""
            pairs.append((self, other))
            return tuple(self) <= tuple(other)

    merge_sort([Key(key) for key in keys])
    return pairs
