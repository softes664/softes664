# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the example table of es_table_testdata.py --example (image apps/tx_example).

Part of the tests test_es_table_testdata*.py (shared parts in _common.py): the written table is a
valid layout that passes every rule with the SABRE Lite values, holds what the application of
apps/tx_example/main.c needs (port names, message sizes, two fragments of the long message) and is
the only file --example writes. A value out of its range is refused by its name, values that break
a rule together by its number, and nothing is written. That the check of core/ accepts the table,
and refuses a wrong BAG and Lmax, is shown by the cross-check es_table_cross.py (make test-tables).
"""

from __future__ import annotations

import contextlib
import io
import os
import re
import tempfile
import unittest
from typing import Final
from unittest import mock

import es_table_example as example
from es_table_example_build import VL_RANGES, Example
from es_table_format import ACT_RX, ACT_TX, NO_VL, SAP, Port, Vl
from test_es_table_testdata_common import ROOT, Counts, TableCase, td
from test_es_table_testdata_format import entries, ports, vls
from test_es_table_testdata_restated import SABRELITE_PLATFORM, message_frames

MAIN_C: Final = os.path.join(ROOT, "apps", "tx_example", "main.c")
EXAMPLE_COUNTS: Final = Counts(3, 3, 240)  # 15 entries in each of the 16 cycles of 8 ms
EXAMPLE_BYTES: Final = 2200
SEEN_US: Final = 20000  # the part of the schedule a first look at a capture shows


def example_main(outdir: str, *options: str) -> tuple[int, str]:
    """Run main() with --example and options; return the exit status and the text on stderr."""
    err = io.StringIO()
    with contextlib.redirect_stderr(err):
        try:
            status = td.main([outdir, "--example", *options])
        except SystemExit as stop:
            status = int(stop.code or 0)
    return status, err.getvalue()


def changed_example(**changed: object) -> Example:
    """Return the example with the changed values, right or wrong."""
    return Example._make({**example.EXAMPLE._asdict(), **changed}.values())


def moved(new_times_us: dict[int, int]) -> tuple[tuple[int, int, int], ...]:
    """Return CYCLE with the times that are keys of new_times_us changed, in time order."""
    changed = [(new_times_us.get(time_us, time_us), vl, act) for time_us, vl, act in example.CYCLE]
    return tuple(sorted(changed))


class ExampleTable(TableCase):
    """The table as it is written."""

    def test_valid(self) -> None:
        """Three transmit VLs of different BAG and Lmax, every rule passes."""
        table = td.example_table(example.EXAMPLE)
        self.check_valid_layout(table, EXAMPLE_COUNTS, SABRELITE_PLATFORM)
        self.assertEqual([(128, 2), (256, 4), (800, 8)], [(v.lmax, v.bag_ms) for v in vls(table)])
        self.assertEqual({1}, {v.direction for v in vls(table)})
        # K 0 (no receive VL), J_A 40000 + (148 + 276 + 820) x 80 ns, J_B 40000 ns.
        self.assertEqual((0, 139520, 40000), td.derived(table, td.SABRELITE))

    def test_frames_in_the_first_20_ms(self) -> None:
        """Every VL has at least two entries in the first 20 ms, each VL exactly at its BAG."""
        table = td.example_table(example.EXAMPLE)
        for vl_index, (first_us, bag_us) in enumerate(((300, 2000), (1000, 4000), (3000, 8000))):
            times_us = [entry[0] for entry in entries(table) if entry[1] == vl_index]
            self.assertEqual(list(range(first_us, 128000, bag_us)), times_us)
            self.assertLess(times_us[1], SEEN_US)

    def test_ports_fit_the_application(self) -> None:
        """The port names, message sizes and periods of main.c: no refused write, two fragments."""
        with open(MAIN_C, encoding="utf-8") as source:
            text = source.read()
        long_bytes = re.search(r"#define TXE_LONG_BYTES\s+(\d+)u", text)
        assert long_bytes is not None
        text = text.replace("TXE_LONG_BYTES,", f"{long_bytes.group(1)}u,")
        rows = re.findall(r'\{ "(\w+)", "([^"]*)", (\d+)u, (\d+)u,', text)
        table = td.example_table(example.EXAMPLE)
        records, port_records = vls(table), ports(table)
        self.assertEqual([name for name, *_ in rows], [port.name for port in example.PORTS])
        self.assertEqual(len(rows), len(port_records))
        for i, (_, _, message_bytes, every_ms) in enumerate(rows):
            port = port_records[i]
            vl = records[port.vl_index]
            frames = message_frames(int(message_bytes), vl.lmax)
            self.assertLessEqual(int(message_bytes), port.max_msg)
            self.assertGreaterEqual(int(every_ms), frames * vl.bag_ms)
            self.assertEqual(2 if port.queue_depth else 1, frames)

    def test_only_file(self) -> None:
        """--example writes tx_example_table.bin alone, without a manifest."""
        with tempfile.TemporaryDirectory() as directory:
            outdir = os.path.join(directory, "new")
            self.assertEqual((0, ""), example_main(outdir))
            self.assertEqual(["tx_example_table.bin"], os.listdir(outdir))
            with open(os.path.join(outdir, "tx_example_table.bin"), "rb") as table_file:
                self.assertEqual(td.example_table(example.EXAMPLE), table_file.read())


class Refused(unittest.TestCase):
    """Changed values the generator refuses, and the usage of --example."""

    def assert_broken(self, rule: int, where: str, **changed: object) -> None:
        """Assert that the example table with the changed values breaks rule at where."""
        with self.assertRaisesRegex(td.ExampleError, f"rule 0x{rule:03x} .* at {where} "):
            td.example_table(changed_example(**changed))

    def assert_named(self, what: str, **changed: object) -> None:
        """Assert that the changed values are refused with a text that begins with what."""
        with self.assertRaises(td.ExampleError) as caught:
            td.example_table(changed_example(**changed))
        self.assertIn(f"not written: {what} is ", str(caught.exception))
        self.assertIn(", allowed: ", str(caught.exception))

    def test_entries_too_close(self) -> None:
        """SLOW 20 us after FAST (rule 0x192), RECEIVE 10 us after SLOW (0x193)."""
        self.assert_broken(0x192, "1, 0", cycle=moved({1000: 320, 5000: 4320}))
        self.assert_broken(0x193, "3, 2", cycle=moved({1600: 1010}))
        self.assertEqual(
            EXAMPLE_BYTES,
            len(td.example_table(example.EXAMPLE._replace(cycle=moved({1600: 1019})))),
        )

    def test_wrong_order(self) -> None:
        """Entries not in the order of their times are refused (rule 0x18F), not sorted."""
        cycle = list(example.CYCLE)
        cycle[4], cycle[5] = cycle[5], cycle[4]
        self.assert_broken(0x18F, "5, 0", cycle=tuple(cycle))

    def test_bag_without_its_entries(self) -> None:
        """Another BAG with the schedule left as it is: too close (0x188), too few (0x18B)."""
        vl_records = example.VLS
        slower = (vl_records[0]._replace(bag_ms=4), *vl_records[1:])
        self.assert_broken(0x188, "0, 0", vls=slower)
        faster = (vl_records[0]._replace(bag_ms=1), *vl_records[1:])
        self.assert_broken(0x18B, "0, 0", vls=faster)

    def test_frame_memory(self) -> None:
        """A queue the frame memory of the board does not hold: 0x197, as at the start."""
        deep = example.PORTS[2]._replace(queue_depth=1000)
        self.assert_broken(0x197, "0, 0", ports=(*example.PORTS[:2], deep))

    def test_whole_table_values(self) -> None:
        """Speed, number and cycle length out of their ranges, and empty lists."""
        for name, changed in (
            ("SPEED", {"speed": 50}),
            ("SPEED", {"speed": 1000}),
            ("CONFIG_ID", {"config_id": 1 << 32}),
            ("CYCLE_MS", {"cycle_ms": 0}),
            ("CYCLE_MS", {"cycle_ms": 3}),
            ("the number of VLS", {"vls": ()}),
            ("the number of PORTS", {"ports": ()}),
            ("the number of entries in CYCLE", {"cycle": ()}),
        ):
            with self.subTest(changed=changed):
                self.assert_named(name, **changed)

    def test_virtual_link_values(self) -> None:
        """Every field of a virtual link just out of its range, a BAG between two, no number."""
        wrong: list[tuple[str, object]] = [("bag_ms", 0), ("bag_ms", 3), ("bag_ms", 256)]
        wrong += [("lmax", "128"), ("lmax", 128.0)]
        for field, (low, high) in VL_RANGES.items():
            wrong += [(field, low - 1), (field, high + 1)]
        self.assertEqual(set(Vl._fields), {field for field, _ in wrong})
        for field, value in wrong:
            with self.subTest(field=field, value=value):
                vl = Vl._make({**example.VLS[1]._asdict(), field: value}.values())
                self.assert_named(f"VLS[1] {field}", vls=(example.VLS[0], vl, example.VLS[2]))

    def test_port_values(self) -> None:
        """Every field of the sampling port SLOW and of the queuing port LONG out of its range."""
        wrong: list[tuple[int, str, object]] = [
            (1, "max_msg", 0),
            (1, "max_msg", 256 - 47 + 1),
            (1, "queue_depth", 1),
            (2, "max_msg", 8193),
            (2, "queue_depth", 0),
            (2, "queue_depth", 65536),
            (1, "vl_index", 3),
            (1, "src_udp", 0),
            (1, "dst_udp", 65536),
            (1, "dst_user_id", 1),
            (1, "mode", SAP),
            (1, "dir", 2),
            (1, "partition", 2),
            (1, "sub_vl", 1),
            (1, "dst_kind", 2),
            (1, "dst_partition", 1),
            (1, "name", ""),
            (1, "name", "S" * 32),
            (1, "name", "TWO WORDS"),
            (1, "name", "SL\u00d6W"),
            (1, "name", 7),
        ]
        self.assertEqual(set(Port._fields), {field for _, field, _ in wrong})
        for index, field, value in wrong:
            with self.subTest(index=index, field=field, value=value):
                changed = list(example.PORTS)
                changed[index] = Port._make({**changed[index]._asdict(), field: value}.values())
                self.assert_named(f"PORTS[{index}] {field}", ports=changed)
        longest = example.PORTS[1]._replace(max_msg=256 - 47, name="S" * 31)
        td.example_table(
            example.EXAMPLE._replace(ports=(example.PORTS[0], longest, example.PORTS[2]))
        )

    def test_schedule_values(self) -> None:
        """A time outside the cycle, a position not in VLS, an unknown action, no whole number."""
        for what, entry in (
            ("time", (-1, 0, ACT_TX)),
            ("time", (8000, 0, ACT_TX)),
            ("position in VLS", (300, 7, ACT_TX)),
            ("action", (300, 0, 0)),
            ("action", (300, 0, 4)),
            ("action", (1600, NO_VL, float(ACT_RX))),
            ("action", (1600, NO_VL, ACT_TX)),
            ("position in VLS", (1600, float(NO_VL), ACT_RX)),
        ):
            with self.subTest(entry=entry):
                self.assert_named(f"CYCLE[0] {what}", cycle=(entry, *example.CYCLE[1:]))

    def test_shape_of_the_lists(self) -> None:
        """An entry with a value too few or too many, a list whose only record has no comma."""
        for row in ((300, 0), (300, 0, ACT_TX, 0), (), 300):
            with self.subTest(row=row):
                self.assert_named("CYCLE[1]", cycle=(example.CYCLE[0], row, *example.CYCLE[2:]))
        self.assert_named("CYCLE[0]", cycle=example.CYCLE[0])
        self.assert_named("VLS[0]", vls=example.VLS[0])
        self.assert_named("PORTS[0]", ports=example.PORTS[0])

    def test_message(self) -> None:
        """A broken rule ends main() with status 2 and its number, nothing is written."""
        with tempfile.TemporaryDirectory() as directory:
            with mock.patch.object(
                td, "example_table", side_effect=td.ExampleError("breaks rule 0x192")
            ):
                status, text = example_main(os.path.join(directory, "new"))
            self.assertEqual(2, status)
            self.assertIn("breaks rule 0x192", text)
            self.assertEqual([], os.listdir(directory))

    def test_region(self) -> None:
        """A table larger than the configuration region breaks rule 0x111 and is not written."""
        with tempfile.TemporaryDirectory() as directory:
            outdir = os.path.join(directory, "new")
            status, text = example_main(outdir, "--region-bytes", str(EXAMPLE_BYTES - 1))
            self.assertEqual(2, status)
            self.assertIn("rule 0x111", text)
            self.assertEqual([], os.listdir(directory))
            self.assertEqual((0, ""), example_main(outdir, "--region-bytes", str(EXAMPLE_BYTES)))

    def test_usage(self) -> None:
        """--example with --tx is a usage error; too few message elements break rule 0x19A."""
        with tempfile.TemporaryDirectory() as directory:
            outdir = os.path.join(directory, "new")
            status, text = example_main(outdir, "--tx")
            self.assertEqual(2, status)
            self.assertIn("not allowed with argument", text)
            status, text = example_main(outdir, "--max-msg", "6")
            self.assertEqual(2, status)
            self.assertIn("rule 0x19a", text)
            self.assertEqual([], os.listdir(directory))


if __name__ == "__main__":
    unittest.main()
