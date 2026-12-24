# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""The main table set, for the tests of the start-up check, and its manifest tables.txt.

Part of the test table generator es_table_testdata.py (test data, host only): tables()
collects every table of the main set for a board of the given capacities (good tables, maximal
tables, region.bin, the copies of good.bin with one field changed, the bad tables of
es_table_bad.py, no_vl.bin, zero.bin) in the order of the manifest; manifest() writes its lines.
The file catalogue is in the comments above each function.
"""

from __future__ import annotations

import struct
from collections.abc import Sequence
from typing import Final, NamedTuple

from es_table_format import BAD_RESERVED_PORT, CRC_MASK, H_BSP_ID, H_CRC, H_LATE_REACTION
from es_table_format import H_MAGIC, H_RESERVED28, H_RESERVED32, H_SPEED, H_VERSION, HEAD_FORMAT
from es_table_format import HEADER_BYTES, MAGIC, NET_A, NET_B, NO_VL, OLD_RX_POLL, OLD_T_APP_MS
from es_table_format import OLD_TX_MODE, OLD_VERSION, OTHER_BSP_ID, P_RESERVED14, PERIOD_US
from es_table_format import PORT_BYTES, REGION_BYTES, V_LMAX, V_NETWORKS, V_RX_SLOTS, VERSION
from es_table_format import VL_BYTES, ZERO_BYTES, Entry, MaximaError, Table, build, header, seal
from es_table_bad import bad_entry_time, bad_rx, bad_schedule, bad_tx_storage_tables
from es_table_bad import count_tables, dup_tables, limit_tables
from es_table_good import GOOD_CONFIG_ID, GOOD_SPEED, GOOD_VLS, elements_fit, good, good_depth
from es_table_good import good_elements, good_fits, good_k, good_parts, tx_no_port, tx_sap
from es_table_max import maximal_rx, maximal_rx_ports, maximal_tx
from es_table_rules import RULE_CRC, RULE_ENTRY_SPACING, RULE_ENTRY_TIME, RULE_LATE_REACTION
from es_table_rules import RULE_PORT_RESERVED, RULE_RESERVED, RULE_RX_BUFFERS, RULE_RX_LOAD
from es_table_rules import RULE_RX_ROOM, RULE_RX_SLOTS, RULE_SPEED, RULE_TOTAL_SIZE
from es_table_rules import RULE_TX_NO_PORT, RULE_TX_SAP, RULE_TX_SPACING, RULE_VERSION
from es_table_rules import RULE_VL_COUNT_ZERO, RULE_VL_LMAX, RULE_VL_NETWORK
from es_table_target import ENTRY_CAP, MAX_TARGET, PORT_CAP, SABRELITE, TX_ELEMENTS, VL_CAP
from es_table_target import BoardTarget, Capacities, gap_us, t_ns, with_caps

RECEIVE_VL_RECORD: Final = HEADER_BYTES + VL_BYTES * 1  # VL record 1 of good.bin, the receive VL
GOOD_10_SPEED: Final = 10  # link speed of good_10.bin, Mb/s
TX_SPACING_BEFORE_END_US: Final = 130  # tx_spacing.bin: VL 2 this long before the period end


class GoodPatch(NamedTuple):
    """A copy of good.bin with one field changed (CRC recomputed) and its manifest line."""

    name: str
    offset: int
    fmt: str
    value: int
    code: int
    detail: int


# bad_vl_lmax.bin: lmax 1519 in VL record 1: rule 0x161, detail 0x00010000 (index1 = VL record 1).
# bad_speed.bin: the speed field 50: rule 0x132, detail 0. bad_speed1000.bin: the speed field 1000
# (a format speed, but not in the ES set of the SABRE Lite, which supports 10 and 100 Mb/s only):
# rule 0x132, detail 0. bad_vl_net_b.bin: VL record 1 on networks A and B (network B is not
# configured on the SABRE Lite): rule 0x163, detail 0x00010000. bad_reserved.bin: the reserved
# field at offset 28 1000, the t_app_ms of a version 3 table: rule 0x133, detail 0.
# bad_reserved32.bin: the reserved field at offset 32 1000, the rx_poll of a version 3 table: rule
# 0x133, detail 0. bad_late_reaction.bin: late_reaction 0 (no default): rule 0x157, detail 0.
# bad_rx_slots.bin: rx_slots 5 in VL record 1 (receive VL, 1 to 4): rule 0x16B, detail 0x00010000.
# bad_port_reserved.bin: the reserved byte 14 of port record 2 (the second transmit sampling port)
# 1, the tx_mode periodic of format version 4: rule 0x17B, detail 0x00020000.
GOOD_PATCHES: Final = (
    GoodPatch("bad_vl_lmax.bin", RECEIVE_VL_RECORD + V_LMAX, ">H", 1519, RULE_VL_LMAX, 1 << 16),
    GoodPatch("bad_speed.bin", H_SPEED, ">I", 50, RULE_SPEED, 0),
    GoodPatch("bad_speed1000.bin", H_SPEED, ">I", 1000, RULE_SPEED, 0),
    GoodPatch(
        "bad_vl_net_b.bin",
        RECEIVE_VL_RECORD + V_NETWORKS,
        ">B",
        NET_A | NET_B,
        RULE_VL_NETWORK,
        1 << 16,
    ),
    GoodPatch("bad_reserved.bin", H_RESERVED28, ">I", OLD_T_APP_MS, RULE_RESERVED, 0),
    GoodPatch("bad_reserved32.bin", H_RESERVED32, ">I", OLD_RX_POLL, RULE_RESERVED, 0),
    GoodPatch("bad_late_reaction.bin", H_LATE_REACTION, ">B", 0, RULE_LATE_REACTION, 0),
    GoodPatch("bad_rx_slots.bin", RECEIVE_VL_RECORD + V_RX_SLOTS, ">B", 5, RULE_RX_SLOTS, 1 << 16),
    GoodPatch(
        "bad_port_reserved.bin",
        HEADER_BYTES + VL_BYTES * GOOD_VLS + PORT_BYTES * BAD_RESERVED_PORT + P_RESERVED14,
        ">B",
        OLD_TX_MODE,
        RULE_PORT_RESERVED,
        BAD_RESERVED_PORT << 16,
    ),
)


def patched(table: bytes, fmt: str, offset: int, value: int) -> bytes:
    """Return table with value written at offset in the struct format fmt and the CRC recomputed."""
    copy = bytearray(table)
    struct.pack_into(fmt, copy, offset, value)
    seal(copy)
    return bytes(copy)


# bad_crc.bin: good.bin with its crc32 field inverted: rule 0x123, detail 0. bad_version.bin:
# good.bin with format_version 4 (the format with tx_mode in byte 14 of the port record): rule
# 0x121, detail 0. The others: GOOD_PATCHES.
def patched_tables(good_100: bytes) -> list[Table]:
    """Return the copies of good.bin with one field changed, in the order of the manifest."""
    bad_crc = bytearray(good_100)
    crc = struct.unpack_from(">I", good_100, H_CRC)[0]
    struct.pack_into(">I", bad_crc, H_CRC, crc ^ CRC_MASK)
    bad_version = bytearray(good_100)
    struct.pack_into(">H", bad_version, H_VERSION, OLD_VERSION)  # not covered by the CRC
    tabs = [
        Table("bad_crc.bin", bytes(bad_crc), "idle", RULE_CRC, 0),
        Table("bad_version.bin", bytes(bad_version), "idle", RULE_VERSION, 0),
    ]
    for patch in GOOD_PATCHES:
        data = patched(good_100, patch.fmt, patch.offset, patch.value)
        tabs.append(Table(patch.name, data, "idle", patch.code, patch.detail))
    return tabs


# good_bsp_id.bin: good.bin with bsp_id OTHER_BSP_ID 2 (CRC recomputed): passes (no rule reads
# bsp_id); es_config_init() calls board_warn_bsp_id(2, 1) after the passed check (warning line
# "### softes664 warning bsp_id table=0x00000002 board=0x00000001", LLR-CFG-031, LLR-BOARD-048).
def good_tables(good_100: bytes, max_port: int, target: BoardTarget) -> list[Table]:
    """Return the tables that pass the start-up check of the SABRE Lite (class ok)."""
    return [
        Table("good.bin", good_100, "ok", None, None),
        Table("good_10.bin", good(GOOD_10_SPEED), "ok", None, None),
        Table("good_k.bin", good_k()[0], "ok", None, None),
        Table("good_bsp_id.bin", patched(good_100, ">I", H_BSP_ID, OTHER_BSP_ID), "ok", None, None),
        Table("good_depth.bin", good_depth(target), "ok", None, None),
        Table("good_elements.bin", good_elements(max_port, target), "ok", None, None),
    ]


def maximal_tables(max_vl: int, max_port: int, max_sched: int, target: BoardTarget) -> list[Table]:
    """Return the maximal tables at the capacities, for the pure check with target (class max)."""
    return [
        Table("max_tx.bin", maximal_tx(max_vl, max_port, max_sched, target), "max", None, None),
        Table("max_rx.bin", maximal_rx(max_vl, max_port, max_sched, target), "max", None, None),
        Table(
            "max_ports.bin",
            maximal_tx(2, max_port, max_sched, target, "max_ports.bin"),
            "max",
            None,
            None,
        ),
        Table("max_rx_ports.bin", maximal_rx_ports(max_port, max_sched, target), "max", None, None),
    ]


def early_tables() -> dict[str, Table]:
    """Return the bad tables of rule groups 7 to 9 that need no capacity, by file name."""
    g0 = gap_us(t_ns(0, GOOD_SPEED, SABRELITE), SABRELITE)
    tabs = {}
    data, detail = bad_entry_time()
    tabs["bad_entry_time.bin"] = Table("bad_entry_time.bin", data, "idle", RULE_ENTRY_TIME, detail)
    for name, rule, tx2_start in (
        ("entry_spacing.bin", RULE_ENTRY_SPACING, 2 * g0 - 1),
        ("tx_spacing.bin", RULE_TX_SPACING, PERIOD_US - TX_SPACING_BEFORE_END_US),
    ):
        data, detail = bad_schedule(name, rule, tx2_start)
        tabs[name] = Table(name, data, "idle", rule, detail)
    for rule, kind in (
        (RULE_RX_ROOM, "room"),
        (RULE_RX_LOAD, "load"),
        (RULE_RX_BUFFERS, "buffers"),
    ):
        name = f"bad_rx_{kind}.bin"
        data, detail = bad_rx(name, rule)
        tabs[name] = Table(name, data, "idle", rule, detail)
    data, detail = tx_no_port()
    tabs["tx_no_port.bin"] = Table("tx_no_port.bin", data, "idle", RULE_TX_NO_PORT, detail)
    data, detail = tx_sap()
    tabs["tx_sap.bin"] = Table("tx_sap.bin", data, "idle", RULE_TX_SAP, detail)
    return tabs


# region.bin: a table of the configuration region size (default 1 MB): magic, version 5, header
# size, total_size = the region size and its CRC, every other byte 0; the CRC runs over the whole
# region, then the speed rule rejects it (speed field 0): rule 0x132, detail 0.
def region(region_bytes: int) -> bytes:
    """Return the region-size table: total_size = region_bytes, valid CRC, speed field 0."""
    table = bytearray(region_bytes)
    struct.pack_into(HEAD_FORMAT, table, H_MAGIC, MAGIC, VERSION, HEADER_BYTES, region_bytes)
    seal(table)
    return bytes(table)


# no_vl.bin: the header values of good.bin with no VL, no port and one entry at 0 without an action
# (correct layout): rule 0x144, detail 0. zero.bin: 4096 zero bytes ("no table": DDR keeps an old
# table across a warm reset): rule 0x111 (total_size 0), detail 0.
def no_vl() -> bytes:
    """Return no_vl.bin: no VL, no port, one entry at 0 without an action (rule 0x144 first)."""
    entries = [Entry(0, NO_VL, 0)]
    return build(header(GOOD_CONFIG_ID, GOOD_SPEED, [], [], entries), [], [], entries)


def region_fits(tabs: Sequence[Table], region_bytes: int) -> None:
    """Raise MaximaError for a table (but region.bin) larger than region_bytes."""
    for table in tabs:
        if table.expect != "region" and len(table.data) > region_bytes:
            raise MaximaError(
                f"region-bytes {region_bytes}: {table.name} has {len(table.data)} bytes"
            )


def tables(  # noqa: PLR0913, PLR0917  (reason below)
    max_vl: int = VL_CAP,
    max_port: int = PORT_CAP,
    max_sched: int = ENTRY_CAP,
    region_bytes: int = REGION_BYTES,
    max_msg: int = TX_ELEMENTS,
    max_body: int = TX_ELEMENTS,
) -> list[Table]:
    """Return the tables of the main set for a board of these capacities, in manifest order.

    MaximaError for capacities or a region the tables cannot be built for.
    """
    # Exception (number of parameters): six, the keyword interface of the callers
    # (es_table_cross.py, the tests).
    good_fits(max_vl, max_port, max_sched)
    caps: Capacities = {
        "vl_cap": max_vl,
        "port_cap": max_port,
        "entry_cap": max_sched,
        "msg_cap": max_msg,
        "body_cap": max_body,
    }
    good_vls, good_ports, _ = good_parts()
    elements_fit("good.bin", good_vls, good_ports, caps)
    target, max_target = with_caps(SABRELITE, caps), with_caps(MAX_TARGET, caps)
    good_100 = good(GOOD_SPEED)
    early = early_tables()
    tabs = [
        *good_tables(good_100, max_port, target),
        *maximal_tables(max_vl, max_port, max_sched, max_target),
        Table("region.bin", region(region_bytes), "region", RULE_SPEED, 0),
        *patched_tables(good_100),
        *count_tables(max_vl, max_port, max_sched),
        *dup_tables(max_vl, max_port),
        # the two tx_ names of this set (not bad_): the same tables serve the --tx set
        early["tx_no_port.bin"],
        early["tx_sap.bin"],
        *bad_tx_storage_tables(target),
        *(early[name] for name in ("bad_entry_time.bin", "entry_spacing.bin", "tx_spacing.bin")),
        *limit_tables(),
        *(early[name] for name in ("bad_rx_room.bin", "bad_rx_load.bin", "bad_rx_buffers.bin")),
        Table("no_vl.bin", no_vl(), "idle", RULE_VL_COUNT_ZERO, 0),
        Table("zero.bin", bytes(ZERO_BYTES), "idlehold", RULE_TOTAL_SIZE, 0),
    ]
    region_fits(tabs, region_bytes)
    return tabs


# tables.txt: the manifest, one line per table: FILE EXPECT CODE DETAIL, EXPECT ok (the start-up
# check passes), max (the pure check with MAX_TARGET passes), idle (the start-up check rejects the
# table with CODE and DETAIL, board_idle()), idlehold (idle, and the board stays in the safe idle
# state without output or reset for the idle observation hold) or region (idle, and the pure check
# rejects the region-size table with CODE and DETAIL after the CRC over the whole region).
def manifest(tabs: Sequence[Table], max_target: BoardTarget | Capacities = MAX_TARGET) -> str:
    """Return the manifest text of tabs; its second line names the values of max_target."""
    target = " ".join(f"{key}={value}" for key, value in max_target.items())
    lines = [
        f"# FILE EXPECT CODE DETAIL (es_table_testdata.py; HLR-CFG format version {VERSION})",
        f"# max: pure check with {target}",
    ]
    for table in tabs:
        if table.code is None:
            lines.append(f"{table.name} {table.expect} - -")
        else:
            lines.append(f"{table.name} {table.expect} 0x{table.code:03x} 0x{table.detail:08x}")
    return "\n".join(lines) + "\n"
