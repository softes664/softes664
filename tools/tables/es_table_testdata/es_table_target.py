# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Board values of the test tables: the SABRE Lite target, the relaxed bench target, T(x), R(k).

Part of the test table generator es_table_testdata.py (test data, host only): the storage capacities
and the TX pool of the SABRE Lite (copies of board_config.h, compared with the board sources by
test_es_table_cross_target.py and the generator's tests), the target dictionaries SABRELITE and
MAX_TARGET in the form of es_cfg_target_t, the board timing functions t_ns() and r_ns() in the form
of the board functions, up(), gap_us(), frames() and the model of the SABRE Lite TX layout
tx_need_bytes().
"""

from __future__ import annotations

from collections.abc import Sequence
from types import MappingProxyType
from typing import Final, TypedDict

from es_table_format import SAMPLING, TX, Port, Vl

# VL, port and schedule entry capacities of the SABRE Lite: copies of CORE_VL_CAP, CORE_PORT_CAP
# and CORE_ENTRY_CAP of board_config.h (LLR-BOARD-126), which the Makefile passes; compared with
# it by test_es_table_cross_target.py.
VL_CAP: Final = 4096
PORT_CAP: Final = 4096
ENTRY_CAP: Final = 16384
MSG_MAX: Final = 8192  # largest max_msg of a queuing or SAP port (HLR-CFG-006)
# Wire time of one byte at the speed field, ns (b).
NS_PER_BYTE: Final = MappingProxyType({10: 800, 100: 80, 1000: 8})
RX_BUF_BYTES: Final = 1536  # one receive buffer of the ES core (HLR-CFG-037)
UDP_OVERHEAD: Final = 47  # m up to lmax - 47: a message of one frame (HLR-TX-018)
FRAG_OVERHEAD: Final = 39  # fragment size F of frames(): lmax - 39 rounded down to 8
FRAGMENT_UNIT: Final = 8  # fragment sizes are multiples of 8 bytes (HLR-TX-018)
UDP_HEADER_BYTES: Final = 8  # the UDP header in the first fragment (HLR-TX-018)
# Link speed index of the board timing functions.
SPEED_INDEX: Final = MappingProxyType({10: 0, 100: 1, 1000: 2})
WIRE_EXTRA_BYTES: Final = 20  # preamble, SFD, inter-frame gap: on the wire with every frame
NS_NONE: Final = 0xFFFFFFFF  # BOARD_NS_NONE: no value of a board timing function
FRAME_MIN: Final = 64  # x range of T(x)
FRAME_MAX: Final = 1518
J_BASE_NS: Final = 40000  # J of a network without a transmit VL (HLR-CFG-027)
J_CAP_NS: Final = 500000  # largest J
NS_PER_MS: Final = 1000000
US_PER_MS: Final = 1000

# SABRE Lite TX pool and its layout (copies of board_config.h TX_POOL_BYTES and of the binding
# netif_1port_enet_tx_start.c, LLR-NETIF-116; compared with the sources by the generator's tests):
# per transmit VL one 16-byte header slot and one 16-byte SN slot per network (network A only),
# then its bodies of lmax - 19 bytes, each rounded up to 16.
TX_POOL_BYTES: Final = 0x000C0000
TX_SLOT: Final = 16
TX_BODY_OVER: Final = 19
# Message elements and body elements of the SABRE Lite (LLR-BOARD-126): the body pieces of the
# smallest size (Lmax 64: 45 bytes, rounded up 48) that fit its TX pool, 786432 / 48 = 16384. The
# one place of the host tools for these two capacities; compared with CORE_MSG_CAP and CORE_BODY_CAP
# of board_config.h, as board_storage.c gives them, by test_es_table_cross_target.py.
TX_ELEMENTS: Final = TX_POOL_BYTES // (-(-(FRAME_MIN - TX_BODY_OVER) // TX_SLOT) * TX_SLOT)


class ElementCaps(TypedDict):
    """Message and body elements of a board for the transmit ports (rule 0x19A)."""

    msg_cap: int
    body_cap: int


class Capacities(ElementCaps):
    """The storage capacities of a board (LLR-BOARD-126)."""

    vl_cap: int
    port_cap: int
    entry_cap: int


class BoardTarget(TypedDict):
    """A target of the check in the form of es_cfg_target_t, the keys in the order of the C type.

    T and R per link speed index s (0, 1, 2 = 10, 100, 1000 Mb/s) in the form of the board
    functions, see t_ns() and r_ns(); speeds and networks as NETIF_SPEED_* and network bits.
    """

    ticks_per_ms: int
    speeds: int
    networks: int
    t0: list[int]
    tk_num: list[int]
    tk_den: list[int]
    tn: list[int]
    tm: list[int]
    r0: list[int]
    rf: list[int]
    rx_ring_total: int
    rx_dma_bytes: int
    vl_cap: int
    port_cap: int
    entry_cap: int
    msg_cap: int
    body_cap: int


# SABRE Lite: ticks per ms of board_time_hz() (3 MHz), the ES set of link speeds as NETIF_SPEED_*
# bits (netif_supported_speeds(): 10 and 100 Mb/s), the configured networks (netif_configured():
# network A only, bit 0) and T(x) of board_tx_time_ns() (LLR-BOARD-112: T0_10 18667, T0_100 19000 ns
# (provisional); slope 800 ns per byte at 10 Mb/s and 80 at 100 Mb/s, n 28400 and 11700 ns, M_10
# 12400 and M_100 12000 ns; no value at 1000 Mb/s); the provisional R(k) of board_rx_time_ns()
# (LLR-BOARD-114: R_0 3334 ns and console drain R_C 22900 ns, R_F 2667 ns per frame at 10 and 100
# Mb/s, no value at 1000 Mb/s), the sum of its RX ring sizes (ring A 64 frames, LLR-BOARD-107) and
# its RX DMA area (1 MB, LLR-BSP-222), the capacities of its storage (LLR-BOARD-126); copies of the
# board values, compared with the board sources by test_es_table_cross_target.py; the good tables
# are placed with them and checked against them (here, and with es_config_check() by the host
# cross-check es_table_cross.py, which passes these lists to its program).
# Exception (module state): a plain dict, never written: its callers compare it with dicts and copy
# it by dict().
SABRELITE: Final[BoardTarget] = {
    "ticks_per_ms": 3000,
    "speeds": 3,
    "networks": 1,
    "t0": [18667, 19000, NS_NONE],
    "tk_num": [800, 80, 0],
    "tk_den": [1, 1, 0],
    "tn": [28400, 11700, 0],
    "tm": [12400, 12000, 0],
    "r0": [26234, 26234, NS_NONE],
    "rf": [2667, 2667, 0],
    "rx_ring_total": 64,
    "rx_dma_bytes": 0x00100000,
    "vl_cap": VL_CAP,
    "port_cap": PORT_CAP,
    "entry_cap": ENTRY_CAP,
    "msg_cap": TX_ELEMENTS,
    "body_cap": TX_ELEMENTS,
}

# Relaxed bench target of the pure check on the maximal tables (the values with which a bench image
# measures the check time on the board): a table at the storage maxima cannot be placed with the
# SABRE Lite values. ticks_per_ms of the SABRE Lite; link speeds 10, 100 and 1000 Mb/s (the maximal
# tables run at 1000 Mb/s, not in the SABRE Lite ES set); networks A and B configured; T(x) = 0 ns
# and R(k) = 0 ns at every speed index (every rule of rule group 9 passes, K = 64), the RX ring
# sizes of the SABRE Lite (64 frames) and the largest RX DMA area (0xFFFFFFC0 bytes). The
# capacities: those of the SABRE Lite, whose storage the bench check uses.
# Exception (module state): a plain dict, never written, as SABRELITE.
MAX_TARGET: Final[BoardTarget] = {
    "ticks_per_ms": SABRELITE["ticks_per_ms"],
    "speeds": 7,
    "networks": 3,
    "t0": [0, 0, 0],
    "tk_num": [0, 0, 0],
    "tk_den": [1, 1, 1],
    "tn": [0, 0, 0],
    "tm": [0, 0, 0],
    "r0": [0, 0, 0],
    "rf": [0, 0, 0],
    "rx_ring_total": 64,
    "rx_dma_bytes": 0xFFFFFFC0,
    "vl_cap": VL_CAP,
    "port_cap": PORT_CAP,
    "entry_cap": ENTRY_CAP,
    "msg_cap": TX_ELEMENTS,
    "body_cap": TX_ELEMENTS,
}


def with_caps(target: BoardTarget, caps: Capacities) -> BoardTarget:
    """Return a copy of target with the capacities caps (the key order of target)."""
    return {**target, **caps}


def t_ns(frame_bytes: int, speed: int, target: BoardTarget) -> int:
    """Return T(x) in ns of target at link speed speed (Mb/s), at most NS_NONE (LLR-BOARD-041).

    T(0) = t0[s]; T(x) = ceil(tk_num[s] x x / tk_den[s]) + tn[s] + tm[s] for x = frame_bytes from
    FRAME_MIN to FRAME_MAX; NS_NONE for any other x and for tk_den 0 (no values at that speed).
    """
    index = SPEED_INDEX[speed]
    if frame_bytes == 0:
        time_ns = target["t0"][index]
    elif FRAME_MIN <= frame_bytes <= FRAME_MAX and target["tk_den"][index]:
        slope_ns = -(-target["tk_num"][index] * frame_bytes // target["tk_den"][index])
        time_ns = slope_ns + target["tn"][index] + target["tm"][index]
    else:
        time_ns = NS_NONE
    return min(time_ns, NS_NONE)


def r_ns(frame_count: int, speed: int, target: BoardTarget) -> int:
    """Return R(k) in ns of target at link speed speed (Mb/s), at most NS_NONE (LLR-BOARD-043).

    R(k) = r0[s] + rf[s] x k for k = frame_count from 0 to rx_ring_total, NS_NONE above it.
    """
    index = SPEED_INDEX[speed]
    if frame_count > target["rx_ring_total"]:
        return NS_NONE
    return min(target["r0"][index] + target["rf"][index] * frame_count, NS_NONE)


def up(time_ns: int, tpm: int) -> int:
    """Return time_ns in ticks of tpm ticks per ms, rounded up (up(t) of LLR-CFG)."""
    return -(-time_ns * tpm // NS_PER_MS)


def gap_us(time_ns: int, target: BoardTarget) -> int:
    """Return the smallest whole us whose ticks reach up(time_ns) (tpm a multiple of 1000: exact).

    The distance the good tables keep for a spacing of T = time_ns.
    """
    tpm = target["ticks_per_ms"]
    return -(-up(time_ns, tpm) * US_PER_MS // tpm)


def frames(msg_bytes: int, lmax: int) -> int:
    """Return the frames of a message of msg_bytes on a VL of Lmax lmax (HLR-TX-018)."""
    if msg_bytes <= lmax - UDP_OVERHEAD:
        return 1
    fragment = (lmax - FRAG_OVERHEAD) // FRAGMENT_UNIT * FRAGMENT_UNIT
    return -(-(msg_bytes + UDP_HEADER_BYTES) // fragment)


def network_count(networks: int) -> int:
    """Return the number of networks set in the network bits networks."""
    return bin(networks).count("1")


def vl_bodies(vl_index: int, vl: Vl, ports: Sequence[Port]) -> int:
    """Return the body pieces the transmit ports of VL vl_index need (LLR-TX-030).

    A transmit sampling port nets + 2 bodies, a transmit queuing port (queue_depth + 1) x
    frames(max_msg) + nets.
    """
    nets = network_count(vl.networks)
    bodies = 0
    for port in ports:
        if port.dir != TX or port.vl_index != vl_index:
            continue
        if port.mode == SAMPLING:
            bodies += nets + 2
        else:
            bodies += (port.queue_depth + 1) * frames(port.max_msg, vl.lmax) + nets
    return bodies


def tx_need_bytes(vls: Sequence[Vl], ports: Sequence[Port]) -> int:
    """Return the bytes of the SABRE Lite TX layout of a table (model of the binding, above).

    Per transmit VL its header and SN slots per network and its body pieces (vl_bodies()).
    """
    total = 0
    for vl_index, vl in enumerate(vls):
        if vl.dir != TX:
            continue
        body = -(-(vl.lmax - TX_BODY_OVER) // TX_SLOT) * TX_SLOT
        total += 2 * TX_SLOT * network_count(vl.networks) + vl_bodies(vl_index, vl, ports) * body
    return total
