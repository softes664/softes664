# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the targets of es_table_cross.py against the sources, run by `make test-tools`.

The targets are the dictionaries of es_table_testdata.py. These tests check that they
are those objects, the SABRE Lite dictionary against the board sources (netif.h, the network
binding, timer.h, the T(x) and R(k) constants and the platform values of the board binding, the
capacities of board_storage.c) and the max dictionary against the bench values of
apps/es_config_check (BENCH_*; a private file: skipped in the public copy). Run by unittest
discover in this folder (on the import path).
"""

from __future__ import annotations

import ast
import operator
import os
import re
import unittest
from collections.abc import Callable, Mapping
from pathlib import Path
from types import MappingProxyType
from typing import Final

import es_table_cross as cross

td: Final = cross.td
ROOT: Final = str(Path(__file__).resolve().parents[3])
# Private tree or public copy (as the Makefile's PRIVATE_TREE): docs/plans/ is never public, so a
# test that reads a private file is skipped only where docs/plans/ is missing.
PRIVATE_TREE: Final = os.path.isdir(os.path.join(ROOT, "docs", "plans"))
BSP: Final = "bsp/imx6q-sabrelite"
# BOARD_NS_NONE of board.h: no time value.
NS_NONE: Final = 0xFFFFFFFF
CAPACITY_KEYS: Final = ("vl_cap", "port_cap", "entry_cap", "msg_cap", "body_cap")
# The integer operators a capacity macro of the C sources may use; "/" is C integer division.
OPERATORS: Final[Mapping[type[ast.operator], Callable[[int, int], int]]] = MappingProxyType(
    {
        ast.Add: operator.add,
        ast.Sub: operator.sub,
        ast.Mult: operator.mul,
        ast.FloorDiv: operator.floordiv,
    }
)

# The BENCH_* defines of apps/es_config_check/main.c, as written there.
BENCH_DEFINES: Final = MappingProxyType(
    {
        "BENCH_SPEEDS": "(NETIF_SPEED_10 | NETIF_SPEED_100 | NETIF_SPEED_1000)",
        "BENCH_NETWORKS": "((1u << NETIF_A) | (1u << NETIF_B))",
        "BENCH_WDOG_MS": "500u",
        "BENCH_TIME_NS": "0u",
        "BENCH_RX_RING_TOTAL": "64u",
        "BENCH_RX_DMA_BYTES": "0xFFFFFFC0u",
    }
)


def read(relative: str) -> str:
    """Return the text of the source file relative to the repository root."""
    with open(os.path.join(ROOT, relative), encoding="utf-8") as source:
        return source.read()


def arithmetic(node: ast.expr) -> int:
    """Return the value of an integer expression of + - * //, signs and parentheses.

    Raises ValueError for any other expression.
    """
    if isinstance(node, ast.Constant) and type(node.value) is int:
        return node.value
    if isinstance(node, ast.UnaryOp) and isinstance(node.op, ast.USub):
        return -arithmetic(node.operand)
    if isinstance(node, ast.UnaryOp) and isinstance(node.op, ast.UAdd):
        return arithmetic(node.operand)
    if isinstance(node, ast.BinOp) and type(node.op) in OPERATORS:
        return OPERATORS[type(node.op)](arithmetic(node.left), arithmetic(node.right))
    raise ValueError(ast.dump(node))


def macro_value(expression: str, macros: Mapping[str, str]) -> int:
    """Return the value of a C macro expression with the macros it names, evaluated recursively."""
    expression = re.sub(r"/\*.*?\*/", " ", expression.replace("\\\n", " "), flags=re.DOTALL)
    expression = re.sub(r"\b(0x[0-9A-Fa-f]+|[0-9]+)u\b", r"\1", expression)
    expression = re.sub(
        r"\b[A-Z]\w*", lambda match: str(macro_value(macros[match.group(0)], macros)), expression
    )
    if not re.fullmatch(r"[0-9a-fA-Fx+\-*/() ]+", expression):
        raise ValueError(expression)
    # Blanks around the expression stripped, as eval() of a string does.
    return arithmetic(ast.parse(expression.replace("/", "//").strip(), mode="eval").body)


def storage_caps() -> dict[str, int]:
    """Return the capacities of the SABRE Lite storage as the common board_storage.c gives them.

    The macros of the capacity members of its descriptor are evaluated with the values of
    board_config.h of the board and netif.h.
    """
    macros: dict[str, str] = {}
    storage = read("bsp/common/board/board_storage.c")
    for text in (read(f"{BSP}/include/board_config.h"), read("core/include/netif.h"), storage):
        macros.update(re.findall(r"^#define (\w+)[ \t]+((?:.*\\\n)*.*)$", text, re.MULTILINE))
    caps = dict(re.findall(r"\.(\w+_cap)\s*= (\w+),", storage))
    return {key: macro_value(caps[key], macros) for key in CAPACITY_KEYS}


def define(text: str, name: str) -> str:
    """Return the value text of the #define of name in text; raises ValueError when missing."""
    match = re.search(rf"^#define {name}\s+(.+?)\s*(?:/\*.*)?$", text, re.MULTILINE)
    if match is None:
        raise ValueError(name)
    return match.group(1)


