#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
r"""Include whitelist of core/ and lib/ (no hardware, no other library), for `make core-portable`.

Verification tool (host only, Python 3 standard library); its output replaces a manual review of
the #include lines, so it needs a DO-330 TQL-5 assessment before credit is taken.
Usage: include_check.py [--dir DIR]... FILE...
Each FILE is brought to logical lines as C99 translation phases 1 to 3 (5.1.1.2): trigraphs
replaced, backslash-newline removed, each comment one blank (a block comment over several lines
too, so `int x; /* c<newline>*/ #include <h>` is no directive, as GCC's cpp; string and character
literals are not searched for comments). A logical line of `#` (or `%:`) and `include` (blanks
around `#` allowed) must be `#include "<name>"`, <name> a plain file name (no `/` or `\`) ending
in `.h` of a file in a DIR (core/: core/include, lib/include and core, the last for the private
header of a module in part files, es_config_priv.h; lib/: lib/include; any other file fails, e.g.
`es_config_board.c`), or `#include <stdint.h>`, `<stdbool.h>` or `<stddef.h>`. Anything else
fails: another system header, a path, a header of another directory, a macro-named header, text
after the name other than a comment. Output: "FAIL <file>:<line>: <text>" per finding (<line>: the
physical line where its logical line starts) and "include_check: N finding(s) in M file(s)", or
"include_check: M file(s), K include line(s), only <DIRs> and <headers>"; an input error prints
only "ERROR include_check: <reason>". Exit status: 0 no finding (or --help), 1 finding(s), 2 input
error (no file, a --dir not a directory, a file unreadable or not UTF-8) or argparse usage error.
"""

from __future__ import annotations

import argparse
import os
import re
import sys
from collections.abc import Sequence
from dataclasses import dataclass
from enum import Enum, IntEnum
from types import MappingProxyType
from typing import Final, NamedTuple


class ExitCode(IntEnum):
    """Exit status of the tool."""

    PASS = 0
    FINDINGS = 1
    INPUT_ERROR = 2


class ScanState(Enum):
    """Where the comment scan of phase 3 is; a literal state's value is its closing quote."""

    CODE = ""
    STRING = '"'
    CHARACTER = "'"
    BLOCK_COMMENT = "/*"
    LINE_COMMENT = "//"


# The only system headers core/ and lib/ may include: types and constants, no library function.
SYSTEM_HEADERS: Final = ("stdint.h", "stdbool.h", "stddef.h")
DIRECTIVE: Final = re.compile(r"^\s*(?:#|%:)\s*include\b(.*)$")
QUOTED: Final = re.compile(r'^\s*"([^"/\\]+\.h)"\s*$')
ANGLED: Final = re.compile(r"^\s*<([^>]+)>\s*$")
# C99 5.2.1.1: the nine trigraph sequences and the character each one stands for.
TRIGRAPHS: Final = MappingProxyType(
    {"??" + mark: "#[\\]^{|}~"[i] for i, mark in enumerate("=(/)'<!>-")}
)
TRIGRAPH_LENGTH: Final = 3
# C99 5.1.1.2 phase 3: each comment is replaced by one space character.
COMMENT_BLANK: Final = " "
COMMENT_OPENERS: Final = MappingProxyType(
    {"/*": ScanState.BLOCK_COMMENT, "//": ScanState.LINE_COMMENT}
)
LITERAL_OPENERS: Final = MappingProxyType({'"': ScanState.STRING, "'": ScanState.CHARACTER})


class SourceCharacter(NamedTuple):
    """One character of a source file and the physical line it comes from."""

    character: str
    line: int


class LogicalLine(NamedTuple):
    """One logical line after translation phases 1 to 3 and the physical line it starts on."""

    number: int
    text: str


@dataclass(frozen=True)
class ScanStep:
    """One step of the comment scan: the next state, the characters kept, the characters used."""

    state: ScanState
    kept: tuple[SourceCharacter, ...]
    consumed: int


@dataclass(frozen=True)
class Directive:
    """One include directive: its logical line and the text after `include`."""

    number: int
    text: str
    rest: str


@dataclass(frozen=True)
class SourceFile:
    """The include directives of one source file, in file order."""

    path: str
    directives: tuple[Directive, ...]


@dataclass(frozen=True)
class FileResult:
    """The check result of one file: the directives not allowed and the number of directives."""

    path: str
    findings: tuple[Directive, ...]
    include_count: int


@dataclass(frozen=True)
class Report:
    """The output lines of a run and its exit status."""

    lines: tuple[str, ...]
    exit_code: ExitCode


@dataclass(frozen=True)
class Arguments:
    """The command line: allowed header directories and the files to check, in given order."""

    header_directories: tuple[str, ...]
    files: tuple[str, ...]


class InputError(Exception):
    """An input the tool refuses: no file, a missing directory or an unreadable file."""


