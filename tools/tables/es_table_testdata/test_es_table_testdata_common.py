# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Shared part of the tests of es_table_testdata.py (test_es_table_testdata*.py).

No test in it: the generator loaded by file path (`td`), the capacities and platforms the tests
use, readers of the generator's records from table bytes, and the base class TableCase with the
table fixture (td.tables()) and the check of a valid layout (check_valid_layout(): every rule a
table expected to pass passes, restated in test_es_table_testdata_restated.py on the bytes read
by test_es_table_testdata_format.py).
"""

from __future__ import annotations

import importlib.util
import os
import unittest
from pathlib import Path
from types import MappingProxyType, ModuleType
from typing import Any, Final, NamedTuple, Protocol

from test_es_table_testdata_format import (
    ACT_RX,
    ACT_TX,
    CRC_START,
    DIR_RX,
    DIR_TX,
    ENTRY_BYTES,
    FORMAT_VERSION,
    H_ACCIDENT_LIMIT,
    H_BSP_ID,
    H_CRC,
    H_HEADER_SIZE,
    H_LATE_M,
    H_LATE_REACTION,
    H_RESERVED27,
    H_RESERVED28,
    H_RESERVED32,
    H_SPEED,
    H_TOTAL_SIZE,
    H_VERSION,
    HEADER_BYTES,
    MAGIC,
    NAME_FIRST,
    NAME_LAST,
    NAME_MAX_CHARS,
    NO_VL,
    PERIOD_US,
    PORT_BYTES,
    RX_SLOTS_MAX,
    VL_BYTES,
    diff_offsets,
    entries,
    layout,
    port_names,
    port_reserved,
    ports,
    table_crc,
    times,
    u16,
    u32,
    vl_reserved,
    vls,
)
from test_es_table_testdata_restated import (
    RULE_RX_BUFFERS,
    RULE_RX_LOAD,
    RULE_RX_ROOM,
    Platform,
    duplicate,
    entry_spacing,
    entry_time,
    rx_rules,
    spacing,
    target_r,
    target_t,
    tx_elements,
    tx_sap_port,
    tx_spacing,
    vl_count_rule,
    vl_no_port,
)

ROOT: Final = str(Path(__file__).resolve().parents[3])
SCRIPT: Final = os.path.join(ROOT, "tools", "tables", "es_table_testdata", "es_table_testdata.py")
REGION_BYTES: Final = 0x00100000  # configuration region (mmu.h MMU_CFG_SIZE)
BSP_ID_SABRELITE: Final = 1  # bsp_id of the tables (LLR-BOARD-107)
LATE_CONTINUE: Final = 1  # late_reaction of the tables: continue (HLR-CFG-029)
# Message and body elements of the SABRE Lite (LLR-BOARD-126): 786432 bytes of pool / 48.
ELEMENTS: Final = 16384
# Capacities of a small board: the counts of good.bin with 3 entries per ms, the elements of
# good_depth.bin (keyword arguments of td.tables()).
SMALL: Final = MappingProxyType(
    {"max_vl": 3, "max_port": 3, "max_sched": 384, "max_msg": 1026, "max_body": 1026}
)


def load_generator() -> ModuleType:
    """Return the generator module loaded from SCRIPT as es_table_testdata, not in sys.modules."""
    spec = importlib.util.spec_from_file_location("es_table_testdata", SCRIPT)
    if spec is None or spec.loader is None:
        raise ImportError(f"cannot load {SCRIPT}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


# Exception (import by path): a load by file path is what the callers of the generator do (make, the
# cross-check).
td: Final = load_generator()
MAX_PLATFORM: Final = Platform(
    target_t(td.MAX_TARGET),
    target_r(td.MAX_TARGET),
    td.MAX_TARGET["rx_ring_total"],
    td.MAX_TARGET["rx_dma_bytes"],
    td.MAX_TARGET["ticks_per_ms"],
)


class GeneratedTable(Protocol):
    """A table of the generator (its Table record): file name, bytes and expected result."""

    name: str
    data: bytes
    expect: str
    code: int | None
    detail: int | None


class Counts(NamedTuple):
    """The record counts of a table: VLs, ports, schedule entries."""

    vl: int
    port: int
    sched: int


GOOD_COUNTS: Final = Counts(3, 3, 130)  # good.bin: 3 VLs, 3 ports, 130 entries


class GeneratorParts(NamedTuple):
    """VL and entry records of the generator read from table bytes, and the speed field."""

    vls: list[Any]
    entries: list[Any]
    speed: int


def generator_parts(table: bytes) -> GeneratorParts:
    """Return the generator's VL and entry records of table and its speed (for its mirrors)."""
    return GeneratorParts(
        [td.Vl(*record) for record in vls(table)],
        [td.Entry(entry.time_us, entry.vl_index, entry.actions) for entry in entries(table)],
        u32(table, H_SPEED),
    )


