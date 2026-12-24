# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the TX tables of es_table_testdata.py --tx.

Part of the tests test_es_table_testdata*.py (shared parts in _common.py): valid layouts that pass
every schedule rule with the SABRE Lite values (restated in _restated.py), the TX entries of each VL
at its rows, the port records, the exact-gap tables, the TX layout need of tx_mem.bin above the
SABRE Lite TX pool (model restated here, compared with the board sources), the start-up expectations
and main(OUTDIR, --tx); the tables pinned by SHA-256.
"""

from __future__ import annotations

import contextlib
import hashlib
import io
import os
import struct
import tempfile
import unittest
from collections.abc import Sequence
from types import MappingProxyType
from typing import Any, Final, NamedTuple

from test_es_table_testdata_common import (
    ROOT,
    Counts,
    GeneratedTable,
    TableCase,
    tables_by_name,
    td,
)
from test_es_table_testdata_format import (
    ENTRY_BYTES,
    H_ACCIDENT_LIMIT,
    H_PORT_COUNT,
    H_PORT_OFF,
    H_SPEED,
    MODE_SAMPLING,
    NAME_BYTES,
    P_NAME,
    PORT_BYTES,
    PortRecord,
    VlRecord,
    entries,
    layout,
    ports,
    times,
    u16,
    u32,
    vls,
)
from test_es_table_testdata_restated import (
    FRAME_OVERHEAD_BYTES,
    SABRELITE_PLATFORM,
    ceil_div,
    dist,
    message_frames,
    sabrelite_t,
    ticks_up,
    tx_sap_port,
    tx_spacing,
    vl_no_port,
)

# SHA-256 of the written tables: a TX table changes only on purpose, together with its pin.
PINS: Final = MappingProxyType(
    {
        "tx_100.bin": "8b99a9743270cd68c4e26ce2cd9fca43566d81809408c8640057a896f83da68d",
        "tx_10.bin": "fa7b23398f52f7b9949874701888ef8bf93badf994a5085c2a433b719b17431d",
        "tx_gap_100.bin": "e4c02cab7932fa0b40cdbe83da25a8ad8feb6b069ba10c0787a19212f272042e",
        "tx_gap_10.bin": "b1ce6157f4e1c9304493eb4b89c646437e7890de8c3d46afbed143d2feef50f0",
        "tx_mem.bin": "fde2432e2aa8632a65aaaec6b12795356f3ab7bacdd1935abda85aa78f24eb8d",
        "tx_acc.bin": "510ef040723876abf19f55aa930450becaebba5c9742d61d205af0d7f7cadd9d",
        "tx_no_port.bin": "4010cfd9ea16bdc5cfd327a071e97eb97fb89a4a7e1ebb605885f6975432938c",
        "tx_sap.bin": "3a6d1e192846ec3427e95e2babf97797085ee36f79e38ff26b24f20a09c162bc",
    }
)
# Restated SABRE Lite TX layout (LLR-NETIF-116, 117, LLR-TX-030): per transmit VL a header slot
# and an SN slot of network A (HDR_SLOT_BYTES each), bodies of Lmax less the Ethernet header (14),
# the SN (1) and the FCS (4), rounded up to ENET_PIECE_ALIGN_BYTES; a sampling port nets + 2
# bodies, a queuing port (depth + held) x frames + nets (network A only here).
TX_SLOT_BYTES: Final = 16
PIECE_ALIGN_BYTES: Final = 16
BODY_OVERHEAD_BYTES: Final = 19
SAMPLING_BODIES: Final = 3
NETWORK_A_BODIES: Final = 1
VL_SLOTS_BYTES: Final = 2 * TX_SLOT_BYTES


class GapTable(NamedTuple):
    """An exact-gap table: name, speed, Lmax of the middle and the largest VL, gaps in us."""

    name: str
    speed: int
    middle: int
    large: int
    gaps_us: tuple[int, int, int]


GAP_TABLES: Final = (
    GapTable("tx_gap_100.bin", 100, 263, 1516, (145, 29, 45)),
    GapTable("tx_gap_10.bin", 10, 259, 1515, (1253, 92, 248)),
)


def vl_bodies(
    vl_index: int, record: VlRecord, port_records: Sequence[PortRecord], held: int
) -> int:
    """Return the bodies of the ports of VL vl_index; held: room of the message in flight."""
    bodies = 0
    for port in port_records:
        if port.vl_index != vl_index:
            continue
        if port.mode == MODE_SAMPLING:
            bodies += SAMPLING_BODIES
        else:
            frames = message_frames(port.max_msg, record.lmax)
            bodies += (port.queue_depth + held) * frames + NETWORK_A_BODIES
    return bodies


def tx_need_bytes(table: bytes, held: int = 1) -> int:
    """Return the restated SABRE Lite TX layout bytes of table (held 0: no message in flight)."""
    port_records = ports(table)
    total = 0
    for i, record in enumerate(vls(table)):
        body = ceil_div(record.lmax - BODY_OVERHEAD_BYTES, PIECE_ALIGN_BYTES) * PIECE_ALIGN_BYTES
        total += VL_SLOTS_BYTES + vl_bodies(i, record, port_records, held) * body
    return total


def port_fields(port: PortRecord) -> tuple[int, int, int, int, int]:
    """Return max_msg, queue_depth, vl_index, mode and direction of a port record."""
    return (port.max_msg, port.queue_depth, port.vl_index, port.mode, port.direction)


def name_at(table: bytes, port: int) -> bytes:
    """Return the name of port record port without its trailing 0 bytes."""
    offset = u32(table, H_PORT_OFF) + PORT_BYTES * port + P_NAME
    return table[offset : offset + NAME_BYTES].rstrip(b"\0")


class TxTables(TableCase):
    """The TX tables of es_table_testdata.py --tx and their start-up expectations."""

    starts: Any

    @classmethod
    def setUpClass(cls) -> None:
        """Write the TX tables and their start-up expectations once for the class."""
        written, cls.starts = td.tx_tables()
        cls.tables = {table.name: table for table in written}

    def test_names_classes_and_starts(self) -> None:
        """The TX table names, their manifest classes and the start-up expectations."""
        self.assertEqual(
            [
                "tx_100.bin",
                "tx_10.bin",
                "tx_gap_100.bin",
                "tx_gap_10.bin",
                "tx_mem.bin",
                "tx_acc.bin",
                "tx_no_port.bin",
                "tx_sap.bin",
            ],
            list(self.tables),
        )
        self.assertTrue(
            all(
                table.expect == "ok" and table.code is None
                for table in self.tables.values()
                if table.name not in ("tx_no_port.bin", "tx_sap.bin")
            )
        )
        no_port = self.tables["tx_no_port.bin"]
        self.assertEqual(
            ("idle", 0x198, 0x00020000), (no_port.expect, no_port.code, no_port.detail)
        )
        sap = self.tables["tx_sap.bin"]
        self.assertEqual(("idle", 0x199, 0x00020000), (sap.expect, sap.code, sap.detail))
        self.assertEqual(
            "# FILE SPEED START CODE DETAIL (es_table_testdata.py --tx; start-up expectation of "
            "the es_tx_run board test)\n"
            "tx_100.bin 100 run - -\ntx_10.bin 10 run - -\n"
            "tx_gap_100.bin 100 gap - -\ntx_gap_10.bin 10 gap - -\n"
            "tx_mem.bin 100 idle 0x197 0x00000000\ntx_acc.bin 100 accident 0x1e0 0x03000002\n"
            "tx_no_port.bin 100 cfgidle 0x198 0x00020000\n"
            "tx_sap.bin 100 cfgidle 0x199 0x00020000\n",
            td.tx_manifest(self.starts),
        )

    def test_tx_no_port(self) -> None:
        """tx_no_port.bin (HLR-CFG-040, LLR-CFG-043): good.bin without the port of VL 2.

        The same bytes in the main set and the --tx set; good.bin without the transmit port of VL
        2 (port records 0 and 1 unchanged, the entries unchanged): the restated rule 0x198 gives
        (2, 0); a valid layout but for that rule. good.bin with neither transmit port: the restated
        rule and the generator mirror give the lower VL, (0, 0).
        """
        table = self.tables["tx_no_port.bin"].data
        main = tables_by_name()
        self.assertEqual(main["tx_no_port.bin"].data, table)
        self.assertEqual(
            (0x198, 0x00020000), (main["tx_no_port.bin"].code, main["tx_no_port.bin"].detail)
        )
        good = main["good.bin"].data
        self.assertEqual((3, 2, 130), layout(table)[:3])
        self.assertEqual(ports(good)[:2], ports(table))
        self.assertEqual(entries(good), entries(table))
        self.assertEqual(vls(good), vls(table))
        self.assertEqual((2, 0), vl_no_port(table))
        self.assertIsNone(vl_no_port(good))
        self.assertIsNone(tx_sap_port(table))
        records, port_records, events = td.good_parts(100)  # VLs 0 and 2 without port: the lower
        port_records = [port for port in port_records if port.dir == td.RX]
        schedule = td.timeline(events)
        two = td.build(
            td.header(1, 100, records, port_records, schedule), records, port_records, schedule
        )
        self.assertEqual((0, 0), vl_no_port(two))
        self.assertEqual((0, 0), td.vl_no_port(records, port_records))

    def test_tx_sap(self) -> None:
        """tx_sap.bin (HLR-CFG-044, LLR-CFG-044): tx_no_port.bin with a transmit SAP port.

        The same bytes in the main set and the --tx set; tx_no_port.bin with a transmit SAP port
        (port record 2: max_msg 100, depth 1, VL 2, src_udp 1001, dst_udp 0, partition 1, no
        destination) added (port records 0 and 1, VLs and entries unchanged): the restated rule
        0x198 passes, the restated temporary rule 0x199 gives (2, 0).
        """
        table = self.tables["tx_sap.bin"].data
        main = tables_by_name()
        self.assertEqual(main["tx_sap.bin"].data, table)
        self.assertEqual((0x199, 0x00020000), (main["tx_sap.bin"].code, main["tx_sap.bin"].detail))
        no_port = main["tx_no_port.bin"].data
        self.assertEqual((3, 3, 130), layout(table)[:3])
        self.assertEqual(ports(no_port), ports(table)[:2])
        self.assertEqual((100, 1, 2, 1001, 0, 0, 3, 1, 0, 1, 0, 0, 0), ports(table)[2])
        self.assertEqual(entries(no_port), entries(table))
        self.assertEqual(vls(no_port), vls(table))
        self.assertIsNone(vl_no_port(table))
        self.assertEqual((2, 0), tx_sap_port(table))
        self.assertIsNone(tx_sap_port(main["good.bin"].data))

    def test_valid_layouts_with_the_sabrelite_values(self) -> None:
        """The run tables are valid layouts with the SABRE Lite values; tx_acc.bin's limit."""
        for name, speed in (
            ("tx_100.bin", 100),
            ("tx_10.bin", 10),
            ("tx_mem.bin", 100),
            ("tx_acc.bin", 100),
        ):
            table = self.tables[name].data
            self.assertEqual(speed, u32(table, H_SPEED))
            port_count = u16(table, H_PORT_COUNT)
            counts = Counts(3, port_count, 128 + 16 + 8 + 32)
            self.check_valid_layout(table, counts, SABRELITE_PLATFORM)
            self.assertEqual(
                td.TX_ACCIDENT_LIMIT if name == "tx_acc.bin" else 3, table[H_ACCIDENT_LIMIT]
            )

    def test_entries_and_ports(self) -> None:
        """TX entries at the row starts, an RX entry 500 us into every row; VLs and ports.

        VL 0 rows 8k + 2, VL 1 rows 16k + 3, VL 2 rows 4k; VLs on network A; ports ESR_SMP
        (sampling, VL 0, max_msg 64), ESR_ONW (sampling, VL 1, max_msg 100), ESR_QUE (queuing, VL
        2, max_msg 2000, depth 8).
        """
        table = self.tables["tx_100.bin"].data
        want = sorted(
            [(row * 1000, 0, 1) for row in range(2, 128, 8)]
            + [(row * 1000, 1, 1) for row in range(3, 128, 16)]
            + [(row * 1000, 2, 1) for row in range(0, 128, 4)]
            + [(row * 1000 + 500, 0xFFFF, 2) for row in range(128)]
        )
        self.assertEqual(want, [entry[:3] for entry in entries(table)])
        self.assertEqual(
            [
                (0x11, 128, 1, 8, 1, 1, 1, 0),
                (0x12, 256, 1, 16, 1, 1, 1, 0),
                (0x13, 1518, 1, 4, 1, 1, 1, 0),
            ],
            vls(table),
        )
        smp, onw, que = ports(table)
        self.assertEqual((64, 0, 0, 1, 1, 0), port_fields(smp) + (smp.reserved14,))
        self.assertEqual((100, 0, 1, 1, 1, 0), port_fields(onw) + (onw.reserved14,))
        for i, text in enumerate((b"ESR_SMP", b"ESR_ONW", b"ESR_QUE")):
            self.assertEqual(text, name_at(table, i))
        self.assertEqual((2000, 8, 2, 2, 1), port_fields(que))
        for name in ("tx_10.bin", "tx_acc.bin"):
            other = self.tables[name].data
            self.assertEqual(table[64:], other[64:])  # same records and entries

    def check_gap_records(self, table: bytes, gap: GapTable) -> list[VlRecord]:
        """Check the VLs, port lengths and names of an exact-gap table; return its VLs."""
        records = vls(table)
        self.assertEqual(
            [
                (0x11, 64, 1, 4, 1, 1, 1, 0),
                (0x12, gap.middle, 1, 4, 1, 1, 1, 0),
                (0x13, gap.large, 1, 4, 1, 1, 1, 0),
                (0x14, 128, 1, 4, 1, 1, 1, 0),
            ],
            records,
        )
        self.assertLessEqual(1500, gap.large)
        self.assertEqual(
            [record.lmax - FRAME_OVERHEAD_BYTES for record in records],
            [port.max_msg for port in ports(table)],
        )
        for i, text in enumerate((b"ESR_SMP", b"ESR_ONW", b"ESR_QUE", b"ESR_END")):
            self.assertEqual(text, name_at(table, i))
        return records

    def check_chains(self, table: bytes, gap: GapTable, records: list[VlRecord]) -> None:
        """Check the 32 chains: VL order, start, RX actions, gaps of exactly up(T(lmax))."""
        schedule = entries(table)
        entry_times_us = times(table)
        for chain_index in range(32):
            chain = schedule[4 * chain_index : 4 * chain_index + 4]
            self.assertEqual([2, 0, 1, 3], [entry.vl_index for entry in chain])
            self.assertEqual(4000 * chain_index + 2000, chain[0].time_us)
            self.assertEqual(
                [1, 3, 1, 1] if chain_index % 2 else [3, 1, 1, 1],
                [entry.actions for entry in chain],
            )
            for k, gap_us in enumerate(gap.gaps_us):
                i = 4 * chain_index + k + 1
                lmax = records[chain[k].vl_index].lmax
                need = ticks_up(sabrelite_t(lmax, gap.speed), 3000)
                self.assertEqual(
                    (need, gap_us),
                    (
                        dist(entry_times_us, i, i - 1, 3000),
                        entry_times_us[i] - entry_times_us[i - 1],
                    ),
                )

    def test_exact_gaps(self) -> None:
        """tx_gap_100.bin, tx_gap_10.bin (HLR-CFG-021, LLR-CFG-024.1).

        Four transmit VLs of BAG 4 ms on network A, the three port names of the run tables and
        ESR_END with messages of one frame of exactly Lmax; a chain every 4 ms in the order
        largest, smallest, middle, VL 3, the three gaps in it exactly up(T(lmax)) of the VL before
        (restated T) in ticks and a whole number of us; RX action on the largest in even chains and
        on the smallest in odd ones, no other RX entry. Every rule passes; with any start of a
        chain one us earlier rule 0x192 fails.
        """
        for gap in GAP_TABLES:
            table = self.tables[gap.name].data
            self.assertEqual(gap.speed, u32(table, H_SPEED))
            self.check_valid_layout(table, Counts(4, 4, 128), SABRELITE_PLATFORM)
            records = self.check_gap_records(table, gap)
            self.check_chains(table, gap, records)
            for k in (1, 2, 3):
                early = bytearray(table)
                offset = layout(table).entry_off + ENTRY_BYTES * k
                struct.pack_into(">I", early, offset, u32(table, offset) - 1)
                self.assertEqual((k, k - 1), tx_spacing(bytes(early), gap.speed, sabrelite_t))

    def test_tx_mem_exceeds_the_pool(self) -> None:
        """tx_mem.bin needs more than the TX pool only with the room of the message in flight.

        Restated SABRE Lite layout (16-byte header and SN slots of network A per transmit VL,
        bodies lmax - 19 rounded up to 16; sampling nets + 2 bodies, queuing (depth + 1) x frames +
        nets, LLR-TX-030): above the TX pool with all ports, not above it without the last added
        port, nor without the room of the message in flight (held 0: depth x frames + nets), so the
        board rejects the table only with that room.
        """
        table = self.tables["tx_mem.bin"].data
        self.assertEqual(3 + 168, u16(table, H_PORT_COUNT))
        self.assertGreater(tx_need_bytes(table), 0xC0000)
        self.assertLessEqual(tx_need_bytes(table, held=0), 0xC0000)
        self.assertEqual(tx_need_bytes(table), td.tx_need_bytes(td.TX_VLS, td.tx_mem_ports(256)))
        self.assertLessEqual(tx_need_bytes(table) - 3 * 1504, 0xC0000)
        self.assertEqual(
            tx_need_bytes(self.tables["tx_100.bin"].data),
            td.tx_need_bytes(td.TX_VLS, td.TX_PORTS),
        )
        for name in ("tx_100.bin", "tx_10.bin", "tx_gap_100.bin", "tx_gap_10.bin", "tx_acc.bin"):
            self.assertLessEqual(tx_need_bytes(self.tables[name].data), 0xC0000, name)
        self.assertLessEqual(u16(table, H_PORT_COUNT), 256)

    def test_pool_and_slot_copies_equal_the_sources(self) -> None:
        """The generator's TX pool size and slot size equal board_config.h and the binding."""
        board = os.path.join(ROOT, "bsp", "imx6q-sabrelite")
        with open(os.path.join(board, "include", "board_config.h"), encoding="utf-8") as source:
            config = source.read()
        with open(
            os.path.join(board, "enet", "netif_1port_enet_tx_start.c"), encoding="utf-8"
        ) as source:
            binding = source.read()
        self.assertIn(f"#define TX_POOL_BYTES  0x{td.TX_POOL_BYTES:08X}u", config)
        self.assertIn(f"#define HDR_SLOT_BYTES  {td.TX_SLOT}u", binding)

    def test_capacities_too_small(self) -> None:
        """Capacities the TX tables do not fit are rejected with MaximaError."""
        with self.assertRaises(td.MaximaError):
            td.tx_tables(max_port=3)
        with self.assertRaises(td.MaximaError):
            td.tx_tables(max_vl=2)
        with self.assertRaises(td.MaximaError):
            td.tx_tables(max_sched=183)

    def test_pins(self) -> None:
        """Each TX table has the SHA-256 of its pin."""
        for name, table in self.tables.items():
            self.assertEqual(PINS[name], hashlib.sha256(table.data).hexdigest(), name)

    def test_main_tx(self) -> None:
        """main(OUTDIR, --tx) writes the TX tables, tables.txt and tx_start.txt only."""
        with tempfile.TemporaryDirectory() as outdir:
            self.assertEqual(0, td.main([outdir, "--tx"]))
            self.check_written(outdir, list(self.tables.values()))
            self.assertFalse(os.path.exists(os.path.join(outdir, "good.bin")))
        with tempfile.TemporaryDirectory() as outdir, contextlib.redirect_stderr(io.StringIO()):
            self.assertRaises(SystemExit, td.main, [outdir, "--tx", "--max-port", "3"])

    def check_written(self, outdir: str, written: list[GeneratedTable]) -> None:
        """Check the tables, tables.txt and tx_start.txt in outdir."""
        for table in written:
            with open(os.path.join(outdir, table.name), "rb") as table_file:
                self.assertEqual(table.data, table_file.read())
        with open(os.path.join(outdir, "tables.txt"), encoding="utf-8") as manifest_file:
            self.assertEqual(td.manifest(written), manifest_file.read())
        with open(os.path.join(outdir, "tx_start.txt"), encoding="utf-8") as starts_file:
            self.assertEqual(td.tx_manifest(self.starts), starts_file.read())


if __name__ == "__main__":
    unittest.main()
