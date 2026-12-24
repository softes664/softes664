# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""gitleaks step of the public check (public_check.py).

When gitleaks is installed ($GITLEAKS, default gitleaks on PATH): `gitleaks dir` on a copy of the
file set in a temporary folder (a symbolic link copied as a link), with the default rules from a
configuration of this tool, an empty ignore file, no gitleaks:allow comment and a redacted JSON
report. Each reported secret is a finding `path:line gitleaks (rule)`, never the secret; an exit
status other than 0 or 1, a report that is not a JSON list, or a list that disagrees with the
exit status gives the one finding `gitleaks gitleaks (no usable result, exit N)`.
"""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import tempfile
from collections.abc import Callable, Mapping
from pathlib import Path
from typing import Any, Final

from public_check_findings import Finding
from public_check_tree import FileData

# gitleaks exit statuses: 0 no leak found, 1 leaks found (the default of --exit-code).
EXIT_NO_LEAK: Final = 0
EXIT_LEAKS: Final = 1
# The default rules only, so that no configuration file of the scanned set steers the scan.
CONFIG_TEXT: Final = "[extend]\nuseDefault = true\n"
RULE_UNSAFE_RE: Final = re.compile(r"[^A-Za-z0-9_.-]")


def find_gitleaks() -> str | None:
    """Return the gitleaks binary: $GITLEAKS or gitleaks on PATH; None when missing."""
    return shutil.which(os.environ.get("GITLEAKS") or "gitleaks")


def stage_files(stage: Path, files: Mapping[str, FileData]) -> None:
    """Write a copy of the file set under *stage*; a symbolic link stays a link."""
    for path, (is_link, data) in files.items():
        copy = stage / path
        copy.parent.mkdir(parents=True, exist_ok=True)
        if is_link:
            os.symlink(os.fsdecode(data), copy)
        else:
            copy.write_bytes(data)


def gitleaks_command(gitleaks: str, scratch: Path, stage: Path) -> list[str]:
    """Return the gitleaks command; writes its configuration and ignore file into *scratch*."""
    config = scratch / "gitleaks.toml"
    config.write_text(CONFIG_TEXT)
    ignore = scratch / "gitleaksignore"
    ignore.write_text("")
    report = scratch / "report.json"
    return [
        gitleaks, "dir", "--no-banner", "--redact", "--ignore-gitleaks-allow",
        "--log-level", "warn", "--config", str(config), "--gitleaks-ignore-path", str(ignore),
        "--report-format", "json", "--report-path", str(report), str(stage),
    ]  # fmt: skip


def read_report(report: Path) -> Any:
    """Return the parsed JSON report (an empty file is an empty list); None when unusable."""
    if not report.is_file():
        return None
    try:
        return json.loads(report.read_text() or "[]")
    except ValueError:
        return None


def row_finding(row: Any, stage: Path, shown: Callable[[str], str]) -> Finding:
    """Return the finding of one report row: path relative to the stage, line and rule."""
    real_stage = os.path.realpath(stage)
    path = str(row.get("File", "?"))
    real = os.path.realpath(path if os.path.isabs(path) else os.path.join(stage, path))
    if real == real_stage or real.startswith(real_stage + os.sep):
        path = Path(os.path.relpath(real, real_stage)).as_posix()
    rule = RULE_UNSAFE_RE.sub("?", str(row.get("RuleID", "?")))
    try:
        line = int(row.get("StartLine", 0))
    except (TypeError, ValueError):
        line = 0
    return Finding(f"{shown(path)}:{line}", "gitleaks", rule)


def report_findings(
    returncode: int, rows: Any, stage: Path, shown: Callable[[str], str]
) -> list[Finding]:
    """Return the findings of a gitleaks run on *stage* from its exit status and report rows."""
    if (
        returncode not in (EXIT_NO_LEAK, EXIT_LEAKS)
        or not isinstance(rows, list)
        or (returncode == EXIT_LEAKS) != bool(rows)
    ):
        return [Finding("gitleaks", "gitleaks", f"no usable result, exit {returncode}")]
    return [row_finding(row, stage, shown) for row in rows]


def gitleaks_findings(
    files: Mapping[str, FileData], gitleaks: str, shown: Callable[[str], str]
) -> list[Finding]:
    """Run `gitleaks dir` on a copy of the set: default rules, no ignore file, no allow comment."""
    with tempfile.TemporaryDirectory() as scratch:
        scratch_dir = Path(scratch)
        stage = scratch_dir / "stage"
        stage_files(stage, files)
        command = gitleaks_command(gitleaks, scratch_dir, stage)
        result = subprocess.run(command, capture_output=True, cwd=scratch, check=False)
        rows = read_report(scratch_dir / "report.json")
        return report_findings(result.returncode, rows, stage, shown)