def generator_ports(table: bytes) -> list[Any]:
    """Return the generator's port records of table, without byte 14 and with empty names."""
    return [td.Port(*record[:8], *record[9:], "") for record in ports(table)]


def tables_by_name(**capacities: int) -> dict[str, GeneratedTable]:
    """Return the tables of td.tables(**capacities) by file name."""
    return {table.name: table for table in td.tables(**capacities)}


class TableCase(unittest.TestCase):
    """Base of the table tests (no test): the tables of td.tables() and the layout checks."""

    tables: dict[str, GeneratedTable]

    @classmethod
    def setUpClass(cls) -> None:
        """Write the tables of the default capacities once for the class."""
        cls.tables = tables_by_name()

    def check_valid_layout(
        self,
        table: bytes,
        counts: Counts,
        platform: Platform | None = None,
        found: tuple[int, int, int] | None = None,
    ) -> None:
        """Check a table of format version 5 that should pass (with found: only that duplicate).

        Layout, CRC, bsp_id 1 (SABRE Lite), the duplicate rules (0x168, 0x17C, 0x17D, 0x17E), the
        header values late_reaction, late_m and accident_limit, the reserved header fields, at
        least one VL, rx_slots, the VL and port reserved bytes (0x17B), 0x198, 0x199 (temporary),
        the message and body elements of the SABRE Lite (0x19A), no row index, the entry times
        (0x18F), the actions and the VL of each TX entry, 0x188, 0x18B, at least one RX entry
        (0x194); with a platform (SABRELITE_PLATFORM or one of a generator target dictionary) also
        0x192 and 0x193 with its T, 0x194, 0x195 and 0x196 with its R and platform values.
        """
        self.check_header(table)
        self.check_counts(table, counts, found)
        self.check_port_names(table)
        self.check_schedule(table)
        self.check_records(table)
        if platform is not None:
            self.check_board_rules(table, platform)

    def check_header(self, table: bytes) -> None:
        """Check magic, version, sizes, CRC, bsp_id, late values and reserved header fields."""
        self.assertEqual(MAGIC, u32(table, 0))
        self.assertEqual(FORMAT_VERSION, u16(table, H_VERSION))
        self.assertEqual(HEADER_BYTES, u16(table, H_HEADER_SIZE))
        self.assertEqual(len(table), u32(table, H_TOTAL_SIZE))
        self.assertEqual(table_crc(table), u32(table, H_CRC))
        self.assertEqual(BSP_ID_SABRELITE, u32(table, H_BSP_ID))
        self.assertEqual(LATE_CONTINUE, table[H_LATE_REACTION])
        self.assertTrue(table[H_LATE_M] >= 1 and table[H_ACCIDENT_LIMIT] >= 1)
        self.assertEqual(0, table[H_RESERVED27])
        self.assertEqual(0, u32(table, H_RESERVED28))  # reserved, 0
        self.assertEqual(0, u32(table, H_RESERVED32))  # reserved, 0

    def check_counts(
        self, table: bytes, counts: Counts, found: tuple[int, int, int] | None
    ) -> None:
        """Check the counts, the rules on the records (duplicates, 0x198, 0x199, 0x19A), offsets."""
        sections = layout(table)
        self.assertEqual(tuple(counts), sections[:3])
        self.assertGreaterEqual(sections.vl_count, 1)  # no table without VLs (0x144)
        self.assertEqual(found, duplicate(table))
        self.assertIsNone(vl_no_port(table))  # a port on every transmit VL (0x198)
        self.assertIsNone(tx_sap_port(table))  # no transmit SAP port (0x199)
        self.assertLessEqual(max(tx_elements(table)), ELEMENTS)  # message, body elements (0x19A)
        self.assertEqual(HEADER_BYTES, sections.vl_off)
        self.assertEqual(HEADER_BYTES + VL_BYTES * sections.vl_count, sections.port_off)
        self.assertEqual(
            HEADER_BYTES
            + VL_BYTES * sections.vl_count
            + PORT_BYTES * sections.port_count
            + ENTRY_BYTES * sections.sched_count,
            len(table),
        )
        self.assertEqual(sections.entry_off + ENTRY_BYTES * sections.sched_count, len(table))

    def check_port_names(self, table: bytes) -> None:
        """Check each port name: 1 to 31 characters of 0x21 to 0x7E, then 0 bytes."""
        for name in port_names(table):
            text = name.rstrip(b"\0")
            self.assertTrue(1 <= len(text) <= NAME_MAX_CHARS)
            self.assertTrue(all(NAME_FIRST <= char <= NAME_LAST for char in text))

    def check_schedule(self, table: bytes) -> None:
        """Check the entry times, the rules of group 8 and the actions and reserved byte."""
        entry_times_us = times(table)
        self.assertTrue(all(0 <= time_us < PERIOD_US for time_us in entry_times_us))
        self.assertEqual(sorted(set(entry_times_us)), entry_times_us)
        self.assertIsNone(entry_time(table))
        self.assertIsNone(spacing(table))
        self.assertIsNone(vl_count_rule(table))
        self.assertTrue(
            all(entry.actions in (1, 2, 3) and entry.reserved == 0 for entry in entries(table))
        )

    def check_records(self, table: bytes) -> None:
        """Check rx_slots, the reserved VL and port bytes, the VL of each entry, an RX entry."""
        records = vls(table)
        sections = layout(table)
        for record in records:
            self.assertTrue(
                1 <= record.rx_slots <= RX_SLOTS_MAX
                if record.direction == DIR_RX
                else record.rx_slots == 0
            )
        self.assertEqual([0] * (6 * sections.vl_count), vl_reserved(table))
        # Port byte 14 is reserved too, 0.
        self.assertEqual([0] * (6 * sections.port_count), port_reserved(table))
        for entry in entries(table):
            if entry.actions & ACT_TX:
                self.assertEqual(DIR_TX, records[entry.vl_index].direction)  # TX on a transmit VL
            else:
                self.assertEqual(NO_VL, entry.vl_index)
        rx = [entry.time_us for entry in entries(table) if entry.actions & ACT_RX]
        self.assertNotEqual([], rx)

    def check_board_rules(self, table: bytes, platform: Platform) -> None:
        """Check 0x192 and 0x193 with the T of platform, 0x194 to 0x196 with its R and values."""
        speed = u32(table, H_SPEED)
        self.assertIsNone(tx_spacing(table, speed, platform.t_ns, platform.ticks_per_ms))
        self.assertIsNone(entry_spacing(table, speed, platform.t_ns, platform.ticks_per_ms))
        results, _ = rx_rules(table, speed, platform)
        self.assertEqual({RULE_RX_ROOM: None, RULE_RX_LOAD: None, RULE_RX_BUFFERS: None}, results)

    def assert_schedule_only(self, name: str, sched_count: int = 130) -> bytes:
        """Check name differs from good.bin only in the CRC and the schedule entries; return it.

        Same VLs, ports, header fields but the CRC; a valid layout but for the rule it breaks.
        """
        good, bad = self.tables["good.bin"].data, self.tables[name].data
        entry_off = layout(good).entry_off
        self.assertEqual(len(good), len(bad))
        self.assertTrue(
            set(diff_offsets(good, bad)) <= {12, 13, 14, 15} | set(range(entry_off, len(bad)))
        )
        self.assertEqual(good[CRC_START:entry_off], bad[CRC_START:entry_off])
        self.assertEqual(table_crc(bad), u32(bad, H_CRC))
        self.assertEqual(sched_count, layout(bad).sched_count)
        return bad