def number(expression: str) -> int:
    """Return the number of a define value such as (0x10u) or ((netif_id_t)0u).

    Raises ValueError for another form.
    """
    match = re.fullmatch(r"\(*(?:\(netif_id_t\))?(0x[0-9a-fA-F]+|[0-9]+)u\)*", expression)
    if match is None:
        raise ValueError(expression)
    return int(match.group(1), 0)


def board_constants(board: str, config: str) -> dict[str, int]:
    """Return the T(x), R(k), speed index, length and platform constants of the board binding."""
    names = [
        "SABRELITE_TX_T0_10_NS",
        "SABRELITE_TX_T0_100_NS",
        "SABRELITE_TX_K_10_NS",
        "SABRELITE_TX_K_100_NS",
        "SABRELITE_TX_N_10_NS",
        "SABRELITE_TX_N_100_NS",
        "SABRELITE_TX_M_10_NS",
        "SABRELITE_TX_M_100_NS",
        "SPEED_IDX_10",
        "SPEED_IDX_100",
        "TX_LEN_MIN",
        "TX_LEN_MAX",
        "SABRELITE_RX_R0_NS",
        "SABRELITE_CONSOLE_NS",
        "SABRELITE_RX_RF_NS",
        "SABRELITE_RING_A",
        "SABRELITE_RING_B",
        "RX_DMA_BYTES",
    ]
    return {
        name: number(define(config if name.startswith(("SABRELITE_", "RX_DMA")) else board, name))
        for name in names
    }


def sabrelite_expected(constants: Mapping[str, int]) -> dict[str, object]:
    """Return the SABRE Lite dictionary the board constants give (forms per speed index)."""
    values = constants
    rx_idle_ns = values["SABRELITE_RX_R0_NS"] + values["SABRELITE_CONSOLE_NS"]
    return {
        "ticks_per_ms": td.SABRELITE["ticks_per_ms"],
        "speeds": td.SABRELITE["speeds"],
        "networks": td.SABRELITE["networks"],
        "t0": [values["SABRELITE_TX_T0_10_NS"], values["SABRELITE_TX_T0_100_NS"], NS_NONE],
        "tk_num": [values["SABRELITE_TX_K_10_NS"], values["SABRELITE_TX_K_100_NS"], 0],
        "tk_den": [1, 1, 0],
        "tn": [values["SABRELITE_TX_N_10_NS"], values["SABRELITE_TX_N_100_NS"], 0],
        "tm": [values["SABRELITE_TX_M_10_NS"], values["SABRELITE_TX_M_100_NS"], 0],
        "r0": [rx_idle_ns, rx_idle_ns, NS_NONE],
        "rf": [values["SABRELITE_RX_RF_NS"], values["SABRELITE_RX_RF_NS"], 0],
        "rx_ring_total": values["SABRELITE_RING_A"] + values["SABRELITE_RING_B"],
        "rx_dma_bytes": values["RX_DMA_BYTES"],
        **storage_caps(),
    }


