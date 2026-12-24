# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the whole driver es_table_cross.py with a fake program, run by `make test-tools`.

The fake program (a Python script) answers from a plan and rejects a table checked with the wrong
networks value, so a table run with the target of another class fails. The driver must pass a
passing set, the TX set of --tx (one SABRE Lite run) and the one table of --example, and fail a run
that names a table of the other target and an empty manifest. Input errors (a missing or malformed
manifest, a failing program, malformed program output) exit 2.
Run by unittest discover in this folder (on the import path).
"""

from __future__ import annotations

import contextlib
import io
import json
import os
import stat
import sys
import tempfile
import unittest
from collections.abc import Mapping, Sequence
from types import MappingProxyType
from typing import Final, NamedTuple
from unittest import mock

import es_table_cross as cross

td: Final = cross.td
# ES_CFG_RC_REJECTED (-1) as the program prints it.
REJECTED: Final = 0xFFFFFFFF
# es_table_cross.py module docstring: the exit statuses of the tool.
EXIT_PASS: Final = 0
EXIT_FAILED: Final = 1
EXIT_INPUT_ERROR: Final = 2

# Fake es_table_cross program: for each table file prints the result of the plan (keyed by the
# file name); a table checked with a networks value other than the plan's prints a rejection by
# rule 0x163 instead (a target mismatch the comparer must see); then a passing line for each name
# of the plan's "__extra__" list of the run's networks value (key "1": SABRE Lite run, "3": max
# run; a table of the other target). K, J_A, J_B: the plan's fifth to seventh values when given,
# else 0 (0 also for the target-mismatch rejection). Logs its argument lists.
FAKE: Final = """#!{python}
import json, os, sys
plan = json.load(open(os.environ["FAKE_PLAN"]))
args = sys.argv[1:]
with open(os.environ["FAKE_LOG"], "a") as log:
    log.write(json.dumps(args) + "\\n")
networks = int(args[args.index("--networks") + 1])
files = args[args.index("--region-bytes") + 2:]
for f in files:
    name = os.path.basename(f)
    rc, rule, detail, want_networks = plan[name][:4]
    k, ja, jb = (plan[name][4:] or [0, 0, 0])
    if networks != want_networks:
        rc, rule, detail, k, ja, jb = 0xFFFFFFFF, 0x163, 0, 0, 0, 0
    print(f"{{name}} 0x{{rc:08x}} 0x{{rule:08x}} 0x{{detail:08x}} 0x{{k:08x}} 0x{{ja:08x}} "
          f"0x{{jb:08x}}")
for name in plan.get("__extra__", {{}}).get(str(networks), []):
    print(f"{{name}} 0x00000000 0x00000000 0x00000000 0x00000000 0x00000000 0x00000000")