def replace_trigraphs(text: str) -> list[SourceCharacter]:
    """Replace the trigraphs of text (phase 1); returns each character with its physical line."""
    characters: list[SourceCharacter] = []
    line = 1
    index = 0
    while index < len(text):
        replacement = TRIGRAPHS.get(text[index : index + TRIGRAPH_LENGTH])
        if replacement is None:
            characters.append(SourceCharacter(text[index], line))
            index += 1
        else:
            characters.append(SourceCharacter(replacement, line))
            index += TRIGRAPH_LENGTH
        if characters[-1].character == "\n":
            line += 1
    return characters


def splice_lines(characters: Sequence[SourceCharacter]) -> list[SourceCharacter]:
    """Remove each backslash directly followed by a newline, with the newline (phase 2)."""
    spliced: list[SourceCharacter] = []
    index = 0
    while index < len(characters):
        if pair_text(characters, index) == "\\\n":
            index += 2
            continue
        spliced.append(characters[index])
        index += 1
    return spliced


def pair_text(characters: Sequence[SourceCharacter], index: int) -> str:
    """Return the text of the character at index and the next one (only the first at the end)."""
    return "".join(item.character for item in characters[index : index + 2])


def step_code(characters: Sequence[SourceCharacter], index: int) -> ScanStep:
    """Return the step at index in code: a comment opener gives one blank, a quote a literal."""
    comment = COMMENT_OPENERS.get(pair_text(characters, index))
    current = characters[index]
    if comment is not None:
        return ScanStep(comment, (SourceCharacter(COMMENT_BLANK, current.line),), 2)
    return ScanStep(LITERAL_OPENERS.get(current.character, ScanState.CODE), (current,), 1)


def step_block_comment(characters: Sequence[SourceCharacter], index: int) -> ScanStep:
    """Return the step at index in a block comment: nothing is kept, `*/` ends it."""
    if pair_text(characters, index) == "*/":
        return ScanStep(ScanState.CODE, (), 2)
    return ScanStep(ScanState.BLOCK_COMMENT, (), 1)


def step_line_comment(characters: Sequence[SourceCharacter], index: int) -> ScanStep:
    """Return the step at index in a line comment: only the newline that ends it is kept."""
    current = characters[index]
    if current.character == "\n":
        return ScanStep(ScanState.CODE, (current,), 1)
    return ScanStep(ScanState.LINE_COMMENT, (), 1)


def step_literal(state: ScanState, characters: Sequence[SourceCharacter], index: int) -> ScanStep:
    """Return the step at index in the literal state (value: its closing quote); all is kept.

    A backslash keeps the next character (not a newline); the closing quote or a newline ends it.
    """
    current = characters[index]
    following = characters[index + 1 : index + 2]
    if current.character == "\\" and following and following[0].character != "\n":
        return ScanStep(state, (current, following[0]), 2)
    if current.character in (state.value, "\n"):
        return ScanStep(ScanState.CODE, (current,), 1)
    return ScanStep(state, (current,), 1)


def take_step(state: ScanState, characters: Sequence[SourceCharacter], index: int) -> ScanStep:
    """Return the step at index of the step function of the state."""
    if state is ScanState.CODE:
        return step_code(characters, index)
    if state is ScanState.BLOCK_COMMENT:
        return step_block_comment(characters, index)
    if state is ScanState.LINE_COMMENT:
        return step_line_comment(characters, index)
    return step_literal(state, characters, index)


def strip_comments(characters: Sequence[SourceCharacter]) -> list[SourceCharacter]:
    """Replace each comment by one blank, outside string and character literals (phase 3).

    A block comment drops its newlines, so the logical line goes on after it. Returns the
    characters left of the phase 2 characters given; a blank has the line of its comment start.
    """
    kept: list[SourceCharacter] = []
    state = ScanState.CODE
    index = 0
    while index < len(characters):
        step = take_step(state, characters, index)
        kept.extend(step.kept)
        state = step.state
        index += step.consumed
    return kept


def join_lines(characters: Sequence[SourceCharacter]) -> tuple[LogicalLine, ...]:
    """Join the phase 3 characters into logical lines (newlines dropped) at each newline.

    Each line, the last one also without a newline, has the physical line of its first character.
    """
    lines: list[LogicalLine] = []
    pending: list[str] = []
    start: int | None = None
    for item in characters:
        if start is None:
            start = item.line
        if item.character == "\n":
            lines.append(LogicalLine(start, "".join(pending)))
            pending, start = [], None
        else:
            pending.append(item.character)
    if start is not None:
        lines.append(LogicalLine(start, "".join(pending)))
    return tuple(lines)


def logical_lines(text: str) -> tuple[LogicalLine, ...]:
    """Return the logical lines of text after C99 phases 1 to 3, each with its first line."""
    return join_lines(strip_comments(splice_lines(replace_trigraphs(text))))


