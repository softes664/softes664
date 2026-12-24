# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the gitleaks step of public_check.py, with the fake and the real gitleaks.

Run by `make test-tools` (discover in this folder); fixture tree, runner and the fake gitleaks
in test_public_check_base.py. The real gitleaks test is skipped when it is not installed; its key
is built by concatenation, so no file of the repository holds it.
"""

from __future__ import annotations

import os
import shutil
import unittest
from pathlib import Path
from unittest import mock

from test_public_check_base import TreeCase


class Gitleaks(TreeCase):
    """gitleaks runs on a copy of the set with fixed flags, its findings never show the secret."""

    def test_flags_config_and_staged_set(self) -> None:
        """Run `gitleaks dir` with the fixed flags, default rules, an empty ignore file."""
        self.make_tree()
        self.assert_passes()
        args = self.gitleaks_log.read_text().split()
        self.assertEqual(args[0], "dir")
        for flag in ("--redact", "--ignore-gitleaks-allow", "--no-banner"):
            self.assertIn(flag, args)
        self.assertEqual(args[args.index("--report-format") + 1], "json")
        for option in ("--config", "--gitleaks-ignore-path", "--report-path"):
            self.assertNotIn(str(self.root), args[args.index(option) + 1])
        self.assertNotIn(str(self.root), args[-1])
        config = Path(str(self.gitleaks_log) + ".config").read_text()
        self.assertIn("useDefault = true", config)
        self.assertEqual(Path(str(self.gitleaks_log) + ".ignore").read_text().strip(), "0")
        self.assertEqual(
            sorted(self.staged_files()),
            [
                "./LICENSE", "./NOTICE", "./public-paths.txt", "./src/a.c", "./src/run.sh",
                "./tests/unity/LICENSE.txt", "./tests/unity/unity.c",
                "./tools/config/closed-references.txt", "./tools/config/leak-patterns.txt",
            ],
        )  # fmt: skip

    def test_finding_fails(self) -> None:
        """Fail on a gitleaks finding, shown without the secret."""
        self.make_tree()
        with mock.patch.dict(os.environ, {"FAKE_GITLEAKS_FIND": "src/a.c"}):
            output = self.assert_finding("src/a.c:3 gitleaks (fake-rule)")
        self.assertNotIn("REDACTED", output)

    def test_not_installed(self) -> None:
        """Skip gitleaks with a notice when it is not installed."""
        self.make_tree()
        with mock.patch.dict(os.environ, {"GITLEAKS": str(self.tmp / "no-gitleaks")}):
            output = self.assert_passes()
        self.assertIn("public-check: gitleaks SKIPPED (not installed)", output)

    def test_no_gitleaks_option(self) -> None:
        """Skip gitleaks with a notice on --no-gitleaks, without running it."""
        self.make_tree()
        output = self.assert_passes("--no-gitleaks")
        self.assertFalse(self.gitleaks_log.exists())
        self.assertIn("public-check: gitleaks SKIPPED (--no-gitleaks)", output)


class GitleaksReport(TreeCase):
    """A gitleaks result that cannot be used is one finding; report rows are shown safely."""

    def run_fake(self, status: int, report: str) -> str:
        """Return the output of a run with the fake's exit *status* and *report* ("-": none)."""
        self.make_tree()
        with mock.patch.dict(
            os.environ, {"FAKE_GITLEAKS_EXIT": str(status), "FAKE_GITLEAKS_REPORT": report}
        ):
            return self.run_tool().output

    def test_unusable_results(self) -> None:
        """Find an unknown exit status, a missing or bad report, rows against the status."""
        for status, report in ((2, "[]"), (0, "-"), (1, "{"), (0, '[{"File": "x"}]'), (1, "{}")):
            with self.subTest(status=status, report=report):
                shutil.rmtree(self.root, True)
                output = self.run_fake(status, report)
                self.assertIn(f"gitleaks gitleaks (no usable result, exit {status})", output)
                self.assertIn("public-check: FAILED", output)

    def test_empty_report_is_no_leak(self) -> None:
        """Pass an empty report file with exit status 0."""
        output = self.run_fake(0, "")
        self.assertIn("public-check: OK", output)

    def test_row_outside_the_copy(self) -> None:
        """Show a path outside the copy as given, line 0 for a bad line, '?' for odd characters."""
        row = '[{"RuleID": "bad rule!", "StartLine": "x", "File": "/elsewhere/key.txt"}]'
        output = self.run_fake(1, row)
        self.assertIn("/elsewhere/key.txt:0 gitleaks (bad?rule?)", output.splitlines())

    def test_relative_row_without_rule_or_line(self) -> None:
        """Take a relative path as inside the copy; no rule is '?', a null line is line 0."""
        output = self.run_fake(1, '[{"File": "src/a.c", "StartLine": null}]')
        self.assertIn("src/a.c:0 gitleaks (?)", output.splitlines())


@unittest.skipUnless(shutil.which("gitleaks"), "gitleaks is not installed")
class RealGitleaks(TreeCase):
    """The installed gitleaks finds a planted key with its default rules."""

    def test_real_gitleaks(self) -> None:
        """Find an AWS key by the rule aws-access-token, never showing the key."""
        os.environ.pop("GITLEAKS")
        key = "AKIA" + "Z7Q2R3T4U5V6W7X3"
        self.make_tree(files={"src/key.txt": f'one\naws = "{key}"\n'})
        output = self.assert_finding("src/key.txt:2 gitleaks (aws-access-token)")
        self.assertNotIn(key, output)


if __name__ == "__main__":
    unittest.main()
