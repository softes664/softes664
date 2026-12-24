# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""The maximal tables: valid at the storage capacities for the pure check with MAX_TARGET.

Part of the test table generator es_table_testdata.py (test data, host only): entries
MAX_STEP 5 us apart from the start of each ms (a row of the placement), at most 199 entries per ms,
link speed 1000 Mb/s, networks A and B; VL IDs, port names and port addresses in the order with the
most comparisons of the sort of the duplicate rules (worst_order()). The check time of the largest
tables (HLR-CFG-022) is measured with them and region.bin. The file catalogue is in the comments
above each function.
"""

from __future__ import annotations

from collections.abc import Sequence
from typing import Final

from es_table_format import ACT_RX, ACT_TX, NAME_BYTES, NAME_CHARS, NAME_FIRST, NET_A, NET_B
from es_table_format import NO_VL, QUEUING, ROW, ROWS, RX, SAMPLING, SAP, TX, UNICAST, MULTICAST
from es_table_format import RX_SLOTS_MAX, Entry, MaximaError, Port, Vl, build, header, require
from es_table_good import elements_fit, rule_results
from es_table_rules import CHECK_ORDER
from es_table_target import FRAG_OVERHEAD, FRAGMENT_UNIT, FRAME_MAX, FRAME_MIN, MAX_TARGET, MSG_MAX
from es_table_target import UDP_HEADER_BYTES, UDP_OVERHEAD, BoardTarget

MAX_STEP: Final = 5  # entry distance of the maximal tables in us
MAX_ROW_ENTRIES: Final = ROW // MAX_STEP - 1
BAGS: Final = (1, 2, 4, 8, 16, 32, 64, 128)  # BAG values in ms (HLR-CFG-005)
MAX_SPEED: Final = 1000  # link speed of the maximal tables, Mb/s
NAME_DIGITS: Final = (2, 1, 0)  # powers of NAME_CHARS of the last three characters of a name
PORT_GROUP: Final = 32  # dst_user_id and dst_partition of the k-th port: k / 32, k % 32
SUB_VLS: Final = 4  # sub_vl_count of the transmit VLs, sub_vl of the k-th port k % 4
RX_VL_SHARE: Final = 64  # one receive VL per 64 VLs in max_rx.bin
MIN_VLS: Final = 2  # the maximal tables need at least 2 VLs (max_ports.bin has 2)
MAX_TX_MSG: Final = 17  # max_msg of the transmit sampling ports of max_tx.bin and max_ports.bin
MAX_SRC_UDP: Final = 1000  # src_udp of the transmit ports of the maximal tables
MAX_DST_UDP: Final = 2000  # their dst_udp
MAX_TX_CONFIG_ID: Final = 0x20261124  # config_id of max_tx.bin and max_ports.bin
MAX_RX_CONFIG_ID: Final = 0x20261125  # config_id of max_rx.bin
MAX_RX_PORTS_CONFIG_ID: Final = 0x20261126  # config_id of max_rx_ports.bin


def row_counts(n_sched: int) -> list[int]:
    """Return the entries per row: n_sched spread over the 128 rows of 1 ms, the first one more."""
    if n_sched < ROWS or n_sched > ROWS * MAX_ROW_ENTRIES:
        raise MaximaError(
            f"max-sched {n_sched}: the maximal tables need {ROWS} to "
            f"{ROWS * MAX_ROW_ENTRIES} entries (1 to {MAX_ROW_ENTRIES} per row of "
            f"{MAX_STEP} us steps)"
        )
    return [n_sched // ROWS + (1 if row < n_sched % ROWS else 0) for row in range(ROWS)]


def tx_rows(n_vl: int, n_sched: int, n_tx: int) -> tuple[list[int], int]:
    """Return row_counts() and the BAG in ms of the n_tx transmit VLs of a maximal table.

    After the checks of the capacities: the smallest BAG with which every row has room for its
    share of them, 1 / BAG of the VLs.
    """
    if n_vl < MIN_VLS:
        raise MaximaError(f"max-vl {n_vl}: the maximal tables need at least 2 VLs")
    counts = row_counts(n_sched)
    bag = next((bag_ms for bag_ms in BAGS if -(-n_tx // bag_ms) <= n_sched // ROWS), None)
    if bag is None:
        raise MaximaError(
            f"max-vl {n_vl} with max-sched {n_sched}: every transmit VL needs an "
            f"entry in the {ROWS} rows ({n_sched // ROWS} per row)"
        )
    return counts, bag


def max_entries(counts: Sequence[int], n_tx: int, bag: int) -> list[Entry]:
    """Return entries MAX_STEP us apart from the start of each row, each with the RX action.

    Entry k of row r at r x 1000 + k x MAX_STEP us: first the TX entries of the VLs v below n_tx
    with v % bag = r % bag (so VL v has its entries exactly bag ms apart), then entries with the
    RX action only.
    """
    entries = []
    for row, count in enumerate(counts):
        for k in range(count):
            time_us, vl_index = row * ROW + k * MAX_STEP, row % bag + k * bag
            if vl_index < n_tx:
                entries.append(Entry(time_us, vl_index, ACT_TX | ACT_RX))
            else:
                entries.append(Entry(time_us, NO_VL, ACT_RX))
    return entries


def require_max(
    name: str,
    vls: Sequence[Vl],
    ports: Sequence[Port],
    entries: Sequence[Entry],
    target: BoardTarget,
) -> None:
    """Require the rules of CHECK_ORDER a maximal table is built to pass (at 1000 Mb/s)."""
    results = rule_results(vls, ports, entries, MAX_SPEED, target)
    for code in CHECK_ORDER:
        require(results[code] is None, f"{name} rule 0x{code:03x}")


def port_name(place: int) -> str:
    """Return the port name with the place place in the order of the names.

    31 characters, the same but for the last three, the digits of place in base 94 (characters 0x21
    to 0x7E). Up to 94 x 94 = 8836 names differ in the last two characters only, and a name
    differs from the one before it in the last character alone unless that starts again, every 94
    names: the longest comparisons of so many names.
    """
    digits = "".join(
        chr(NAME_FIRST + place // NAME_CHARS**power % NAME_CHARS) for power in NAME_DIGITS
    )
    return "PORT_".ljust(NAME_BYTES - 1 - len(digits), "N") + digits


def split_block(block: Sequence[int], width: int) -> list[int]:
    """Return the keys of block in the order of its two runs of width keys (worst_order()).

    From the largest key down, in turn to the right and the left run, each filled from its end;
    when a run is full, the rest goes to the other one.
    """
    left: list[int] = []
    right: list[int] = []  # from the largest key down
    for k, key in enumerate(reversed(block)):
        if len(left) == width or (k % 2 == 0 and len(right) < len(block) - width):
            right.append(key)
        else:
            left.append(key)
    return left[::-1] + right[::-1]


def worst_order(count: int) -> list[int]:
    """Return keys 0 to count - 1 at each record index, in the order with the most comparisons.

    The sort of the duplicate rules (es_config_sort.c sort_records(): a merge sort of the records in
    index order, run widths 1, 2, 4 ..) merges two runs of m records with m - 1 comparisons, the
    most there are, when the two largest keys are in different runs. So the passes are run
    backwards from the sorted keys, block by block (split_block()). A run without a partner stays
    as it is.
    """
    keys = list(range(count))
    widths = [1 << power for power in range(count.bit_length()) if 1 << power < count]
    for width in reversed(widths):
        for low in range(0, count - width, 2 * width):
            keys[low : low + 2 * width] = split_block(keys[low : low + 2 * width], width)
    return keys


# max_tx.bin: a valid table at the capacities (default 4096 VLs, 4096 ports, 16384 entries) for the
# pure check with the relaxed bench values of MAX_TARGET (T = R = 0 ns): every VL a transmit VL on
# A and B, all of the smallest BAG with which their entries fit (default 32 ms: 128 entries in every
# ms, every entry a TX entry), each entry with the RX action too (the RX room rule needs an RX
# entry), entries left over with the RX action only; every port a transmit sampling port, one on
# each of VL 1 and up (rule 0x198), the others on VL 0. The most work for the sorts of the
# duplicate rules: VL IDs, port names and port addresses each in worst_order() (45057 comparisons
# for 4096 records), names of 31 characters that differ only at the end (port_name()). Two
# addresses with one port on each VL differ in the first field compared, the VL index.
# max_ports.bin: max_tx.bin with 2 VLs: all ports but one on VL 0, equal in the address fields but
# the last two compared, dst_user_id and dst_partition: the longest comparison of addresses, in
# worst order.
def maximal_tx(
    n_vl: int,
    n_port: int,
    n_sched: int,
    target: BoardTarget = MAX_TARGET,
    file: str = "max_tx.bin",
) -> bytes:
    """Return a table valid at the capacities with target, with n_vl transmit VLs.

    VLs of Lmax 64 on networks A and B at 1000 Mb/s (wire time 672 ns, below MAX_STEP) of the BAG
    of tx_rows(), n_sched entries of max_entries(); n_port transmit sampling ports, unicast, equal
    in every compared field but dst_user_id (k / 32), dst_partition (k % 32) and vl_index, k the
    place of the port in the order of the addresses: the last n_vl - 1 one on each of VL 1 to
    n_vl - 1 (MaximaError for fewer ports than VLs), the others on VL 0.
    """
    if n_port < n_vl:
        raise MaximaError(
            f"max-port {n_port} with max-vl {n_vl}: {file} needs a transmit port "
            f"on each of its {n_vl} transmit VLs"
        )
    counts, bag = tx_rows(n_vl, n_sched, n_vl)
    vls = [Vl(k + 1, FRAME_MIN, TX, bag, NET_A | NET_B, SUB_VLS, 1, 0) for k in worst_order(n_vl)]
    ports = [
        Port(
            MAX_TX_MSG,
            0,
            max(0, k - (n_port - n_vl)),
            MAX_SRC_UDP,
            MAX_DST_UDP,
            k // PORT_GROUP,
            SAMPLING,
            TX,
            1,
            k % SUB_VLS,
            UNICAST,
            k % PORT_GROUP,
            port_name(k),
        )
        for k in worst_order(n_port)
    ]
    entries = max_entries(counts, n_vl, bag)
    elements_fit(file, vls, ports, target)
    require_max(file, vls, ports, entries, target)
    return build(header(MAX_TX_CONFIG_ID, MAX_SPEED, vls, ports, entries), vls, ports, entries)


def max_rx_msg(n_ports: int, body_cap: int) -> int:
    """Return the largest max_msg of the transmit queuing ports of max_rx.bin.

    n_ports ports of depth 1 on VLs of Lmax 1518 and networks A and B need at most body_cap body
    elements (2 messages of f frames + 2 a port).
    """
    frame_count = (body_cap // n_ports - 2) // 2
    if frame_count < 1:
        raise MaximaError(
            f"max-body {body_cap}: too few for the {n_ports} transmit queuing ports of max_rx.bin"
        )
    fragment = (FRAME_MAX - FRAG_OVERHEAD) // FRAGMENT_UNIT * FRAGMENT_UNIT
    if frame_count == 1:
        return FRAME_MAX - UDP_OVERHEAD
    return min(MSG_MAX, frame_count * fragment - UDP_HEADER_BYTES)


def max_rx_ports(n_port: int, n_tx_ports: int, n_tx: int, n_rx: int, msg: int) -> list[Port]:
    """Return the ports of max_rx.bin: transmit and receive ports in turn while both are left.

    n_tx_ports transmit queuing ports of max_msg msg in turn on the n_tx transmit VLs, the others
    receive queuing and SAP ports in turn on the n_rx receive VLs after them; names in worst order.
    """
    names = worst_order(n_port)
    ports = []
    tx_count = rx_count = 0  # transmit and receive ports so far
    for i in range(n_port):
        if tx_count < n_tx_ports and (tx_count == rx_count or rx_count == n_port - n_tx_ports):
            udp = (MAX_SRC_UDP, MAX_DST_UDP)
            tx_port = (msg, 1, tx_count % n_tx, *udp, i // PORT_GROUP, QUEUING, TX, 1)
            tail = (i % SUB_VLS, UNICAST, i % PORT_GROUP, port_name(names[i]))
            ports.append(Port(*tx_port, *tail))
            tx_count += 1
        else:
            mode = (QUEUING, SAP)[rx_count % 2]
            rx_port = (MSG_MAX, 1, n_tx + rx_count % n_rx, 0, 1 + i, 0, mode, RX, i % PORT_GROUP)
            ports.append(Port(*rx_port, 0, MULTICAST, 0, port_name(names[i])))
            rx_count += 1
    return ports


# max_rx.bin: as max_tx.bin with receive VLs (one per 64 VLs, at least 1 and at most 64, the RX
# ring of MAX_TARGET: one frame of each in the at most 1 ms between RX entries), transmit queuing
# ports of depth 1 (one on every transmit VL at least, rule 0x198; no transmit SAP port, temporary
# rule 0x199) and receive queuing and SAP ports of max_msg 8192 in turn; the transmit messages are
# the largest whose frames fit the body elements (default one frame, 1471 bytes; rule 0x19A). VL
# IDs and names in worst order, the addresses not.
def maximal_rx(n_vl: int, n_port: int, n_sched: int, target: BoardTarget = MAX_TARGET) -> bytes:
    """Return max_rx.bin: maximal_tx() with receive VLs (BAG 1 ms, Lmax 1518, network A).

    After the transmit VLs (Lmax 1518), 4 reassembly slots each: one per 64 VLs, at least 1 and at
    most rx_ring_total of target (each brings one frame in the at most 1 ms between two RX
    entries, K = rx_ring_total). Half of the ports, but at least one per transmit VL
    (MaximaError for fewer ports), transmit queuing ports of max_msg max_rx_msg().
    """
    n_rx = max(1, min(target["rx_ring_total"], n_vl // RX_VL_SHARE))
    n_tx = n_vl - n_rx
    counts, bag = tx_rows(n_vl, n_sched, n_tx)
    if n_port < n_tx:
        raise MaximaError(
            f"max-port {n_port} with max-vl {n_vl}: max_rx.bin needs a transmit "
            f"port on each of its {n_tx} transmit VLs"
        )
    n_tx_ports = max(n_tx, n_port - n_port // 2)
    msg = max_rx_msg(n_tx_ports, target["body_cap"])
    ids = worst_order(n_vl)
    vls = [Vl(k + 1, FRAME_MAX, TX, bag, NET_A | NET_B, SUB_VLS, 1, 0) for k in ids[:n_tx]]
    vls += [Vl(k + 1, FRAME_MAX, RX, 1, NET_A, 0, 0, RX_SLOTS_MAX) for k in ids[n_tx:]]
    entries = max_entries(counts, n_tx, bag)
    ports = max_rx_ports(n_port, n_tx_ports, n_tx, n_rx, msg)
    elements_fit("max_rx.bin", vls, ports, target)
    require_max("max_rx.bin", vls, ports, entries, target)
    return build(header(MAX_RX_CONFIG_ID, MAX_SPEED, vls, ports, entries), vls, ports, entries)


# max_rx_ports.bin: as max_tx.bin with one receive VL and no transmit VL, so entries with the RX
# action only: every port a receive queuing or SAP port (in turn, depth 1, max_msg 8192) on that
# VL, equal in the address fields but dst_udp (1 to the number of ports): the receive address rule
# 0x17E in worst order, and a message of more than one frame on every port for the receive buffer
# rule.
def maximal_rx_ports(n_port: int, n_sched: int, target: BoardTarget = MAX_TARGET) -> bytes:
    """Return max_rx_ports.bin: one receive VL (as in maximal_rx()) and n_port receive ports.

    n_sched entries with the RX action only; queuing and SAP ports in turn on that VL (depth 1,
    max_msg 8192, multicast). The names and the dst_udp (1 to n_port) are in worst_order().
    """
    vls = [Vl(1, FRAME_MAX, RX, 1, NET_A, 0, 0, RX_SLOTS_MAX)]
    ports = [
        Port(
            MSG_MAX,
            1,
            0,
            0,
            1 + k,
            0,
            (QUEUING, SAP)[i % 2],
            RX,
            i % PORT_GROUP,
            0,
            MULTICAST,
            0,
            port_name(k),
        )
        for i, k in enumerate(worst_order(n_port))
    ]
    entries = max_entries(row_counts(n_sched), 0, 1)
    require_max("max_rx_ports.bin", vls, ports, entries, target)
    fields = header(MAX_RX_PORTS_CONFIG_ID, MAX_SPEED, vls, ports, entries)
    return build(fields, vls, ports, entries)
