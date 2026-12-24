# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Comparer of the table cross-check es_table_cross.py: manifest, program output, verdicts.

Pure functions without I/O: parse_manifest() reads the manifest lines FILE EXPECT CODE DETAIL,
parse_output() the program lines NAME RC RULE DETAIL K J_A J_B, judge() compares the results of
each program run with the manifest (verdict() per table) and report() forms the output lines and
the exit status of es_table_cross.py (its module docstring). TARGET_OF maps a manifest class to
the target of its check. Malformed input raises ValueError.
"""

from __future__ import annotations

import re
from collections.abc import Mapping, Sequence
from enum import IntEnum
from types import MappingProxyType
from typing import Final, NamedTuple


class ExitCode(IntEnum):
    """Exit status of es_table_cross.py (see its module docstring)."""

    PASS = 0
    FAILED = 1
    INPUT_ERROR = 2


class Entry(NamedTuple):
    """One manifest line FILE EXPECT CODE DETAIL (code and detail None for '-').

    derived: the expected (K, J_A, J_B) of a passing table; None: not compared (unit tests of the
    comparer only; main() sets it for every passing table).
    """

    name: str
    expect: str
    code: int | None
    detail: int | None
    derived: tuple[int, int, int] | None = None


class Result(NamedTuple):
    """One program result: status, rule and detail, then K, J_A, J_B (0 after a rejection)."""

    status: int
    rule: int
    detail: int
    k: int = 0
    j_a: int = 0
    j_b: int = 0


class Verdict(NamedTuple):
    """The verdict of one manifest entry: None when it passed, else the reason."""

    entry: Entry
    reason: str | None


class Judgement(NamedTuple):
    """The verdicts in manifest order and the other failure texts of judge()."""

    verdicts: list[Verdict]
    other: list[str]


class Report(NamedTuple):
    """The output lines of a run and its exit status."""

    lines: tuple[str, ...]
    exit_code: ExitCode


# Manifest class -> target of the check. ok, idle, idlehold, region: "sabrelite", the generator's
# SABRELITE (copies of the SABRE Lite board values, compared with the board sources by
# test_es_table_cross_target.py); max: "max", the generator's MAX_TARGET; both with the
# capacities of the command line (es_table_cross.py TARGETS).
TARGET_OF: Final = MappingProxyType(
    {
        "ok": "sabrelite",
        "idle": "sabrelite",
        "idlehold": "sabrelite",
        "region": "sabrelite",
        "max": "max",
    }
)
PASSING: Final = ("ok", "max")
REJECTED: Final = 0xFFFFFFFF  # ES_CFG_RC_REJECTED (-1) as printed by the program
MANIFEST_FIELDS: Final = 4  # FILE EXPECT CODE DETAIL
HEX: Final = r"0x[0-9a-f]{8}"
OUT_RE: Final = re.compile(rf"(\S+) ({HEX}) ({HEX}) ({HEX}) ({HEX}) ({HEX}) ({HEX})")
STATUS_MISMATCH: Final = (
    "rc=0x{:08x} rule=0x{:08x} detail=0x{:08x}, expected rc=0x{:08x} rule=0x{:08x} detail=0x{:08x}"
)
DERIVED_MISMATCH: Final = "k={} j_a={} j_b={}, expected k={} j_a={} j_b={}"


def manifest_entry(line: str) -> Entry:
    """Return the entry of one manifest line FILE EXPECT CODE DETAIL; raises ValueError."""
    parts = line.split()
    if len(parts) != MANIFEST_FIELDS:
        raise ValueError(f"manifest line '{line}': not FILE EXPECT CODE DETAIL")
    name, expect, code, detail = parts
    if (code == "-") != (detail == "-"):
        raise ValueError(f"manifest line '{line}': CODE and DETAIL not both '-'")
    if code == "-":
        return Entry(name, expect, None, None)
    try:
        return Entry(name, expect, int(code, 16), int(detail, 16))
    except ValueError:
        raise ValueError(f"manifest line '{line}': CODE or DETAIL not hexadecimal") from None


def parse_manifest(text: str) -> list[Entry]:
    """Return the manifest lines FILE EXPECT CODE DETAIL ('-' for no code) of text.

    '#' lines and empty lines are skipped. Raises ValueError on a malformed or doubled line.
    """
    entries: list[Entry] = []
    for line in text.splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        entry = manifest_entry(line)
        if any(known.name == entry.name for known in entries):
            raise ValueError(f"manifest: {entry.name} twice")
        entries.append(entry)
    return entries


def parse_output(text: str) -> dict[str, Result]:
    """Return the program output lines NAME RC RULE DETAIL K J_A J_B by name.

    Each value is 0x and 8 hexadecimal digits. Raises ValueError on a malformed or doubled line.
    """
    results: dict[str, Result] = {}
    for line in text.splitlines():
        match = OUT_RE.fullmatch(line)
        if match is None:
            raise ValueError(f"program output line '{line}': not NAME RC RULE DETAIL K J_A J_B")
        if match.group(1) in results:
            raise ValueError(f"program output: {match.group(1)} twice")
        results[match.group(1)] = Result(*(int(value, 16) for value in match.groups()[1:]))
    return results


def code_reason(entry: Entry, passing: bool) -> str | None:
    """Return the reason when the manifest CODE does not fit the class (passing: ok or max)."""
    if passing and entry.code is not None:
        return f"class {entry.expect} with CODE 0x{entry.code:03x} in the manifest"
    if not passing and entry.code is None:
        return f"class {entry.expect} without CODE in the manifest"
    return None


def verdict(entry: Entry, result: Result | None) -> str | None:
    """Return None when the result of one table matches its manifest entry, else the reason.

    A passing class (ok, max) needs status 0, rule 0, detail 0 and the K and J of entry.derived
    (when given); a rejected class (idle, idlehold, region) needs status REJECTED, the rule CODE,
    the detail DETAIL and K and J 0.
    """
    if entry.expect not in TARGET_OF:
        return f"unknown EXPECT '{entry.expect}'"
    if result is None:
        return "no result"
    passing = entry.expect in PASSING
    reason = code_reason(entry, passing)
    if reason is not None:
        return reason
    want = (0, 0, 0) if passing else (REJECTED, entry.code, entry.detail)
    got = (result.status, result.rule, result.detail)
    if got != want:
        return STATUS_MISMATCH.format(*got, *want)
    want_derived = entry.derived if passing else (0, 0, 0)
    got_derived = (result.k, result.j_a, result.j_b)
    if want_derived is not None and got_derived != tuple(want_derived):
        return DERIVED_MISMATCH.format(*got_derived, *want_derived)
    return None


def stray_results(entries: Sequence[Entry], runs: Mapping[str, Mapping[str, Result]]) -> list[str]:
    """Return per run the texts of a result of a table not in the manifest or of another target."""
    target_of_name = {entry.name: TARGET_OF.get(entry.expect) for entry in entries}
    texts: list[str] = []
    for target_name in sorted(runs):
        for name in sorted(runs[target_name]):
            if name not in target_of_name:
                texts.append(f"{name}: result of a table not in the manifest ({target_name} run)")
            elif target_of_name[name] not in (None, target_name):
                texts.append(
                    f"{name}: result in the {target_name} run, a table of target "
                    f"{target_of_name[name]}"
                )
    return texts


def judge(entries: Sequence[Entry], runs: Mapping[str, Mapping[str, Result]]) -> Judgement:
    """Judge the results of each program run, given by its target name (never merged).

    Every manifest table needs exactly one result, from the run of the target of its class: a
    table without a result in that run fails, also when the other run gives one; per run a result
    of a manifest table of the other target fails, as does one of a table not in the manifest; a
    manifest without tables fails; an entry of an unknown class fails by its verdict alone.
    Returns the verdicts in manifest order and the other failure texts (empty: passed).
    """
    verdicts = [
        Verdict(
            entry, verdict(entry, runs.get(TARGET_OF.get(entry.expect, ""), {}).get(entry.name))
        )
        for entry in entries
    ]
    other = [] if entries else ["manifest without tables"]
    return Judgement(verdicts, other + stray_results(entries, runs))


def failures(entries: Sequence[Entry], runs: Mapping[str, Mapping[str, Result]]) -> list[str]:
    """Return the failure texts of judge() (empty: every manifest table matched)."""
    verdicts, other = judge(entries, runs)
    reasons = [
        f"{entry.name} ({entry.expect}): {reason}"
        for entry, reason in verdicts
        if reason is not None
    ]
    return reasons + other


def names_by_target(entries: Sequence[Entry]) -> dict[str, list[str]]:
    """Return the table names of entries by the target of their class, targets sorted.

    A target without a table and an entry of an unknown class are left out.
    """
    names: dict[str, list[str]] = {}
    for target_name in sorted(set(TARGET_OF.values())):
        of_target = [entry.name for entry in entries if TARGET_OF.get(entry.expect) == target_name]
        if of_target:
            names[target_name] = of_target
    return names


def report(entries: Sequence[Entry], judgement: Judgement) -> Report:
    """Return the output lines and the exit status of the judgement of entries."""
    lines: list[str] = []
    for entry, reason in judgement.verdicts:
        where = f"es_table_cross: {entry.name} ({entry.expect}, {TARGET_OF.get(entry.expect, '?')})"
        lines.append(f"{where}: PASS" if reason is None else f"{where}: FAIL {reason}")
    failed_count = sum(1 for _, reason in judgement.verdicts if reason is not None)
    lines += [f"es_table_cross: {text}" for text in judgement.other]
    lines.append(f"es_table_cross: {len(entries)} table(s), {failed_count} failed")
    passed = not judgement.other and failed_count == 0
    lines.append("es_table_cross: PASS" if passed else "es_table_cross: FAIL")
    return Report(tuple(lines), ExitCode.PASS if passed else ExitCode.FAILED)
