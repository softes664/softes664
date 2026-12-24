# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the rule mirrors of es_table_testdata.py at the cases of core/'s tests.

Part of the tests test_es_table_testdata*.py (shared parts in _common.py). The generator's mirrors
of the rules of group 9 (TX spacing 0x192 and entry spacing 0x193 by T(x), RX room 0x194, RX
load 0x195, receive buffers 0x196 and K by R(k), J), of group 8 (entry time 0x18F, at least BAG
0x188, entry count 0x18B) and T(x) of the SABRE Lite give the result of the airborne check (the
cases of the host tests of core/) and of the rules restated in _restated.py on the written bytes.
"""

from __future__ import annotations

import unittest
from typing import Any, Final, NamedTuple

from test_es_table_testdata_common import TableCase, generator_parts, generator_ports, td
from test_es_table_testdata_format import MODE_QUEUING, MODE_SAMPLING, PERIOD_US, ROW_US, ROWS
from test_es_table_testdata_restated import (
    RULE_DUP_VL_ID,
    Platform,
    duplicate,
    entry_time,
    entry_spacing,
    rx_rules,
    sabrelite_t,
    spacing,
    target_r,
    target_t,
    tx_elements,
    tx_spacing,
    vl_count_rule,
)

BENCH_DMA_BYTES: Final = 0xFFFFFFC0  # RX DMA area of the bench target (MAX_TARGET)
# TX spacing cases (ticks per ms, fixed ns, ns per byte, Lmax of the first and the second TX
# entry's VL, time of the second TX entry in us, expected detail).
TX_SPACING_CASES: Final = (
    (3000, 30000, 0, 64, 64, 30, None),
    (3000, 30000, 0, 64, 64, 29, (1, 0)),
    (3000, 30001, 0, 64, 64, 30, (1, 0)),
    (19200, 10000, 0, 64, 64, 10, None),
    (19200, 10001, 0, 64, 64, 10, (1, 0)),
    (19200, 2968, 0, 64, 64, 3, None),
    (19200, 2969, 0, 64, 64, 3, (1, 0)),
    (3000, 0, 1000, 105, 1518, 105, None),
    (3000, 0, 1000, 105, 1518, 104, (1, 0)),
    (3000, 0, 1000, 105, 1518, PERIOD_US - 1518, None),
    (3000, 0, 1000, 105, 1518, PERIOD_US - 1517, (0, 1)),
)


class Built(NamedTuple):
    """Generator records of a test table and its bytes."""

    vls: list[Any]
    ports: list[Any]
    entries: list[Any]
    table: bytes


def build(vls: list[Any], ports: list[Any], entries: list[Any], speed: int = 100) -> Built:
    """Return the records and the bytes td.build() writes of them (bsp_id 1, speed)."""
    table: bytes = td.build(td.header(1, speed, vls, ports, entries), vls, ports, entries)
    return Built(vls, ports, entries, table)


def tx_vl(vl_id: int, lmax: int, bag_ms: int = 128) -> Any:
    """Return a transmit VL record of the generator on network A with one sub-VL."""
    return td.Vl(vl_id, lmax, td.TX, bag_ms, td.NET_A, 1, 0, 0)


def spacing_target(
    ticks_per_ms: int, t0_ns: int = 0, fixed_ns: int = 0, per_byte_ns: int = 0
) -> dict[str, Any]:
    """Return a generator target of the T form: T(0) t0_ns, T(x) = per_byte_ns x x + fixed_ns."""
    return {
        "ticks_per_ms": ticks_per_ms,
        "t0": [t0_ns] * 3,
        "tk_num": [per_byte_ns] * 3,
        "tk_den": [1] * 3,
        "tn": [fixed_ns] * 3,
        "tm": [0] * 3,
    }


def rx_target(
    t0_ns: int = 0, r0_ns: int = 0, rf_ns: int = 0, ring: int = 64, dma: int = BENCH_DMA_BYTES
) -> dict[str, Any]:
    """Return a generator target at tpm 3000 with T(0) and R(k) = r0_ns + rf_ns x k."""
    return dict(
        spacing_target(3000, t0_ns),
        r0=[r0_ns] * 3,
        rf=[rf_ns] * 3,
        rx_ring_total=ring,
        rx_dma_bytes=dma,
    )


def two_tx(speed: int, lmax_first: int, lmax_second: int, time_us: int) -> Built:
    """Return two TX entries: VL 1 (Lmax lmax_first) at 0, VL 0 (lmax_second) at time_us."""
    records = [tx_vl(1, lmax_second), tx_vl(2, lmax_first)]
    return build(records, [], [td.Entry(0, 1, td.ACT_TX), td.Entry(time_us, 0, td.ACT_TX)], speed)


def wrap_inner(rx_after: bool, time_us: int) -> Built:
    """Return the wrap-pair table of the host test fixture tbl_wrap_inner() of core/.

    100 Mb/s, 130 entries: VL 0 TX Lmax 64, VL 1 TX Lmax 1518, VL 2 RX, RX-only entries at the
    rows 1 to 127. rx_after False: RX only at 0, VL 0 at 5 us (entry 1, the first TX entry), VL 1
    at time_us (entry 129, the last entry); True: VL 0 with RX at 0, VL 1 at time_us (entry 128),
    RX only at 127990 us.
    """
    records = [tx_vl(1, 64), tx_vl(2, 1518), td.Vl(3, 1518, td.RX, 128, td.NET_A, 0, 0, 1)]
    if rx_after:
        events = [(0, 0, td.ACT_TX | td.ACT_RX)]
    else:
        events = [(0, td.NO_VL, td.ACT_RX), (5, 0, td.ACT_TX)]
    events += [(row * ROW_US, td.NO_VL, td.ACT_RX) for row in range(1, ROWS)]
    events.append((time_us, 1, td.ACT_TX))
    if rx_after:
        events.append((PERIOD_US - 10, td.NO_VL, td.ACT_RX))
    return build(records, [], td.timeline(events))


def rx_only(
    dropped_row: int | None = None,
    bag_ms: int = 2,
    lmax: int = 1518,
    max_msg: int = 100,
    mode: int = MODE_QUEUING,
) -> Built:
    """Return RX entries every row (but dropped_row) with a receive VL and its port, 100 Mb/s."""
    records = [td.Vl(20, lmax, td.RX, bag_ms, td.NET_A, 0, 0, 1)]
    depth = 4 if mode != MODE_SAMPLING else 0
    ports = [td.Port(max_msg, depth, 0, 0, 3000, 0, mode, td.RX, 2, 0, td.MULTICAST, 0, "RX_PORT")]
    schedule = [
        td.Entry(row * ROW_US, td.NO_VL, td.ACT_RX) for row in range(ROWS) if row != dropped_row
    ]
    return build(records, ports, schedule)


def room(result: tuple[int, int] | None) -> dict[int, tuple[int, int] | None]:
    """Return the RX results with result for 0x194 and the other two rules passed."""
    return {0x194: result, 0x195: None, 0x196: None}


class GroupNineMirrors(TableCase):
    """The generator's mirrors of the rules of group 9 and of T(x), R(k) and J."""

    def test_board_rules(self) -> None:
        """The mirrors of 0x192, 0x193 and T(x) at the cases of the host tests of core/.

        They give the result of the airborne check and of the restated rules here: TX spacing at
        equality (tpm 3000: T 30000 ns at 30 us passes, 29 us fails as (1, 0), T 30001 ns fails at
        30 us; tpm 19200: T 10000 ns at 10 us passes, 10001 ns fails; 3 us = 57 ticks: T 2968 ns
        passes, 2969 ns fails), x = lmax of the previous TX entry's VL (1000 ns per byte: VL 1 Lmax
        105 at 0, VL 0 at 105 us passes, 104 fails as (1, 0); the wrap pair with Lmax 1518 at
        128000 - 1518 passes, - 1517 fails as (0, 1)), the wrap pair over RX-only entries (100 ns
        per byte: wrap_inner() as (1, 129) and (0, 128)); entry spacing (T(0) 18000 ns at tpm 3000:
        18 us passes, 17 us fails as (1, 0), the wrap as (0, 2)); the generator's T of SABRELITE
        equals the restated SABRE Lite T at x = 0, 64 to 1518 and outside the range.
        """
        self.check_tx_spacing_cases()
        self.check_wrap_pairs()
        self.check_entry_spacing_cases()
        for speed in (10, 100, 1000):
            for frame_bytes in [0, 1, 63, *range(64, 1519), 1519, 2000]:
                self.assertEqual(
                    sabrelite_t(frame_bytes, speed),
                    td.t_ns(frame_bytes, speed, td.SABRELITE),
                    (speed, frame_bytes),
                )
        self.assertEqual(
            (28820, 145140, 92000, 1255200),
            (
                td.t_ns(64, 100, td.SABRELITE),
                td.t_ns(1518, 100, td.SABRELITE),
                td.t_ns(64, 10, td.SABRELITE),
                td.t_ns(1518, 10, td.SABRELITE),
            ),
        )

    def check_tx_spacing_cases(self) -> None:
        """Check TX_SPACING_CASES: the mirror and the restated 0x192, 0x193 passing."""
        for tpm, fixed_ns, per_byte_ns, lmax1, lmax2, time_us, result in TX_SPACING_CASES:
            with self.subTest(tpm=tpm, fix=fixed_ns, per_byte=per_byte_ns, d=time_us):
                built = two_tx(100, lmax1, lmax2, time_us)
                target = spacing_target(tpm, fixed_ns=fixed_ns, per_byte_ns=per_byte_ns)
                self.assertEqual(result, td.tx_spacing(built.vls, built.entries, 100, target))
                self.assertEqual(result, tx_spacing(built.table, 100, target_t(target), tpm))
                self.assertIsNone(td.entry_spacing(built.entries, 100, target))

    def check_wrap_pairs(self) -> None:
        """Check the wrap pair over RX-only entries: wrap_inner() at 100 ns per byte."""
        for rx_after, time_us, result in (
            (False, PERIOD_US + 5 - 152, None),
            (False, PERIOD_US + 5 - 151, (1, 129)),
            (True, PERIOD_US - 152, None),
            (True, PERIOD_US - 151, (0, 128)),
        ):
            with self.subTest(rx_after=rx_after, t=time_us):
                built = wrap_inner(rx_after, time_us)
                target = spacing_target(3000, per_byte_ns=100)
                self.assertEqual(result, td.tx_spacing(built.vls, built.entries, 100, target))
                self.assertEqual(result, tx_spacing(built.table, 100, target_t(target)))

    def check_entry_spacing_cases(self) -> None:
        """Check entry spacing with T(0) 18000 ns at tpm 3000 and the wrap."""
        for second_us, third_us, result in (
            (18, 36, None),
            (17, 36, (1, 0)),
            (18, 35, (2, 1)),
            (18, PERIOD_US - 18, None),
            (18, PERIOD_US - 17, (0, 2)),
        ):
            with self.subTest(s1=second_us, s2=third_us):
                records = [tx_vl(i + 1, 64) for i in range(3)]
                schedule = [
                    td.Entry(time_us, i, td.ACT_TX)
                    for i, time_us in enumerate((0, second_us, third_us))
                ]
                built = build(records, [], schedule, 1000)
                target = spacing_target(3000, t0_ns=18000)
                self.assertEqual(result, td.entry_spacing(built.entries, 1000, target))
                self.assertEqual(result, entry_spacing(built.table, 1000, target_t(target)))
                self.assertIsNone(td.tx_spacing(built.vls, built.entries, 1000, target))

    def both(self, built: Built, target: dict[str, Any]) -> tuple[dict[int, Any], int]:
        """Check the mirror and the restated RX rules and K agree; return the mirror's and K."""
        mirror, k = td.group9(built.vls, built.ports, built.entries, 100, target)
        platform = Platform(
            target_t(target), target_r(target), target["rx_ring_total"], target["rx_dma_bytes"]
        )
        restated, restated_k = rx_rules(built.table, 100, platform)
        self.assertEqual(k, restated_k)
        mirror = {code: mirror[code] for code in (0x194, 0x195, 0x196)}
        self.assertEqual(mirror, restated)
        return mirror, k

    def test_rx_rules(self) -> None:
        """The mirrors of 0x194 to 0x196 and K at the cases of the host tests of core/.

        HLR-CFG-035 to 037, LLR-CFG-033, 037 to 039; equal to the restated rules here (tpm 3000,
        100 Mb/s): RX entries 1000 us apart with a receive VL (BAG 2, Lmax 1518, queuing port
        depth 4, max_msg 100, 1 slot): R(1) 999666 ns passes, 999667 ns fails as (0, 0); R(k) =
        100000 x k gives K = 9; the wrap and count cases of wrap_inner() (T(0) 5000 ns, entry 2 at
        1001 us: R 989666 ns passes, 989667 fails as (128, 0); with the RX entry after the last TX
        entry, T(0) 1000 ns: R 8666 passes, 8667 fails as (129, 0)); without a receive VL R(0)
        against the room of the single TX + RX entry (127999666 passes, 127999667 fails as (0,
        0)); the load (one RX entry dropped, BAG 1: 2 frames, ring 1 fails as (0, 0), ring 2
        passes); the buffers (69 at max_msg 100 and 1471, 74 at 1472, 94 at 8192, Lmax 64: 69 at
        17, 74 at 18, 1774 at 8192, a sampling port 67: 1536 x B passes, 64 bytes less fails as
        (0, 0)).
        """
        built = rx_only()
        self.assertEqual((room(None), 64), self.both(built, rx_target(r0_ns=999666)))
        self.assertEqual(room((0, 0)), self.both(built, rx_target(r0_ns=999667))[0])
        self.assertEqual(9, self.both(built, rx_target(rf_ns=100000))[1])
        self.check_rx_wrap_cases()
        single = build([tx_vl(1, 64)], [], [td.Entry(0, 0, td.ACT_TX | td.ACT_RX)])
        self.assertEqual((room(None), 0), self.both(single, rx_target(r0_ns=127999666)))
        self.assertEqual(room((0, 0)), self.both(single, rx_target(r0_ns=127999667))[0])
        built = rx_only(dropped_row=5, bag_ms=1)
        self.assertEqual(
            {0x194: None, 0x195: (0, 0), 0x196: None}, self.both(built, rx_target(ring=1))[0]
        )
        self.assertEqual(room(None), self.both(built, rx_target(ring=2))[0])
        self.check_rx_buffer_cases()

    def check_rx_wrap_cases(self) -> None:
        """Check the room at the wrap and with the count of entries of wrap_inner()."""
        for rx_after, t0_ns, r_ok, result in (
            (False, 5000, 989666, (128, 0)),
            (True, 1000, 8666, (129, 0)),
        ):
            with self.subTest(rx_after=rx_after):
                records, _, schedule, _ = wrap_inner(rx_after, 127500)
                if not rx_after:
                    schedule[2] = schedule[2]._replace(time_us=1001)
                built = build(records, [], schedule)
                ok_target = rx_target(t0_ns=t0_ns, r0_ns=r_ok)
                self.assertEqual(room(None), self.both(built, ok_target)[0])
                bad_target = rx_target(t0_ns=t0_ns, r0_ns=r_ok + 1)
                self.assertEqual(room(result), self.both(built, bad_target)[0])

    def check_rx_buffer_cases(self) -> None:
        """Check the receive buffers: 1536 x B passes, 64 bytes less fails as (0, 0)."""
        for lmax, max_msg, mode, buffers in (
            (1518, 100, td.QUEUING, 69),
            (1518, 1471, td.QUEUING, 69),
            (1518, 1472, td.QUEUING, 74),
            (1518, 8192, td.QUEUING, 94),
            (64, 17, td.QUEUING, 69),
            (64, 18, td.QUEUING, 74),
            (64, 8192, td.QUEUING, 1774),
            (1518, 100, td.SAMPLING, 67),
        ):
            with self.subTest(lmax=lmax, msg=max_msg, mode=mode):
                built = rx_only(lmax=lmax, max_msg=max_msg, mode=mode)
                self.assertEqual(room(None), self.both(built, rx_target(dma=1536 * buffers))[0])
                self.assertEqual(
                    {0x194: None, 0x195: None, 0x196: (0, 0)},
                    self.both(built, rx_target(dma=1536 * buffers - 64))[0],
                )

    def test_j_ns(self) -> None:
        """The generator's J mirror (HLR-CFG-027, LLR-CFG-032) at the cases of core/'s tests.

        Lmax 64 at 100 Mb/s on A {46720, 40000}, on B, on A and B; receive VLs not counted; two
        VLs at 1000 Mb/s (Lmax 64 and 1518) 52976; 10 Mb/s Lmax 554 499200, 555 500000, 556 and
        1518 capped to 500000; good.bin {46720 + 1538 x 80 = 169760, 40000}.
        """

        def vl(lmax: int, networks: int, direction: int = td.TX) -> Any:
            """Return a VL record of the generator of Lmax lmax on networks."""
            return td.Vl(1, lmax, direction, 128, networks, 1, 0, 0)

        self.assertEqual([46720, 40000], td.j_ns([vl(64, td.NET_A)], 100))
        self.assertEqual([40000, 46720], td.j_ns([vl(64, td.NET_B)], 100))
        self.assertEqual([46720, 46720], td.j_ns([vl(64, td.NET_A | td.NET_B)], 100))
        self.assertEqual([40000, 40000], td.j_ns([vl(1518, td.NET_A, td.RX)], 100))
        self.assertEqual([52976, 40000], td.j_ns([vl(64, td.NET_A), vl(1518, td.NET_A)], 1000))
        for lmax, j_ns in ((554, 499200), (555, 500000), (556, 500000), (1518, 500000)):
            self.assertEqual([j_ns, 40000], td.j_ns([vl(lmax, td.NET_A)], 10))
        records = generator_parts(self.tables["good.bin"].data).vls
        self.assertEqual([169760, 40000], td.j_ns(records, 100))


