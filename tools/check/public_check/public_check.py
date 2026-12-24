#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Public check of the paths this repository opens (`make public-check`), standard library only.

  public_check.py [--root DIR] [--paths NAME] [--closed FILE] [--required] [--no-gitleaks]
--root: repository root (default: the folder above tools/). --paths: the allowlist, a file name at
the root (default public-paths.txt; its form: parse_list()). --closed: the closed (site-specific)
patterns, kept outside the public paths (default local/public-closed.txt under the root,
git-ignored); missing or without a pattern line: the closed scan is SKIPPED with a notice, a
finding with --required (`make public-check TRACE_REQUIRED=1`). --no-gitleaks: skip gitleaks.
Steps: the list and the pattern files leak-patterns.txt and closed-references.txt of tools/config/
read from the index with .git, else from the disk (public_check_tree); the list checked and the
opened file set read (file_set()); names, lines and link targets scanned (public_check_patterns,
public_check_scan); references to closed documents (public_check_closed); licence lines; gitleaks
when installed (public_check_gitleaks, else a notice). It stands alone, so it runs in a public clone
too. Output: a line per finding `path:line RULE (patterns-file:line)`, never the matched text (a
matching path segment shown as `<sha256:...>`, the closed file by its base name), the notices,
the count line and `public-check: OK` or `FAILED`; a refusal one line `public-check: refused:
<cause>`. Exit status (ExitCode), kept for the callers although a refused input has no status of its
own: 0 clean, 1 a finding or a refused input, 2 a usage error.
"""

from __future__ import annotations

import argparse
import os
import sys
from collections.abc import Mapping, Sequence
from dataclasses import dataclass
from enum import IntEnum
from pathlib import Path
from typing import Final, NamedTuple

REPOSITORY_ROOT: Final = Path(__file__).resolve().parents[3]
# The parts are sibling modules: a load of this file by its path (importlib) finds them too.
TOOLS_DIR: Final = os.path.dirname(os.path.abspath(__file__))
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)
# No __pycache__ next to the tool from a plain run (as when it was one file).
sys.dont_write_bytecode = True

from public_check_closed import CLOSED_REFERENCES, closed_reference_findings  # noqa: E402
from public_check_findings import Finding, RefusalError, hidden  # noqa: E402
from public_check_gitleaks import find_gitleaks, gitleaks_findings  # noqa: E402
from public_check_patterns import (  # noqa: E402
    OPEN_PATTERNS,
    POSIX_CLASSES,
    PatternLine,
    Scanner,
    compile_pattern,
    parse_patterns,
)
from public_check_scan import OWN_FILES, licence_findings, scan_files  # noqa: E402
from public_check_tree import (  # noqa: E402
    MODE_SUBMODULE,
    FileData,
    IndexEntry,
    OpenedFile,
    check_text,
    contents,
    link_in_path,
    on_disk,
    tracked,
)

# The names other files use (the tests): kept on this module.
__all__ = [
    "OWN_FILES",
    "POSIX_CLASSES",
    "compile_pattern",
    "file_set",
    "hidden",
    "main",
    "parse_list",
]

LIST_NAME: Final = "public-paths.txt"
DEFAULT_CLOSED: Final = "local/public-closed.txt"
# Never public, at any depth: these file names, and anything below these folder sequences.
DENY_FILE_NAMES: Final = ("CLAUDE.md", "CLAUDE.local.md")
DENY_FOLDERS: Final = (("docs", "plans"), (".claude",), ("local",))
DENY_TEXT: Final = "docs/plans/, .claude/, CLAUDE.md, CLAUDE.local.md, local/"
NOT_CANONICAL_SEGMENTS: Final = ("", ".", "..")


class ExitCode(IntEnum):
    """Exit status of the tool (kept for its callers: see the docstring)."""

    PASS = 0
    FAILED = 1
    USAGE = 2


class ListEntry(NamedTuple):
    """One entry of the allowlist: its line number and its path (a folder entry ends in '/')."""

    line: int
    path: str


@dataclass(frozen=True)
class Options:
    """The command line of one run."""

    root: str
    paths: str
    closed: str | None
    required: bool
    no_gitleaks: bool


@dataclass(frozen=True)
class ClosedFile:
    """Where the closed pattern file is: its path, its base name, its path under the root."""

    path: Path
    label: str
    relative: str | None
    shown_name: str


@dataclass(frozen=True)
class StepResult:
    """The patterns, findings and notices of one step of the run."""

    findings: tuple[Finding, ...] = ()
    notices: tuple[str, ...] = ()
    patterns: tuple[PatternLine, ...] = ()


def denied(segments: Sequence[str]) -> bool:
    """Return True when a path, given by its segments, is or lies inside a denied path."""
    if segments and segments[-1] in DENY_FILE_NAMES:
        return True
    return any(
        tuple(segments[start : start + len(folder)]) == folder
        for folder in DENY_FOLDERS
        for start in range(len(segments) - len(folder) + 1)
    )


def canonical(raw: str) -> bool:
    """Return True for a canonical relative path: no blank edge, backslash, control, dot part."""
    segments = (raw[:-1] if raw.endswith("/") else raw).split("/")
    return not (
        raw != raw.strip()
        or "\\" in raw
        or raw.startswith("/")
        or any(character < " " for character in raw)
        or any(segment in NOT_CANONICAL_SEGMENTS for segment in segments)
    )


def check_nesting(entries: Sequence[ListEntry], name: str) -> None:
    """Raise RefusalError for the first entry (in list order) inside a folder entry."""
    for entry in entries:
        for outer in entries:
            if outer.path.endswith("/") and outer != entry and entry.path.startswith(outer.path):
                raise RefusalError(
                    f"{name}:{entry.line}: inside the folder entry of line {outer.line}"
                )


def parse_list(text: str, name: str = LIST_NAME) -> list[ListEntry]:
    """Return the entries of the allowlist *name*: one per line, '#' starts a comment line.

    An entry ending in '/' opens that folder recursively, any other names one file. Raises
    RefusalError for a path that is not canonical and relative, a duplicate, a denied path at any
    depth (DENY_TEXT), an entry inside a folder entry, an empty list.
    """
    entries: list[ListEntry] = []
    seen: dict[str, int] = {}
    for number, raw in enumerate(text.split("\n"), start=1):
        if raw == "" or raw.startswith("#"):
            continue
        where = f"{name}:{number}"
        if not canonical(raw):
            raise RefusalError(f"{where}: not a canonical relative path")
        if raw in seen:
            raise RefusalError(f"{where}: duplicates line {seen[raw]}")
        seen[raw] = number
        if denied((raw[:-1] if raw.endswith("/") else raw).split("/")):
            raise RefusalError(f"{where}: a denied path ({DENY_TEXT})")
        entries.append(ListEntry(number, raw))
    check_nesting(entries, name)
    if not entries:
        raise RefusalError(f"{name}: the list names no entry")
    return entries


def entry_paths(
    root: Path, entry: str, where: str, index: Mapping[str, IndexEntry] | None
) -> dict[str, OpenedFile]:
    """Return the paths one entry opens: tracked with an index, else on disk (no link in path)."""
    if index is not None:
        if entry.endswith("/"):
            return {
                path: OpenedFile(value.mode, value.blob_id)
                for path, value in index.items()
                if path.startswith(entry)
            }
        if entry not in index:
            return {}
        return {entry: OpenedFile(index[entry].mode, index[entry].blob_id)}
    if link_in_path(root, entry):
        raise RefusalError(f"{where}: a symbolic link in its path (never followed)")
    return {path: OpenedFile(mode, None) for path, mode in on_disk(root, entry).items()}


def check_opened(where: str, path: str, mode: str, closed_relative: str | None) -> None:
    """Raise RefusalError when an opened path is a submodule, a denied path or the closed file."""
    if mode == MODE_SUBMODULE:
        raise RefusalError(f"{where}: holds a submodule")
    if denied(path.split("/")):
        raise RefusalError(f"{where}: opens a denied path ({DENY_TEXT})")
    if closed_relative is not None and path == closed_relative:
        raise RefusalError(f"{where}: opens the closed pattern file")


def file_set(
    root: Path,
    entries: Sequence[ListEntry],
    closed_relative: str | None,
    name: str = LIST_NAME,
    index: Mapping[str, IndexEntry] | None = None,
) -> dict[str, OpenedFile]:
    """Return the paths the list *name* opens, sorted, with their mode and blob id.

    With .git the tracked paths (*index* when the caller has read it), without .git the paths on
    disk (blob id None). Raises RefusalError for an entry that is not tracked (not on disk), a
    symbolic link in an entry's path without .git, a submodule, an opened denied path or closed
    file.
    """
    use_git = (root / ".git").exists()
    known = (index if index is not None else tracked(root)) if use_git else None
    opened: dict[str, OpenedFile] = {}
    for number, entry in entries:
        where = f"{name}:{number}"
        inside = entry_paths(root, entry, where, known)
        if not inside:
            raise RefusalError(f"{where}: " + ("not tracked" if use_git else "not on disk"))
        for path, (mode, blob_id) in inside.items():
            check_opened(where, path, mode, closed_relative)
            opened[path] = OpenedFile(mode, blob_id)
    return dict(sorted(opened.items()))


def closed_location(root: Path, closed: str | None) -> ClosedFile:
    """Return where the closed pattern file is: --closed, else DEFAULT_CLOSED under the root."""
    path = Path(closed).resolve() if closed else root / DEFAULT_CLOSED
    try:
        relative: str | None = path.relative_to(root).as_posix()
    except ValueError:
        relative = None
    return ClosedFile(path, path.name, relative, path.name if closed else DEFAULT_CLOSED)


def read_closed(closed: ClosedFile, required: bool) -> StepResult:
    """Return the closed patterns; a missing or empty file is a notice, with *required* a finding.

    Raises RefusalError for a file that cannot be read or a pattern that does not compile.
    """
    name = closed.shown_name
    if not closed.path.is_file():
        if required:
            return StepResult(findings=(Finding(name, "closed-missing", "--required"),))
        return StepResult(notices=(f"public-check: closed patterns SKIPPED (no {name})",))
    try:
        text = closed.path.read_bytes().decode("utf-8", "surrogateescape")
    except OSError:
        raise RefusalError(f"pattern file {closed.label} cannot be read") from None
    patterns = tuple(parse_patterns(text, closed.label))
    if patterns:
        return StepResult(patterns=patterns)
    if required:
        return StepResult(findings=(Finding(name, "closed-empty", "--required"),))
    return StepResult(notices=(f"public-check: closed patterns SKIPPED (no pattern in {name})",))


def gitleaks_step(files: Mapping[str, FileData], scanner: Scanner, skip: bool) -> StepResult:
    """Return the gitleaks findings, or the notice that it was skipped (option, not installed)."""
    if skip:
        return StepResult(notices=("public-check: gitleaks SKIPPED (--no-gitleaks)",))
    gitleaks = find_gitleaks()
    if gitleaks is None:
        return StepResult(notices=("public-check: gitleaks SKIPPED (not installed)",))
    return StepResult(findings=tuple(gitleaks_findings(files, gitleaks, scanner.shown)))


def report(
    findings: Sequence[Finding], notices: Sequence[str], files: int, binary: int
) -> ExitCode:
    """Print the findings, the notices, the count line and the verdict; return the exit status."""
    for line in [finding.line() for finding in findings] + list(notices):
        print(line)
    print(f"public-check: {files} files scanned, {binary} binary skipped, {len(findings)} findings")
    if findings:
        print("public-check: FAILED")
        return ExitCode.FAILED
    print("public-check: OK")
    return ExitCode.PASS


def run(options: Options) -> ExitCode:
    """Run the check on the repository of *options*; raise RefusalError for a refused input."""
    root = Path(options.root).resolve()
    index = tracked(root) if (root / ".git").exists() else None
    list_text = check_text(root, index, options.paths)
    open_text = check_text(root, index, OPEN_PATTERNS)
    reference_text = check_text(root, index, CLOSED_REFERENCES)
    closed = closed_location(root, options.closed)
    entries = parse_list(list_text, options.paths)
    files = contents(root, file_set(root, entries, closed.relative, options.paths, index))
    open_patterns = tuple(parse_patterns(open_text, OPEN_PATTERNS))
    reference_patterns = parse_patterns(reference_text, CLOSED_REFERENCES, ignore_case=False)
    for patterns, name in ((open_patterns, OPEN_PATTERNS), (reference_patterns, CLOSED_REFERENCES)):
        if not patterns:
            raise RefusalError(f"{name}: no pattern in it, its rule would check nothing")
    closed_step = read_closed(closed, options.required)
    scanner = Scanner(open_patterns, closed_step.patterns, closed.label)
    scanned = scan_files(files, scanner)
    references = tuple(closed_reference_findings(files, reference_patterns, scanner.shown))
    licence = tuple(licence_findings(files, scanner.shown))
    leaks = gitleaks_step(files, scanner, options.no_gitleaks)
    findings = closed_step.findings + scanned.findings + references + licence + leaks.findings
    notices = closed_step.notices + leaks.notices
    return report(findings, notices, len(files), scanned.binary_count)


def list_name(text: str) -> str:
    """Return the --paths value, a plain file name at the root; raise ArgumentTypeError if not."""
    if (
        text in NOT_CANONICAL_SEGMENTS
        or "/" in text
        or "\\" in text
        or text != text.strip()
        or any(character < " " for character in text)
    ):
        raise argparse.ArgumentTypeError("a file name at the root")
    return text


def build_parser() -> argparse.ArgumentParser:
    """Return the parser of the command line."""
    parser = argparse.ArgumentParser(description="Public check of the paths in public-paths.txt.")
    parser.add_argument(
        "--root",
        default=str(REPOSITORY_ROOT),
        help="repository root (default: the folder above tools/)",
    )
    parser.add_argument(
        "--paths",
        default=LIST_NAME,
        type=list_name,
        help=f"the allowlist, a file name at the root (default {LIST_NAME})",
    )
    parser.add_argument(
        "--closed", help=f"closed pattern file (default {DEFAULT_CLOSED} under the root)"
    )
    parser.add_argument(
        "--required", action="store_true", help="a missing closed pattern file is a finding"
    )
    parser.add_argument("--no-gitleaks", action="store_true", help="skip gitleaks")
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    """Run the tool on *argv* (default sys.argv); return the exit status (ExitCode)."""
    try:
        args = build_parser().parse_args(argv)
    except SystemExit as error:
        return ExitCode.USAGE if error.code else ExitCode.PASS
    options = Options(args.root, args.paths, args.closed, args.required, args.no_gitleaks)
    try:
        return run(options)
    except RefusalError as refusal:
        print(f"public-check: refused: {refusal}")
        return ExitCode.FAILED


if __name__ == "__main__":
    sys.exit(main())
