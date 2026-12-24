#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Host cross-check of the configuration test tables (host only, Python 3 standard library).

Verification tool; its output replaces a manual run of every test table through the start-up check
and the comparison with the manifest, so it needs a DO-330 TQL-5 assessment before credit is
taken.
Usage: es_table_cross.py --program PATH --outdir DIR --max-vl N --max-port N --max-sched N
                         --region-bytes N [--max-msg N] [--max-body N] [--tx | --example]
Writes the test tables of es_table_testdata.py into DIR with the same options (--tx: its TX tables,
--example: the one table of the image apps/tx_example, which has no manifest and must pass), runs
the host program PATH (tests/core/es_table_cross.c) once per target with the tables of the manifest
classes of that target (TARGET_OF) and judges each result against its manifest line FILE EXPECT
CODE DETAIL (judge(), verdict()).
Output: one line per table "es_table_cross: NAME (EXPECT, TARGET): PASS" or "...: FAIL <reason>",
the other failure texts, "es_table_cross: N table(s), M failed", then "es_table_cross: PASS" or
"es_table_cross: FAIL". Exit status: 0 every table passed, 1 verdict failure(s), 2 input error (one
line "ERROR es_table_cross: ...", no verdict: a manifest that cannot be read or is malformed, a
program run that does not exit 0, malformed program output) and the option errors of argparse, the
generator's included (a bad --region-bytes too).
"""

from __future__ import annotations

import argparse
import importlib.util
import os
import subprocess
import sys
from collections.abc import Mapping, Sequence
from pathlib import Path
from types import MappingProxyType, ModuleType
from typing import Final, NamedTuple, cast

TOOLS: Final = os.path.dirname(os.path.abspath(__file__))
# The sibling modules are found in the tool's own directory also when a caller loads this file by
# its path from elsewhere: the one sys.path change of the tool.
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

# The class map is read through its module (judging.TARGET_OF) at each use, so a test that patches
# it there changes every use; the names are also exported here for the callers of this tool.
import es_table_cross_judge as judging  # noqa: E402 (after the sys.path change)
from es_table_cross_judge import (  # noqa: E402 (after the sys.path change)
    PASSING,
    REJECTED,
    TARGET_OF,
    Entry,
    ExitCode,
    Judgement,
    Report,
    Result,
    Verdict,
    failures,
    judge,
    parse_manifest,
    parse_output,
    report,
    verdict,
)

__all__ = [
    "PASSING",
    "REJECTED",
    "TARGETS",
    "TARGET_OF",
    "Arguments",
    "Entry",
    "ExitCode",
    "Judgement",
    "Report",
    "Result",
    "Verdict",
    "failures",
    "judge",
    "load_generator",
    "main",
    "parse_manifest",
    "parse_output",
    "report",
    "target_args",
    "td",
    "verdict",
    "with_derived",
]

ROOT: Final = str(Path(__file__).resolve().parents[3])
GENERATOR_NAME: Final = "es_table_testdata"
TESTDATA: Final = os.path.join(ROOT, "tools", "tables", GENERATOR_NAME, f"{GENERATOR_NAME}.py")


def same_file(first: str, second: str) -> bool:
    """Return whether the paths first and second name the same file after resolving links."""
    return os.path.realpath(first) == os.path.realpath(second)


def load_generator(path: str) -> ModuleType:
    """Return the table generator of path, registered in sys.modules as GENERATOR_NAME.

    A module of that name already loaded from the same file is reused. Raises ImportError when
    path cannot be loaded as a module.
    """
    # Exception (import by path): the generator is a tool of its own folder, outside every import
    # path; loading it by its file is the one dynamic import of the tool, which does not change
    # sys.path itself.
    loaded = sys.modules.get(GENERATOR_NAME)
    loaded_file = getattr(loaded, "__file__", None)
    if loaded is not None and loaded_file is not None and same_file(loaded_file, path):
        return loaded
    spec = importlib.util.spec_from_file_location(GENERATOR_NAME, path)
    if spec is None or spec.loader is None:
        raise ImportError(f"cannot load {path}")
    module = importlib.util.module_from_spec(spec)
    # Registered before it runs: dataclasses and postponed annotations look the module up there.
    sys.modules[GENERATOR_NAME] = module
    spec.loader.exec_module(module)
    return module


# The generator module (callers and tests use the name td).
td: Final = load_generator(TESTDATA)


# A NamedTuple, no dataclass: a caller may load this file by its path without registering it in
# sys.modules, where a dataclass with postponed annotations looks its module up.
class Arguments(NamedTuple):
    """The command line: program, output directory, capacities, region size, the table set."""

    program: str
    outdir: str
    capacities: Mapping[str, int]
    region_bytes: int
    tx: bool
    example: bool


# Target dictionaries of the generator by target name.
TARGETS: Final = MappingProxyType({"sabrelite": td.SABRELITE, "max": td.MAX_TARGET})
# Program options in command-line order and the target dictionary key of each.
OPTIONS: Final = (
    ("--tpm", "ticks_per_ms"),
    ("--speeds", "speeds"),
    ("--networks", "networks"),
    ("--t0", "t0"),
    ("--tk-num", "tk_num"),
    ("--tk-den", "tk_den"),
    ("--tn", "tn"),
    ("--tm", "tm"),
    ("--r0", "r0"),
    ("--rf", "rf"),
    ("--rx-ring-total", "rx_ring_total"),
    ("--rx-dma-bytes", "rx_dma_bytes"),
    ("--max-vl", "vl_cap"),
    ("--max-port", "port_cap"),
    ("--max-sched", "entry_cap"),
    ("--max-msg", "msg_cap"),
    ("--max-body", "body_cap"),
)
# The capacity options of the command line, in the generator's order, and the target key of each.
CAPACITY_OPTIONS: Final = OPTIONS[-5:]
MANIFEST_NAME: Final = "tables.txt"  # written by the generator into DIR


def target_args(target: Mapping[str, object], region_bytes: int) -> list[str]:
    """Return the program command line of a target and the region size.

    The values come from the target dictionary; a list (the values per speed index) is given comma
    separated.
    """
    args: list[str] = []
    for option, key in OPTIONS:
        value = target[key]
        args += [option, ",".join(str(v) for v in value) if isinstance(value, list) else str(value)]
    return [*args, "--region-bytes", str(region_bytes)]


def with_derived(entry: Entry, table: bytes) -> Entry:
    """Return the entry of a passing class with the expected (K, J_A, J_B) of its table bytes.

    The values are the generator's model of what the ES derives (es_table_testdata.derived(): K by
    group9(), J by j_ns()) for the table and the target of the class.
    """
    model = td.derived(table, TARGETS[judging.TARGET_OF[entry.expect]])
    return entry._replace(derived=cast("tuple[int, int, int]", model))


def read_entries(outdir: str, example: bool = False) -> list[Entry]:
    """Read the manifest of outdir and each table of a passing class (with_derived()).

    Returns the entries in manifest order; example: the one table of --example, which has no
    manifest, expected to pass. Raises OSError for a file that cannot be read and ValueError for a
    malformed manifest.
    """
    if example:
        return [read_derived(outdir, Entry(td.EXAMPLE_NAME, "ok", None, None))]
    with open(os.path.join(outdir, MANIFEST_NAME)) as manifest_file:
        entries = parse_manifest(manifest_file.read())
    return [read_derived(outdir, entry) if entry.expect in PASSING else entry for entry in entries]


def read_derived(outdir: str, entry: Entry) -> Entry:
    """Return the entry of a passing class with_derived() of its table in outdir; raises OSError."""
    with open(os.path.join(outdir, entry.name), "rb") as table_file:
        return with_derived(entry, table_file.read())


def run_program(
    program: str,
    target_name: str,
    capacities: Mapping[str, int],
    region_bytes: int,
    files: Sequence[str],
) -> dict[str, Result]:
    """Run the program on files with one target and the capacities; returns the results by name.

    capacities has the keys vl_cap, port_cap, entry_cap, msg_cap and body_cap. Raises ValueError
    when the program does not exit 0 or its output is malformed.
    """
    target = {**TARGETS[target_name], **capacities}
    args = [program, *target_args(target, region_bytes), *files]
    proc = subprocess.run(args, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise ValueError(
            f"{os.path.basename(program)} (target {target_name}) exit "
            f"{proc.returncode}: {proc.stderr.strip()}"
        )
    return parse_output(proc.stdout)


def run_targets(arguments: Arguments, entries: Sequence[Entry]) -> dict[str, dict[str, Result]]:
    """Run the program once per target that has tables; returns the results by target name.

    Raises ValueError as run_program().
    """
    runs: dict[str, dict[str, Result]] = {}
    for target_name, names in judging.names_by_target(entries).items():
        files = [os.path.join(arguments.outdir, name) for name in names]
        runs[target_name] = run_program(
            arguments.program, target_name, arguments.capacities, arguments.region_bytes, files
        )
    return runs


def generator_argv(arguments: Arguments) -> list[str]:
    """Return the generator command line of the same options (it checks their ranges itself)."""
    argv = [arguments.outdir]
    for option, key in CAPACITY_OPTIONS:
        argv += [option, str(arguments.capacities[key])]
    argv += ["--region-bytes", str(arguments.region_bytes)]
    if arguments.example:
        return [*argv, "--example"]
    return [*argv, "--tx"] if arguments.tx else argv


def parse_arguments(argv: Sequence[str] | None) -> Arguments:
    """Parse argv (None: sys.argv); argparse ends the run on a usage error (2) or --help (0).

    --max-msg and --max-body (the message and body elements of the target, rule 0x19A) default to
    the generator's SABRE Lite capacities.
    """
    parser = argparse.ArgumentParser(
        prog="es_table_cross.py", description=(__doc__ or "").splitlines()[0]
    )
    parser.add_argument("--program", required=True)
    parser.add_argument("--outdir", required=True)
    for option in ("--max-vl", "--max-port", "--max-sched"):
        parser.add_argument(option, required=True, type=td.capacity)
    parser.add_argument("--region-bytes", required=True, type=td.size)
    parser.add_argument("--max-msg", type=td.capacity, default=td.SABRELITE["msg_cap"])
    parser.add_argument("--max-body", type=td.capacity, default=td.SABRELITE["body_cap"])
    table_set = parser.add_mutually_exclusive_group()
    table_set.add_argument("--tx", action="store_true")
    table_set.add_argument("--example", action="store_true")
    namespace = parser.parse_args(argv)
    # argparse destination of an option: its name without the dashes, "-" as "_".
    capacities = {
        key: getattr(namespace, option[2:].replace("-", "_")) for option, key in CAPACITY_OPTIONS
    }
    return Arguments(
        namespace.program,
        namespace.outdir,
        capacities,
        namespace.region_bytes,
        namespace.tx,
        namespace.example,
    )


def main(argv: Sequence[str] | None = None) -> int:
    """Write the tables, run the program, print the report; returns the exit status.

    Raises SystemExit from argparse (also the generator's) for --help (0) or a usage error (2).
    """
    arguments = parse_arguments(argv)
    td.main(generator_argv(arguments))
    try:
        entries = read_entries(arguments.outdir, arguments.example)
        runs = run_targets(arguments, entries)
    except (OSError, ValueError) as error:
        print(f"ERROR es_table_cross: {error}")
        return int(ExitCode.INPUT_ERROR)
    result = judging.report(entries, judging.judge(entries, runs))
    for line in result.lines:
        print(line)
    return int(result.exit_code)


if __name__ == "__main__":
    sys.exit(main())