def bag_table(bag_ms: int, count: int | None = None, shift: tuple[int, int] | None = None) -> Built:
    """Return VL 0 at 0 and the entries of VL 1 of BAG bag_ms, 10 us after each BAG start.

    count: that many entries of VL 1 (default 128 / BAG); shift (k, us): entry k of VL 1 moved.
    """
    records = [tx_vl(1, 64), tx_vl(2, 64, bag_ms)]
    rows = 128 // bag_ms if count is None else count
    entry_times_us = [10 + k * bag_ms * 1000 for k in range(rows)]
    if shift is not None:
        entry_times_us[shift[0]] += shift[1]
    schedule = [td.Entry(0, 0, td.ACT_TX)] + [
        td.Entry(time_us, 1, td.ACT_TX) for time_us in entry_times_us
    ]
    return build(records, [], schedule)


class RecordMirrors(TableCase):
    """The generator's mirrors of the rules of group 8, the duplicates and 0x19A."""

    def test_schedule_rules(self) -> None:
        """The mirrors of the rules of group 8 at the cases of the host tests of core/.

        They give the result of the airborne check and of the restated rules here: entry time
        (127999 passes, 128000 fails at that entry, a time equal to the one before fails at the
        later entry); at least BAG, cyclic (BAG 4 ms: 4000 us passes, 3999 fails at the early
        entry, a late last entry fails at the first entry over the wrap, a single entry of BAG 128
        passes); entry count (3 entries of a VL of BAG 32 fail as (v, 0)).
        """
        for arguments, spaced, counted in (
            ((4,), None, None),
            ((4, None, (2, -1)), (3, 1), None),
            ((4, None, (2, 1)), (4, 1), None),
            ((4, None, (31, 1)), (1, 1), None),
            ((4, None, (0, -1)), (1, 1), None),
            ((128,), None, None),
            ((32, 3), None, (1, 0)),
        ):
            with self.subTest(args=arguments):
                built = bag_table(*arguments)
                self.assertIsNone(td.entry_time(built.entries))
                self.assertIsNone(entry_time(built.table))
                self.assertEqual(spaced, td.vl_spacing(built.vls, built.entries))
                self.assertEqual(spaced, spacing(built.table))
                self.assertEqual(counted, td.vl_entries(built.vls, built.entries))
                self.assertEqual(counted, vl_count_rule(built.table))
        records, _, schedule, _ = bag_table(4)
        for i, time_us, result in (
            (32, PERIOD_US - 1, None),
            (32, PERIOD_US, (32, 0)),
            (5, schedule[4].time_us, (5, 0)),
            (1, 0, (1, 0)),
        ):
            with self.subTest(i=i, t=time_us):
                changed = list(schedule)
                changed[i] = changed[i]._replace(time_us=time_us)
                built = build(records, [], changed)
                self.assertEqual(result, td.entry_time(changed))
                self.assertEqual(result, entry_time(built.table))

    def test_duplicate_rules(self) -> None:
        """The generator's mirrors of the duplicate rules equal the restated ones.

        For every table with records; the lowest i, its lowest j, the name before the address at
        the same i, transmit and receive ports never equal.
        """
        for table in list(self.tables.values()) + td.tx_tables()[0]:
            if table.name in ("zero.bin", "region.bin"):
                continue
            with self.subTest(name=table.name):
                _, records, port_records, _ = td.parse(table.data)
                want = duplicate(table.data)
                vl = td.vl_id_dup(records)
                self.assertEqual(want[1:] if want and want[0] == RULE_DUP_VL_ID else None, vl)
                if vl is None:
                    self.assertEqual({want[0]: want[1:]} if want else {}, td.port_dup(port_records))
        _, port_records, _ = td.good_parts(100)
        tx, rx, tx2 = port_records
        for ports_in_order, want_found in (
            ([tx, rx, tx2], {}),
            ([tx, tx2, tx2, tx], {0x17C: (2, 1)}),
            ([tx, tx2._replace(name="X"), tx], {0x17C: (2, 0)}),
            ([tx, rx, tx._replace(name="X"), rx], {0x17D: (2, 0)}),
            ([rx, tx, rx._replace(name="X"), rx._replace(name="Y")], {0x17E: (2, 0)}),
            ([tx, tx2, tx2._replace(name=tx.name)], {0x17C: (2, 0)}),
            ([tx, rx._replace(vl_index=0, dst_udp=tx.dst_udp)], {}),
        ):
            self.assertEqual(want_found, td.port_dup(ports_in_order))

    def test_tx_storage_rule(self) -> None:
        """The generator's mirror of rule 0x19A at the cases of the host tests of core/.

        Equal needs pass, one above each fails as (0, 0) or (0, 1), the messages first; the needs
        equal to the restated ones for every table of the generator.
        """
        for table in list(self.tables.values()) + td.tx_tables()[0]:
            if table.name in ("zero.bin", "region.bin", "no_vl.bin", "bad_vl_lmax.bin"):
                continue  # no VL or port records to count
            records = generator_parts(table.data).vls
            port_records = generator_ports(table.data)
            with self.subTest(name=table.name):
                messages, bodies = tx_elements(table.data)
                self.assertEqual((messages, bodies), td.tx_elements(records, port_records))
                for capacity, result in (
                    ((messages, bodies), None),
                    ((messages - 1, bodies), (0, 0)),
                    ((messages, bodies - 1), (0, 1)),
                    ((messages - 1, bodies - 1), (0, 0)),
                ):
                    self.assertEqual(
                        result,
                        td.tx_storage(
                            records,
                            port_records,
                            {"msg_cap": capacity[0], "body_cap": capacity[1]},
                        ),
                    )


if __name__ == "__main__":
    unittest.main()
