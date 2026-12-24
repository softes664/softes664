# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Byte format of the configuration tables: format version 5 of the HLR-CFG requirements.

Part of the test table generator es_table_testdata.py (test data, host only, Python 3 standard
library): the field offsets and codes of the format, the records of a table (Vl, Port, Entry), a
written table (Table), the generator's own errors (MaximaError, require()) and the writer and reader
header(), build(), parse(), seal(). Big-endian fields at fixed offsets, CRC-32 of zlib over byte 16
to the end; no row index, each schedule entry holds its time from the period start in us. Own
minimal writer of hand-made test data: no code shared with the host tests of core/.
"""

from __future__ import annotations

import struct
import zlib
from collections.abc import Sequence
from typing import Final, NamedTuple

MAGIC: Final = 0x45534354  # "ESCT"
VERSION: Final = 5
OLD_VERSION: Final = 4  # format with tx_mode in port byte 14 (bad_version.bin)
HEADER_BYTES: Final = 64
VL_BYTES: Final = 16
PORT_BYTES: Final = 56
NAME_BYTES: Final = 32
NAME_FIRST: Final = 0x21  # characters of a port name: 0x21 to 0x7E (HLR-CFG-043)
NAME_CHARS: Final = 94
ENTRY_BYTES: Final = 8
CRC_START: Final = 16
CRC_MASK: Final = 0xFFFFFFFF  # zlib.crc32() as an unsigned 32-bit value
NO_VL: Final = 0xFFFF
# detail of a rule that names two elements: (index1 << DETAIL_SHIFT) | index2 (board_idle()).
DETAIL_SHIFT: Final = 16
RX_SLOTS_MAX: Final = 4  # largest rx_slots of a receive VL (rule 0x16B)
# Placement of the test tables: 128 steps (rows) of 1 ms, a choice of the generator, not a value of
# the format; one row in us.
ROWS: Final = 128
ROW: Final = 1000
PERIOD_US: Final = ROWS * ROW  # schedule period in us
TIME_MAX_US: Final = PERIOD_US - 1  # largest entry time in us (HLR-CFG-008)

# Header field offsets (HLR-CFG-004); magic, version, header size and total size are packed
# together from H_MAGIC, vl_off and port_off from H_VL_OFF.
H_MAGIC: Final = 0
H_VERSION: Final = 4
H_CRC: Final = 12
H_CONFIG_ID: Final = 16
H_BSP_ID: Final = 20
H_LATE_REACTION: Final = 24
H_LATE_M: Final = 25
H_ACCIDENT_LIMIT: Final = 26
H_RESERVED27: Final = 27
H_RESERVED28: Final = 28
H_RESERVED32: Final = 32
H_SPEED: Final = 36
H_MAC_CONST: Final = 40
H_USER_ID: Final = 44
H_IP_TTL: Final = 46
H_IP_TOS: Final = 47
H_VL_COUNT: Final = 48
H_PORT_COUNT: Final = 50
H_SCHED_COUNT: Final = 52
H_VL_OFF: Final = 56
# VL record: lmax, networks, rx_slots (HLR-CFG-005, 031).
V_LMAX: Final = 2
V_NETWORKS: Final = 8
V_RX_SLOTS: Final = 11
P_RESERVED14: Final = 14  # port record: reserved byte, 0
P_NAME: Final = 24  # port record: name, NAME_BYTES bytes (HLR-CFG-043)
# Record layouts (HLR-CFG-003, 005, 006, 009): the struct formats of the writer and the reader.
HEAD_FORMAT: Final = ">IHHI"
OFFSETS_FORMAT: Final = ">II"
VL_FORMAT: Final = ">HH2xBBBBBB"
PORT_FORMAT: Final = ">HHHHHHBBxBBBB"
ENTRY_FORMAT: Final = ">IHB"

# Codes of the format (HLR-CFG-005, 006, 009).
TX: Final = 1
RX: Final = 2
NET_A: Final = 1
NET_B: Final = 2
SAMPLING: Final = 1
QUEUING: Final = 2
SAP: Final = 3
MULTICAST: Final = 1
UNICAST: Final = 2
ACT_TX: Final = 1
ACT_RX: Final = 2
# Header values of the tables (HLR-CFG-029, 030, 038).
LATE_CONTINUE: Final = 1  # late_reaction of the tables (HLR-CFG-029)
LATE_M: Final = 3  # late_m of the tables
ACCIDENT_LIMIT: Final = 3  # accident_limit of the tables
BSP_ID: Final = 0x00000001  # bsp_id of the tables: the SABRE Lite BSP ID (LLR-BOARD-107)
OTHER_BSP_ID: Final = 0x00000002  # bsp_id of good_bsp_id.bin: another BSP (warning only)
MAC_CONST: Final = 0x03000000
USER_ID: Final = 0x0102
IP_TTL: Final = 1
IP_TOS: Final = 0

OLD_T_APP_MS: Final = 1000  # t_app_ms of a version 3 table (bad_reserved.bin)
OLD_RX_POLL: Final = 1000  # rx_poll of a version 3 table, us (bad_reserved32.bin)
OLD_TX_MODE: Final = 1  # tx_mode periodic of a version 4 table (bad_port_reserved.bin)
BAD_RESERVED_PORT: Final = 2  # its port record: the second transmit sampling port of good.bin
ZERO_BYTES: Final = 4096
REGION_BYTES: Final = (
    0x00100000  # configuration region (mmu.h MMU_CFG_SIZE; the Makefile passes it)
)

# One header field: offset, struct format, value.
HeaderField = tuple[int, str, int]


class Vl(NamedTuple):
    """A VL record (HLR-CFG-005, 031): the fields in record order."""

    vl_id: int
    lmax: int
    dir: int
    bag_ms: int
    networks: int
    sub_vl_count: int
    src_partition: int
    rx_slots: int


class Port(NamedTuple):
    """A port record (HLR-CFG-006, 043): the fields in record order, the name last."""

    max_msg: int
    queue_depth: int
    vl_index: int
    src_udp: int
    dst_udp: int
    dst_user_id: int
    mode: int
    dir: int
    partition: int
    sub_vl: int
    dst_kind: int
    dst_partition: int
    name: str


class Entry(NamedTuple):
    """A schedule entry (HLR-CFG-009): its time from the period start in us, VL index, actions."""

    time_us: int
    vl_index: int
    actions: int


class Table(NamedTuple):
    """A written table: file name, bytes and its manifest line (expect class, code, detail)."""

    name: str
    data: bytes
    expect: str
    code: int | None
    detail: int | None


class MaximaError(ValueError):
    """Capacities the test tables cannot be built for."""


def require(ok: bool, what: str) -> None:
    """Raise ValueError when a rule a fixed test table is built to pass fails.

    A generator error; not an assert, so it also holds under python -O.
    """
    if not ok:
        raise ValueError(f"test table generator: {what}")


def header(
    config_id: int, speed: int, vls: Sequence[Vl], ports: Sequence[object], entries: Sequence[Entry]
) -> list[HeaderField]:
    """Return the header fields (HLR-CFG-004, 029, 030, 038) as (offset, struct format, value).

    The reserved fields are 0; the counts are those of vls, ports and entries.
    """
    return [
        (H_CONFIG_ID, ">I", config_id),
        (H_BSP_ID, ">I", BSP_ID),
        (H_LATE_REACTION, ">B", LATE_CONTINUE),
        (H_LATE_M, ">B", LATE_M),
        (H_ACCIDENT_LIMIT, ">B", ACCIDENT_LIMIT),
        (H_RESERVED27, ">B", 0),
        (H_RESERVED28, ">I", 0),
        (H_RESERVED32, ">I", 0),
        (H_SPEED, ">I", speed),
        (H_MAC_CONST, ">I", MAC_CONST),
        (H_USER_ID, ">H", USER_ID),
        (H_IP_TTL, ">B", IP_TTL),
        (H_IP_TOS, ">B", IP_TOS),
        (H_VL_COUNT, ">H", len(vls)),
        (H_PORT_COUNT, ">H", len(ports)),
        (H_SCHED_COUNT, ">I", len(entries)),
    ]


def pack_ports(table: bytearray, port_off: int, ports: Sequence[Port]) -> None:
    """Write the port records of ports into table from port_off on, each with its name."""
    for i, port in enumerate(ports):
        record = port_off + PORT_BYTES * i
        struct.pack_into(PORT_FORMAT, table, record, *port[:-1])
        name = port.name.encode("ascii")
        table[record + P_NAME : record + P_NAME + len(name)] = name


def build(
    fields: Sequence[HeaderField],
    vls: Sequence[Vl],
    ports: Sequence[Port],
    entries: Sequence[Entry],
) -> bytes:
    """Return the table bytes: header, VL records, port records, schedule entries, CRC.

    The layout of HLR-CFG-003: the records follow the header in this order, without a gap.
    """
    vl_off = HEADER_BYTES
    port_off = vl_off + VL_BYTES * len(vls)
    entry_off = port_off + PORT_BYTES * len(ports)
    total = entry_off + ENTRY_BYTES * len(entries)
    table = bytearray(total)
    struct.pack_into(HEAD_FORMAT, table, H_MAGIC, MAGIC, VERSION, HEADER_BYTES, total)
    for off, fmt, value in fields:
        struct.pack_into(fmt, table, off, value)
    struct.pack_into(OFFSETS_FORMAT, table, H_VL_OFF, vl_off, port_off)
    for i, vl in enumerate(vls):
        struct.pack_into(VL_FORMAT, table, vl_off + VL_BYTES * i, *vl)
    pack_ports(table, port_off, ports)
    for i, entry in enumerate(entries):
        struct.pack_into(ENTRY_FORMAT, table, entry_off + ENTRY_BYTES * i, *entry)
    seal(table)
    return bytes(table)


def parse(table: bytes | bytearray) -> tuple[int, list[Vl], list[Port], list[Entry]]:
    """Return (speed, vls, ports, entries) of a table build() wrote: the inverse of build().

    Read from the header counts and offsets (the driver's model input for the values the ES
    derives, derived()).
    """
    (speed,) = struct.unpack_from(">I", table, H_SPEED)
    n_vl, n_port, n_sched = struct.unpack_from(">HHI", table, H_VL_COUNT)
    vl_off, port_off = struct.unpack_from(OFFSETS_FORMAT, table, H_VL_OFF)
    entry_off = port_off + PORT_BYTES * n_port
    vls = [Vl(*struct.unpack_from(VL_FORMAT, table, vl_off + VL_BYTES * i)) for i in range(n_vl)]
    ports = []
    for i in range(n_port):
        record = port_off + PORT_BYTES * i
        raw = bytes(table[record + P_NAME : record + P_NAME + NAME_BYTES])
        name = raw.split(b"\0", 1)[0].decode("ascii")
        ports.append(Port._make((*struct.unpack_from(PORT_FORMAT, table, record), name)))
    entries = [
        Entry(*struct.unpack_from(ENTRY_FORMAT, table, entry_off + ENTRY_BYTES * i))
        for i in range(n_sched)
    ]
    return speed, vls, ports, entries


def seal(table: bytearray) -> None:
    """Write the CRC-32 of table from CRC_START to its end into the crc32 field (HLR-CFG-004)."""
    struct.pack_into(">I", table, H_CRC, zlib.crc32(bytes(table[CRC_START:])) & CRC_MASK)
