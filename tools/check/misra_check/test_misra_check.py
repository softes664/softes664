# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of misra_check.sh and of the Makefile misra target, run by `make test-tools`.

misra_check.sh is the step of `make misra`. A stub cppcheck prints a chosen text to stdout or
stderr and exits with a chosen status. The step must pass only when the stub prints nothing and
exits 0; a whole-program addon finding printed with exit status 0 (cppcheck 2.13, rules 2.5 and
5.9) must fail it. The target (`make misra CPPCHECK=<stub>`) must run the step once per bench app
with bsp/, core/ and lib/ and fail when any one app prints a finding. One fixture with a known
MISRA finding (two exit points, rule 15.5) runs through the real cppcheck in `make misra-hello` of a
temporary copy of the tree (cppcheck writes its dump files beside the sources) and must fail it.
"""

from __future__ import annotations

import os
import shutil
import stat
import subprocess
import tempfile
import unittest
from pathlib import Path
from typing import Final, NamedTuple

SCRIPT: Final = os.path.join(os.path.dirname(os.path.abspath(__file__)), "misra_check.sh")
REPO: Final = str(Path(__file__).resolve().parents[3])
APPS: Final = tuple(
    sorted(
        directory
        for directory in os.listdir(os.path.join(REPO, "apps"))
        if os.path.isdir(os.path.join(REPO, "apps", directory))
    )
)
# core/ source selection of the misra run (LLR-CFG-029): every core/*.c, without the two
# entry-point modules for the apps that define es_sched_handler()/es_rx_service() themselves.
CORE_ENTRY_SRC: Final = ("core/es_sched.c", "core/es_live.c")
APPS_OWN_ENTRIES: Final = (
    "hello",
    "enet_probe",
    "enet_tx",
    "enet_stop",
    "es_config_check",
    "bsp_test",
)
# Exit statuses of misra_check.sh: 1 findings or a cppcheck failure, 2 usage error.
EXIT_FINDINGS: Final = 1
EXIT_USAGE: Final = 2
# Time limits of one run of the step and of one run of the make target, in seconds; a run of the
# real cppcheck over one app.
STEP_TIMEOUT_S: Final = 30
TARGET_TIMEOUT_S: Final = 60
REAL_TIMEOUT_S: Final = 600
# Make switches of the calling make that the target run must not inherit.
INHERITED: Final = ("MAKEFLAGS", "MAKELEVEL", "BSP_TEST_WRAP", "ENET_TX_SPEED", "BSP_TEST_END")

STUB: Final = """\
#!/bin/sh
printf '%s' "$STUB_OUT"
printf '%s' "$STUB_ERR" >&2
echo "$@" > "$STUB_ARGS"
exit "$STUB_RC"
"""

FINDING_2_5: Final = (
    "core/include/x.h:3:0: style: misra violation (use --rule-texts=<file> to get "
    "proper output) [misra-c2012-2.5]\n#define UNUSED 1\n^\n"
)
FINDING_8_9: Final = (
    "bsp/x.c:1:12: style: misra violation (use --rule-texts=<file> to get proper "
    "output) [misra-c2012-8.9]\n"
)

# The fixture: a function with two exit points (MISRA C:2012 rule 15.5), added to apps/hello of
# the copy.
FIXTURE_NAME: Final = "misra_fixture.c"
FIXTURE_TEXT: Final = """\
/* MISRA fixture of tools/check/misra_check/test_misra_check.py: two exit points (rule 15.5). */
#include <stdint.h>
int32_t misra_fixture(uint32_t a);
int32_t misra_fixture(uint32_t a)
{
    if (a > 2u) {
        return 1;
    }
    return 0;
}
"""
# What the make target misra-hello reads: copied into a temporary tree for the real run.
COPIED: Final = (
    "Makefile",
    "VERSION",
    "misra-suppressions.txt",
    "configs",
    "bsp",
    "core",
    "lib",
    "apps/hello",
)

# Stub for the Makefile target: one line of arguments per call; prints a finding for the app named
# in STUB_FAIL_APP (empty: none).
MAKE_STUB: Final = """\
#!/bin/sh
echo "$@" >> "$STUB_ARGS"
case " $* " in *" apps/$STUB_FAIL_APP "*)
    [ -n "$STUB_FAIL_APP" ] && echo "apps/x.c:1:1: style: misra violation [misra-c2012-2.5]";;
