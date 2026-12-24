# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Checks the values of es_table_example.py and builds the example table from them.

Part of the test table generator es_table_testdata.py (option --example). example_table() refuses
with ExampleError what the table check of the board would refuse: first a single value out of its
range, named by its place in es_table_example.py, then the rules that compare several values
(size of the table, duplicates, schedule, storage and frame memory), named by the number the board
would report.
"""

from __future__ import annotations

from collections.abc import Sequence
from typing import Final, NamedTuple, NoReturn

from es_table_format import ACT_RX, ACT_TX, MULTICAST, NAME_BYTES, NAME_CHARS, NAME_FIRST, NET_A
from es_table_format import NO_VL, PERIOD_US, QUEUING, REGION_BYTES, ROW, SAMPLING, TX, Entry
from es_table_format import Port, Vl, build, header
from es_table_good import rule_results
from es_table_max import BAGS
from es_table_rules import CHECK_ORDER, RULE_TOTAL_SIZE, START_TX_MEMORY
from es_table_target import FRAME_MAX, FRAME_MIN, MSG_MAX, SABRELITE, TX_POOL_BYTES, UDP_OVERHEAD
from es_table_target import BoardTarget, tx_need_bytes

EXAMPLE_NAME: Final = "tx_example_table.bin"
SPEEDS_MBPS: Final = (10, 100)
TIMES_MS: Final = BAGS  # every BAG is also a divisor of the period, so a length of the cycle
U16_MAX: Final = 0xFFFF
U32_MAX: Final = 0xFFFFFFFF
SUB_VL_MAX: Final = 4
PARTITION_MAX: Final = 31
CYCLE_FIELDS: Final = 3  # time, position in VLS, action
# Smallest and largest value of the fields of a transmit virtual link but its BAG. The board has
# network A only.
VL_RANGES: Final = {
    "vl_id": (0, U16_MAX),
    "lmax": (FRAME_MIN, FRAME_MAX),
    "dir": (TX, TX),
    "networks": (NET_A, NET_A),
    "sub_vl_count": (1, SUB_VL_MAX),
    "src_partition": (0, PARTITION_MAX),
    "rx_slots": (0, 0),
}


class Example(NamedTuple):
    """The values of es_table_example.py, each under the name it has there."""

    config_id: int
    speed: int
    vls: Sequence[Vl]
    ports: Sequence[Port]
    cycle_ms: int
    cycle: Sequence[tuple[int, int, int]]


class ExampleError(ValueError):
    """The values of es_table_example.py give a table the board would refuse."""


def refuse(cause: str) -> NoReturn:
    """Raise ExampleError with cause."""
    raise ExampleError(f"{EXAMPLE_NAME} not written: {cause}")


def in_range(value: object, low: int, high: int) -> bool:
    """Return True for a whole number from low to high."""
    return isinstance(value, int) and low <= value <= high


def check_number(what: str, value: object, low: int, high: int) -> None:
    """Refuse a value that is not a whole number from low to high."""
    if not in_range(value, low, high):
        allowed = f"{low} to {high}" if low != high else f"only {low}"
        refuse(f"{what} is {value!r}, allowed: {allowed}")


def check_choice(what: str, value: object, choices: tuple[int, ...]) -> None:
    """Refuse a value that is none of choices."""
    if not isinstance(value, int) or value not in choices:
        refuse(f"{what} is {value!r}, allowed: {', '.join(map(str, choices))}")


def check_record(where: str, value: object, kind: type, allowed: str) -> None:
    """Refuse an element of a list that is not of kind, as after a comma left out."""
    if not isinstance(value, kind):
        refuse(f"{where} is {value!r}, allowed: {allowed}")


def check_vl(where: str, vl: Vl) -> None:
    """Refuse a virtual link with a field out of its range."""
    check_record(where, vl, Vl, "a virtual link, tx_vl(...)")
    for field, (low, high) in VL_RANGES.items():
        check_number(f"{where} {field}", getattr(vl, field), low, high)
    check_choice(f"{where} bag_ms", vl.bag_ms, TIMES_MS)


def check_port(where: str, port: Port, vls: Sequence[Vl]) -> None:
    """Refuse a port with a field out of its range; vls: the checked virtual links."""
    check_record(where, port, Port, "a port, tx_port(...)")
    name: object = port.name
    if (
        not isinstance(name, str)
        or not 0 < len(name) < NAME_BYTES
        or any(not NAME_FIRST <= ord(char) < NAME_FIRST + NAME_CHARS for char in name)
    ):
        refuse(
            f"{where} name is {name!r}, allowed: 1 to {NAME_BYTES - 1} ASCII characters, no blank"
        )
    check_number(f"{where} vl_index", port.vl_index, 0, len(vls) - 1)
    vl = vls[port.vl_index]
    sampling = port.mode == SAMPLING
    ranges = {
        "mode": (SAMPLING, QUEUING),
        "max_msg": (1, vl.lmax - UDP_OVERHEAD if sampling else MSG_MAX),
        "queue_depth": (0, 0) if sampling else (1, U16_MAX),
        "src_udp": (1, U16_MAX),
        "dst_udp": (1, U16_MAX),
        "dst_user_id": (0, 0),
        "dir": (TX, TX),
        "partition": (vl.src_partition, vl.src_partition),
        "sub_vl": (0, vl.sub_vl_count - 1),
        "dst_kind": (MULTICAST, MULTICAST),
        "dst_partition": (0, 0),
    }
    for field, (low, high) in ranges.items():
        check_number(f"{where} {field}", getattr(port, field), low, high)


def check_cycle(example: Example) -> None:
    """Refuse a length of the cycle, a time or an action that has no meaning."""
    check_choice("CYCLE_MS", example.cycle_ms, TIMES_MS)
    for i, row in enumerate(example.cycle):
        fields = "(time, position in VLS, action)"
        check_record(f"CYCLE[{i}]", row, tuple, fields)
        if len(row) != CYCLE_FIELDS:
            refuse(f"CYCLE[{i}] is {row!r}, allowed: {fields}")
        time_us, vl_index, action = row
        check_number(f"CYCLE[{i}] time", time_us, 0, example.cycle_ms * ROW - 1)
        if in_range(vl_index, NO_VL, NO_VL):
            check_number(f"CYCLE[{i}] action", action, ACT_RX, ACT_RX)
            continue
        check_number(f"CYCLE[{i}] position in VLS", vl_index, 0, len(example.vls) - 1)
        check_choice(f"CYCLE[{i}] action", action, (ACT_TX, ACT_TX | ACT_RX))


def check_values(example: Example, target: BoardTarget) -> None:
    """Refuse the first single value out of its range, and more records than the board holds."""
    check_choice("SPEED", example.speed, SPEEDS_MBPS)
    check_number("CONFIG_ID", example.config_id, 0, U32_MAX)
    check_number("the number of VLS", len(example.vls), 1, target["vl_cap"])
    check_number("the number of PORTS", len(example.ports), 1, target["port_cap"])
    for i, vl in enumerate(example.vls):
        check_vl(f"VLS[{i}]", vl)
    for i, port in enumerate(example.ports):
        check_port(f"PORTS[{i}]", port, example.vls)
    check_cycle(example)
    cycles = PERIOD_US // (example.cycle_ms * ROW)
    check_number(
        "the number of entries in CYCLE", len(example.cycle), 1, target["entry_cap"] // cycles
    )


def example_table(
    example: Example, target: BoardTarget = SABRELITE, region_bytes: int = REGION_BYTES
) -> bytes:
    """Return the bytes of the table of example; ExampleError names the first thing wrong with it.

    The schedule is the cycle repeated over the whole period, in the order written there.
    region_bytes: the configuration region of the board, which holds the table.
    """
    check_values(example, target)
    vls, ports = example.vls, example.ports
    entries = [
        Entry(start_us + time_us, vl_index, actions)
        for start_us in range(0, PERIOD_US, example.cycle_ms * ROW)
        for time_us, vl_index, actions in example.cycle
    ]
    head = header(example.config_id, example.speed, vls, ports, entries)
    table = build(head, vls, ports, entries)
    results = rule_results(vls, ports, entries, example.speed, target)
    if len(table) > region_bytes:
        results[RULE_TOTAL_SIZE] = (0, 0)
    if tx_need_bytes(vls, ports) > TX_POOL_BYTES:
        results[START_TX_MEMORY] = (0, 0)
    for code in (RULE_TOTAL_SIZE, *CHECK_ORDER, START_TX_MEMORY):
        broken = results.get(code)
        if broken is not None:
            refuse(
                f"breaks rule 0x{code:03x} of the table check at {broken[0]}, {broken[1]} "
                "(ES_CFG_RULE_* in core/include/es_config.h)"
            )
    return table
