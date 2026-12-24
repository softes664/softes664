# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the comparer of the table cross-check, es_table_cross_judge.py (make test-tools).

The comparer judges fake program results against a manifest of every class (ok, max, region,
idle, idlehold): one mutated manifest entry of each class fails; a rejected status with the
expected rule, a missing or an extra result fails; the K and J of every result are compared with
the model; a rejected class without CODE and an unknown class fail. The parsers read the manifest
(blank lines skipped) and the program output and refuse malformed or doubled lines (ValueError).
Also: the report of a judgement. Run by unittest discover in this folder (on the import path).
"""

from __future__ import annotations

import unittest
from collections.abc import Mapping
from typing import Final

import es_table_cross_judge as judging
from es_table_cross_judge import Entry, Result

# ES_CFG_RC_REJECTED (-1) as the program prints it.
REJECTED: Final = 0xFFFFFFFF

# Manifest of the generator (classes ok, max, region, idle, idlehold).
MANIFEST: Final = (
    Entry("good.bin", "ok", None, None),
    Entry("max_tx.bin", "max", None, None),
    Entry("region.bin", "region", 0x132, 0),
    Entry("bad_vl_lmax.bin", "idle", 0x161, 0x10000),
    Entry("zero.bin", "idlehold", 0x111, 0),
)

Runs = Mapping[str, Mapping[str, Result]]


def passing_results() -> dict[str, Result]:
    """Return the results of a passing run of MANIFEST: (status, rule, detail) per table."""
    return {
        "good.bin": Result(0, 0, 0),
        "max_tx.bin": Result(0, 0, 0),
        "region.bin": Result(REJECTED, 0x132, 0),
        "bad_vl_lmax.bin": Result(REJECTED, 0x161, 0x10000),
        "zero.bin": Result(REJECTED, 0x111, 0),
    }


def runs_of(
    results: Mapping[str, Result], manifest: tuple[Entry, ...] = MANIFEST
) -> dict[str, dict[str, Result]]:
    """Return results split into the program runs by the target of each table's class.

    A name not in the manifest goes into the SABRE Lite run.
    """
    target_of = {entry.name: judging.TARGET_OF.get(entry.expect, "sabrelite") for entry in manifest}
    runs: dict[str, dict[str, Result]] = {}
    for name, result in results.items():
        runs.setdefault(target_of.get(name, "sabrelite"), {})[name] = result
    return runs


class JudgeTest(unittest.TestCase):
    """failures() on fake results."""

    def test_mutated_entry_of_each_class_fails(self) -> None:
        """One manifest entry changed per class: the same results no longer match it."""
        mutations = {
            "ok": Entry("good.bin", "ok", 0x123, 0),  # ok with a code
            "max": Entry("max_tx.bin", "idle", 0x190, 0),  # max made a rejection
            "region": Entry("region.bin", "region", 0x133, 0),  # other code
            "idle": Entry("bad_vl_lmax.bin", "idle", 0x161, 0),  # other detail
            "idlehold": Entry("zero.bin", "idlehold", 0x110, 0),  # other code
        }
        for manifest_class, mutated in mutations.items():
            with self.subTest(cls=manifest_class):
                manifest = tuple(
                    mutated if entry.name == mutated.name else entry for entry in MANIFEST
                )
                fails = judging.failures(manifest, runs_of(passing_results(), manifest))
                self.assertEqual(1, len(fails), fails)
                self.assertIn(mutated.name, fails[0])

    def test_rejected_status_with_pass_rule_fails(self) -> None:
        """Status and rule must agree: REJECTED needs the manifest code, OK needs rule 0."""
        results = passing_results()
        results["region.bin"] = Result(0, 0x132, 0)
        self.assertEqual(1, len(judging.failures(MANIFEST, runs_of(results))))

    def test_missing_and_extra_results_fail(self) -> None:
        """A missing result fails, as does a result of a table not in the manifest."""
        results = passing_results()
        del results["zero.bin"]
        self.assertEqual(1, len(judging.failures(MANIFEST, runs_of(results))))
        results = passing_results()
        results["other.bin"] = Result(0, 0, 0)
        self.assertEqual(1, len(judging.failures(MANIFEST, runs_of(results))))

    def test_derived_values_compared(self) -> None:
        """A passing table with expected (K, J_A, J_B): equal values pass, one different fails.

        A rejected table needs K and J 0 (the values are invalid).
        """
        entry = Entry("good.bin", "ok", None, None, (64, 169760, 40000))
        runs: Runs = {"sabrelite": {"good.bin": Result(0, 0, 0, 64, 169760, 40000)}}
        self.assertEqual([], judging.failures([entry], runs))
        for changed in ((63, 169760, 40000), (64, 169761, 40000), (64, 169760, 40001)):
            with self.subTest(changed=changed):
                runs = {"sabrelite": {"good.bin": Result(0, 0, 0, *changed)}}
                fails = judging.failures([entry], runs)
                self.assertEqual(1, len(fails), fails)
                self.assertIn("expected k=64 j_a=169760 j_b=40000", fails[0])
        entry = Entry("zero.bin", "idlehold", 0x111, 0)
        for changed in ((1, 0, 0), (0, 1, 0), (0, 0, 1)):
            with self.subTest(changed=changed):
                runs = {"sabrelite": {"zero.bin": Result(REJECTED, 0x111, 0, *changed)}}
                self.assertEqual(1, len(judging.failures([entry], runs)))

    def test_rejected_class_without_code_fails(self) -> None:
        """A rejected class needs CODE and DETAIL in the manifest, whatever the result."""
        manifest = [Entry("zero.bin", "idle", None, None)]
        runs = {"sabrelite": {"zero.bin": Result(REJECTED, 0x111, 0)}}
        self.assertEqual(
            ["zero.bin (idle): class idle without CODE in the manifest"],
            judging.failures(manifest, runs),
        )

    def test_unknown_class_fails(self) -> None:
        """An entry of a class that is not in the class map fails."""
        manifest = [Entry("good.bin", "maybe", None, None)]
        runs = {"sabrelite": {"good.bin": Result(0, 0, 0)}}
        self.assertEqual(1, len(judging.failures(manifest, runs)))


class ParseTest(unittest.TestCase):
    """parse_manifest() and parse_output()."""

    def test_manifest(self) -> None:
        """Comment and empty lines are skipped; '-' gives no code and detail."""
        text = (
            "# FILE EXPECT CODE DETAIL\n# max: pure check\n"
            "good.bin ok - -\nbad_vl_lmax.bin idle 0x161 0x00010000\n\n"
        )
        self.assertEqual(
            [
                Entry("good.bin", "ok", None, None),
                Entry("bad_vl_lmax.bin", "idle", 0x161, 0x10000),
            ],
            judging.parse_manifest(text),
        )

    def test_manifest_malformed(self) -> None:
        """A short line, one '-' only, a code not hexadecimal and a doubled name are refused."""
        for text in (
            "good.bin ok -\n",
            "good.bin idle 0x161\n",
            "good.bin idle x 0\n",
            "good.bin ok - -\ngood.bin ok - -\n",
        ):
            with self.subTest(text=text), self.assertRaises(ValueError):
                judging.parse_manifest(text)

    def test_manifest_code_without_detail(self) -> None:
        """CODE and DETAIL are both '-' or both hexadecimal."""
        for text in ("good.bin idle - 0x161\n", "good.bin idle 0x161 -\n"):
            with self.subTest(text=text), self.assertRaises(ValueError) as caught:
                judging.parse_manifest(text)
            self.assertEqual(
                f"manifest line '{text.strip()}': CODE and DETAIL not both '-'",
                str(caught.exception),
            )

    def test_output_malformed(self) -> None:
        """Short values, too few values, a bad digit and a doubled name are refused."""
        zeros = " 0x00000000 0x00000000 0x00000000"
        for text in (
            "good.bin 0x0 0x0\n",
            "good.bin 0 0 0\n",
            "good.bin 0x00000000 0x0000000g 0x00000000" + zeros + "\n",
            "good.bin 0x00000000 0x00000000 0x00000000\n",
            "a.bin 0x00000000 0x00000000 0x00000000" + zeros + "\n"
            "a.bin 0x00000000 0x00000000 0x00000000" + zeros + "\n",
        ):
            with self.subTest(text=text), self.assertRaises(ValueError):
                judging.parse_output(text)


class ReportTest(unittest.TestCase):
    """report() of a judgement: one line per table, the other texts, the count and the verdict."""

    def test_report_lines(self) -> None:
        """A passed and a failed table, one other text: FAIL, exit 1; nothing failed: PASS."""
        judgement = judging.Judgement(
            [
                judging.Verdict(MANIFEST[0], None),
                judging.Verdict(Entry("x.bin", "maybe", 1, 0), "r"),
            ],
            ["stray"],
        )
        result = judging.report(MANIFEST[:2], judgement)
        self.assertEqual(
            (
                "es_table_cross: good.bin (ok, sabrelite): PASS",
                "es_table_cross: x.bin (maybe, ?): FAIL r",
                "es_table_cross: stray",
                "es_table_cross: 2 table(s), 1 failed",
                "es_table_cross: FAIL",
            ),
            result.lines,
        )
        self.assertEqual(judging.ExitCode.FAILED, result.exit_code)
        passed = judging.report(
            MANIFEST[:1], judging.Judgement([judging.Verdict(MANIFEST[0], None)], [])
        )
        self.assertEqual("es_table_cross: PASS", passed.lines[-1])
        self.assertEqual(judging.ExitCode.PASS, passed.exit_code)


if __name__ == "__main__":
    unittest.main()
