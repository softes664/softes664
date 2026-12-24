# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Restated table format of the tests of es_table_testdata.py: offsets and readers.

Shared part of the tests test_es_table_testdata*.py (no test in it): the field offsets, record
sizes and codes of the configuration table of format version 5 (HLR-CFG-003 to HLR-CFG-009,
HLR-CFG-031, HLR-CFG-043), restated here independently of the generator, and readers of written
table bytes into records (big-endian, CRC-32 of zlib from byte 16). The rules restated on these
records are in test_es_table_testdata_restated.py.
"""

from __future__ import annotations

import struct
import zlib
from typing import Final, NamedTuple

# Header (HLR-CFG-003, HLR-CFG-004): sizes and field offsets.
HEADER_BYTES: Final = 64
MAGIC: Final = 0x45534354  # "ESCT"
FORMAT_VERSION: Final = 5
H_MAGIC: Final = 0
H_VERSION: Final = 4
H_HEADER_SIZE: Final = 6  # Exception (unit suffix): offset of the field header_size, not a size
H_TOTAL_SIZE: Final = 8  # Exception (unit suffix): offset of the field total_size, not a size
H_CRC: Final = 12
CRC_START: Final = 16  # the CRC covers the bytes from here to the end
CRC_MASK: Final = 0xFFFFFFFF  # zlib.crc32() as an unsigned 32-bit value
H_BSP_ID: Final = 20
H_LATE_REACTION: Final = 24
H_LATE_M: Final = 25
H_ACCIDENT_LIMIT: Final = 26
H_RESERVED27: Final = 27
H_RESERVED28: Final = 28
H_RESERVED32: Final = 32
H_SPEED: Final = 36
H_VL_COUNT: Final = 48  # config_id .. ip_tos end here: the header before the counts
H_PORT_COUNT: Final = 50
H_SCHED_COUNT: Final = 52
H_VL_OFF: Final = 56
H_PORT_OFF: Final = 60
HEAD_FORMAT: Final = ">IHHI"  # magic, format_version, header_size, total_size
# VL record (HLR-CFG-005, HLR-CFG-031): size, offsets, reserved bytes and reader format.
VL_BYTES: Final = 16
V_LMAX: Final = 2
V_BAG: Final = 7
V_NETWORKS: Final = 8
V_RX_SLOTS: Final = 11
VL_RESERVED: Final = (4, 5, 12, 13, 14, 15)
VL_FORMAT: Final = ">HH2xBBBBBB"
# Port record (HLR-CFG-006, HLR-CFG-018, HLR-CFG-043): size, offsets, reserved bytes, format.
PORT_BYTES: Final = 56
P_RESERVED14: Final = 14
PORT_RESERVED: Final = (14, 19, 20, 21, 22, 23)
P_NAME: Final = 24
NAME_BYTES: Final = 32
NAME_MAX_CHARS: Final = 31  # a name ends with at least one 0 byte
NAME_FIRST: Final = 0x21  # characters of a name: 0x21 to 0x7E (HLR-CFG-043)
NAME_LAST: Final = 0x7E
PORT_FORMAT: Final = ">HHHHHHBBBBBBB"
# Schedule entry (HLR-CFG-008): size and reader format (time, vl_index, actions, reserved).
ENTRY_BYTES: Final = 8
ENTRY_FORMAT: Final = ">IHBB"
# Codes of the format (HLR-CFG-005, HLR-CFG-006, HLR-CFG-008).
DIR_TX: Final = 1
DIR_RX: Final = 2
NET_A: Final = 1
NET_B: Final = 2
MODE_SAMPLING: Final = 1
MODE_QUEUING: Final = 2
MODE_SAP: Final = 3
ACT_TX: Final = 1
ACT_RX: Final = 2
NO_VL: Final = 0xFFFF  # vl_index of an entry without a TX action
RX_SLOTS_MAX: Final = 4  # rx_slots of a receive VL: 1 to 4 (HLR-CFG-031)
# Schedule period (HLR-CFG-008): 128 ms; the test tables are placed in 1 ms steps (rows; the
# format has no row index).
PERIOD_MS: Final = 128
ROWS: Final = 128
ROW_US: Final = 1000
US_PER_MS: Final = 1000
PERIOD_US: Final = 128000


class Layout(NamedTuple):
    """Counts and section offsets of a table (HLR-CFG-003, HLR-CFG-004)."""

    vl_count: int
    port_count: int
    sched_count: int
    vl_off: int
    port_off: int
    entry_off: int


class VlRecord(NamedTuple):
    """A VL record (HLR-CFG-005, HLR-CFG-031): the fields in record order, no reserved byte."""

    vl_id: int
    lmax: int
    direction: int
    bag_ms: int
    networks: int
    sub_vl_count: int
    src_partition: int
    rx_slots: int


class PortRecord(NamedTuple):
    """A port record (HLR-CFG-006): the fields before the name, byte 14 (reserved) included."""

    max_msg: int
    queue_depth: int
    vl_index: int
    src_udp: int
    dst_udp: int
    dst_user_id: int
    mode: int
    direction: int
    reserved14: int
    partition: int
    sub_vl: int
    dst_kind: int
    dst_partition: int


class EntryRecord(NamedTuple):
    """A schedule entry (HLR-CFG-008): time from the period start in us, VL, actions, reserved."""

    time_us: int
    vl_index: int
    actions: int
    reserved: int


def u16(table: bytes, offset: int) -> int:
    """Return the big-endian 16-bit field of table at offset."""
    value: int = struct.unpack_from(">H", table, offset)[0]
    return value


def u32(table: bytes, offset: int) -> int:
    """Return the big-endian 32-bit field of table at offset."""
    value: int = struct.unpack_from(">I", table, offset)[0]
    return value


def table_crc(table: bytes) -> int:
    """Return the CRC-32 of table computed by zlib from byte CRC_START to the end."""
    return zlib.crc32(table[CRC_START:]) & CRC_MASK


def layout(table: bytes) -> Layout:
    """Return the counts and section offsets: the entries follow the port records (no row index)."""
    port_off = u32(table, H_PORT_OFF)
    port_count = u16(table, H_PORT_COUNT)
    return Layout(
        u16(table, H_VL_COUNT),
        port_count,
        u32(table, H_SCHED_COUNT),
        u32(table, H_VL_OFF),
        port_off,
        port_off + PORT_BYTES * port_count,
    )


def diff_offsets(first: bytes, second: bytes) -> list[int]:
    """Return the offsets where first and second differ, the bytes beyond the shorter included."""
    return [
        offset
        for offset in range(max(len(first), len(second)))
        if offset >= len(first) or offset >= len(second) or first[offset] != second[offset]
    ]


def entries(table: bytes) -> list[EntryRecord]:
    """Return the schedule entries of table."""
    sections = layout(table)
    return [
        EntryRecord._make(
            struct.unpack_from(ENTRY_FORMAT, table, sections.entry_off + ENTRY_BYTES * i)
        )
        for i in range(sections.sched_count)
    ]


def times(table: bytes) -> list[int]:
    """Return the time of each entry in us from the period start."""
    return [entry.time_us for entry in entries(table)]


def vls(table: bytes) -> list[VlRecord]:
    """Return the VL records of table (reserved bytes in vl_reserved())."""
    return [
        VlRecord._make(struct.unpack_from(VL_FORMAT, table, HEADER_BYTES + VL_BYTES * i))
        for i in range(u16(table, H_VL_COUNT))
    ]


def vl_reserved(table: bytes) -> list[int]:
    """Return the reserved bytes 4, 5 and 12 to 15 of every VL record, in record order."""
    return [
        table[HEADER_BYTES + VL_BYTES * i + offset]
        for i in range(u16(table, H_VL_COUNT))
        for offset in VL_RESERVED
    ]


def ports(table: bytes) -> list[PortRecord]:
    """Return the port records of table without their names (in port_names())."""
    port_off = u32(table, H_PORT_OFF)
    return [
        PortRecord._make(struct.unpack_from(PORT_FORMAT, table, port_off + PORT_BYTES * i))
        for i in range(u16(table, H_PORT_COUNT))
    ]


def port_names(table: bytes) -> list[bytes]:
    """Return the NAME_BYTES name bytes of every port record (HLR-CFG-043)."""
    port_off = u32(table, H_PORT_OFF)
    return [
        table[port_off + PORT_BYTES * i + P_NAME : port_off + PORT_BYTES * (i + 1)]
        for i in range(u16(table, H_PORT_COUNT))
    ]


def port_addresses(table: bytes) -> list[tuple[int, ...]]:
    """Return the fields the duplicate rules 0x17D and 0x17E compare (HLR-CFG-034) of each port.

    vl_index, dst_udp, for a transmit port also src_udp, dst_kind, dst_user_id and dst_partition.
    """
    return [
        (port.vl_index, port.dst_udp)
        + (
            (port.src_udp, port.dst_kind, port.dst_user_id, port.dst_partition)
            if port.direction == DIR_TX
            else ()
        )
        for port in ports(table)
    ]


def port_reserved(table: bytes) -> list[int]:
    """Return the reserved bytes 14 and 19 to 23 of every port record (HLR-CFG-018)."""
    port_off = u32(table, H_PORT_OFF)
    return [
        table[port_off + PORT_BYTES * i + offset]
        for i in range(u16(table, H_PORT_COUNT))
        for offset in PORT_RESERVED
    ]
