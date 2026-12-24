# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Scans of the file set and the licence check of the public check (public_check.py).

Scans: every relative path name, every symbolic link target and every text line, by the scanner
of public_check_patterns. The open patterns skip the check's own files, which hold them or plant
hits (OWN_FILES); the other scans cover all files. A file with a NUL byte in its first 8 KB is
binary: the text scans skip it, the summary counts it. Any other file that is not valid UTF-8 is a
finding NOT-UTF8 (path only), not scanned line by line.
Licence: LICENSE and NOTICE in the set, each a regular file that is not empty; each own source
file (.c .h .S .py .sh .mk .ld .awk .toml, Makefile) outside NO_SPDX_FOLDERS starts
with the three header lines HEADER_TEXTS in this order, exactly in the form of its kind:
C_HEADER for .c .h .S .ld, else HASH_HEADER (after a shebang line); the copied compiler-rt vectors
(OTHER_HOLDER_FILES) have instead a comment line with their own SPDX expression in their first 3
lines; the tests/unity/ sources carry the MIT licence (SPDX line or text) in their first 30 lines,
tests/unity/LICENSE.txt is in the set. Other text files are not checked here (review).
"""

from __future__ import annotations

import re
from collections.abc import Callable, Mapping
from dataclasses import dataclass
from typing import Final

from public_check_findings import Finding
from public_check_patterns import OPEN_PATTERNS, Scanner
from public_check_tree import FileData

OWN_FILES: Final = (
    OPEN_PATTERNS,
    "tools/check/public_check/public_check.py",
    "tools/check/public_check/test_public_check.py",
)

# A NUL byte within the first 8 KB marks a binary file.
BINARY_PROBE_BYTES: Final = 8192
SOURCE_SUFFIXES: Final = (".c", ".h", ".S", ".py", ".sh", ".mk", ".ld", ".awk", ".toml")
SOURCE_NAMES: Final = ("Makefile",)
NO_SPDX_FOLDERS: Final = ("tests/unity/", "tools/check/trace_check/testdata/")
UNITY: Final = "tests/unity/"
UNITY_LICENSE: Final = "tests/unity/LICENSE.txt"
LICENCE_FILES: Final = ("LICENSE", "NOTICE")
COMMENT_RE: Final = re.compile(r"[ \t]*(#|//|/\*|\*)")
# The REUSE header of an own file: copyright holder, licence, project.
HEADER_TEXTS: Final = (
    "SPDX-FileCopyrightText: 2026 Konstantin Tarandevich",
    "SPDX-License-Identifier: Apache-2.0",
    "softes664: ARINC 664 Part 7 End System",
)
C_SUFFIXES: Final = (".c", ".h", ".S", ".ld")
C_HEADER: Final = (f"/* {HEADER_TEXTS[0]}", f" * {HEADER_TEXTS[1]}", f" * {HEADER_TEXTS[2]} */")
HASH_HEADER: Final = tuple(f"# {text}" for text in HEADER_TEXTS)
# Files of another copyright holder: their own SPDX line only (their header names the source).
OTHER_HOLDER_FILES: Final = {
    "tests/lib/udiv_vectors_compiler_rt.h": (
        "SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception"
    ),
}
MIT_RE: Final = re.compile(
    r"SPDX-License-Identifier:\s*MIT\b|\bMIT License\b|Permission is hereby granted"
)
# Lines searched: the SPDX line may follow a shebang and a comment opener; the MIT text is longer.
SPDX_LINES: Final = 3
MIT_LINES: Final = 30


@dataclass(frozen=True)
class ScanResult:
    """The findings of the scans of a file set and the number of binary files skipped."""

    findings: tuple[Finding, ...]
    binary_count: int


def is_binary(data: bytes) -> bool:
    """Return True for the data of a binary file: a NUL byte in its first BINARY_PROBE_BYTES."""
    return b"\0" in data[:BINARY_PROBE_BYTES]


def text_findings(path: str, data: bytes, shown: str, scanner: Scanner) -> list[Finding]:
    """Return the findings of the text lines of one file that is not binary (NOT-UTF8 whole)."""
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError:
        return [Finding(shown, "NOT-UTF8")]
    with_open = path not in OWN_FILES
    return [
        Finding(f"{shown}:{number}", hit.rule, hit.reference)
        for number, line in enumerate(text.split("\n"), start=1)
        for hit in scanner.hits(line, with_open)
    ]


def scan_files(files: Mapping[str, FileData], scanner: Scanner) -> ScanResult:
    """Scan the path names, link targets and text lines of the set, in its order."""
    findings: list[Finding] = []
    binary_count = 0
    for path, (is_link, data) in files.items():
        shown = scanner.shown(path)
        findings += [Finding(shown, hit.rule, hit.reference) for hit in scanner.hits(path)]
        if is_link:
            # Never followed: the stored target text is scanned.
            text = data.decode("utf-8", "surrogateescape")
            findings += [
                Finding(f"{shown} link-target", hit.rule, hit.reference)
                for hit in scanner.hits(text)
            ]
        elif is_binary(data):
            binary_count += 1
        else:
            findings += text_findings(path, data, shown, scanner)
    return ScanResult(tuple(findings), binary_count)


def head_lines(data: bytes, count: int) -> list[str]:
    """Return the first *count* lines of a text file's bytes."""
    return data[:BINARY_PROBE_BYTES].decode("utf-8", "replace").split("\n")[:count]


