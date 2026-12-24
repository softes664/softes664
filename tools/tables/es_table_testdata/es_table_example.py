# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""The configuration table of the image apps/tx_example, written by es_table_testdata.py --example.

Change a value below and write the table again: VLS (the virtual links), PORTS (the transmit ports
the application writes to) and CYCLE (the schedule: which virtual link may send when). The table is
checked here with the timing of the SABRE Lite board. When something is wrong with it, it is not
written: the message names the value and what is allowed, or the number of the rule of the table
check it breaks, the same number the board would report. The board checks the table again,
completely, before it sends anything.
"""

from __future__ import annotations

from typing import Final

from es_table_example_build import Example
from es_table_format import ACT_RX, ACT_TX, MULTICAST, NET_A, NO_VL, QUEUING, SAMPLING, TX, Port, Vl

CONFIG_ID: Final = 0x00000001  # a number of your own for the table; no rule reads it
SPEED: Final = 100  # link speed in Mb/s, 10 or 100; the link partner must use the same


def tx_vl(vl_id: int, lmax: int, bag_ms: int) -> Vl:
    """Return a virtual link that sends on network A, from partition 1.

    vl_id: its number, 0 to 65535, part of the destination address. lmax: its largest frame in
    bytes, 64 to 1518 with the FCS. bag_ms: its smallest time between two frames, 1, 2, 4 .. 128 ms.
    """
    return Vl(
        vl_id=vl_id,
        lmax=lmax,
        dir=TX,
        bag_ms=bag_ms,
        networks=NET_A,
        sub_vl_count=1,
        src_partition=1,
        rx_slots=0,
    )


def tx_port(name: str, vl_index: int, udp_port: int, max_msg: int, queue_depth: int = 0) -> Port:
    """Return a transmit port of VL vl_index that sends to the multicast address of the VL.

    udp_port: source and destination UDP port; max_msg: the longest message in bytes. queue_depth
    0: a sampling port, which holds only the newest message; else a queuing port for that many
    messages, each split into IP fragments when it does not fit one frame.
    """
    return Port(
        max_msg=max_msg,
        queue_depth=queue_depth,
        vl_index=vl_index,
        src_udp=udp_port,
        dst_udp=udp_port,
        dst_user_id=0,
        mode=QUEUING if queue_depth else SAMPLING,
        dir=TX,
        partition=1,
        sub_vl=0,
        dst_kind=MULTICAST,
        dst_partition=0,
        name=name,
    )


# Positions in VLS, used by PORTS and CYCLE.
FAST: Final = 0
SLOW: Final = 1
LONG: Final = 2

VLS: Final = (
    tx_vl(vl_id=101, lmax=128, bag_ms=2),
    tx_vl(vl_id=102, lmax=256, bag_ms=4),
    tx_vl(vl_id=103, lmax=800, bag_ms=8),
)

# The application finds its ports by these names. The 1200 bytes of LONG need two frames of its VL.
PORTS: Final = (
    tx_port("FAST", FAST, udp_port=2001, max_msg=64),
    tx_port("SLOW", SLOW, udp_port=2002, max_msg=64),
    tx_port("LONG", LONG, udp_port=2003, max_msg=1200, queue_depth=4),
)

# The schedule: the entries of one cycle in the order of their times, repeated until the period of
# 128 ms is full. Each entry: time in us from the start of the cycle, position in VLS, action. An
# entry gives its VL the right to send one frame, exactly every bag_ms. RECEIVE is the moment for
# the work beside sending: it needs no VL and must come often, since the watchdog and the console
# are served there.
RECEIVE: Final = (NO_VL, ACT_RX)
CYCLE_MS: Final = 8  # a divisor of 128, at least the largest bag_ms
CYCLE: Final = (
    (300, FAST, ACT_TX),
    (600, *RECEIVE),
    (1000, SLOW, ACT_TX),
    (1600, *RECEIVE),
    (2300, FAST, ACT_TX),
    (2600, *RECEIVE),
    (3000, LONG, ACT_TX),
    (3600, *RECEIVE),
    (4300, FAST, ACT_TX),
    (4600, *RECEIVE),
    (5000, SLOW, ACT_TX),
    (5600, *RECEIVE),
    (6300, FAST, ACT_TX),
    (6600, *RECEIVE),
    (7600, *RECEIVE),
)

EXAMPLE: Final = Example(CONFIG_ID, SPEED, VLS, PORTS, CYCLE_MS, CYCLE)
