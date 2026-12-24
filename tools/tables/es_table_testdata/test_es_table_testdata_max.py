# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the maximal tables of es_table_testdata.py and of the capacity options.

Part of the tests test_es_table_testdata*.py (shared parts in _common.py). The tables at the
storage capacities of the SABRE Lite (max_tx.bin, max_rx.bin, max_ports.bin, max_rx_ports.bin:
valid with the bench target MAX_TARGET, their VL IDs, names and addresses in the order with the
most comparisons of the sort of the duplicate checks, LLR-CFG-054), the same at other capacities,
the capacities the generator refuses (MaximaError), and worst_order().
"""

from __future__ import annotations

import itertools
import unittest
from collections.abc import Mapping, Sequence
from types import MappingProxyType
from typing import Any, Final

from test_es_table_testdata_common import (
    MAX_PLATFORM,
    REGION_BYTES,
    SMALL,
    Counts,
    TableCase,
    tables_by_name,
    td,
)
from test_es_table_testdata_format import (
    ACT_RX,
    ACT_TX,
    DIR_RX,
    DIR_TX,
    H_RESERVED28,
    H_RESERVED32,
    H_SPEED,
    entries,
    port_addresses,
    port_names,
    ports,
    times,
    u32,
    vls,
)
from test_es_table_testdata_restated import (
    Platform,
    SortResult,
    compared_pairs,
    merge_sort,
    rx_rules,
    target_r,
    target_t,
    tx_elements,
)

# Maximal table: which of its VL IDs, names and addresses are in worst order, so that sorting them
# takes the most comparisons any order takes.
WORST: Final = MappingProxyType(
    {
        "max_tx.bin": (True, True, True),
        "max_rx.bin": (True, True, False),
        "max_ports.bin": (True, True, True),
        "max_rx_ports.bin": (True, True, True),
    }
)
# With fewer records than this every order takes the same comparisons.
FEWEST_RECORDS_THAT_DIFFER: Final = 3
MAX_COUNTS: Final = Counts(4096, 4096, 16384)  # the storage capacities of the SABRE Lite


def first_difference(first: Sequence[Any], second: Sequence[Any]) -> int:
    """Return the first index where first and second differ."""
    return next(k for k in range(min(len(first), len(second))) if first[k] != second[k])


class MaxTables(TableCase):
    """The maximal tables at the SABRE Lite capacities and at other capacities."""

    def test_max_tx_table(self) -> None:
        """max_tx.bin: 4096 transmit VLs on A and B, BAG 32 ms, 4 entries each; fits the region.

        BAG 32 ms is the smallest one with which their entries fit (4096 / 32 = 128 a ms); every
        entry a TX entry with the RX action (the RX room rule needs an RX entry; no receive VL),
        128 in every ms, 5 us apart; one port on each VL (rule 0x198).
        """
        table = self.tables["max_tx.bin"].data
        self.check_valid_layout(table, MAX_COUNTS, MAX_PLATFORM)
        self.assertLessEqual(len(table), REGION_BYTES)
        self.assertEqual(1000, u32(table, H_SPEED))
        self.assertEqual(0, u32(table, H_RESERVED28))
        self.assertEqual(
            [1000 * row + 5 * k for row in range(128) for k in range(128)], times(table)
        )
        self.assertTrue(
            all(
                (record.direction, record.bag_ms, record.networks) == (1, 32, 3)
                for record in vls(table)
            )
        )
        schedule = entries(table)
        # TX and RX in every entry
        self.assertTrue(all(entry.actions == ACT_TX | ACT_RX for entry in schedule))
        self.assertEqual(
            sorted(4 * list(range(4096))), sorted(entry.vl_index for entry in schedule)
        )
        self.assertEqual(list(range(4096)), sorted(port.vl_index for port in ports(table)))

    def test_max_rx_ports_table(self) -> None:
        """max_rx_ports.bin: one receive VL with 4096 receive queuing and SAP ports in turn.

        No transmit VL; the ports equal in the compared fields but dst_udp (1 to 4096), each
        message of 6 frames (a division for every port in the receive buffer rule); 128 entries
        with the RX action in every ms.
        """
        table = self.tables["max_rx_ports.bin"].data
        self.check_valid_layout(table, Counts(1, 4096, 16384), MAX_PLATFORM)
        self.assertLessEqual(len(table), REGION_BYTES)
        self.assertEqual(
            [(1518, 2, 1, 1, 4)],
            [(vl[1], vl[2], vl[3], vl[4], vl[7]) for vl in vls(table)],
        )
        port_records = ports(table)
        self.assertEqual(
            [(8192, 1, 0, 0, 2 + i % 2, 2) for i in range(4096)],
            [(port[0], port[1], port[2], port[3], port[6], port[7]) for port in port_records],
        )
        self.assertEqual(list(range(1, 4097)), sorted(port.dst_udp for port in port_records))
        self.assertEqual(
            [1000 * row + 5 * k for row in range(128) for k in range(128)], times(table)
        )
        self.assertEqual(
            {(0xFFFF, 2)}, {(entry.vl_index, entry.actions) for entry in entries(table)}
        )

    def test_max_sort_comparisons(self) -> None:
        """Comparisons of the sorts of the VL IDs, port names, port addresses of the maximal tables.

        merge_sort(), LLR-CFG-054: at the most for the counts where the table is in worst order
        (45057 for 4096 records, 1 for 2, 0 for 1), also at other capacities.
        """
        count: dict[str, tuple[int, ...]] = {}
        capacity_sets: tuple[Mapping[str, int], ...] = (
            {},
            SMALL,
            dict(SMALL, max_vl=7, max_port=13, region_bytes=8192),
        )
        for capacities in capacity_sets:
            written = tables_by_name(**capacities)
            for name, worst in WORST.items():
                table = written[name].data
                keys = (
                    [record.vl_id for record in vls(table)],
                    port_names(table),
                    port_addresses(table),
                )
                done = [merge_sort(key) for key in keys]
                with self.subTest(name=name, caps=capacities):
                    self.check_comparisons(done, worst)
                count.setdefault(name, tuple(comparisons for _, comparisons, _ in done))
        self.assertEqual(
            {
                "max_tx.bin": (45057, 45057, 45057),
                "max_rx.bin": (45057, 45057, 28416),
                "max_ports.bin": (1, 45057, 45057),
                "max_rx_ports.bin": (0, 45057, 45057),
            },
            count,
        )

    def check_comparisons(self, done: list[SortResult], worst: tuple[bool, ...]) -> None:
        """Check each sort takes at most its most comparisons, exactly so where worst says."""
        for index, (_, comparisons, most) in enumerate(done):
            self.assertLessEqual(comparisons, most)
            if worst[index]:
                self.assertEqual(most, comparisons)

    def test_max_names(self) -> None:
        """Names of the maximal tables: 31 characters, at 4096 ports equal in all but the last two.

        In sorted order a name differs from the one before it in the last character only, but for
        the 43 where the last one starts again (94 characters, 0x21 to 0x7E); no comparison of the
        sort ends before the last but one character, about half end at the last. max_ports.bin: no
        comparison of two ports on VL 0 ends before dst_user_id and dst_partition.
        """
        for name in WORST:
            with self.subTest(name=name):
                names = port_names(self.tables[name].data)
                self.assertEqual({31}, {len(text.rstrip(b"\0")) for text in names})
                self.assertEqual(1, len({text[:29] for text in names}))
                names.sort()
                at = [first_difference(names[i], names[i + 1]) for i in range(len(names) - 1)]
                self.assertEqual((4095 - 43, 43), (at.count(30), at.count(29)))
                pairs = compared_pairs(port_names(self.tables[name].data))
                self.assertEqual(45057, len(pairs))
                at = [first_difference(first, second) for first, second in pairs]
                self.assertEqual((23094, 45057 - 23094), (at.count(30), at.count(29)))
        pairs = compared_pairs(port_addresses(self.tables["max_ports.bin"].data))
        self.assertEqual(
            {4, 5},
            {
                first_difference(first, second)
                for first, second in pairs
                if first[0] == second[0] == 0
            },
        )
        # Comparisons across the VLs: VL 1, once a pass.
        self.assertLessEqual(len([1 for first, second in pairs if first[0] != second[0]]), 12)

    def test_max_rx_table(self) -> None:
        """max_rx.bin: 64 receive VLs after 4032 transmit VLs, RX in every entry.

        4096 / 64 = 64 receive VLs (4 reassembly slots, as many as the RX ring has frames) after
        4032 transmit VLs, RX in every entry; a transmit queuing port of depth 1 on each transmit
        VL (rule 0x198), the other 64 ports receive queuing and SAP ports in turn, alternating with
        the first transmit ports, one on each receive VL; no transmit SAP port (temporary rule
        0x199). The transmit messages have one frame: two would need 4032 x (2 x 2 + 2) bodies,
        above the elements (0x19A).
        """
        table = self.tables["max_rx.bin"].data
        self.check_valid_layout(table, MAX_COUNTS, MAX_PLATFORM)
        records = vls(table)
        self.assertEqual(
            [(1, 0)] * 4032 + [(2, 4)] * 64, [(vl.direction, vl.rx_slots) for vl in records]
        )
        self.assertEqual({(32, 3)}, {(vl.bag_ms, vl.networks) for vl in records[:4032]})
        self.assertEqual({(1, 1)}, {(vl.bag_ms, vl.networks) for vl in records[4032:]})
        self.assertTrue(
            all(entry.actions & ACT_RX for entry in entries(table))
        )  # RX in every entry
        self.assertEqual(0, u32(table, H_RESERVED32))  # reserved, 0
        port_records = ports(table)
        self.assertEqual([1, 2] * 64 + [1] * (4096 - 128), [port[7] for port in port_records])
        self.assertEqual(
            [(1471, 1, i, 2) for i in range(4032)],
            [(port[0], port[1], port[2], port[6]) for port in port_records if port[7] == DIR_TX],
        )
        self.assertEqual(
            [(8192, 1, 4032 + i, 2 + i % 2) for i in range(64)],
            [(port[0], port[1], port[2], port[6]) for port in port_records if port[7] == DIR_RX],
        )
        self.assertEqual((8064, 4032 * 4), tx_elements(table))
        platform = Platform(target_t(td.MAX_TARGET), target_r(td.MAX_TARGET), 64, 0xFFFFFFC0)
        _, k = rx_rules(table, 1000, platform)
        self.assertEqual(64, k)  # the load of the 64 receive VLs is exactly K

    def test_max_rx_messages(self) -> None:
        """max_rx_msg(): the largest message whose frames fit the body elements.

        With n ports of depth 1 on A and B (2 x frames + 2 bodies each): 1471 bytes in one frame, 2
        x 1472 - 8 in two, 8192 (6 frames) at most; below 4 bodies a port rejected.
        """
        for bodies, max_msg in (
            (4, 1471),
            (5, 1471),
            (6, 2936),
            (12, 5 * 1472 - 8),
            (14, 8192),
            (400, 8192),
        ):
            self.assertEqual(max_msg, td.max_rx_msg(7, 7 * bodies + 6))
        with self.assertRaisesRegex(td.MaximaError, "max_rx.bin"):
            td.max_rx_msg(7, 27)

    def test_max_bag(self) -> None:
        """BAG of the transmit VLs: the smallest one with which each ms has room for its share.

        A VL has its entries at the same place of the ms. 130 entries: one a ms (two in the first
        two), 3 VLs need BAG 4, a ms without an entry of them has an RX entry; more VLs than
        entries in 128 ms are rejected.
        """
        for vl_count, sched_count, bag_ms in (
            (2, 256, 1),
            (3, 256, 2),
            (4, 256, 2),
            (5, 256, 4),
            (3, 130, 4),
            (128, 130, 128),
            (256, 256, 128),
            (4096, 16384, 32),
        ):
            with self.subTest(n_vl=vl_count, n_sched=sched_count):
                table = td.maximal_tx(vl_count, vl_count, sched_count)
                counts = Counts(vl_count, vl_count, sched_count)
                self.check_valid_layout(table, counts, MAX_PLATFORM)
                self.assertEqual({bag_ms}, {record.bag_ms for record in vls(table)})
        self.assertEqual(
            [
                (0, 0, 3, 0),
                (5, 0xFFFF, 2, 0),
                (1000, 1, 3, 0),
                (1005, 0xFFFF, 2, 0),
                (2000, 2, 3, 0),
                (3000, 0xFFFF, 2, 0),
                (4000, 0, 3, 0),
            ],
            entries(td.maximal_tx(3, 3, 130))[:7],
        )
        with self.assertRaisesRegex(td.MaximaError, "max-vl 129"):
            td.maximal_tx(129, 129, 130)


class MaxCapacities(TableCase):
    """Capacities and elements the generator cannot build its tables for (MaximaError)."""

    def test_capacities_not_supported(self) -> None:
        """Capacities below the tables or above the schedule are rejected with MaximaError."""
        for keywords in ({"max_vl": 1}, {"max_sched": 127}, {"max_sched": 128 * 200}):
            with self.assertRaises(td.MaximaError):
                td.tables(**{**SMALL, **keywords})
        for builder in (td.maximal_tx, td.maximal_rx):
            with self.assertRaisesRegex(td.MaximaError, "max-vl 1: .* 2 VLs"):
                builder(1, 3, 384)
        for sched_count in (127, 128 * 200):
            with self.assertRaisesRegex(td.MaximaError, "max-sched"):
                td.maximal_rx_ports(3, sched_count)
        with self.assertRaisesRegex(td.MaximaError, "bad_port_count.bin"):
            td.count_tables(3, 65535, 130)
        with self.assertRaisesRegex(td.MaximaError, "bad_vl_count.bin"):
            td.count_tables(65535, 3, 130)
        with self.assertRaisesRegex(td.MaximaError, "region-bytes 3352: bad_sched_count.bin"):
            td.tables(region_bytes=3352, **SMALL)  # the maximal tables fit

    def test_port_per_tx_vl(self) -> None:
        """Rule 0x198: the maximal tables need a transmit port on each transmit VL.

        Fewer ports are rejected with a message naming the table (max_rx.bin has one transmit VL
        less).
        """
        with self.assertRaisesRegex(td.MaximaError, "max_tx.bin"):
            td.tables(**dict(SMALL, max_vl=4))
        with self.assertRaisesRegex(td.MaximaError, "max_tx.bin"):
            td.maximal_tx(4, 3, 512)
        with self.assertRaisesRegex(td.MaximaError, "max_rx.bin"):
            td.maximal_rx(5, 3, 512)
        table = td.maximal_rx(4, 3, 512)  # every port a transmit port
        self.assertEqual([1, 1, 1], [port[7] for port in ports(table)])

    def test_no_cpu_budget(self) -> None:
        """No rule limits the number of entries per row: 199 are valid.

        199 entries per row of 5 us steps, each with the RX action, are built and valid.
        """
        table = td.maximal_rx(3, 3, 128 * 199)
        self.check_valid_layout(table, Counts(3, 3, 128 * 199), MAX_PLATFORM)

    def test_elements_too_few(self) -> None:
        """Elements a table that should pass does not fit are rejected naming the table.

        Also elements too few for the tables at and above them.
        """
        for keywords, text in (
            ({"max_msg": 1}, "good.bin"),
            ({"max_msg": 1025}, "good_depth.bin"),
            ({"max_body": 1025}, "good_depth.bin"),
            ({"max_msg": 1028}, "good_elements.bin"),
            ({"max_body": 1028}, "bad_tx_bodies.bin"),
        ):
            with self.subTest(kw=keywords), self.assertRaisesRegex(td.MaximaError, text):
                td.tables(**{**SMALL, **keywords})
        with self.assertRaisesRegex(td.MaximaError, "max-msg 15.*max_tx.bin needs 16"):
            td.maximal_tx(3, 16, 384, dict(td.MAX_TARGET, msg_cap=15))
        with self.assertRaisesRegex(td.MaximaError, "max-msg 3.*max_rx.bin needs 4"):
            td.maximal_rx(3, 3, 384, dict(td.MAX_TARGET, msg_cap=3))
        with self.assertRaisesRegex(td.MaximaError, "max-body 7.*max_rx.bin"):
            td.maximal_rx(3, 3, 384, dict(td.MAX_TARGET, body_cap=7))
        for keywords in ({"max_msg": 178}, {"max_body": 18}):  # it needs 179 and 19
            with self.assertRaisesRegex(td.MaximaError, "tx_mem.bin"):
                td.tx_tables(**keywords)


class WorstOrder(unittest.TestCase):
    """worst_order(): an order of the records with which the sort makes the most comparisons."""

    def test_all_sizes(self) -> None:
        """Every size up to 300 and around 4096: a permutation taking the most comparisons."""
        for count in [*range(301), 4095, 4096, 4097]:
            with self.subTest(n=count):
                keys = td.worst_order(count)
                self.assertEqual(list(range(count)), sorted(keys))
                order, comparisons, most = merge_sort(keys)
                self.assertEqual(list(range(count)), [keys[i] for i in order])
                self.assertEqual(most, comparisons)
                passes = (count - 1).bit_length() if count else 0
                # LLR-CFG-054: at most n x ceil(log2 n) - n + 1 comparisons.
                self.assertLessEqual(comparisons, max(0, count * passes - count + 1))
                if count and count & (count - 1) == 0:
                    self.assertEqual(count * passes - count + 1, comparisons)
        self.assertEqual(45057, merge_sort(td.worst_order(4096))[1])

    def test_no_order_takes_more(self) -> None:
        """Every order of up to 7 records: none takes more comparisons, some take fewer."""
        for count in range(1, 8):
            counts = [merge_sort(keys)[1] for keys in itertools.permutations(range(count))]
            self.assertEqual(max(counts), merge_sort(td.worst_order(count))[1])
            self.assertEqual(count < FEWEST_RECORDS_THAT_DIFFER, min(counts) == max(counts))


if __name__ == "__main__":
    unittest.main()