def is_source(path: str) -> bool:
    """Return True for an own source file kind (SOURCE_SUFFIXES) or a Makefile."""
    name = path.rsplit("/", 1)[-1]
    return name in SOURCE_NAMES or name.endswith(SOURCE_SUFFIXES)


def licence_file_findings(files: Mapping[str, FileData]) -> list[Finding]:
    """Return the findings of LICENSE, NOTICE and, with tests/unity/ files, its LICENSE.txt."""
    findings = []
    for name in LICENCE_FILES:
        if name not in files:
            findings.append(Finding(name, "licence-missing", "not in the public paths"))
        elif files[name].is_link or not files[name].data.strip():
            findings.append(Finding(name, "licence-invalid", "empty or not a regular file"))
    if any(path.startswith(UNITY) for path in files) and UNITY_LICENSE not in files:
        findings.append(Finding(UNITY_LICENSE, "licence-missing", "not in the public paths"))
    return findings


def source_licence_finding(path: str, data: bytes, shown: Callable[[str], str]) -> list[Finding]:
    """Return the finding of one own source file without its licence line (or none)."""
    if path.startswith(UNITY):
        if any(MIT_RE.search(line) for line in head_lines(data, MIT_LINES)):
            return []
        return [Finding(shown(path), "licence-mit", f"no MIT licence in {MIT_LINES} lines")]
    if path.startswith(NO_SPDX_FOLDERS):
        return []
    if path in OTHER_HOLDER_FILES:
        return other_holder_finding(path, data, shown)
    if has_header(path, head_lines(data, len(HEADER_TEXTS) + 1)):
        return []
    return [Finding(shown(path), "header-missing", "the 3 header lines do not start the file")]


def other_holder_finding(path: str, data: bytes, shown: Callable[[str], str]) -> list[Finding]:
    """Return the finding of a file of another holder without its own SPDX line (or none)."""
    expression = OTHER_HOLDER_FILES[path]
    if any(
        COMMENT_RE.match(line) and line.rstrip().endswith(expression)
        for line in head_lines(data, SPDX_LINES)
    ):
        return []
    return [Finding(shown(path), "spdx-missing", f"no line '{expression}' in {SPDX_LINES} lines")]


def has_header(path: str, lines: list[str]) -> bool:
    """Return True when *lines* start with the header form of the kind of *path*.

    C_HEADER for a C, assembly or linker script file; else HASH_HEADER, after a shebang line.
    """
    if path.endswith(C_SUFFIXES):
        return tuple(lines[: len(C_HEADER)]) == C_HEADER
    if lines and lines[0].startswith("#!"):
        lines = lines[1:]
    return tuple(lines[: len(HASH_HEADER)]) == HASH_HEADER


def licence_findings(files: Mapping[str, FileData], shown: Callable[[str], str]) -> list[Finding]:
    """Return the licence findings: LICENSE, NOTICE, header lines, the MIT licence of Unity."""
    findings = licence_file_findings(files)
    for path, (is_link, data) in files.items():
        if is_source(path) and not is_link:
            findings += source_licence_finding(path, data, shown)
    return findings