"""

# Capacities of a small board, message and body elements above the 1026 of good_depth.bin.
MAX_MSG: Final = 1100
MAX_BODY: Final = 1101
GEN_ARGS: Final = (
    "--max-vl 3 --max-port 3 --max-sched 384 "
    f"--max-msg {MAX_MSG} --max-body {MAX_BODY} --region-bytes 4096"
).split()
# The generator arguments of the TX set, capacities in hexadecimal as the make targets pass them.
TX_GEN_ARGS: Final = (
    "--max-vl",
    "0x00001000",
    "--max-port",
    "0x00001000",
    "--max-sched",
    "0x00004000",
    "--region-bytes",
    "0x00100000",
    "--tx",
)
CAPACITY_OPTIONS: Final = ("--max-vl", "--max-port", "--max-sched", "--max-msg", "--max-body")
# Networks value of each target's run: SABRE Lite 1 (network A), MAX_TARGET 3 (A and B).
SABRELITE_NETWORKS: Final = 1
MAX_NETWORKS: Final = 3
PASSING_SABRELITE: Final = [
    "good.bin",
    "good_10.bin",
    "good_k.bin",
    "good_bsp_id.bin",
    "good_depth.bin",
    "good_elements.bin",
    "limit_100_64_29.bin",
    "limit_10_64_92.bin",
    "limit_100_1518_146.bin",
    "limit_10_1518_1256.bin",
]
PASSING_MAX: Final = ["max_tx.bin", "max_rx.bin", "max_ports.bin", "max_rx_ports.bin"]
# Rejected tables of the generator: (rule, detail) of each, all checked with the SABRE Lite target.
REJECTIONS: Final = MappingProxyType(
    {
        "region.bin": (0x132, 0),
        "bad_crc.bin": (0x123, 0),
        "bad_version.bin": (0x121, 0),
        "bad_vl_lmax.bin": (0x161, 0x10000),
        "bad_speed.bin": (0x132, 0),
        "bad_speed1000.bin": (0x132, 0),
        "bad_vl_net_b.bin": (0x163, 0x10000),
        "bad_reserved.bin": (0x133, 0),
        "bad_reserved32.bin": (0x133, 0),
        "bad_late_reaction.bin": (0x157, 0),
        "bad_rx_slots.bin": (0x16B, 0x10000),
        "bad_port_reserved.bin": (0x17B, 0x20000),
        "bad_vl_count.bin": (0x140, 0),
        "bad_port_count.bin": (0x141, 0),
        "bad_sched_count.bin": (0x142, 0),
        "bad_dup_vl_id.bin": (0x168, 0x20000),
        "bad_dup_name.bin": (0x17C, 0x20000),
        "bad_dup_tx_port.bin": (0x17D, 0x20000),
        "bad_dup_rx_port.bin": (0x17E, 0x20000),
        "tx_no_port.bin": (0x198, 0x20000),
        "tx_sap.bin": (0x199, 0x20000),
        "bad_tx_messages.bin": (0x19A, 0),
        "bad_tx_bodies.bin": (0x19A, 1),
        "bad_entry_time.bin": (0x18F, 0x810000),
        "entry_spacing.bin": (0x193, 0x20001),
        "tx_spacing.bin": (0x192, 0x81),
        "limit_100_64_28.bin": (0x192, 0x10000),
        "limit_10_64_91.bin": (0x192, 0x10000),
        "limit_100_1518_145.bin": (0x192, 0x81),
        "limit_10_1518_1255.bin": (0x192, 0x80),
        "bad_rx_room.bin": (0x194, 0x10000),
        "bad_rx_load.bin": (0x195, 0),
        "bad_rx_buffers.bin": (0x196, 0),
        "no_vl.bin": (0x144, 0),
        "zero.bin": (0x111, 0),
    }
)

Plan = Mapping[str, object]


class DriverRun(NamedTuple):
    """The exit status and the stdout of one driver run."""

    status: int
    stdout: str


def derived_of_gen() -> dict[str, list[int]]:
    """Return (K, J_A, J_B) of the passing tables the driver writes with GEN_ARGS.

    The values are the generator's model, es_table_testdata.derived().
    """
    tables = td.tables(
        max_vl=3, max_port=3, max_sched=384, region_bytes=4096, max_msg=MAX_MSG, max_body=MAX_BODY
    )
    return {
        table.name: list(td.derived(table.data, cross.TARGETS[cross.TARGET_OF[table.expect]]))
        for table in tables
        if table.expect in cross.PASSING
    }


def fake_plan() -> dict[str, list[int]]:
    """Return the results of a passing run for the tables of the generator.

    Each with the networks value of the target of its class and the K and J of the passing tables.
    """
    derived = derived_of_gen()
    plan = {name: [0, 0, 0, SABRELITE_NETWORKS, *derived[name]] for name in PASSING_SABRELITE}
    plan.update({name: [0, 0, 0, MAX_NETWORKS, *derived[name]] for name in PASSING_MAX})
    plan.update(
        {
            name: [REJECTED, rule, detail, SABRELITE_NETWORKS]
            for name, (rule, detail) in REJECTIONS.items()
        }
    )
    return plan


def write_manifest(directory: str, text: str | None) -> None:
    """Create directory and write text as its manifest (None: no manifest)."""
    os.makedirs(directory, exist_ok=True)
    if text is not None:
        with open(os.path.join(directory, "tables.txt"), "w", encoding="utf-8") as manifest:
            manifest.write(text)


class DriverTest(unittest.TestCase):
    """main() with the fake program in a temporary directory."""

    directory: str
    program: str
    plan_path: str
    log: str

    def setUp(self) -> None:
        """Write the fake program; its plan and log paths go into the environment."""
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.directory = temporary.name
        self.program = os.path.join(self.directory, "fake_cross")
        self.write_program(FAKE.format(python=sys.executable))
        self.plan_path = os.path.join(self.directory, "plan.json")
        self.log = os.path.join(self.directory, "log.txt")
        environment = mock.patch.dict(
            os.environ, {"FAKE_PLAN": self.plan_path, "FAKE_LOG": self.log}
        )
        environment.start()
        self.addCleanup(environment.stop)

    def write_program(self, text: str) -> None:
        """Write text as the program and make it executable."""
        with open(self.program, "w", encoding="utf-8") as program:
            program.write(text)
        os.chmod(self.program, os.stat(self.program).st_mode | stat.S_IXUSR)

    def run_driver(self, plan: Plan, gen_args: Sequence[str] = GEN_ARGS) -> DriverRun:
        """Run main() with the plan and the generator arguments; returns status and stdout."""
        with open(self.plan_path, "w", encoding="utf-8") as plan_file:
            json.dump(plan, plan_file)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = cross.main(
                ["--program", self.program, "--outdir", os.path.join(self.directory, "tables")]
                + list(gen_args)
            )
        return DriverRun(status, out.getvalue())

    def logged_runs(self) -> list[list[str]]:
        """Return the argument lists of the program runs, in run order."""
        with open(self.log, encoding="utf-8") as log:
            return [json.loads(line) for line in log]

    def assert_capacities(self, args: Sequence[str], values: Sequence[str]) -> None:
        """Assert the values of the five capacity options in the program arguments args."""
        for index, option in enumerate(CAPACITY_OPTIONS):
            self.assertEqual(values[index], args[args.index(option) + 1])

    def assert_counts(self, out: str, tables: int, failed: int, passed: bool) -> None:
        """Assert the count line and the final verdict line of out."""
        self.assertIn(f"es_table_cross: {tables} table(s), {failed} failed", out)
        verdict = "es_table_cross: PASS" if passed else "es_table_cross: FAIL"
        self.assertTrue(out.rstrip().endswith(verdict), out)

    def test_passing_run(self) -> None:
        """A passing set: one program run per target, the generator's region size, every table."""
        status, out = self.run_driver(fake_plan())
        self.assertEqual(EXIT_PASS, status, out)
        self.assert_counts(out, 49, 0, passed=True)
        runs = self.logged_runs()
        self.assertEqual(2, len(runs))
        seen: list[str] = []
        for args in runs:
            self.assertEqual("4096", args[args.index("--region-bytes") + 1])
            self.assert_capacities(args, ("3", "3", "384", str(MAX_MSG), str(MAX_BODY)))
            seen += [os.path.basename(f) for f in args[args.index("--region-bytes") + 2 :]]
        self.assertEqual(sorted(fake_plan()), sorted(seen))

    def test_tx_set(self) -> None:
        """--tx: the generator writes its TX tables, checked in one SABRE Lite run.

        Capacities in hexadecimal as the make targets pass them; tx_mem.bin needs about 175
        ports; class ok but tx_no_port.bin (idle 0x198) and tx_sap.bin (idle 0x199); K and J of
        the model.
        """
        tables, _ = td.tx_tables()
        plan: dict[str, object] = {
            table.name: [0, 0, 0, 1, *td.derived(table.data, td.SABRELITE)]
            for table in tables
            if table.expect == "ok"
        }
        plan["tx_no_port.bin"] = [REJECTED, 0x198, 0x20000, 1]
        plan["tx_sap.bin"] = [REJECTED, 0x199, 0x20000, 1]
        status, out = self.run_driver(plan, TX_GEN_ARGS)
        self.assertEqual(EXIT_PASS, status, out)
        self.assertIn("es_table_cross: 8 table(s), 0 failed", out)
        for name in ("tx_100.bin", "tx_10.bin", "tx_gap_100.bin", "tx_gap_10.bin"):
            self.assertIn(f"es_table_cross: {name} (ok, sabrelite): PASS", out)
        for name in ("tx_mem.bin", "tx_acc.bin"):
            self.assertIn(f"es_table_cross: {name} (ok, sabrelite): PASS", out)
        self.assertIn("es_table_cross: tx_no_port.bin (idle, sabrelite): PASS", out)
        self.assertIn("es_table_cross: tx_sap.bin (idle, sabrelite): PASS", out)
        runs = self.logged_runs()
        self.assertEqual(1, len(runs))
        self.assert_capacities(runs[0], ("4096", "4096", "16384", "16384", "16384"))
        plan["tx_mem.bin"] = [REJECTED, 0x174, 0, 1]
        status, out = self.run_driver(plan, TX_GEN_ARGS)
        self.assertEqual(EXIT_FAILED, status, out)
        self.assertIn("es_table_cross: 8 table(s), 1 failed", out)

    def test_example_set(self) -> None:
        """--example: the one table of apps/tx_example, without a manifest, must pass.

        A rejection fails; --example with --tx is a usage error.
        """
        options = [*TX_GEN_ARGS[:-1], "--example"]
        name = "tx_example_table.bin"
        derived = td.derived(td.example_table(td.EXAMPLE), td.SABRELITE)
        status, out = self.run_driver({name: [0, 0, 0, SABRELITE_NETWORKS, *derived]}, options)
        self.assertEqual(EXIT_PASS, status, out)
        self.assertIn(f"es_table_cross: {name} (ok, sabrelite): PASS", out)
        self.assert_counts(out, 1, 0, passed=True)
        self.assertEqual([name], os.listdir(os.path.join(self.directory, "tables")))
        status, out = self.run_driver({name: [REJECTED, 0x192, 1, SABRELITE_NETWORKS]}, options)
        self.assertEqual(EXIT_FAILED, status, out)
        self.assert_counts(out, 1, 1, passed=False)
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            self.run_driver({}, [*options, "--tx"])

    def test_program_derived_values_differ_fails(self) -> None:
        """good_k.bin with K one less, max_rx.bin with J_B one more than the model: both fail."""
        plan = fake_plan()
        self.assertEqual(20, plan["good_k.bin"][4])
        plan["good_k.bin"][4] = 19
        plan["max_rx.bin"][6] += 1
        status, out = self.run_driver(plan)
        self.assertEqual(EXIT_FAILED, status, out)
        self.assertIn("es_table_cross: 49 table(s), 2 failed", out)
        self.assertIn("good_k.bin (ok, sabrelite): FAIL k=19", out)
        self.assertIn("max_rx.bin (max, max): FAIL", out)

    def test_run_naming_a_table_of_the_other_target_fails(self) -> None:
        """Duplicate result: a table of one target also in the run of the other target."""
        for extra, name, run, target in (
            ({"3": ["good.bin"]}, "good.bin", "max", "sabrelite"),
            ({"1": ["max_tx.bin"]}, "max_tx.bin", "sabrelite", "max"),
        ):
            with self.subTest(name=name):
                status, out = self.run_driver({**fake_plan(), "__extra__": extra})
                self.assertEqual(EXIT_FAILED, status, out)
                self.assert_counts(out, 49, 0, passed=False)
                self.assertIn(
                    f"es_table_cross: {name}: result in the {run} run, a table of target {target}",
                    out,
                )

    def test_empty_manifest_fails(self) -> None:
        """A generator that writes a manifest without tables: no program run, FAIL."""

        def empty_main(argv: Sequence[str]) -> int:
            write_manifest(argv[0], "# FILE EXPECT CODE DETAIL\n")
            return 0

        with mock.patch.object(td, "main", empty_main):
            status, out = self.run_driver(fake_plan())
        self.assertEqual(EXIT_FAILED, status, out)
        self.assertIn("es_table_cross: manifest without tables", out)
        self.assertIn("es_table_cross: 0 table(s), 0 failed", out)
        self.assertFalse(os.path.exists(self.log))

    def assert_input_error(self, run: DriverRun, needle: str) -> None:
        """Input error: exit 2, one "ERROR es_table_cross: ..." line naming it, no verdict."""
        self.assertEqual(EXIT_INPUT_ERROR, run.status, run.stdout)
        errors = [
            line for line in run.stdout.splitlines() if line.startswith("ERROR es_table_cross: ")
        ]
        self.assertEqual(1, len(errors), run.stdout)
        self.assertIn(needle, errors[0])
        self.assertNotIn("PASS", run.stdout)
        self.assertNotIn("FAIL", run.stdout)

    def test_program_failure_is_an_input_error(self) -> None:
        """A program run that exits 2 is an input error naming the program and its target."""
        self.write_program(f"#!{sys.executable}\nimport sys\nsys.exit(2)\n")
        run = self.run_driver(fake_plan())
        self.assertIn("exit 2", run.stdout)
        self.assert_input_error(run, "fake_cross (target max) exit 2")

    def test_malformed_program_output_is_an_input_error(self) -> None:
        """A program line that is not NAME and seven values is an input error."""
        self.write_program(f"#!{sys.executable}\nprint('garbage')\n")
        self.assert_input_error(self.run_driver(fake_plan()), "program output line 'garbage'")

    def test_unreadable_or_malformed_manifest_is_an_input_error(self) -> None:
        """A generator that writes no manifest, or a malformed one: exit 2, no program run."""
        for text, needle in ((None, "tables.txt"), ("good.bin ok -\n", "not FILE EXPECT")):

            def bad_main(argv: Sequence[str], text: str | None = text) -> int:
                write_manifest(argv[0], text)
                return 0

            with self.subTest(text=text), mock.patch.object(td, "main", bad_main):
                self.assert_input_error(self.run_driver(fake_plan()), needle)
                self.assertFalse(os.path.exists(self.log))


if __name__ == "__main__":
    unittest.main()
