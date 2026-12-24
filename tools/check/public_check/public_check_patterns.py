# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Pattern files and text scans of the public check (public_check.py).

A pattern file holds one grep -E expression per line, '#' starts a comment line; it is matched as in
the C locale (ASCII only), case-insensitively but for closed-references.txt (public_check_closed).
The POSIX classes of POSIX_CLASSES are translated, any other `[:name:]` is refused. The scans
of one text: the open patterns of leak-patterns.txt, the closed patterns, Cyrillic letters
(U+0400..U+052F) and the trademark word, case-insensitive.
"""

from __future__ import annotations

import re
from collections.abc import Iterator
from dataclasses import dataclass
from types import MappingProxyType
from typing import Final, NamedTuple

from public_check_findings import RefusalError, hidden

OPEN_PATTERNS: Final = "tools/config/leak-patterns.txt"

# POSIX bracket classes of grep -E (POSIX.1-2017 XBD 9.3.5) in the C locale, in Python's form.
POSIX_CLASSES: Final = MappingProxyType(
    {
        "alpha": "a-zA-Z",
        "digit": "0-9",
        "alnum": "a-zA-Z0-9",
        "upper": "A-Z",
        "lower": "a-z",
        "space": r" \t\n\r\f\v",
        "blank": r" \t",
        "punct": r"!-/:-@\[-`{-~",
        "print": r" -~",
        "graph": r"!-~",
        "cntrl": r"\x00-\x1f\x7f",
        "xdigit": "0-9A-Fa-f",
    }
)
POSIX_CLASS_RE: Final = re.compile(r"\[:([A-Za-z]+):\]")

# The trademark word, built from its code points so that no file holds it.
TRADEMARK_RE: Final = re.compile(
    "".join(chr(code) for code in (0x41, 0x46, 0x44, 0x58)), re.IGNORECASE
)
CYRILLIC_RE: Final = re.compile("[" + chr(0x0400) + "-" + chr(0x052F) + "]")


class PatternLine(NamedTuple):
    """One pattern of a pattern file: its line number and its compiled expression."""

    line: int
    regex: re.Pattern[str]


class Hit(NamedTuple):
    """One scan a text fails: the rule and the pattern line it names (None for the fixed scans)."""

    rule: str
    reference: str | None


class TextLine(NamedTuple):
    """One line of a pattern file: its number and its text without a trailing CR."""

    number: int
    text: str


def content_lines(text: str) -> Iterator[TextLine]:
    """Yield the lines of a pattern file that are neither empty nor '#' comments."""
    for number, raw in enumerate(text.split("\n"), start=1):
        line = raw.rstrip("\r")
        if line != "" and not line.startswith("#"):
            yield TextLine(number, line)


def posix_class(match: re.Match[str]) -> str:
    """Return the Python form of one POSIX bracket class; raise ValueError for another name."""
    if match.group(1) not in POSIX_CLASSES:
        raise ValueError("POSIX class")
    return POSIX_CLASSES[match.group(1)]


def compile_pattern(text: str, ignore_case: bool = True) -> re.Pattern[str]:
    """Compile one grep -E pattern, ASCII as in the C locale, case-insensitive by default.

    POSIX bracket classes are translated; another class name raises ValueError, an expression
    that does not compile raises re.error.
    """
    flags = re.ASCII | re.IGNORECASE if ignore_case else re.ASCII
    return re.compile(POSIX_CLASS_RE.sub(posix_class, text), flags)


def parse_patterns(text: str, label: str, ignore_case: bool = True) -> list[PatternLine]:
    """Return the patterns of a pattern file's text; raise RefusalError naming *label*:line."""
    patterns = []
    for line in content_lines(text):
        try:
            patterns.append(PatternLine(line.number, compile_pattern(line.text, ignore_case)))
        except ValueError:
            names = " ".join(f"[:{name}:]" for name in POSIX_CLASSES)
            raise RefusalError(f"{label}:{line.number}: a POSIX class other than {names}") from None
        except re.error:
            raise RefusalError(f"{label}:{line.number}: the pattern does not compile") from None
    return patterns


@dataclass(frozen=True)
class Scanner:
    """The text scans: open patterns, closed patterns, Cyrillic letters, the trademark word."""

    open_patterns: tuple[PatternLine, ...]
    closed_patterns: tuple[PatternLine, ...]
    closed_label: str

    def hits(self, text: str, with_open: bool = True) -> list[Hit]:
        """Return a hit for every scan *text* fails; *with_open* False skips the open patterns."""
        found = []
        if with_open:
            found += [
                Hit("open-pattern", f"{OPEN_PATTERNS}:{pattern.line}")
                for pattern in self.open_patterns
                if pattern.regex.search(text)
            ]
        found += [
            Hit("closed-pattern", f"{self.closed_label}:{pattern.line}")
            for pattern in self.closed_patterns
            if pattern.regex.search(text)
        ]
        if CYRILLIC_RE.search(text):
            found.append(Hit("cyrillic", None))
        if TRADEMARK_RE.search(text):
            found.append(Hit("trademark", None))
        return found

    def shown(self, path: str) -> str:
        """Return *path* with each segment that fails a scan (or the whole path) hidden."""
        masked = "/".join(
            hidden(segment) if self.hits(segment) else segment for segment in path.split("/")
        )
        return hidden(path) if self.hits(masked) else masked