esac
exit 0
"""


def core_sources(app: str) -> list[str]:
    """Return the core/ sources of the misra run of app, sorted."""
    files = sorted("core/" + f for f in os.listdir(os.path.join(REPO, "core")) if f.endswith(".c"))
    if app in APPS_OWN_ENTRIES:
        files = [f for f in files if f not in CORE_ENTRY_SRC]
    return files


class StepRun(NamedTuple):
    """The exit status and the joined stdout and stderr of one run."""

    status: int
    output: str


class TargetRun(NamedTuple):
    """The exit status, the joined output and the stub's argument lists of one make run."""

    status: int
    output: str
    calls: list[list[str]]


class StubCase(unittest.TestCase):
    """Base of the tests: the stub cppcheck in a temporary directory and its argument file."""

    stub_text = STUB
    directory: str
    stub: str
    args_file: str

    def setUp(self) -> None:
        """Write the stub (stub_text) as an executable cppcheck in a temporary directory."""
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.directory = temporary.name
        self.stub = os.path.join(self.directory, "cppcheck")
        with open(self.stub, "w", encoding="utf-8") as stub:
            stub.write(self.stub_text)
        os.chmod(self.stub, stat.S_IRWXU)
        self.args_file = os.path.join(self.directory, "args")


class MisraCheckTest(StubCase):
    """misra_check.sh with the stub."""

    def run_step(self, out: str = "", err: str = "", rc: int = 0) -> StepRun:
        """Run the step with the stub printing out and err and exiting with rc."""
        env = dict(
            os.environ, STUB_OUT=out, STUB_ERR=err, STUB_RC=str(rc), STUB_ARGS=self.args_file
        )
        proc = subprocess.run(
            ["sh", SCRIPT, self.stub, "--quiet", "bsp", "core", "apps/a"],
            env=env,
            check=False,
            capture_output=True,
            text=True,
            timeout=STEP_TIMEOUT_S,
        )
        return StepRun(proc.returncode, proc.stdout + proc.stderr)

    def test_clean_run_passes(self) -> None:
        """No output and status 0 pass silently; the arguments reach cppcheck."""
        rc, out = self.run_step()
        self.assertEqual(rc, 0)
        self.assertEqual(out, "")
        with open(self.args_file, encoding="utf-8") as args:
            self.assertEqual(args.read().strip(), "--quiet bsp core apps/a")

    def test_whole_program_finding_with_status_0_fails(self) -> None:
        """A finding on stderr with status 0 (whole-program rule 2.5) fails."""
        rc, out = self.run_step(err=FINDING_2_5, rc=0)
        self.assertEqual(rc, EXIT_FINDINGS)
        self.assertIn("[misra-c2012-2.5]", out)
        self.assertIn("misra: FAIL (cppcheck printed findings, exit status 0)", out)

    def test_finding_on_stdout_with_status_0_fails(self) -> None:
        """A finding on stdout with status 0 fails."""
        rc, out = self.run_step(out=FINDING_8_9, rc=0)
        self.assertEqual(rc, EXIT_FINDINGS)
        self.assertIn("[misra-c2012-8.9]", out)

    def test_nonzero_status_fails(self) -> None:
        """A finding with status 1 fails and names the status."""
        rc, out = self.run_step(err=FINDING_8_9, rc=1)
        self.assertEqual(rc, EXIT_FINDINGS)
        self.assertIn("[misra-c2012-8.9]", out)
        self.assertIn("misra: FAIL (cppcheck exit status 1)", out)

    def test_nonzero_status_without_output_fails(self) -> None:
        """Status 2 without output fails and names the status."""
        rc, out = self.run_step(rc=2)
        self.assertEqual(rc, EXIT_FINDINGS)
        self.assertIn("exit status 2", out)

    def test_no_command_is_usage_error(self) -> None:
        """The step without a cppcheck command is a usage error."""
        proc = subprocess.run(
            ["sh", SCRIPT], check=False, capture_output=True, text=True, timeout=STEP_TIMEOUT_S
        )
        self.assertEqual(proc.returncode, EXIT_USAGE)


