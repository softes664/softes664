#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Configuration tables for the tests of the table check (test data, host only, Python 3 stdlib).

Usage: es_table_testdata.py OUTDIR [--max-vl N] [--max-port N] [--max-sched N] [--max-msg N]
                             [--max-body N] [--region-bytes N] [--tx | --example]
--max-vl, --max-port, --max-sched: the storage capacities of the board (rules 0x140 to 0x142; the
make targets pass those of board_config.h, the defaults are copies of them); --max-msg, --max-body:
its message and body elements (rule 0x19A, default TX_ELEMENTS); --region-bytes: the configuration
region (default 1 MB). Numbers decimal or 0x hexadecimal. Writes into OUTDIR the tables of format
version 5 of the HLR-CFG requirements (es_table_sets.tables()) and their manifest tables.txt (FILE
EXPECT CODE DETAIL); with --tx instead the TX tables, for board tests of transmission
(es_table_tx.py), tables.txt and tx_start.txt (FILE SPEED START CODE DETAIL); with --example only
the table of the image apps/tx_example (its values in es_table_example.py, checked and built by
es_table_example_build.py). Each table is checked here against the rules it is built to pass or to
break (es_table_rules.py); the check of core/ is run on them by the host cross-check
es_table_cross.py. This entry and its sibling modules es_table_*.py are one package
(catalogue of the files in their comments); the entry keeps the names its callers use.
Exit status: 0 tables written; 2 usage error, capacities the tables cannot be
built for or an example table the board would refuse (argparse message); 1 with a traceback for a
generator error (ValueError of require()).
"""

from __future__ import annotations

import argparse
import os
import sys
from collections.abc import Sequence
from typing import Final

# The sibling modules live next to this file; callers load it by file path (importlib), so its
# directory is put on the import path once, before the siblings are imported.
HERE: Final = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)
# No __pycache__ next to the generator from a plain run.
sys.dont_write_bytecode = True

from es_table_format import (  # noqa: E402
    ACT_RX,
    ACT_TX,
    BSP_ID,
    ENTRY_BYTES,
    H_MAGIC,
    H_VL_OFF,
    HEADER_BYTES,
    MAGIC,
    MULTICAST,
    NET_A,
    NET_B,
    NO_VL,
    OTHER_BSP_ID,
    P_NAME,
    PERIOD_US,
    PORT_BYTES,
    QUEUING,
    REGION_BYTES,
    ROW,
    ROWS,
    RX,
    SAMPLING,
    TX,
    VL_BYTES,
    Entry,
    MaximaError,
    Port,
    Table,
    Vl,
    build,
    header,
    parse,
    require,
    seal,
)
from es_table_rules import (  # noqa: E402
    derived,
    entry_spacing,
    entry_time,
    group9,
    j_ns,
    port_dup,
    tx_elements,
    tx_spacing,
    tx_storage,
    vl_entries,
    vl_id_dup,
    vl_no_port,
    vl_spacing,
)
from es_table_target import (  # noqa: E402
    ENTRY_CAP,
    FRAME_MAX,
    FRAME_MIN,
    MAX_TARGET,
    NS_PER_BYTE,
    PORT_CAP,
    SABRELITE,
    TX_ELEMENTS,
    TX_POOL_BYTES,
    TX_SLOT,
    VL_CAP,
    WIRE_EXTRA_BYTES,
    BoardTarget,
    Capacities,
    r_ns,
    t_ns,
    tx_need_bytes,
    up,
    with_caps,
)
from es_table_bad import count_tables  # noqa: E402
from es_table_example import EXAMPLE  # noqa: E402
from es_table_example_build import EXAMPLE_NAME, ExampleError, example_table  # noqa: E402
from es_table_good import good, good_k, good_parts, timeline  # noqa: E402
from es_table_max import max_rx_msg, maximal_rx, maximal_rx_ports, maximal_tx, worst_order  # noqa: E402
from es_table_sets import manifest, tables  # noqa: E402
from es_table_tx import (  # noqa: E402
    TX_ACCIDENT_LIMIT,
    TX_PORTS,
    TX_VLS,
    TxStart,
    tx_manifest,
    tx_mem_ports,
    tx_tables,
)

__all__ = [
    "ACT_RX",
    "ACT_TX",
    "BSP_ID",
    "ENTRY_BYTES",
    "ENTRY_CAP",
    "EXAMPLE",
    "EXAMPLE_NAME",
    "FRAME_MAX",
    "FRAME_MIN",
    "HEADER_BYTES",
    "H_MAGIC",
    "H_VL_OFF",
    "MAGIC",
    "MAX_TARGET",
    "MULTICAST",
    "NET_A",
    "NET_B",
    "NO_VL",
    "NS_PER_BYTE",
    "OTHER_BSP_ID",
    "PERIOD_US",
    "PORT_BYTES",
    "PORT_CAP",
    "P_NAME",
    "QUEUING",
    "REGION_BYTES",
    "ROW",
    "ROWS",
    "RX",
    "SABRELITE",
    "SAMPLING",
    "TX",
    "TX_ACCIDENT_LIMIT",
    "TX_ELEMENTS",
    "TX_POOL_BYTES",
    "TX_PORTS",
    "TX_SLOT",
    "TX_VLS",
    "VL_BYTES",
    "VL_CAP",
    "WIRE_EXTRA_BYTES",
    "Entry",
    "ExampleError",
    "MaximaError",
    "Port",
    "Table",
    "TxStart",
    "Vl",
    "build",
    "capacity",
    "count_tables",
    "derived",
    "entry_spacing",
    "entry_time",
    "example_table",
    "good",
    "good_k",
    "good_parts",
    "group9",
    "header",
    "j_ns",
    "main",
    "manifest",
    "max_rx_msg",
    "maximal_rx",
    "maximal_rx_ports",
    "maximal_tx",
    "parse",
    "port_dup",
    "r_ns",
    "require",
    "seal",
    "size",
    "t_ns",
    "tables",
    "timeline",
    "tx_elements",
    "tx_manifest",
    "tx_mem_ports",
    "tx_need_bytes",
    "tx_spacing",
    "tx_storage",
    "tx_tables",
    "up",
    "vl_entries",
    "vl_id_dup",
    "vl_no_port",
    "vl_spacing",
    "worst_order",
]

PROG: Final = "es_table_testdata.py"
DESCRIPTION: Final = (
    "Configuration tables for the tests of the table check (test data, host only, Python 3 stdlib)."
)
CAPACITY_MIN: Final = 1  # the storage capacities of board_config.h are 16-bit counts
CAPACITY_MAX: Final = 65535
REGION_MIN_BYTES: Final = 64  # a region holds at least the header (HEADER_BYTES)
REGION_MAX_BYTES: Final = 1 << 31


def number(text: str) -> int:
    """Return text as a decimal or 0x hexadecimal integer; ArgumentTypeError when it is none."""
    try:
        return int(text, 0)
    except ValueError:
        raise argparse.ArgumentTypeError(f"{text}: not an integer") from None


def capacity(text: str) -> int:
    """Return a storage capacity, decimal or 0x hexadecimal (board_config.h form), 1 to 65535."""
    value = number(text)
    if not CAPACITY_MIN <= value <= CAPACITY_MAX:
        raise argparse.ArgumentTypeError(f"{text}: not in 1..65535")
    return value


def size(text: str) -> int:
    """Return a byte count, decimal or 0x hexadecimal (mmu.h form), 64 to 2^31."""
    value = number(text)
    if not REGION_MIN_BYTES <= value <= REGION_MAX_BYTES:
        raise argparse.ArgumentTypeError(f"{text}: not in 64..2147483648")
    return value


def build_parser() -> argparse.ArgumentParser:
    """Return the parser of the command line (see the module docstring)."""
    parser = argparse.ArgumentParser(prog=PROG, description=DESCRIPTION)
    parser.add_argument("outdir")
    parser.add_argument("--max-vl", type=capacity, default=VL_CAP)
    parser.add_argument("--max-port", type=capacity, default=PORT_CAP)
    parser.add_argument("--max-sched", type=capacity, default=ENTRY_CAP)
    parser.add_argument("--max-msg", type=capacity, default=SABRELITE["msg_cap"])
    parser.add_argument("--max-body", type=capacity, default=SABRELITE["body_cap"])
    parser.add_argument("--region-bytes", type=size, default=REGION_BYTES)
    table_set = parser.add_mutually_exclusive_group()
    table_set.add_argument(
        "--tx",
        action="store_true",
        help="write the TX tables (tx_tables()) and tx_start.txt instead",
    )
    table_set.add_argument(
        "--example",
        action="store_true",
        help=f"write only the table of the image apps/tx_example, {EXAMPLE_NAME}, instead",
    )
    return parser


def with_arguments(target: BoardTarget, args: argparse.Namespace) -> BoardTarget:
    """Return target with the capacities of the command line."""
    caps: Capacities = {
        "vl_cap": args.max_vl,
        "port_cap": args.max_port,
        "entry_cap": args.max_sched,
        "msg_cap": args.max_msg,
        "body_cap": args.max_body,
    }
    return with_caps(target, caps)


def write_set(outdir: str, tabs: Sequence[Table], texts: dict[str, str]) -> None:
    """Write the tables tabs and the text files texts (file name: text) into outdir."""
    os.makedirs(outdir, exist_ok=True)
    for table in tabs:
        with open(os.path.join(outdir, table.name), "wb") as out:
            out.write(table.data)
    for file, text in texts.items():
        with open(os.path.join(outdir, file), "w", encoding="utf-8") as out:
            out.write(text)


def write_tables(args: argparse.Namespace) -> None:
    """Write the table set of the command line; MaximaError when it cannot be built.

    ExampleError when the board would refuse the example table.
    """
    if args.example:
        data = example_table(EXAMPLE, with_arguments(SABRELITE, args), args.region_bytes)
        write_set(args.outdir, [Table(EXAMPLE_NAME, data, "ok", None, None)], {})
        return
    starts: list[TxStart] | None = None
    if args.tx:
        tabs, starts = tx_tables(
            args.max_vl, args.max_port, args.max_sched, args.max_msg, args.max_body
        )
    else:
        tabs = tables(
            args.max_vl,
            args.max_port,
            args.max_sched,
            args.region_bytes,
            args.max_msg,
            args.max_body,
        )
    # The second line of tables.txt names MAX_TARGET with the capacities of the command line.
    texts = {"tables.txt": manifest(tabs, with_arguments(MAX_TARGET, args))}
    if starts is not None:
        texts["tx_start.txt"] = tx_manifest(starts)
    write_set(args.outdir, tabs, texts)


def main(argv: Sequence[str] | None = None) -> int:
    """Write the tables of the command line argv (default sys.argv); return the exit status 0."""
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        write_tables(args)
    except (ExampleError, MaximaError) as error:
        parser.error(str(error))
    return 0


if __name__ == "__main__":
    sys.exit(main())
