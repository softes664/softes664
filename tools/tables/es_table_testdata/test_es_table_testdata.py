# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the test data script es_table_testdata.py, run by `make test-tools`.

The script writes the configuration tables of the main set (HLR-CFG format version 5: header bsp_id,
late_reaction, late_m, accident_limit, reserved u8 at 27 and u32 at 28 and 32; VL rx_slots, VL bytes
4, 5, 12..15 reserved; port records, bytes 14, 19..23 reserved; schedule entries with their times
from the period start, no row index; big-endian, CRC-32 from byte 16, times in us) and a manifest of
the expected result of each. The tests check the written bytes against the format independently of
the writer (offsets and rules restated in test_es_table_testdata_format.py and _restated.py, CRC by
zlib) and that each bad table differs from the good one only in the field it is meant to break. This
file: the names and the manifest, the good tables, main(); the others: _bad.py (bad fields and
records), _schedule.py (schedule tables), _rules.py (the generator's rule mirrors), _max.py (maximal
tables, capacities), _tx.py (the TX tables of --tx); shared parts (no test) in _common.py
(generator, base class), _format.py and _restated.py.
Whether the tables pass or fail the check of core/ with the expected rule is shown by the host
cross-check es_table_cross.py (make test-tables).
"""

from __future__ import annotations

import argparse
import contextlib
import io
import os
import sys
import tempfile
import unittest
from typing import Final

from test_es_table_testdata_common import (
    ELEMENTS,
    GOOD_COUNTS,
    MAX_PLATFORM,
    SMALL,
    Counts,
    TableCase,
    generator_parts,
    generator_ports,
    load_generator,
    tables_by_name,
    td,
)
from test_es_table_testdata_format import (
    H_BSP_ID,
    H_CRC,
    H_SPEED,
    HEADER_BYTES,
    diff_offsets,
    entries,
    layout,
    ports,
    table_crc,
    times,
    u32,
    vls,
)
from test_es_table_testdata_restated import (
    SABRELITE_PLATFORM,
    Platform,
    rx_rules,
    sabrelite_r,
    sabrelite_t,
    ticks_up,
    tx_elements,
)

# The tables of the default set in written order; tx_no_port.bin and tx_sap.bin keep their tx_
# names (not bad_): tables of both sets.
TABLE_NAMES: Final = (
    "good.bin",
    "good_10.bin",
    "good_k.bin",
    "good_bsp_id.bin",
    "good_depth.bin",
    "good_elements.bin",
    "max_tx.bin",
    "max_rx.bin",
    "max_ports.bin",
    "max_rx_ports.bin",
    "region.bin",
    "bad_crc.bin",
    "bad_version.bin",
    "bad_vl_lmax.bin",
    "bad_speed.bin",
    "bad_speed1000.bin",
    "bad_vl_net_b.bin",
    "bad_reserved.bin",
    "bad_reserved32.bin",
    "bad_late_reaction.bin",
    "bad_rx_slots.bin",
    "bad_port_reserved.bin",
    "bad_vl_count.bin",
    "bad_port_count.bin",
    "bad_sched_count.bin",
    "bad_dup_vl_id.bin",
    "bad_dup_name.bin",
    "bad_dup_tx_port.bin",
    "bad_dup_rx_port.bin",
    "tx_no_port.bin",
    "tx_sap.bin",
    "bad_tx_messages.bin",
    "bad_tx_bodies.bin",
    "bad_entry_time.bin",
    "entry_spacing.bin",
    "tx_spacing.bin",
    "limit_100_64_28.bin",
    "limit_100_64_29.bin",
    "limit_10_64_91.bin",
    "limit_10_64_92.bin",
    "limit_100_1518_145.bin",
    "limit_100_1518_146.bin",
    "limit_10_1518_1255.bin",
    "limit_10_1518_1256.bin",
    "bad_rx_room.bin",
    "bad_rx_load.bin",
    "bad_rx_buffers.bin",
    "no_vl.bin",
    "zero.bin",
)
# The manifest lines (FILE EXPECT CODE DETAIL) of the default set.
MANIFEST_LINES: Final = (
    "good.bin ok - -",
    "good_10.bin ok - -",
    "good_k.bin ok - -",
    "good_bsp_id.bin ok - -",
    "good_depth.bin ok - -",
    "good_elements.bin ok - -",
    "max_tx.bin max - -",
    "max_rx.bin max - -",
    "max_ports.bin max - -",
    "max_rx_ports.bin max - -",
    "region.bin region 0x132 0x00000000",
    "bad_crc.bin idle 0x123 0x00000000",
    "bad_version.bin idle 0x121 0x00000000",
    "bad_vl_lmax.bin idle 0x161 0x00010000",
    "bad_speed.bin idle 0x132 0x00000000",
    "bad_speed1000.bin idle 0x132 0x00000000",
    "bad_vl_net_b.bin idle 0x163 0x00010000",
    "bad_reserved.bin idle 0x133 0x00000000",
    "bad_reserved32.bin idle 0x133 0x00000000",
    "bad_late_reaction.bin idle 0x157 0x00000000",
    "bad_rx_slots.bin idle 0x16b 0x00010000",
    "bad_port_reserved.bin idle 0x17b 0x00020000",
    "bad_vl_count.bin idle 0x140 0x00000000",
    "bad_port_count.bin idle 0x141 0x00000000",
    "bad_sched_count.bin idle 0x142 0x00000000",
    "bad_dup_vl_id.bin idle 0x168 0x0fff0000",
    "bad_dup_name.bin idle 0x17c 0x0fff0000",
    "bad_dup_tx_port.bin idle 0x17d 0x0fff0000",
    "bad_dup_rx_port.bin idle 0x17e 0x0fff0000",
    "tx_no_port.bin idle 0x198 0x00020000",
    "tx_sap.bin idle 0x199 0x00020000",
    "bad_tx_messages.bin idle 0x19a 0x00000000",
    "bad_tx_bodies.bin idle 0x19a 0x00000001",
    "bad_entry_time.bin idle 0x18f 0x00810000",
    "entry_spacing.bin idle 0x193 0x00020001",
    "tx_spacing.bin idle 0x192 0x00000081",
    "limit_100_64_28.bin idle 0x192 0x00010000",
    "limit_100_64_29.bin ok - -",
    "limit_10_64_91.bin idle 0x192 0x00010000",
    "limit_10_64_92.bin ok - -",
    "limit_100_1518_145.bin idle 0x192 0x00000081",
    "limit_100_1518_146.bin ok - -",
    "limit_10_1518_1255.bin idle 0x192 0x00000080",
    "limit_10_1518_1256.bin ok - -",
    "bad_rx_room.bin idle 0x194 0x00010000",
    "bad_rx_load.bin idle 0x195 0x00000000",
    "bad_rx_buffers.bin idle 0x196 0x00000000",
    "no_vl.bin idle 0x144 0x00000000",
    "zero.bin idlehold 0x111 0x00000000",
)


class Manifest(TableCase):
    """The table names, the manifest, require() and parse()."""

    def test_names_and_manifest(self) -> None:
        """The table names in order, the manifest lines and its head (version, bench target)."""
        self.assertEqual(list(TABLE_NAMES), list(self.tables))
        text = td.manifest(list(self.tables.values()))
        lines = [line for line in text.splitlines() if not line.startswith("#")]
        self.assertEqual(list(MANIFEST_LINES), lines)
        head = text.splitlines()
        self.assertIn("format version 5", head[0])
        self.assertIn("ticks_per_ms=3000 speeds=7 networks=3", head[1])  # bench: 10..1000, A, B
        self.assertIn("t0=[0, 0, 0]", head[1])
        self.assertIn(
            "vl_cap=4096 port_cap=4096 entry_cap=16384 msg_cap=16384 body_cap=16384", head[1]
        )

    def test_require(self) -> None:
        """A failed rule of a fixed table raises ValueError, not MaximaError.

        Not an assert: python -O keeps it; no capacities to report.
        """
        td.require(True, "passes")
        with self.assertRaises(ValueError) as caught:
            td.require(False, "fails")
        self.assertNotIsInstance(caught.exception, td.MaximaError)
        self.assertIn("fails", str(caught.exception))

    def test_parse_inverts_build(self) -> None:
        """parse() gives back what build() wrote; derived() of good.bin.

        parse() (the model input of derived()) gives back the speed, VLs, ports and entries
        build() wrote, for good.bin at 10 and 100 Mb/s; derived() of good.bin: K 64 (the ring),
        J_A 40000 + (84 + 1538) x 80 = 169760, J_B 40000.
        """
        for speed in (10, 100):
            records, port_records, events = td.good_parts(speed)
            schedule = td.timeline(events)
            data = td.build(
                td.header(0x20261123, speed, records, port_records, schedule),
                records,
                port_records,
                schedule,
            )
            self.assertEqual((speed, records, port_records, schedule), td.parse(data))
        self.assertEqual(
            (64, 169760, 40000), td.derived(self.tables["good.bin"].data, td.SABRELITE)
        )


class GoodTables(TableCase):
    """The tables expected to pass with the SABRE Lite values: good.bin and its variants."""

    def test_good_table(self) -> None:
        """good.bin: three VLs on A, 130 entries with their times.

        VL 0 (transmit, Lmax 64) at 0, an RX entry 19 us after every whole ms (T(0) of the SABRE
        Lite at 100 Mb/s, 19000 ns = 57 ticks = 19 us), VL 2 (transmit, Lmax 1518) 19 us after the
        first RX entry (38 us: T(64) = 28820 ns after VL 0 is below it).
        """
        table = self.tables["good.bin"].data
        self.check_valid_layout(table, GOOD_COUNTS, SABRELITE_PLATFORM)
        self.assertEqual(0, u32(table, 32))  # reserved, 0
        self.assertEqual((1, 3, 3), tuple(table[24:27]))  # late_reaction, late_m, accident_limit
        self.assertEqual(100, u32(table, H_SPEED))  # one link speed: 100 Mb/s
        self.assertTrue(all(record.networks == 1 for record in vls(table)))  # network A only
        self.assertEqual([1, 2, 1], [record.direction for record in vls(table)])  # VL 2 transmit
        self.assertEqual(
            [(0, 1, 1), (1, 2, 2), (2, 1, 1)],  # its own transmit sampling port
            [(port.vl_index, port.mode, port.direction) for port in ports(table)],
        )
        self.assertEqual([0, 1, 0], [record.rx_slots for record in vls(table)])  # receive VL 1
        self.assertEqual(
            [(0, 0, 1, 0), (19, 0xFFFF, 2, 0), (38, 2, 1, 0)]
            + [(1000 * row + 19, 0xFFFF, 2, 0) for row in range(1, 128)],
            entries(table),
        )

    def test_good_table_speeds(self) -> None:
        """good.bin (100 Mb/s) and good_10.bin differ in the speed and the second TX entry.

        The speed field (u32 at offset 36) is that speed, the RX entries start 19 us (T(0): 19000
        ns at 100 Mb/s, 18667 ns = 57 ticks at 10 Mb/s) after the TX entry of VL 0, the TX entry of
        VL 2 at the larger of 19 us after the RX entry (38 us) and T(64) of the SABRE Lite after VL
        0 in whole us (10 Mb/s: 92000 ns = 276 ticks = 92 us), every rule of the SABRE Lite passes
        (0x18F, 0x188, 0x18B, 0x192, 0x193); the tables differ from good.bin only in the speed,
        the time of the second TX entry, and the CRC.
        """
        for name, speed, second_tx_us in (("good_10.bin", 10, 92), ("good.bin", 100, 38)):
            with self.subTest(speed=speed):
                table = self.tables[name].data
                self.check_valid_layout(table, GOOD_COUNTS, SABRELITE_PLATFORM)
                self.assertEqual(speed, u32(table, H_SPEED))
                self.assertEqual([0, 19, second_tx_us], times(table)[:3])
                good = self.tables["good.bin"].data
                self.assertEqual(len(good), len(table))
                entry_off = layout(table).entry_off
                self.assertTrue(
                    set(diff_offsets(good, table))
                    <= {12, 13, 14, 15, 36, 37, 38, 39} | set(range(entry_off, len(table)))
                )
                self.assertEqual(good[HEADER_BYTES:entry_off], table[HEADER_BYTES:entry_off])

    def test_good_k_table(self) -> None:
        """good_k.bin: K = 20 with the SABRE Lite R(k), only schedule bytes and CRC changed.

        good.bin with the TX entry of VL 2 at 119 us (100 us after the first RX entry) with the RX
        action: valid, the room of the first RX entry 300 - 57 = 243 ticks gives K = 20 with the
        SABRE Lite R(k) (R(20) 79574 ns = 239 ticks, R(21) 82241 ns = 247 ticks), below the RX ring
        of 64; only the schedule bytes and the CRC differ from good.bin.
        """
        table = self.assert_schedule_only("good_k.bin")
        self.check_valid_layout(table, GOOD_COUNTS, SABRELITE_PLATFORM)
        self.assertEqual([(0, 0, 1, 0), (19, 0xFFFF, 2, 0), (119, 2, 3, 0)], entries(table)[:3])
        _, k = rx_rules(table, 100, Platform(sabrelite_t, sabrelite_r, 64, 0x100000))
        self.assertEqual(20, k)
        self.assertEqual(
            (239, 247),
            (ticks_up(sabrelite_r(20, 100), 3000), ticks_up(sabrelite_r(21, 100), 3000)),
        )
        records, schedule, speed = generator_parts(table)
        port_records = generator_ports(table)
        self.assertEqual(20, td.group9(records, port_records, schedule, speed, td.SABRELITE)[1])
        self.assertEqual(20, td.good_k()[1])

    def test_good_bsp_id_table(self) -> None:
        """good_bsp_id.bin: good.bin with bsp_id 2, valid.

        bsp_id 2 (u32 at offset 20, another BSP than the SABRE Lite's 1): only those bytes and the
        CRC differ, valid (no rule reads bsp_id; es_config_init() warns, LLR-CFG-031).
        """
        good, table = self.tables["good.bin"].data, self.tables["good_bsp_id.bin"].data
        self.assertTrue(set(diff_offsets(good, table)) <= {12, 13, 14, 15, 20, 21, 22, 23})
        self.assertEqual(len(good), len(table))
        self.assertEqual(2, u32(table, H_BSP_ID))
        self.assertEqual(td.OTHER_BSP_ID, u32(table, H_BSP_ID))
        self.assertNotEqual(td.BSP_ID, td.OTHER_BSP_ID)
        self.assertEqual(table_crc(table), u32(table, H_CRC))

    def test_at_the_elements(self) -> None:
        """good_elements.bin and good_depth.bin at the elements of the board pass every rule.

        good_elements.bin needs exactly the message and body elements of the board, good_depth.bin
        has a transmit queuing port of depth 1024 and a TX layout that fits the pool; both pass
        every rule with the SABRE Lite values. With fewer bodies than messages the bodies are used
        up too, with more only the messages.
        """
        for capacities in (
            {},
            SMALL,
            dict(SMALL, max_port=9, max_msg=1030),
            dict(SMALL, max_body=1027),
        ):
            with self.subTest(caps=capacities):
                written = tables_by_name(**capacities)
                messages = capacities.get("max_msg", ELEMENTS)
                bodies = capacities.get("max_body", ELEMENTS)
                table = written["good_elements.bin"].data
                extra = 1 + max(0, messages - bodies)
                self.check_valid_layout(table, Counts(3, 2 + extra, 130), SABRELITE_PLATFORM)
                self.assertEqual((messages, min(messages, bodies)), tx_elements(table))
                table = written["good_depth.bin"].data
                self.check_valid_layout(table, GOOD_COUNTS, SABRELITE_PLATFORM)
                self.assertEqual((17, 1024, 0), ports(table)[0][:3])
                self.assertEqual((1026, 1026), tx_elements(table))

    def test_good_not_supported(self) -> None:
        """Capacities good.bin does not fit (3 VLs, 3 ports, 130 entries) are rejected.

        The message names good.bin.
        """
        for keywords in ({"max_vl": 2}, {"max_port": 2}, {"max_sched": 129}):
            with self.assertRaisesRegex(td.MaximaError, "good.bin"):
                td.tables(**{**SMALL, **keywords})
        written = tables_by_name(**dict(SMALL, max_sched=130))
        self.check_valid_layout(written["good.bin"].data, GOOD_COUNTS, SABRELITE_PLATFORM)
        self.check_valid_layout(written["max_rx.bin"].data, GOOD_COUNTS, MAX_PLATFORM)


class Main(unittest.TestCase):
    """main(): the capacity options, bad arguments."""

    def test_capacity_options(self) -> None:
        """The capacity options (decimal or 0x) reach the tables and the manifest."""
        with tempfile.TemporaryDirectory() as outdir:
            self.assertEqual(
                0,
                td.main(
                    [outdir, "--max-vl", "0x3", "--max-port", "4", "--max-sched", "0x00000180"]
                    + ["--max-msg", "1027", "--max-body", "0x402", "--region-bytes", "0x1000"]
                ),
            )
            with open(os.path.join(outdir, "max_rx.bin"), "rb") as table_file:
                table = table_file.read()
            self.assertEqual((3, 4, 384), layout(table)[:3])
            with open(os.path.join(outdir, "good_elements.bin"), "rb") as table_file:
                self.assertEqual((1027, 1026), tx_elements(table_file.read()))
            with open(os.path.join(outdir, "tables.txt"), encoding="utf-8") as manifest_file:
                self.assertIn(
                    "vl_cap=3 port_cap=4 entry_cap=384 msg_cap=1027 body_cap=1026",
                    manifest_file.read(),
                )
            self.assertEqual(4096, os.path.getsize(os.path.join(outdir, "region.bin")))

    def test_bad_arguments(self) -> None:
        """Bad command lines exit by argparse and write no file."""
        with tempfile.TemporaryDirectory() as outdir, contextlib.redirect_stderr(io.StringIO()):
            for arguments in (
                [],
                [outdir, "--max-vl", "0"],
                [outdir, "--max-vl", "129", "--max-sched", "130"],  # maximal tables not built
                [outdir, "--max-port", "2"],  # good.bin not built
                [outdir, "--max-port", "65536"],
                [outdir, "--max-port", "many"],
                [outdir, "--max-queue-depth", "256"],  # no limit of the queues
                [outdir, "--region-bytes", "1M"],
                [outdir, "--speed-a", "100"],  # no build speed
            ):
                with self.assertRaises(SystemExit):
                    td.main(arguments)
            self.assertEqual([], os.listdir(outdir))


class GeneratorEdges(unittest.TestCase):
    """Paths of the generator no table of a command line reaches (for branch coverage)."""

    def test_size_range(self) -> None:
        """--region-bytes takes 64 to 2^31 and refuses a value outside with its range."""
        self.assertEqual(64, td.size("64"))
        self.assertEqual(1 << 31, td.size("0x80000000"))
        for text in ("10", "0x80000001"):
            with self.assertRaisesRegex(argparse.ArgumentTypeError, "not in 64..2147483648"):
                td.size(text)

    def test_sched_count_without_time(self) -> None:
        """bad_sched_count.bin refuses an entry capacity above the free times of the period."""
        with self.assertRaisesRegex(
            td.MaximaError,
            "^max-sched 100000: bad_sched_count.bin has no time for 100001 entries$",
        ):
            td.count_tables(3, 3, 100000)

    def test_rx_room_without_rx_entry(self) -> None:
        """Rule 0x194 reports (0xFFFF, 0) and K 0 for a table without an RX entry."""
        vls, ports, events = td.good_parts(100)
        tx_only = [(time_us, vl, actions) for time_us, vl, actions in events if actions & td.ACT_TX]
        results, k_frames = td.group9(vls, ports, td.timeline(tx_only), 100, td.SABRELITE)
        self.assertEqual({402: None, 403: None, 404: (0xFFFF, 0), 405: None, 406: None}, results)
        self.assertEqual(0, k_frames)

    def test_import_path_set_once(self) -> None:
        """A second load by path adds the generator's directory to sys.path no second time."""
        before = sys.path.count(td.HERE)
        load_generator()
        self.assertGreaterEqual(before, 1)
        self.assertEqual(before, sys.path.count(td.HERE))


if __name__ == "__main__":
    unittest.main()