class TargetTest(unittest.TestCase):
    """The target dictionaries and the storage capacities against the sources."""

    def test_storage_caps(self) -> None:
        """The capacities of the sources; the defaults of the generator are the same.

        Messages and bodies: 786432 bytes of pool in pieces of 48 bytes.
        """
        caps = {
            "vl_cap": 4096,
            "port_cap": 4096,
            "entry_cap": 16384,
            "msg_cap": 16384,
            "body_cap": 16384,
        }
        self.assertEqual(caps, storage_caps())
        self.assertEqual(
            caps,
            {
                "vl_cap": td.VL_CAP,
                "port_cap": td.PORT_CAP,
                "entry_cap": td.ENTRY_CAP,
                "msg_cap": td.TX_ELEMENTS,
                "body_cap": td.TX_ELEMENTS,
            },
        )

    def test_targets_are_the_generator_dicts(self) -> None:
        """The targets are the generator's dictionaries themselves."""
        self.assertIs(td.SABRELITE, cross.TARGETS["sabrelite"])
        self.assertIs(td.MAX_TARGET, cross.TARGETS["max"])
        # SABRE Lite: ES set 10/100 (NETIF_SPEED_* bits), network A only (netif_configured()).
        self.assertEqual(3, td.SABRELITE["speeds"])
        self.assertEqual(1, td.SABRELITE["networks"])

    def test_sabrelite_dict_equals_the_board_sources(self) -> None:
        """The SABRE Lite target is a copy of board values (LLR-BOARD-107, 112, 114, 117, 126).

        netif_supported_speeds() and netif_configured() of the network binding of
        configs/sabrelite-1port.mk (NETIF_SPEED_* and NETIF_A of netif.h), board_time_hz() / 1000
        (timer.h TIMER_HZ), T(x) of board_tx_time_ns() per speed index (t0 SABRELITE_TX_T0_*,
        slope SABRELITE_TX_K_* / 1, n SABRELITE_TX_N_*, m SABRELITE_TX_M_*; no value at 1000 Mb/s:
        BOARD_NS_NONE for x = 0, tk_den 0), R(k) of board_rx_time_ns() (r0
        SABRELITE_RX_R0_NS + SABRELITE_CONSOLE_NS, rf SABRELITE_RX_RF_NS at 10 and 100 Mb/s,
        BOARD_NS_NONE at 1000 Mb/s, k up to
        SABRELITE_RING_TOTAL), rx_ring_total and rx_dma_bytes of the board_platform() initializer
        (members of board.h only) and the capacities of board_storage.c (storage_caps()).
        """
        self.check_network_values()
        board = read(f"{BSP}/board/board_timing.c")
        init = re.search(r"sabrelite_platform = \{(.*?)\};", board, re.DOTALL)
        self.assertIsNotNone(init)
        platform = init.group(1) if init is not None else ""
        self.assertEqual(
            ["wdog_ms", "bsp_id", "rx_ring", "rx_ring_total", "rx_dma_bytes"],
            re.findall(r"\.(\w+) =", platform),
        )
        constants = board_constants(board, read(f"{BSP}/include/board_config.h"))
        self.assertEqual(
            "(SABRELITE_RING_A + SABRELITE_RING_B)", define(board, "SABRELITE_RING_TOTAL")
        )
        self.assertEqual(
            (0, 1, 64, 1518),
            tuple(
                constants[n] for n in ("SPEED_IDX_10", "SPEED_IDX_100", "TX_LEN_MIN", "TX_LEN_MAX")
            ),
        )
        self.assertEqual((td.FRAME_MIN, td.FRAME_MAX), (64, 1518))
        self.assertEqual(NS_NONE, number(define(read("core/include/board.h"), "BOARD_NS_NONE")))
        self.assertEqual(sabrelite_expected(constants), td.SABRELITE)
        self.assertIn(".rx_ring = { SABRELITE_RING_A, SABRELITE_RING_B },", platform)
        self.assertIn(".rx_ring_total = SABRELITE_RING_TOTAL,", platform)
        self.assertIn(".rx_dma_bytes = RX_DMA_BYTES", platform)
        self.check_rx_form(board)
        self.check_tx_form(board)

    def check_network_values(self) -> None:
        """Check the binding of the configuration, its ES speed set, networks and tick rate."""
        config = read("configs/sabrelite-1port.mk")
        for part in ("netif_1port_enet.c", "netif_1port_enet_tx_start.c"):
            self.assertIn(f"{BSP.replace('imx6q-sabrelite', '$(BOARD)')}/enet/{part}", config)
        netif_h = read("core/include/netif.h")
        bits = {
            f"NETIF_SPEED_{speed}": number(define(netif_h, f"NETIF_SPEED_{speed}"))
            for speed in (10, 100)
        }
        binding = read(f"{BSP}/enet/netif_1port_enet.c")
        self.assertEqual("(NETIF_SPEED_10 | NETIF_SPEED_100)", define(binding, "ES_SPEEDS"))
        self.assertEqual(sum(bits.values()), td.SABRELITE["speeds"])
        priv = read(f"{BSP}/include/netif_1port_enet_priv.h")
        self.assertEqual("(1u << NETIF_A)", define(priv, "NETIF_1PORT_ENET_CONFIGURED_NETS"))
        self.assertEqual(1 << number(define(netif_h, "NETIF_A")), td.SABRELITE["networks"])
        self.assertEqual(
            number(define(read(f"{BSP}/include/timer.h"), "TIMER_HZ")) // 1000,
            td.SABRELITE["ticks_per_ms"],
        )

    def check_rx_form(self, board: str) -> None:
        """R(k) of the binding: R_0 + R_C + R_F x k for k up to the ring at 10 and 100 Mb/s."""
        self.assertIn(
            "if (((s == SPEED_IDX_10) || (s == SPEED_IDX_100)) && (k <= SABRELITE_RING_TOTAL)) {",
            board,
        )
        self.assertIn(
            "r = SABRELITE_RX_R0_NS + SABRELITE_CONSOLE_NS + (SABRELITE_RX_RF_NS * k);", board
        )
        for k in (0, 1, 64):
            self.assertEqual(26234 + 2667 * k, td.r_ns(k, 100, td.SABRELITE))
        self.assertEqual(NS_NONE, td.r_ns(65, 100, td.SABRELITE))
        self.assertEqual(NS_NONE, td.r_ns(0, 1000, td.SABRELITE))

    def check_tx_form(self, board: str) -> None:
        """T(x) of the binding: k x + n per speed (no rounding: den 1) plus m.

        f(x) in sabrelite_tx_frame(), m added in board_tx_time_ns(); blanks and line breaks of the
        source collapsed.
        """
        flat = " ".join(board.split())
        self.assertIn("f = (SABRELITE_TX_K_10_NS * x) + SABRELITE_TX_N_10_NS;", flat)
        self.assertIn("f = (SABRELITE_TX_K_100_NS * x) + SABRELITE_TX_N_100_NS;", flat)
        self.assertIn("const uint32_t f = sabrelite_tx_frame(x, s);", flat)
        self.assertIn("return sabrelite_tx_frame(x, s);", flat)
        self.assertIn("t = f + SABRELITE_TX_M_10_NS;", flat)
        self.assertIn("t = f + SABRELITE_TX_M_100_NS;", flat)

    @unittest.skipUnless(PRIVATE_TREE, "public copy: apps/es_config_check/main.c is private")
    def test_max_dict_equals_the_bench_values(self) -> None:
        """The max target is the relaxed bench target of the pure check of apps/es_config_check.

        Its BENCH_* defines assigned to es_cfg_target_t: T(x) and R(k) BENCH_TIME_NS 0 ns at every
        length and speed index (0 ns for x = 0 and every x of 64 to 1518, for k 0 to
        rx_ring_total); rx_ring_total BENCH_RX_RING_TOTAL and rx_dma_bytes BENCH_RX_DMA_BYTES;
        ticks per ms the board's, as in SABRELITE; the link speeds BENCH_SPEEDS 10, 100 and 1000
        Mb/s, not the board's ES set (the maximal tables run at 1000 Mb/s); the storage the
        board's (the capacities as in SABRELITE); wdog_ms not in the dictionary (the pure check
        does not read it).
        """
        source = read("apps/es_config_check/main.c")
        defines = {
            match.group(1): match.group(2)
            for match in re.finditer(
                r"^#define (BENCH_\w+)\s+(.+?)\s*(?:/\*.*)?$", source, re.MULTILINE
            )
        }
        self.assertEqual(BENCH_DEFINES, defines)
        self.check_bench_assignments(source)
        expected: dict[str, object] = {
            "ticks_per_ms": td.SABRELITE["ticks_per_ms"],
            "speeds": 7,
            "networks": 3,
            **{key: [0, 0, 0] for key in ("t0", "tk_num", "tn", "tm", "r0", "rf")},
            "tk_den": [1, 1, 1],
            "rx_ring_total": 64,
            "rx_dma_bytes": 0xFFFFFFC0,
        }
        self.assertEqual(1, source.count("target.storage = board_storage();"))
        self.assertEqual({**expected, **storage_caps()}, td.MAX_TARGET)
        for speed in (10, 100, 1000):
            for x in (0, 64, 1518):
                self.assertEqual(0, td.t_ns(x, speed, td.MAX_TARGET))

    def check_bench_assignments(self, source: str) -> None:
        """Check the members of the bench target and the BENCH_* value or function of each."""
        assigned = {
            match.group(1): match.group(2)
            for match in re.finditer(
                r"target\.(?:platform\.)?(\w+) = (BENCH_\w+|tpm|&bench_\w+);", source
            )
        }
        self.assertEqual(
            {
                "ticks_per_ms": "tpm",
                "speeds": "BENCH_SPEEDS",
                "networks": "BENCH_NETWORKS",
                "wdog_ms": "BENCH_WDOG_MS",
                "rx_ring_total": "BENCH_RX_RING_TOTAL",
                "rx_dma_bytes": "BENCH_RX_DMA_BYTES",
                "t_ns": "&bench_time_ns",
                "r_ns": "&bench_time_ns",
            },
            assigned,
        )
        self.assertEqual(1, source.count("return BENCH_TIME_NS;"))  # bench_time_ns()


class MacroTest(unittest.TestCase):
    """macro_value(): the arithmetic of the capacity macros and the refused forms."""

    def test_arithmetic(self) -> None:
        """Hexadecimal, u suffix, comments, continued lines, macros, C division, unary minus."""
        macros = {"A": "(0x10u * 3u)", "B": "(A / 5u) /* five */"}
        self.assertEqual(9 - 2, macro_value("B - \\\n 2u", macros))
        self.assertEqual(-4, macro_value("-(2 + 2)", {}))
        self.assertEqual(1, macro_value("+1", {}))

    def test_refused_forms(self) -> None:
        """A character outside the arithmetic, a power (not C) and a name left after the macros."""
        for expression in ("1 % 2", "2 ** 3", "1 < 2", "abc"):
            with self.subTest(expression=expression), self.assertRaises(ValueError):
                macro_value(expression, {})


if __name__ == "__main__":
    unittest.main()