def find_directives(path: str, text: str) -> SourceFile:
    """Return the include directives of text, the source of path, in line order."""
    directives: list[Directive] = []
    for line in logical_lines(text):
        match = DIRECTIVE.match(line.text)
        if match is not None:
            directives.append(Directive(line.number, line.text, match.group(1)))
    return SourceFile(path, tuple(directives))


def quoted_name(rest: str) -> str | None:
    """Return the name of rest (the text after `include`) of form `"<name>.h"`, else None."""
    match = QUOTED.match(rest)
    return match.group(1) if match else None


def quoted_names(source: SourceFile) -> frozenset[str]:
    """Return the distinct quoted header names of the directives of source."""
    names = (quoted_name(directive.rest) for directive in source.directives)
    return frozenset(name for name in names if name is not None)


def is_allowed(rest: str, found_headers: frozenset[str]) -> bool:
    """Return whether rest (after `include`) names one of found_headers or a system header."""
    name = quoted_name(rest)
    if name is not None:
        return name in found_headers
    match = ANGLED.match(rest)
    return match is not None and match.group(1) in SYSTEM_HEADERS


def check_source(source: SourceFile, found_headers: frozenset[str]) -> FileResult:
    """Return the directives of source not allowed with found_headers, and the directive count."""
    rejected = (item for item in source.directives if not is_allowed(item.rest, found_headers))
    return FileResult(source.path, tuple(rejected), len(source.directives))


def report(outcome: Sequence[FileResult] | InputError, directories: Sequence[str]) -> Report:
    """Form the output lines and the exit status of a run.

    outcome is the result of every file in command line order or the input error that ended the
    run, directories the allowed header directories as given. Returns the lines and exit status.
    """
    # A path is printed as the caller gives it (make core-portable: relative to the root).
    if isinstance(outcome, InputError):
        return Report((f"ERROR include_check: {outcome}",), ExitCode.INPUT_ERROR)
    fails = tuple(
        f"FAIL {result.path}:{finding.number}: {finding.text.strip()}"
        for result in outcome
        for finding in result.findings
    )
    if fails:
        summary = f"include_check: {len(fails)} finding(s) in {len(outcome)} file(s)"
        return Report((*fails, summary), ExitCode.FINDINGS)
    count = sum(result.include_count for result in outcome)
    shown = " ".join(directories) or "no directory"
    headers = " ".join(f"<{header}>" for header in SYSTEM_HEADERS)
    summary = (
        f"include_check: {len(outcome)} file(s), {count} include line(s), only {shown} and "
        f"{headers}"
    )
    return Report((summary,), ExitCode.PASS)


def read_source(path: str) -> str:
    """Read one source file as UTF-8 text; raises InputError if unreadable or not UTF-8."""
    try:
        with open(path, encoding="utf-8") as source:
            return source.read()
    except (OSError, UnicodeDecodeError) as error:
        raise InputError(f"cannot read {path}: {error}") from error


def existing_headers(names: frozenset[str], header_directories: Sequence[str]) -> frozenset[str]:
    """Return the found headers: the names that are a file in at least one header directory."""
    return frozenset(
        name
        for name in names
        if any(os.path.isfile(os.path.join(directory, name)) for directory in header_directories)
    )


def run_checks(arguments: Arguments) -> tuple[FileResult, ...]:
    """Check the arguments, then read and check each file in command line order.

    The headers a file names are looked up right after it is read. Returns the result of every
    file. Raises InputError for no file, then for the first --dir that is not a directory, then for
    the first unreadable file.
    """
    if not arguments.files:
        raise InputError("no file")
    for directory in arguments.header_directories:
        if not os.path.isdir(directory):
            raise InputError(f"no directory {directory}")
    results: list[FileResult] = []
    for path in arguments.files:
        source = find_directives(path, read_source(path))
        found = existing_headers(quoted_names(source), arguments.header_directories)
        results.append(check_source(source, found))
    return tuple(results)


def parse_arguments(argv: Sequence[str] | None) -> Arguments:
    """Parse argv (None: sys.argv); argparse ends the run on a usage error (2) or --help (0)."""
    parser = argparse.ArgumentParser(description="Include whitelist of core/ and lib/.")
    parser.add_argument("--dir", action="append", default=[], help="allowed header directory")
    parser.add_argument("files", nargs="*")
    namespace = parser.parse_args(argv)
    return Arguments(tuple(namespace.dir), tuple(namespace.files))


def main(argv: Sequence[str] | None = None) -> int:
    """Run the check on argv (None: sys.argv), print the report; returns the exit status.

    Raises SystemExit from argparse for --help (0) or a usage error (2).
    """
    arguments = parse_arguments(argv)
    outcome: tuple[FileResult, ...] | InputError
    try:
        outcome = run_checks(arguments)
    except InputError as error:
        outcome = error
    result = report(outcome, arguments.header_directories)
    for line in result.lines:
        print(line)
    return int(result.exit_code)


if __name__ == "__main__":
    sys.exit(main())
