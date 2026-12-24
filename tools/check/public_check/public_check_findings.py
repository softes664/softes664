# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Findings, refusals and hidden names of the public check (public_check.py).

A finding is one output line `where RULE (reference)`; it never holds the text a pattern matched.
A refusal stops the check: the input cannot be checked, the message names the cause in one line.
hidden() is the stand-in of a text that must not be shown, such as a path segment that matches a
pattern or a path named in a refusal.
"""

from __future__ import annotations

import hashlib
from dataclasses import dataclass
from typing import Final

# Hex digits of the SHA-256 shown for a hidden text: enough to tell names apart in a report line.
HIDDEN_DIGITS: Final = 12


class RefusalError(Exception):
    """The check cannot run on this input: the message names the cause in one line."""


@dataclass(frozen=True)
class Finding:
    """One finding: where it is (path, path:line or a name), its rule and an optional reference."""

    where: str
    rule: str
    reference: str | None = None

    def line(self) -> str:
        """Return the report line `where RULE (reference)`, without the reference when empty."""
        return f"{self.where} {self.rule}" + (f" ({self.reference})" if self.reference else "")


def hidden(text: str) -> str:
    """Return the stand-in `<sha256:...>` of a text that must not be shown."""
    digest = hashlib.sha256(text.encode("utf-8", "surrogateescape")).hexdigest()
    return "<sha256:" + digest[:HIDDEN_DIGITS] + ">"
