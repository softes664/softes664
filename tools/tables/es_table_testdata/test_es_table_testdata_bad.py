# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the bad tables of es_table_testdata.py: one broken field or count each.

Part of the tests test_es_table_testdata*.py (shared parts in _common.py). Each bad table differs
from good.bin only in the field it is meant to break and the CRC (BadFields), or has one record
kind above its capacity, a duplicate record or more elements than the board has (BadRecords);
region.bin, no_vl.bin and zero.bin too.
"""

from __future__ import annotations

import itertools
import struct
import unittest
from collections.abc import Mapping

from test_es_table_testdata_common import (
    ELEMENTS,
    GOOD_COUNTS,
    REGION_BYTES,
    SMALL,
    Counts,
    TableCase,
    tables_by_name,
    td,
)
from test_es_table_testdata_format import (
    CRC_START,
    DIR_TX,
    ENTRY_BYTES,
    H_CRC,
    H_MAGIC,
    H_PORT_OFF,
    H_RESERVED28,
    H_RESERVED32,
    H_SPEED,
    H_TOTAL_SIZE,
    H_VERSION,
    H_VL_COUNT,
    HEAD_FORMAT,
    HEADER_BYTES,
    P_RESERVED14,
    PORT_BYTES,
    V_LMAX,
    V_NETWORKS,
    V_RX_SLOTS,
    VL_BYTES,
    diff_offsets,
    entries,
    layout,
    port_addresses,
    port_names,
    ports,
    table_crc,
    u16,
    u32,
    vls,
)
from test_es_table_testdata_restated import (
    RULE_DUP_NAME,
    RULE_DUP_RX_PORT,
    RULE_DUP_TX_PORT,
    RULE_DUP_VL_ID,
    SABRELITE_PLATFORM,
    duplicate,
    entry_time,
    tx_elements,
    tx_sap_port,
    vl_no_port,
)


class BadFields(TableCase):
    """Bad tables that differ from good.bin in one field and the CRC; region, no_vl, zero."""

    def assert_good_but(self, name: str, allowed: set[int]) -> bytes:
        """Check name differs from good.bin only at offsets in allowed; return its bytes."""
        good, bad = self.tables["good.bin"].data, self.tables[name].data
        self.assertTrue(set(diff_offsets(good, bad)) <= allowed)
        return bad

    def test_region_table(self) -> None:
        """Region size, version 5, every byte after the CRC 0.

        The speed field 0 fails 0x132, the first rule after the CRC over the whole region.
        """
        table = self.tables["region.bin"].data
        self.assertEqual(REGION_BYTES, len(table))
        self.assertEqual(
            (0x45534354, 5, HEADER_BYTES, REGION_BYTES), struct.unpack_from(HEAD_FORMAT, table, 0)
        )
        self.assertEqual(table_crc(table), u32(table, H_CRC))
        self.assertEqual(bytes(REGION_BYTES - CRC_START), table[CRC_START:])
        self.assertEqual(0, u32(table, H_SPEED))

    def test_bad_crc(self) -> None:
        """bad_crc.bin: only the CRC differs, from byte 12 on, and does not match."""
        good, bad = self.tables["good.bin"].data, self.tables["bad_crc.bin"].data
        self.assertEqual([12], diff_offsets(good, bad)[:1])
        self.assertTrue(set(diff_offsets(good, bad)) <= {12, 13, 14, 15})
        self.assertNotEqual(table_crc(bad), u32(bad, H_CRC))

    def test_bad_version(self) -> None:
        """format_version 4 (the format with tx_mode in port byte 14): rule 0x121."""
        good, bad = self.tables["good.bin"].data, self.tables["bad_version.bin"].data
        self.assertEqual([5], diff_offsets(good, bad))
        self.assertEqual(4, u16(bad, H_VERSION))

    def test_bad_vl_lmax(self) -> None:
        """bad_vl_lmax.bin: Lmax of VL record 1 1519, CRC recomputed."""
        lmax_off = HEADER_BYTES + VL_BYTES * 1 + V_LMAX
        bad = self.assert_good_but("bad_vl_lmax.bin", {12, 13, 14, 15, lmax_off, lmax_off + 1})
        self.assertEqual(1519, u16(bad, lmax_off))
        self.assertEqual(table_crc(bad), u32(bad, H_CRC))

    def test_bad_speed(self) -> None:
        """Speed field 50 (not 10, 100 or 1000), CRC recomputed: rule 0x132."""
        bad = self.assert_good_but("bad_speed.bin", {12, 13, 14, 15, 36, 37, 38, 39})
        self.assertEqual(50, u32(bad, H_SPEED))
        self.assertEqual(table_crc(bad), u32(bad, H_CRC))

    def test_bad_speed1000(self) -> None:
        """Speed field 1000, CRC recomputed: rule 0x132.

        A format speed, not in the SABRE Lite ES set 10|100 (LLR-NETIF-111); the SABRE Lite target
        has no NETIF_SPEED_1000 bit.
        """
        bad = self.assert_good_but("bad_speed1000.bin", {12, 13, 14, 15, 36, 37, 38, 39})
        self.assertEqual(1000, u32(bad, H_SPEED))
        self.assertEqual(table_crc(bad), u32(bad, H_CRC))
        self.assertEqual(3, td.SABRELITE["speeds"])  # NETIF_SPEED_10 | NETIF_SPEED_100

    def test_bad_vl_net_b(self) -> None:
        """VL record 1 on networks A and B, CRC recomputed: rule 0x163, detail VL 1.

        B is not configured on sabrelite-1port.
        """
        net_off = HEADER_BYTES + VL_BYTES * 1 + V_NETWORKS
        bad = self.assert_good_but("bad_vl_net_b.bin", {12, 13, 14, 15, net_off})
        self.assertEqual(3, bad[net_off])
        self.assertEqual(table_crc(bad), u32(bad, H_CRC))

    def test_bad_reserved(self) -> None:
        """Reserved field at offset 28 1000, the t_app_ms of a version 3 table, CRC recomputed.

        Rule 0x133 (after the speed rule 0x132, which passes).
        """
        bad = self.assert_good_but("bad_reserved.bin", {12, 13, 14, 15, 28, 29, 30, 31})
        self.assertEqual(1000, u32(bad, H_RESERVED28))
        self.assertEqual(100, u32(bad, H_SPEED))
        self.assertEqual(table_crc(bad), u32(bad, H_CRC))

    def test_bad_reserved32(self) -> None:
        """Reserved field at offset 32 1000, the rx_poll of a version 3 table, CRC recomputed.

        Rule 0x133, detail 0 (as offset 28).
        """
        bad = self.assert_good_but("bad_reserved32.bin", {12, 13, 14, 15, 32, 33, 34, 35})
        self.assertEqual(1000, u32(bad, H_RESERVED32))
        self.assertEqual(0, u32(bad, H_RESERVED28))
        self.assertEqual(table_crc(bad), u32(bad, H_CRC))

    def test_bad_late_reaction(self) -> None:
        """late_reaction (u8 at offset 24) 0, no default, CRC recomputed: rule 0x157."""
        bad = self.assert_good_but("bad_late_reaction.bin", {12, 13, 14, 15, 24})
        self.assertEqual(0, bad[24])
        self.assertEqual(table_crc(bad), u32(bad, H_CRC))

    def test_bad_rx_slots(self) -> None:
        """rx_slots of VL record 1, the receive VL, 5 (1 to 4), CRC recomputed: rule 0x16B.

        rx_slots is VL record offset 11; detail VL 1.
        """
        good = self.tables["good.bin"].data
        offset = HEADER_BYTES + VL_BYTES * 1 + V_RX_SLOTS
        bad = self.assert_good_but("bad_rx_slots.bin", {12, 13, 14, 15, offset})
        self.assertEqual((1, 5), (good[offset], bad[offset]))
        self.assertEqual(2, vls(bad)[1].direction)
        self.assertEqual(table_crc(bad), u32(bad, H_CRC))

    def test_bad_port_reserved(self) -> None:
        """Byte 14 of port record 2 (a transmit sampling port) 1, CRC recomputed: rule 0x17B.

        The tx_mode periodic of a version 4 table; detail port 2.
        """
        good, bad = self.tables["good.bin"].data, self.tables["bad_port_reserved.bin"].data
        offset = u32(good, H_PORT_OFF) + PORT_BYTES * 2 + P_RESERVED14
        self.assertEqual({offset}, set(diff_offsets(good, bad)) - {12, 13, 14, 15})
        self.assertEqual((0, 1), (good[offset], bad[offset]))
        self.assertEqual((1, 1), ports(bad)[2][6:8])
        self.assertEqual(table_crc(bad), u32(bad, H_CRC))

    def test_no_vl(self) -> None:
        """No VL and no port, the header values of good.bin, one entry at 0 without an action.

        The idle entry no format version has: the layout is right (0x143 passes), rule 0x144
        rejects it before any schedule rule.
        """
        table = self.tables["no_vl.bin"].data
        good = self.tables["good.bin"].data
        self.assertEqual(
            (0x45534354, 5, HEADER_BYTES, len(table)),
            struct.unpack_from(HEAD_FORMAT, table, H_MAGIC),
        )
        self.assertEqual(table_crc(table), u32(table, H_CRC))
        self.assertEqual((0, 0, 1, HEADER_BYTES, HEADER_BYTES, HEADER_BYTES), layout(table))
        self.assertEqual(HEADER_BYTES + ENTRY_BYTES, len(table))
        self.assertEqual(good[16:48], table[16:48])  # config_id .. ip_tos
        self.assertEqual([(0, 0xFFFF, 0, 0)], entries(table))

    def test_zero(self) -> None:
        """zero.bin: at least a header of 0 bytes only."""
        table = self.tables["zero.bin"].data
        self.assertGreaterEqual(len(table), HEADER_BYTES)
        self.assertEqual(bytes(len(table)), table)


class BadRecords(TableCase):
    """Tables with a count above its capacity, a duplicate record, or too many elements."""

    def check_count_table(self, table: bytes, good: bytes) -> None:
        """Check a count table: layout, CRC, speed, the records of good.bin, distinct VL IDs."""
        self.assertIsNone(duplicate(table))
        sections = layout(table)
        self.assertEqual(
            (
                64,
                64 + 16 * sections.vl_count,
                64 + 16 * sections.vl_count + 56 * sections.port_count,
            ),
            (sections.vl_off, sections.port_off, sections.entry_off),
        )
        self.assertEqual(sections.entry_off + 8 * sections.sched_count, len(table))
        self.assertEqual(len(table), u32(table, H_TOTAL_SIZE))
        self.assertEqual(table_crc(table), u32(table, H_CRC))
        self.assertEqual(100, u32(table, H_SPEED))
        self.assertEqual(vls(good), vls(table)[:3])
        self.assertEqual(ports(good), ports(table)[:3])
        self.assertEqual(sections.vl_count, len({record.vl_id for record in vls(table)}))
        self.assertIsNone(entry_time(table))

    def test_count_tables(self) -> None:
        """bad_vl_count.bin, bad_port_count.bin, bad_sched_count.bin: one count one above.

        good.bin with one record kind one above its capacity, the others unchanged (layout and CRC
        right, speed 100 Mb/s: the count rule is the first that fails); the port table would pass
        every other rule.
        """
        cases = (
            (0, "bad_vl_count.bin", 0x140),
            (1, "bad_port_count.bin", 0x141),
            (2, "bad_sched_count.bin", 0x142),
        )
        capacity_sets: tuple[Mapping[str, int], ...] = ({}, SMALL)
        written_sets = [
            (capacities, self.tables if not capacities else tables_by_name(**capacities))
            for capacities in capacity_sets
        ]
        for (capacities, written), (i, name, code) in itertools.product(written_sets, cases):
            top = [
                capacities.get(key, default)
                for key, default in (("max_vl", 4096), ("max_port", 4096), ("max_sched", 16384))
            ]
            with self.subTest(name=name, caps=capacities):
                table = written[name]
                self.assertEqual(("idle", code, 0), (table.expect, table.code, table.detail))
                want = [3, 3, 130]
                want[i] = top[i] + 1
                self.assertEqual(tuple(want), layout(table.data)[:3])
                if i == 1:
                    self.check_valid_layout(table.data, Counts(*want), SABRELITE_PLATFORM)
                self.check_count_table(table.data, written["good.bin"].data)

    def check_duplicate_table(self, table: bytes, good: bytes, code: int, count: int) -> None:
        """Check a duplicate table of count records: rule, distinct keys, the rest of good.bin."""
        self.assertEqual((code, count - 1, 0), duplicate(table))
        self.assertEqual(
            (count, 3, 130) if code == RULE_DUP_VL_ID else (3, count, 130), layout(table)[:3]
        )
        vl_count, port_count = layout(table)[:2]
        self.assertEqual(
            [
                vl_count - (code == RULE_DUP_VL_ID),
                port_count - (code == RULE_DUP_NAME),
                port_count - (code in (RULE_DUP_TX_PORT, RULE_DUP_RX_PORT)),
            ],
            [
                len(set(keys))
                for keys in (
                    [record.vl_id for record in vls(table)],
                    port_names(table),
                    port_addresses(table),
                )
            ],
        )
        self.assertEqual(table_crc(table), u32(table, H_CRC))
        self.assertEqual(good[CRC_START:H_VL_COUNT], table[CRC_START:H_VL_COUNT])  # but counts
        self.assertEqual(entries(good), entries(table))
        self.assertEqual(
            [record[1:] for record in vls(good)], [record[1:] for record in vls(table)][:3]
        )
        self.assertEqual({1}, {record.networks for record in vls(table)})  # network A only

    def test_duplicate_tables(self) -> None:
        """The duplicate tables (HLR-CFG-032, HLR-CFG-034): the last record equal to record 0.

        good.bin with as many VLs or ports as the board has room for, the last record equal to
        record 0 in the VL ID, the name or the address, no other two equal; speed, networks and
        entries of good.bin. At the capacities of the SABRE Lite the port tables pass every other
        rule.
        """
        capacity_sets: tuple[Mapping[str, int], ...] = (
            {},
            SMALL,
            dict(SMALL, max_vl=5, max_port=6, region_bytes=8192),
        )
        cases = (
            ("bad_dup_vl_id.bin", 0x168),
            ("bad_dup_name.bin", 0x17C),
            ("bad_dup_tx_port.bin", 0x17D),
            ("bad_dup_rx_port.bin", 0x17E),
        )
        written_sets = [(capacities, tables_by_name(**capacities)) for capacities in capacity_sets]
        for (capacities, written), (name, code) in itertools.product(written_sets, cases):
            with self.subTest(name=name, caps=capacities):
                table = written[name]
                count = capacities.get("max_vl" if code == RULE_DUP_VL_ID else "max_port", 4096)
                self.assertEqual(
                    ("idle", code, (count - 1) << 16), (table.expect, table.code, table.detail)
                )
                self.check_duplicate_table(table.data, written["good.bin"].data, code, count)
                if code != RULE_DUP_VL_ID and count > GOOD_COUNTS.port:
                    vl_count, port_count = layout(table.data)[:2]
                    self.check_valid_layout(
                        table.data,
                        Counts(vl_count, port_count, 130),
                        SABRELITE_PLATFORM,
                        (code, count - 1, 0),
                    )

    def test_tx_storage_tables(self) -> None:
        """bad_tx_messages.bin and bad_tx_bodies.bin (HLR-CFG-048, LLR-CFG-053): one above.

        good.bin with two transmit queuing ports (max_msg 1) on VL 0 and VL 2 in place of its
        transmit sampling ports; the messages one above the elements, or the bodies one above them
        and the messages within; the rules before 0x19A pass, the schedule is the one of good.bin;
        also with the few elements of a small board; depths that differ by at most one.
        """
        capacity_sets: tuple[Mapping[str, int], ...] = ({}, SMALL)
        written_sets = [(capacities, tables_by_name(**capacities)) for capacities in capacity_sets]
        cases = (("bad_tx_messages.bin", 0), ("bad_tx_bodies.bin", 1))
        for (capacities, written), (name, detail) in itertools.product(written_sets, cases):
            capacity = capacities.get("max_msg", ELEMENTS)
            with self.subTest(name=name, cap=capacity):
                table = written[name]
                self.assertEqual(("idle", 0x19A, detail), (table.expect, table.code, table.detail))
                need = tx_elements(table.data)
                self.assertEqual(capacity + 1, need[detail])
                if detail == 1:
                    self.assertLessEqual(need[0], capacity)
                self.check_tx_storage_table(table.data, written["good.bin"].data)

    def check_tx_storage_table(self, table: bytes, good: bytes) -> None:
        """Check a storage table: 0x198, 0x199 pass, two queuing ports, the VLs and entries."""
        self.assertIsNone(vl_no_port(table))
        self.assertIsNone(tx_sap_port(table))
        tx = [port for port in ports(table) if port.direction == DIR_TX]
        self.assertEqual([(1, 0, 2), (1, 2, 2)], [(port[0], port[2], port[6]) for port in tx])
        self.assertIn(tx[0][1] - tx[1][1], (0, 1))
        self.assertEqual(entries(good), entries(table))
        self.assertEqual(vls(good), vls(table))
        self.assertEqual(table_crc(table), u32(table, H_CRC))


if __name__ == "__main__":
    unittest.main()