class MisraTargetTest(StubCase):
    """The Makefile misra target with the stub."""

    stub_text = MAKE_STUB

    def run_target(self, fail_app: str = "") -> TargetRun:
        """Run `make misra` with the stub; the stub fails the run of fail_app (empty: none).

        The switches of the calling make (`make BSP_TEST_WRAP=0 check` exports it) are not
        inherited: the target runs with its defaults.
        """
        env = dict(os.environ, STUB_FAIL_APP=fail_app, STUB_ARGS=self.args_file)
        for name in INHERITED:
            env.pop(name, None)
        cmd = ["make", "-s", "-C", REPO, "misra", "CPPCHECK=" + self.stub]
        cmd.append("BUILD=" + os.path.join(self.directory, "build"))
        proc = subprocess.run(
            cmd, env=env, check=False, capture_output=True, text=True, timeout=TARGET_TIMEOUT_S
        )
        calls: list[list[str]] = []
        if os.path.exists(self.args_file):
            with open(self.args_file, encoding="utf-8") as args:
                calls = [line.split() for line in args.read().splitlines()]
        return TargetRun(proc.returncode, proc.stdout + proc.stderr, calls)

    def test_every_app_checked_once(self) -> None:
        """Every app once with bsp/, its core/ sources (LLR-CFG-029), lib/ and the addon."""
        rc, out, calls = self.run_target()
        self.assertEqual(rc, 0, out)
        self.assertIn(f"misra: {len(APPS)} run(s), no finding", out)
        self.assertEqual(len(calls), len(APPS))
        for index, app in enumerate(APPS):
            args = calls[index]
            want_tail = ["bsp", *core_sources(app), "lib", "apps/" + app]
            self.assertEqual(args[-len(want_tail) :], want_tail)
            self.assertIn("-Ilib/include", args)  # lib/ headers found
            self.assertIn("--addon=misra", args)

    def test_finding_in_last_app_fails(self) -> None:
        """A finding in the last app fails the target after every app ran."""
        rc, out, calls = self.run_target(fail_app=APPS[-1])
        self.assertNotEqual(rc, 0)
        self.assertIn("[misra-c2012-2.5]", out)
        self.assertNotIn("no finding", out)
        self.assertEqual(len(calls), len(APPS))

    def test_finding_in_first_app_stops(self) -> None:
        """A finding in the first app stops the target after that run."""
        rc, out, calls = self.run_target(fail_app=APPS[0])
        self.assertNotEqual(rc, 0)
        self.assertNotIn("no finding", out)
        self.assertEqual(len(calls), 1)


class RealCppcheckTest(unittest.TestCase):
    """The real cppcheck in `make misra-hello` of a tree copy with the fixture in apps/hello."""

    def test_fixture_finding_fails_the_target(self) -> None:
        """The two exit points of the fixture (rule 15.5) fail the run, named on one line."""
        if shutil.which("cppcheck") is None:
            if os.environ.get("TRACE_REQUIRED") == "1":
                self.fail("no cppcheck on PATH (TRACE_REQUIRED=1)")
            self.skipTest("no cppcheck on PATH")
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        tree = temporary.name
        for name in COPIED:
            source = os.path.join(REPO, name)
            if os.path.isdir(source):
                # A cppcheck of `make check` beside this test writes and deletes such files here.
                passing = shutil.ignore_patterns("*.dump", "*.ctu-info")
                shutil.copytree(source, os.path.join(tree, name), ignore=passing)
            else:
                shutil.copy(source, os.path.join(tree, name))
        script = os.path.join(tree, os.path.relpath(SCRIPT, REPO))
        os.makedirs(os.path.dirname(script))
        shutil.copy(SCRIPT, script)
        with open(os.path.join(tree, "apps", "hello", FIXTURE_NAME), "w", encoding="utf-8") as text:
            text.write(FIXTURE_TEXT)
        env = dict(os.environ)
        for name in (*INHERITED, "TRACE_REQUIRED"):
            env.pop(name, None)
        cmd = ["make", "-s", "-C", tree, "misra-hello", "BUILD=" + os.path.join(tree, "build")]
        proc = subprocess.run(
            cmd, env=env, check=False, capture_output=True, text=True, timeout=REAL_TIMEOUT_S
        )
        out = proc.stdout + proc.stderr
        self.assertNotEqual(proc.returncode, 0, out)
        lines = [line for line in out.splitlines() if FIXTURE_NAME in line]
        self.assertTrue([line for line in lines if "[misra-c2012-15.5]" in line], out)
        self.assertIn("misra: FAIL", out)


if __name__ == "__main__":
    unittest.main()
