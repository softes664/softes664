# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Closed references in the public files (public_check.py), rule `closed-reference`.

A public file names no document that a reader of the public copy cannot open and no history of the
development. The patterns of such references are in tools/config/closed-references.txt, in the form
of the other pattern files but case-sensitive. Every line of every text file of the set is matched.
Not scanned: the pattern file itself (exempt from this rule only), the copied Unity sources, link
targets, binary files and files that are not UTF-8 (a finding of public_check_scan).
"""

from __future__ import annotations

from collections.abc import Callable, Mapping, Sequence
from typing import Final

from public_check_findings import Finding
from public_check_patterns import PatternLine
from public_check_scan import UNITY, is_binary
from public_check_tree import FileData

CLOSED_REFERENCES: Final = "tools/config/closed-references.txt"
RULE: Final = "closed-reference"


def in_scope(path: str) -> bool:
    """Return True for a file this rule scans: neither the pattern file nor a file of Unity."""
    return path != CLOSED_REFERENCES and not path.startswith(UNITY)


def text_lines(data: bytes) -> list[str]:
    """Return the lines of a text file; none for a binary file or one that is not UTF-8."""
    if is_binary(data):
        return []
    try:
        return data.decode("utf-8").split("\n")
    except UnicodeDecodeError:
        return []


def closed_reference_findings(
    files: Mapping[str, FileData], patterns: Sequence[PatternLine], shown: Callable[[str], str]
) -> list[Finding]:
    """Return a finding for every line of the set and every pattern that matches it."""
    return [
        Finding(f"{shown(path)}:{number}", RULE, f"{CLOSED_REFERENCES}:{pattern.line}")
        for path, (is_link, data) in files.items()
        if in_scope(path) and not is_link
        for number, line in enumerate(text_lines(data), start=1)
        for pattern in patterns
        if pattern.regex.search(line)
    ]
