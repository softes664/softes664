# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""The TX test tables for board tests of transmission (written with --tx) and tx_start.txt.

Part of the test table generator es_table_testdata.py (test data, host only):
tx_100.bin, tx_10.bin, tx_gap_100.bin, tx_gap_10.bin, tx_mem.bin and tx_acc.bin pass the start-up
check (manifest tables.txt class ok); tx_no_port.bin and tx_sap.bin are rejected with 0x198 and
0x199 (class idle). tx_start.txt holds their start-up expectations (FILE SPEED START CODE DETAIL).
They are a separate set: tx_mem.bin needs about 170 ports, more than the small capacities of the
host tests of the main set.
"""

from __future__ import annotations

from collections.abc import Sequence
from typing import Final, NamedTuple

from es_table_format import ACCIDENT_LIMIT, ACT_RX, ACT_TX, H_ACCIDENT_LIMIT, MULTICAST, NET_A
from es_table_format import NO_VL, QUEUING, ROW, ROWS, SAMPLING, TX, MaximaError, Port, Table, Vl
from es_table_format import build, header, require
from es_table_good import Event, checked, elements_fit, timeline, tx_no_port, tx_sap
from es_table_rules import RULE_TX_NO_PORT, RULE_TX_SAP, START_ACCIDENT, START_TX_MEMORY
from es_table_target import FRAME_MAX, FRAME_MIN, SABRELITE, TX_ELEMENTS, TX_POOL_BYTES
from es_table_target import UDP_OVERHEAD, ENTRY_CAP, PORT_CAP, VL_CAP, US_PER_MS, ElementCaps
from es_table_target import t_ns, tx_need_bytes, up

# TX test tables. Three transmit VLs on network A, each with one transmit port, and an RX entry (no
# receive VL) in the middle of every row of 1 ms, so the RX level runs (liveness check and watchdog
# kick) once per ms:
#   VL 0 (vl_id 0x0011, Lmax 128, BAG 8 ms): sampling port ESR_SMP (max_msg 64), TX entries at the
#        start of the rows r with r % 8 = 2 (16 per period);
#   VL 1 (vl_id 0x0012, Lmax 256, BAG 16 ms): sampling port ESR_ONW (max_msg 100), rows r % 16 = 3
#        (8 per period);
#   VL 2 (vl_id 0x0013, Lmax 1518, BAG 4 ms): queuing port ESR_QUE (max_msg 2000: two IP
#        fragments, queue depth 8), rows r % 4 = 0 (32 per period).
# A TX entry follows a TX entry of VL 2 by at least 2 ms, above T(1518) at 10 Mb/s (1.255 ms): the
# tables pass the start-up check at 10 and 100 Mb/s.
TX_VLS: Final = (
    Vl(0x0011, 128, TX, 8, NET_A, 1, 1, 0),
    Vl(0x0012, 256, TX, 16, NET_A, 1, 1, 0),
    Vl(0x0013, 1518, TX, 4, NET_A, 1, 1, 0),
)
TX_PORTS: Final = (
    Port(64, 0, 0, 1100, 2100, 0, SAMPLING, TX, 1, 0, MULTICAST, 0, "ESR_SMP"),
    Port(100, 0, 1, 1101, 2101, 0, SAMPLING, TX, 1, 0, MULTICAST, 0, "ESR_ONW"),
    Port(2000, 8, 2, 1102, 2102, 0, QUEUING, TX, 1, 0, MULTICAST, 0, "ESR_QUE"),
)
TX_ROWS_OF: Final = ((8, 2), (16, 3), (4, 0))  # per TX VL: (row step, first row) of its entries
TX_RX_OFFSET: Final = 500  # RX entry of every row, us after the row start
TX_ACCIDENT_LIMIT: Final = 2  # accident_limit of tx_acc.bin
TX_MEM_MSG: Final = 64  # max_msg of the added ports of tx_mem.bin
TX_MEM_UDP: Final = 3000  # first src_udp/dst_udp of the added ports
ACCIDENT_REASON_STEP: Final = 3  # kept accident reason STEP of tx_acc.bin (LLR-TX-062)
REASON_SHIFT: Final = 24  # start report detail (reason << REASON_SHIFT) | count (LLR-TX-062)
SPEED_10: Final = 10  # link speeds of the TX tables, Mb/s
SPEED_100: Final = 100
# config_id of the TX tables
TX_100_ID: Final = 0x20261210
TX_10_ID: Final = 0x20261211
TX_MEM_ID: Final = 0x20261212
TX_ACC_ID: Final = 0x20261213
TX_GAP_100_ID: Final = 0x20261214
TX_GAP_10_ID: Final = 0x20261215

# Exact-gap tables tx_gap_100.bin and tx_gap_10.bin (the spacing check, gate (A) of es_tx.c, at the
# smallest distance the table check allows, rule 0x192 at equality): four transmit VLs (smallest,
# middle, largest Lmax, the ports and their order as in TX_PORTS, and VL 3 that only ends the chain,
# with the sampling port TX_GAP_PORT), one entry each in a chain every TX_GAP_BAG ms in the order
# largest, smallest, middle, VL 3, each start exactly up(T(lmax)) after the one before it in the
# chain; RX action on TX entries (largest in even chains, smallest in odd ones), no RX entry alone.
# The port TX_GAP_PORT also tells the test image to load the memory: every chain meets cold caches.
# The chains begin TX_GAP_START after the period start: a test image can write its ports between
# es_start() and entry 0, so the first handler run has a frame.
TX_GAP_BAG: Final = 4
TX_GAP_START: Final = 2000  # us: first entry after the start of the period
TX_GAP_SMALL: Final = 64
TX_GAP_MIDDLE: Final = 256
TX_GAP_LAST: Final = 128
TX_GAP_ORDER: Final = (2, 0, 1, 3)  # VL indices in chain order
TX_GAP_VL: Final = Vl(0x0014, TX_GAP_LAST, TX, TX_GAP_BAG, NET_A, 1, 1, 0)
TX_GAP_PORT: Final = Port(
    TX_GAP_LAST - UDP_OVERHEAD, 0, 3, 1103, 2103, 0, SAMPLING, TX, 1, 0, MULTICAST, 0, "ESR_END"
)


class TxStart(NamedTuple):
    """Start-up expectation of a TX table (a line of tx_start.txt).

    start: run (starts and sends, the frames are judged; also used for runs with a link loss), gap
    (as run, the exact-gap tables, not used with a link loss), idle (safe idle with CODE and DETAIL
    right after the start report), cfgidle (safe idle with CODE and DETAIL from the table check of
    es_config_init(), no start report), accident (runs in which the application stops returning:
    accident_limit runs, each reset by the watchdog after a liveness stop, then the safe idle with
    CODE and DETAIL).
    """

    name: str
    speed: int
    start: str
    code: int | None
    detail: int | None


def tx_events() -> list[Event]:
    """Return the events of the TX tables: TX entries of TX_ROWS_OF, an RX entry in every row."""
    events = [
        (row * ROW, vl_index, ACT_TX)
        for vl_index, (step, first) in enumerate(TX_ROWS_OF)
        for row in range(first, ROWS, step)
    ]
    return events + [(row * ROW + TX_RX_OFFSET, NO_VL, ACT_RX) for row in range(ROWS)]


def exact_gap(lmax: int, speed: int) -> int | None:
    """Return up(T(lmax)) in us when it is a whole number of us with the SABRE Lite values."""
    tpm = SABRELITE["ticks_per_ms"]
    gap_us, rest = divmod(up(t_ns(lmax, speed, SABRELITE), tpm) * US_PER_MS, tpm)
    return None if rest else gap_us


def tx_gap_parts(speed: int) -> tuple[list[Vl], list[Port], list[Event]]:
    """Return the VLs, ports and events of the exact-gap table at link speed speed.

    Lmax of the largest VL the largest value, that of the middle VL the smallest value from
    TX_GAP_MIDDLE on with a whole up(T(lmax)) in us; every port a message of one frame of exactly
    Lmax (max_msg lmax - 47).
    """
    large = next(x for x in range(FRAME_MAX, FRAME_MIN, -1) if exact_gap(x, speed) is not None)
    middle = next(x for x in range(TX_GAP_MIDDLE, FRAME_MAX) if exact_gap(x, speed) is not None)
    require(
        exact_gap(TX_GAP_SMALL, speed) is not None,
        f"tx_gap: up(T({TX_GAP_SMALL})) at {speed} Mb/s is no whole number of us",
    )
    lmax = (TX_GAP_SMALL, middle, large)
    # TX_VLS, TX_PORTS and lmax have one element per VL of the chain but VL 3
    vls = [vl._replace(lmax=lmax[i], bag_ms=TX_GAP_BAG) for i, vl in enumerate(TX_VLS)]
    vls.append(TX_GAP_VL)
    ports = [port._replace(max_msg=lmax[i] - UDP_OVERHEAD) for i, port in enumerate(TX_PORTS)]
    ports.append(TX_GAP_PORT)
    events = []
    for chain in range(ROWS // TX_GAP_BAG):
        time_us = chain * TX_GAP_BAG * ROW + TX_GAP_START
        for k, vl_index in enumerate(TX_GAP_ORDER):
            events.append((time_us, vl_index, ACT_TX | ACT_RX if k == chain % 2 else ACT_TX))
            if vl_index < len(lmax):
                time_us += exact_gap(lmax[vl_index], speed) or 0
    return vls, ports, events


def tx_gap_table(name: str, config_id: int, speed: int) -> bytes:
    """Return the exact-gap table at link speed speed, checked against the schedule rules."""
    vls, ports, events = tx_gap_parts(speed)
    checked(name, (vls, ports, events), speed)
    entries = timeline(events)
    return build(header(config_id, speed, vls, ports, entries), vls, ports, entries)


def tx_table(
    name: str,
    config_id: int,
    speed: int,
    ports: Sequence[Port] = TX_PORTS,
    accident_limit: int = ACCIDENT_LIMIT,
) -> bytes:
    """Return a TX table at link speed speed, checked against the schedule rules (checked()).

    config_id and accident_limit in the header.
    """
    vls, table_ports = list(TX_VLS), list(ports)
    entries = timeline(tx_events())
    checked(name, (vls, table_ports, tx_events()), speed)
    fields = [
        (off, fmt, accident_limit if off == H_ACCIDENT_LIMIT else value)
        for off, fmt, value in header(config_id, speed, vls, table_ports, entries)
    ]
    return build(fields, vls, table_ports, entries)


def tx_mem_ports(max_port: int) -> list[Port]:
    """Return TX_PORTS and ports added on VL 2 until the TX layout is above TX_POOL_BYTES.

    Transmit sampling ports on VL 2 (Lmax 1518: 3 bodies of 1504 bytes each) until the SABRE Lite
    TX layout is above the pool; MaximaError when that needs more than max_port ports.
    """
    ports = list(TX_PORTS)
    while tx_need_bytes(TX_VLS, ports) <= TX_POOL_BYTES:
        added = len(ports) - len(TX_PORTS)
        udp = TX_MEM_UDP + added
        name = f"ESR_M{added:03d}"
        ports.append(Port(TX_MEM_MSG, 0, 2, udp, udp, 0, SAMPLING, TX, 1, 0, MULTICAST, 0, name))
    if len(ports) > max_port:
        raise MaximaError(
            f"max-port {max_port}: tx_mem.bin needs {len(ports)} ports to exceed the "
            f"TX pool of {TX_POOL_BYTES} bytes"
        )
    return ports


def tx_fits(max_vl: int, max_port: int, max_sched: int) -> None:
    """Raise MaximaError for capacities the TX tables (tx_100.bin as the base) do not fit."""
    need = {
        "max-vl": (max_vl, len(TX_VLS)),
        "max-port": (max_port, len(TX_PORTS)),
        "max-sched": (max_sched, len(tx_events())),
    }
    for opt, (have, want) in need.items():
        if have < want:
            raise MaximaError(f"{opt} {have}: the TX tables need {want}")


def tx_tables(
    max_vl: int = VL_CAP,
    max_port: int = PORT_CAP,
    max_sched: int = ENTRY_CAP,
    max_msg: int = TX_ELEMENTS,
    max_body: int = TX_ELEMENTS,
) -> tuple[list[Table], list[TxStart]]:
    """Return the TX test tables and their start-up expectations (tables, starts).

    tx_100.bin and tx_10.bin (100, 10 Mb/s): run; tx_gap_100.bin, tx_gap_10.bin (tx_gap_parts()):
    gap; tx_mem.bin: tx_100.bin with transmit sampling ports added on VL 2 until the TX layout of
    the SABRE Lite exceeds its TX pool: es_start() idles with 0x197 (LLR-TX-061, LLR-CFG-003),
    detail 0; tx_acc.bin: tx_100.bin with accident_limit 2: accident (two liveness stops, reason
    STEP 3), idle 0x1E0 with detail (3 << 24) | 2 (LLR-TX-062); tx_no_port.bin and tx_sap.bin (also
    in the main set, manifest class idle 0x198 and 0x199, detail (2 << 16)): es_config_init()
    idles before es_start(), no start report (start cfgidle).
    """
    tx_fits(max_vl, max_port, max_sched)
    # tx_mem.bin has the ports of the others and more
    caps: ElementCaps = {"msg_cap": max_msg, "body_cap": max_body}
    elements_fit("tx_mem.bin", TX_VLS, tx_mem_ports(max_port), caps)
    no_port, no_port_detail = tx_no_port()
    sap, sap_detail = tx_sap()
    accident_detail = (ACCIDENT_REASON_STEP << REASON_SHIFT) | TX_ACCIDENT_LIMIT
    built = {
        "tx_100.bin": tx_table("tx_100.bin", TX_100_ID, SPEED_100),
        "tx_10.bin": tx_table("tx_10.bin", TX_10_ID, SPEED_10),
        "tx_gap_100.bin": tx_gap_table("tx_gap_100.bin", TX_GAP_100_ID, SPEED_100),
        "tx_gap_10.bin": tx_gap_table("tx_gap_10.bin", TX_GAP_10_ID, SPEED_10),
        "tx_mem.bin": tx_table("tx_mem.bin", TX_MEM_ID, SPEED_100, tx_mem_ports(max_port)),
        "tx_acc.bin": tx_table(
            "tx_acc.bin", TX_ACC_ID, SPEED_100, accident_limit=TX_ACCIDENT_LIMIT
        ),
    }
    tabs = [Table(name, data, "ok", None, None) for name, data in built.items()]
    tabs.append(Table("tx_no_port.bin", no_port, "idle", RULE_TX_NO_PORT, no_port_detail))
    tabs.append(Table("tx_sap.bin", sap, "idle", RULE_TX_SAP, sap_detail))
    starts = [
        TxStart("tx_100.bin", SPEED_100, "run", None, None),
        TxStart("tx_10.bin", SPEED_10, "run", None, None),
        TxStart("tx_gap_100.bin", SPEED_100, "gap", None, None),
        TxStart("tx_gap_10.bin", SPEED_10, "gap", None, None),
        TxStart("tx_mem.bin", SPEED_100, "idle", START_TX_MEMORY, 0),
        TxStart("tx_acc.bin", SPEED_100, "accident", START_ACCIDENT, accident_detail),
        TxStart("tx_no_port.bin", SPEED_100, "cfgidle", RULE_TX_NO_PORT, no_port_detail),
        TxStart("tx_sap.bin", SPEED_100, "cfgidle", RULE_TX_SAP, sap_detail),
    ]
    return tabs, starts


def tx_manifest(starts: Sequence[TxStart]) -> str:
    """Return tx_start.txt: one line per TX table, FILE SPEED START CODE DETAIL ('-' for none)."""
    lines = [
        "# FILE SPEED START CODE DETAIL (es_table_testdata.py --tx; start-up expectation of "
        "the es_tx_run board test)"
    ]
    for start in starts:
        code = "- -" if start.code is None else f"0x{start.code:03x} 0x{start.detail:08x}"
        lines.append(f"{start.name} {start.speed} {start.start} {code}")
    return "\n".join(lines) + "\n"
