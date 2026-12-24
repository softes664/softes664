# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the schedule tables of es_table_testdata.py: rules of groups 8 and 9.

Part of the tests test_es_table_testdata*.py (shared parts in _common.py). The tables that differ
from good.bin only in their schedule entries (and the CRC) or in the receive VL and port: the
entry time rule 0x18F, entry spacing 0x193, TX spacing 0x192 and the RX rules 0x194 to 0x196, each
by the rules restated in _restated.py.
"""

from __future__ import annotations

import unittest

from test_es_table_testdata_common import TableCase, generator_parts, td
from test_es_table_testdata_format import (
    ENTRY_BYTES,
    HEADER_BYTES,
    PERIOD_US,
    PORT_BYTES,
    V_BAG,
    V_LMAX,
    VL_BYTES,
    diff_offsets,
    entries,
    layout,
    times,
    u16,
    vls,
)
from test_es_table_testdata_restated import (
    Platform,
    entry_spacing,
    entry_time,
    rx_rules,
    sabrelite_r,
    sabrelite_t,
    spacing,
    tx_spacing,
    vl_count_rule,
)


class ScheduleTables(TableCase):
    """Tables that break one schedule rule of good.bin."""

    def test_bad_entry_time_table(self) -> None:
        """bad_entry_time.bin: the last entry at 128000 us fails 0x18F as (129, 0).

        good.bin with the time of the last entry (129, an RX entry at 127019 us) 128000 us, one
        above the largest time: only those time bytes and the CRC differ; rule 0x18F as (129, 0),
        every entry before it passes.
        """
        table = self.assert_schedule_only("bad_entry_time.bin")
        offset = layout(table).entry_off + ENTRY_BYTES * 129
        self.assertTrue(
            set(diff_offsets(self.tables["good.bin"].data, table))
            <= {12, 13, 14, 15, offset, offset + 1, offset + 2, offset + 3}
        )
        self.assertEqual((PERIOD_US, 0xFFFF, 2, 0), entries(table)[129])
        self.assertEqual((129, 0), entry_time(table))
        self.assertEqual((129, 0), td.entry_time(generator_parts(table).entries))

    def test_entry_spacing_table(self) -> None:
        """entry_spacing.bin: VL 2 at 37 us fails 0x193 as (2, 1), the other rules pass.

        good.bin with the TX entry of VL 2 at 37 us, 18 us after the first RX entry (one us below
        T(0) = 19000 ns = 57 ticks = 19 us of the SABRE Lite at 100 Mb/s): the rules of group 8
        and 0x192 pass, 0x193 fails as (2, 1).
        """
        table = self.assert_schedule_only("entry_spacing.bin")
        self.assertEqual([0, 19, 37], times(table)[:3])
        self.assertIsNone(entry_time(table))
        self.assertIsNone(spacing(table))
        self.assertIsNone(tx_spacing(table, 100, sabrelite_t))
        self.assertEqual((2, 1), entry_spacing(table, 100, sabrelite_t))

    def test_tx_spacing_table(self) -> None:
        """tx_spacing.bin: VL 2 130 us before the period end fails 0x192 as (0, 129).

        good.bin with the TX entry of VL 2 (Lmax 1518) 130 us before the period end (entry 129):
        the wrap to the TX entry of VL 0 is above the wire time (123.04 us) and fails 0x192 with
        T(1518) of the SABRE Lite at 100 Mb/s (145140 ns = 436 ticks; 130 us = 390 ticks) as (0,
        129).
        """
        table = self.assert_schedule_only("tx_spacing.bin")
        self.assertEqual(PERIOD_US - 130, times(table)[129])
        self.assertIsNone(spacing(table))
        self.assertEqual((0, 129), tx_spacing(table, 100, sabrelite_t))

    def test_bad_rx_tables(self) -> None:
        """bad_rx_room.bin, bad_rx_load.bin, bad_rx_buffers.bin fail 0x194, 0x195, 0x196.

        bad_rx_room.bin: good.bin with the TX entry of VL 2 (38 us) with the RX action, room of the
        first RX entry 0: 0x194 fails as (1, 0), every rule before it passes. bad_rx_load.bin: the
        RX entries but the first (19 us) removed, the receive VL of BAG 1 (VL byte 7): G = 128000
        us, 128 frames above K = 64: 0x195 as (0, 0). bad_rx_buffers.bin: the receive VL of Lmax 64
        and its port of max_msg 8192 (only those bytes and the CRC differ): 1774 buffers: 0x196 as
        (0, 0).
        """
        platform = Platform(sabrelite_t, sabrelite_r, 64, 0x100000)
        table = self.assert_schedule_only("bad_rx_room.bin")
        self.assertEqual((38, 2, 3, 0), entries(table)[2])
        self.assertIsNone(tx_spacing(table, 100, sabrelite_t))
        self.assertIsNone(entry_spacing(table, 100, sabrelite_t))
        self.assertEqual(
            {0x194: (1, 0), 0x195: None, 0x196: None}, rx_rules(table, 100, platform)[0]
        )
        self.check_rx_load_table(platform)
        self.check_rx_buffers_table(platform)

    def check_rx_load_table(self, platform: Platform) -> None:
        """Check bad_rx_load.bin: one RX entry, the receive VL of BAG 1, 0x195 as (0, 0), K 64."""
        good = self.tables["good.bin"].data
        table = self.tables["bad_rx_load.bin"].data
        self.assertEqual([(0, 0, 1, 0), (19, 0xFFFF, 2, 0), (38, 2, 1, 0)], entries(table))
        self.assertEqual(1, vls(table)[1].bag_ms)
        vl_1 = HEADER_BYTES + VL_BYTES
        self.assertEqual(good[vl_1 : vl_1 + V_BAG], table[vl_1 : vl_1 + V_BAG])
        self.assertIsNone(entry_time(table))
        self.assertIsNone(spacing(table))
        self.assertIsNone(vl_count_rule(table))
        results, k = rx_rules(table, 100, platform)
        self.assertEqual(({0x194: None, 0x195: (0, 0), 0x196: None}, 64), (results, k))

    def check_rx_buffers_table(self, platform: Platform) -> None:
        """Check bad_rx_buffers.bin: Lmax 64 and max_msg 8192, 0x196 as (0, 0) below 1774 x 1536."""
        good = self.tables["good.bin"].data
        table = self.tables["bad_rx_buffers.bin"].data
        lmax_off = HEADER_BYTES + VL_BYTES + V_LMAX
        msg_off = HEADER_BYTES + VL_BYTES * 3 + PORT_BYTES
        self.assertTrue(
            set(diff_offsets(good, table))
            <= {12, 13, 14, 15, lmax_off, lmax_off + 1, msg_off, msg_off + 1}
        )
        self.assertEqual((64, 8192), (u16(table, lmax_off), u16(table, msg_off)))
        self.assertEqual(
            {0x194: None, 0x195: None, 0x196: (0, 0)}, rx_rules(table, 100, platform)[0]
        )
        self.assertEqual(
            {0x194: None, 0x195: None, 0x196: None},
            rx_rules(table, 100, platform._replace(dma_bytes=1536 * 1774))[0],
        )


if __name__ == "__main__":
    unittest.main()
