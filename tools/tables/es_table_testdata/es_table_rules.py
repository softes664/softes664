# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Rules of the start-up check the test tables are built to pass or to break, computed here.

Part of the test table generator es_table_testdata.py (test data, host only): the rule
codes of the check and the rules the generator restates apart from module es_config: the duplicate
rules (0x168, 0x17C, 0x17D, 0x17E), rule group 7 (0x198, 0x199, 0x19A), rule group 8 (0x18F, 0x188,
0x18B) and rule group 9 (0x192 to 0x196, with K), and the values the ES derives (K and J,
derived()). Each rule function takes the records and returns None when the rule passes, else the
(index1, index2) of the reported detail.
"""

from __future__ import annotations

from collections import Counter
from collections.abc import Hashable, Sequence
from typing import Final

from es_table_format import (
    ACT_RX,
    ACT_TX,
    NO_VL,
    PERIOD_US,
    QUEUING,
    ROWS,
    RX,
    SAMPLING,
    SAP,
    TIME_MAX_US,
    TX,
)
from es_table_format import Entry, Port, Vl, parse
from es_table_target import J_BASE_NS, J_CAP_NS, NS_PER_BYTE, RX_BUF_BYTES, US_PER_MS
from es_table_target import WIRE_EXTRA_BYTES, BoardTarget, ElementCaps, frames, network_count
from es_table_target import r_ns, t_ns, up

# Rule codes of the start-up check (HLR-CFG, es_config.h ES_CFG_RULE_*) and the start-up codes of
# es_start() (LLR-TX-061, 062) the manifests name.
RULE_TOTAL_SIZE: Final = 0x111
RULE_VERSION: Final = 0x121
RULE_CRC: Final = 0x123
RULE_SPEED: Final = 0x132
RULE_RESERVED: Final = 0x133
RULE_VL_COUNT: Final = 0x140
RULE_PORT_COUNT: Final = 0x141
RULE_SCHED_COUNT: Final = 0x142
RULE_VL_COUNT_ZERO: Final = 0x144
RULE_LATE_REACTION: Final = 0x157
RULE_VL_LMAX: Final = 0x161
RULE_VL_NETWORK: Final = 0x163
RULE_DUP_VL_ID: Final = 0x168
RULE_RX_SLOTS: Final = 0x16B
RULE_PORT_RESERVED: Final = 0x17B
RULE_DUP_NAME: Final = 0x17C
RULE_DUP_TX_PORT: Final = 0x17D
RULE_DUP_RX_PORT: Final = 0x17E
RULE_BAG_SPACING: Final = 0x188
RULE_ENTRY_COUNT: Final = 0x18B
RULE_ENTRY_TIME: Final = 0x18F
RULE_TX_SPACING: Final = 0x192
RULE_ENTRY_SPACING: Final = 0x193
RULE_RX_ROOM: Final = 0x194
RULE_RX_LOAD: Final = 0x195
RULE_RX_BUFFERS: Final = 0x196
START_TX_MEMORY: Final = 0x197
RULE_TX_NO_PORT: Final = 0x198
RULE_TX_SAP: Final = 0x199
RULE_TX_ELEMENTS: Final = 0x19A
START_ACCIDENT: Final = 0x1E0
# The rules checked() and require_max() apply, in the check order of module es_config.
CHECK_ORDER: Final = (
    RULE_DUP_VL_ID,
    RULE_DUP_NAME,
    RULE_DUP_TX_PORT,
    RULE_DUP_RX_PORT,
    RULE_TX_NO_PORT,
    RULE_TX_SAP,
    RULE_TX_ELEMENTS,
    RULE_ENTRY_TIME,
    RULE_BAG_SPACING,
    RULE_ENTRY_COUNT,
    RULE_TX_SPACING,
    RULE_ENTRY_SPACING,
    RULE_RX_ROOM,
    RULE_RX_LOAD,
    RULE_RX_BUFFERS,
)
NETWORK_INDICES: Final = (0, 1)  # networks A and B of J

# The (index1, index2) of a failed rule.
Pair = tuple[int, int]


def entry_time(entries: Sequence[Entry]) -> Pair | None:
    """Return (i, 0) of the first entry that fails the entry time rule 0x18F (HLR-CFG-019).

    None when every entry passes.
    """
    for i, entry in enumerate(entries):
        if entry.time_us > TIME_MAX_US or (i > 0 and entry.time_us <= entries[i - 1].time_us):
            return (i, 0)
    return None


def first_equal(keys: Sequence[Hashable]) -> Pair | None:
    """Return (i, j): the lowest index i with an equal key at a lower index, j the lowest such.

    None when all keys are different.
    """
    seen: dict[Hashable, int] = {}
    for i, key in enumerate(keys):
        if key in seen:
            return (i, seen[key])
        seen[key] = i
    return None


def vl_id_dup(vls: Sequence[Vl]) -> Pair | None:
    """Return rule 0x168 (HLR-CFG-032, LLR-CFG-020.9) by first_equal() on the vl_ids."""
    return first_equal([vl.vl_id for vl in vls])


def address_key(port: Port) -> tuple[int, ...]:
    """Return the address fields of port the duplicate address rules compare (HLR-CFG-034)."""
    common = (port.vl_index, port.dst_udp, port.dir)
    if port.dir == TX:
        return (*common, port.src_udp, port.dst_kind, port.dst_user_id, port.dst_partition)
    return common


def port_dup(ports: Sequence[Port]) -> dict[int, Pair]:
    """Return {code: (i, j)} of the duplicate port rule reported, {} when none fails.

    Rules 0x17C (name), 0x17D and 0x17E (address of a transmit, a receive port) (HLR-CFG-034,
    LLR-CFG-021.12 to 021.14), by first_equal() on the names and on address_key().
    """
    name_at = first_equal([port.name for port in ports])
    addr_at = first_equal([address_key(port) for port in ports])
    if name_at is not None and (addr_at is None or name_at[0] <= addr_at[0]):
        return {RULE_DUP_NAME: name_at}
    if addr_at is not None:
        code = RULE_DUP_TX_PORT if ports[addr_at[0]].dir == TX else RULE_DUP_RX_PORT
        return {code: addr_at}
    return {}


def vl_no_port(vls: Sequence[Vl], ports: Sequence[Port]) -> Pair | None:
    """Return rule 0x198 (HLR-CFG-040, LLR-CFG-043): (v, 0) of a transmit VL without a port."""
    bound = {port.vl_index for port in ports if port.dir == TX}
    for vl_index, vl in enumerate(vls):
        if vl.dir == TX and vl_index not in bound:
            return (vl_index, 0)
    return None


def tx_sap_port(ports: Sequence[Port]) -> Pair | None:
    """Return the temporary rule 0x199 (HLR-CFG-044, LLR-CFG-044): (p, 0) of a transmit SAP port."""
    for i, port in enumerate(ports):
        if port.dir == TX and port.mode == SAP:
            return (i, 0)
    return None


def tx_elements(vls: Sequence[Vl], ports: Sequence[Port]) -> tuple[int, int]:
    """Return (messages, bodies): the elements the transmit ports need (LLR-TX-030, LLR-CFG-053).

    A sampling port one message; a queuing port queue_depth + 1 messages and (queue_depth + 1) x
    frames + networks bodies (HLR-CFG-048).
    """
    msgs = bodies = 0
    for port in ports:
        if port.dir == TX and port.mode == SAMPLING:
            msgs += 1
        elif port.dir == TX and port.mode == QUEUING:
            vl = vls[port.vl_index]
            msgs += port.queue_depth + 1
            bodies += (port.queue_depth + 1) * frames(port.max_msg, vl.lmax) + network_count(
                vl.networks
            )
    return msgs, bodies


def tx_storage(vls: Sequence[Vl], ports: Sequence[Port], target: ElementCaps) -> Pair | None:
    """Return rule 0x19A (HLR-CFG-048, LLR-CFG-053) from tx_elements(), msg_cap and body_cap.

    (0, 0) for too many messages, (0, 1) for too many bodies, None when the rule passes.
    """
    msgs, bodies = tx_elements(vls, ports)
    if msgs > target["msg_cap"]:
        return (0, 0)
    return (0, 1) if bodies > target["body_cap"] else None


def vl_spacing(vls: Sequence[Vl], entries: Sequence[Entry]) -> Pair | None:
    """Return the spacing rule 0x188 (HLR-CFG-020): (i, v) of the TX entry reported, cyclic."""
    last = {}
    for entry in entries:
        if entry.actions & ACT_TX:
            last[entry.vl_index] = entry.time_us - PERIOD_US
    for i, entry in enumerate(entries):
        if entry.actions & ACT_TX:
            vl_index = entry.vl_index
            if entry.time_us - last[vl_index] < vls[vl_index].bag_ms * US_PER_MS:
                return (i, vl_index)
            last[vl_index] = entry.time_us
    return None


def vl_entries(vls: Sequence[Vl], entries: Sequence[Entry]) -> Pair | None:
    """Return the entry count rule 0x18B (HLR-CFG-020): (v, 0) of the transmit VL reported."""
    count = Counter(entry.vl_index for entry in entries if entry.actions & ACT_TX)
    for vl_index, vl in enumerate(vls):
        if vl.dir == TX and count[vl_index] * vl.bag_ms != ROWS:
            return (vl_index, 0)
    return None


def d_ticks(entries: Sequence[Entry], a_index: int, b_index: int, tpm: int) -> int:
    """Return D(a, b) of LLR-CFG on the converted times C = floor(time x tpm / 1000).

    C(a) - C(b) when b is lower than a, else C(a) + P - C(b) (P = 128 x tpm when b = a).
    """
    time_a_ticks = entries[a_index].time_us * tpm // US_PER_MS
    time_b_ticks = entries[b_index].time_us * tpm // US_PER_MS
    if b_index < a_index:
        return time_a_ticks - time_b_ticks
    return time_a_ticks + ROWS * tpm - time_b_ticks


def tx_spacing(
    vls: Sequence[Vl], entries: Sequence[Entry], speed: int, target: BoardTarget
) -> Pair | None:
    """Return the TX spacing rule 0x192 (HLR-CFG-021, LLR-CFG-024.1): (i, p), p the previous TX.

    By d_ticks(), up() and t_ns(); None when every TX entry passes.
    """
    tpm = target["ticks_per_ms"]
    tx = [i for i, entry in enumerate(entries) if entry.actions & ACT_TX]
    if not tx:
        return None
    previous = tx[-1]
    for i in tx:
        need = up(t_ns(vls[entries[previous].vl_index].lmax, speed, target), tpm)
        if d_ticks(entries, i, previous, tpm) < need:
            return (i, previous)
        previous = i
    return None


def entry_spacing(entries: Sequence[Entry], speed: int, target: BoardTarget) -> Pair | None:
    """Return the entry spacing rule 0x193 (HLR-CFG-021, LLR-CFG-024.2): (i, pe(i)), cyclic.

    By d_ticks(), up() and t_ns(0); None when every entry passes.
    """
    tpm = target["ticks_per_ms"]
    need = up(t_ns(0, speed, target), tpm)
    for i in range(len(entries)):
        before = i - 1 if i > 0 else len(entries) - 1
        if d_ticks(entries, i, before, tpm) < need:
            return (i, before)
    return None


def rx_room(
    vls: Sequence[Vl], entries: Sequence[Entry], speed: int, target: BoardTarget
) -> tuple[Pair | None, int, int]:
    """Return (result, K, G) of the RX room rule 0x194 (HLR-CFG-035, LLR-CFG-037) and of K.

    K by HLR-CFG-028, LLR-CFG-033; by d_ticks(), up(), t_ns() and r_ns(); result None when the
    rule passes, else its (i, j); G in us, the input of rx_load().
    """
    tpm = target["ticks_per_ms"]
    count_all = len(entries)
    rx = [i for i, entry in enumerate(entries) if entry.actions & ACT_RX]
    if not rx:
        return (NO_VL, 0), 0, 0
    room_t0 = up(t_ns(0, speed, target), tpm)
    rooms, largest_gap_us = [], 0
    for j, i in enumerate(rx):
        following = rx[(j + 1) % len(rx)]
        count = following - i if following > i else following + count_all - i
        rooms.append((d_ticks(entries, following, i, tpm) - count * room_t0, i))
        gap = (entries[following].time_us - entries[i].time_us) % PERIOD_US or PERIOD_US
        largest_gap_us = max(largest_gap_us, gap)
    room, at = min(rooms)
    if any(vl.dir == RX for vl in vls):
        fits = [
            k
            for k in range(1, target["rx_ring_total"] + 1)
            if up(r_ns(k, speed, target), tpm) < room
        ]
        k_frames = max(fits, default=0)
        return (None if 1 in fits else (at, 0)), k_frames, largest_gap_us
    passed = up(r_ns(0, speed, target), tpm) < room
    return (None if passed else (at, 0)), 0, largest_gap_us


def rx_load(vls: Sequence[Vl], largest_gap_us: int, k_frames: int) -> Pair | None:
    """Return the RX load rule 0x195 (HLR-CFG-036, LLR-CFG-038) from G (us) and K of rx_room().

    (0, 0) when it fails, None when it passes.
    """
    total = sum(
        network_count(vl.networks) * -(-largest_gap_us // (vl.bag_ms * US_PER_MS))
        for vl in vls
        if vl.dir == RX
    )
    return (0, 0) if total > k_frames else None


def rx_buffers(vls: Sequence[Vl], ports: Sequence[Port], target: BoardTarget) -> Pair | None:
    """Return the receive buffer rule 0x196 (HLR-CFG-037, LLR-CFG-039).

    By frames() and the rx_ring_total and rx_dma_bytes of target: (0, 0) when it fails, None when
    it passes.
    """
    buffers = target["rx_ring_total"]
    largest: dict[int, int] = {}
    for port in ports:
        if port.dir == RX:
            chains = 2 if port.mode == SAMPLING else port.queue_depth
            buffers += chains * frames(port.max_msg, vls[port.vl_index].lmax)
            largest[port.vl_index] = max(largest.get(port.vl_index, 0), port.max_msg)
    buffers += sum(
        vls[vl_index].rx_slots * frames(msg, vls[vl_index].lmax)
        for vl_index, msg in largest.items()
    )
    return (0, 0) if RX_BUF_BYTES * buffers > target["rx_dma_bytes"] else None


def group9(
    vls: Sequence[Vl],
    ports: Sequence[Port],
    entries: Sequence[Entry],
    speed: int,
    target: BoardTarget,
) -> tuple[dict[int, Pair | None], int]:
    """Return the results of rule group 9 in check order {code: None or (i, j)} and K.

    0x195 is None (not reached) when 0x194 fails: the load needs the K of a passed room rule.
    """
    room, k_frames, largest_gap_us = rx_room(vls, entries, speed, target)
    results = {
        RULE_TX_SPACING: tx_spacing(vls, entries, speed, target),
        RULE_ENTRY_SPACING: entry_spacing(entries, speed, target),
        RULE_RX_ROOM: room,
        RULE_RX_LOAD: rx_load(vls, largest_gap_us, k_frames) if room is None else None,
        RULE_RX_BUFFERS: rx_buffers(vls, ports, target),
    }
    return results, k_frames


def j_ns(vls: Sequence[Vl], speed: int) -> list[int]:
    """Return the transmit lateness bound J per network [J_A, J_B] in ns (HLR-CFG-027, LLR-CFG-032).

    From J_BASE_NS, J_CAP_NS, WIRE_EXTRA_BYTES and NS_PER_BYTE.
    """
    return [
        min(
            J_BASE_NS
            + sum(
                (vl.lmax + WIRE_EXTRA_BYTES) * NS_PER_BYTE[speed]
                for vl in vls
                if vl.dir == TX and vl.networks & (1 << network)
            ),
            J_CAP_NS,
        )
        for network in NETWORK_INDICES
    ]


def derived(table: bytes | bytearray, target: BoardTarget) -> tuple[int, ...]:
    """Return (K, J of network A, J of network B) the ES derives from a table that passes.

    By group9() and j_ns() with target.
    """
    speed, vls, ports, entries = parse(table)
    k_frames = group9(vls, ports, entries, speed, target)[1]
    return (k_frames, *j_ns(vls, speed))
