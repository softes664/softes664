# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the real program of the table cross-check (tests/core/es_table_cross.c), ProgramTest.

The driver es_table_cross.py writes the test tables of es_table_testdata.py, runs this program
(es_config_check() of core/) once per target and compares each result with the manifest (LLR-CFG-013
to LLR-CFG-024 through the rule codes and details). Its other tests: test_es_table_cross_judge.py
(comparer, parsers), _target.py (targets against the sources), _driver.py (the driver with a fake
program); LoaderTest here (the generator loader, the exported names, a load by path). ProgramTest
runs the program on bad command lines and bad files (exit 2) and checks that the T form of --t0 ..
--tm and the R form of --r0, --rf, --rx-ring-total reach the check in speed index order and give
T(x) and R(k) of their form (and --rx-dma-bytes the buffer limit), and on the example table with a
wrong BAG or Lmax. `make test-tables` runs it as `ES_TABLE_CROSS_PROGRAM=<program> python3
test_es_table_cross.py ProgramTest` with the program built for the configuration (the test then
fails without the program); without the variable, e.g. in `make test-tools`, ProgramTest is skipped:
no fallback to a program that may be out of date.
"""

from __future__ import annotations

import os
import subprocess
import sys
import tempfile
import unittest
from collections.abc import Iterable, Mapping
from typing import Final, NamedTuple
from unittest import mock

import es_table_cross as cross
import es_table_cross_judge as judging

td: Final = cross.td
SCRIPT: Final = os.path.join(os.path.dirname(os.path.abspath(__file__)), "es_table_cross.py")
PROGRAM: Final = os.environ.get("ES_TABLE_CROSS_PROGRAM", "")
# Program exit status of a usage error or a bad file.
EXIT_USAGE: Final = 2
NS_NONE: Final = 0xFFFFFFFF  # BOARD_NS_NONE: no time value
OK_LINE: Final = "t.bin 0x00000000 0x00000000 0x00000000\n"
# A T form of 0 ns at every length and speed index.
ZERO_T: Final = {
    "--t0": [0, 0, 0],
    "--tk-num": [0, 0, 0],
    "--tk-den": [1, 1, 1],
    "--tn": [0, 0, 0],
    "--tm": [0, 0, 0],
}

# The count capacity options, in the order of the counts (VLs, ports, entries) of a table.
COUNT_OPTIONS: Final = ("--max-vl", "--max-port", "--max-sched")
# A T or R form of the command line: option -> three values (one per speed index) or a number.
Form = Mapping[str, object]


class SingleTable(NamedTuple):
    """The table of run_single(): one TX + RX entry at speed, TX VL of Lmax lmax.

    rx_vl: with a receive VL (Lmax 1518, BAG 128, no port); queuing: (max_msg, queue_depth) of a
    transmit queuing port instead of the transmit sampling port.
    """

    speed: int
    lmax: int = 64
    rx_vl: bool = False
    queuing: tuple[int, int] | None = None


def option_text(values: object) -> str:
    """Return the command line text of an option value: a list comma separated, else the value."""
    if isinstance(values, list):
        return ",".join(str(value) for value in values)
    return str(values)


@unittest.skipUnless(
    PROGRAM,
    "ES_TABLE_CROSS_PROGRAM not set (make test-tables runs this class with the program of the "
    "configuration)",
)
class ProgramTest(unittest.TestCase):
    """The real program on bad command lines and bad files: exit 2 with a message, no result line.

    Its link-time stubs (exit 3) are not reachable from the command line: es_config_check() calls
    no board or netif function (a call would fail make test-tables as a program failure).
    """

    program: str
    directory: str
    table: str

    def setUp(self) -> None:
        """Check the program and write a table of 64 zero bytes in a temporary directory."""
        self.program = PROGRAM
        self.assertTrue(os.access(self.program, os.X_OK), self.program)
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.directory = temporary.name
        self.table = os.path.join(self.directory, "t.bin")
        with open(self.table, "wb") as table:
            table.write(bytes(64))

    def run_prog(self, args: list[str]) -> subprocess.CompletedProcess[str]:
        """Run the program with args; returns the completed process."""
        return subprocess.run([self.program, *args], capture_output=True, text=True, check=False)

    def good_args(self, region: str = "64", caps: Iterable[tuple[str, str]] = ()) -> list[str]:
        """Return the SABRE Lite command line with the region size and the capacity values."""
        args = cross.target_args(td.SABRELITE, 64)
        args[-1] = region
        for option, value in caps:
            args[args.index(option) + 1] = value
        return args

    def assert_usage(self, args: list[str], needle: str) -> None:
        """Assert exit 2, no stdout and needle in stderr of a run with args."""
        proc = self.run_prog(args)
        self.assertEqual(EXIT_USAGE, proc.returncode, proc.stdout + proc.stderr)
        self.assertEqual("", proc.stdout)
        self.assertIn(needle, proc.stderr)

    def run_table(self, table: SingleTable, form: Form) -> str:
        """Write and check the table with every speed in the set and the T and R form.

        R(k) is 0 ns at every index unless form gives it. Returns the output line of seven fields
        (K and J 0 after a rejection, asserted).
        """
        vls = [td.Vl(1, table.lmax, td.TX, 128, td.NET_A, 1, 0, 0)]
        if table.rx_vl:
            vls.append(td.Vl(2, 1518, td.RX, 128, td.NET_A, 0, 0, 1))
        entries = [td.Entry(0, 0, td.ACT_TX | td.ACT_RX)]
        # A transmit port on the TX VL (rule 0x198).
        port = td.Port(
            17, 0, 0, 1000, 2000, 0, td.SAMPLING, td.TX, 0, 0, td.MULTICAST, 0, "TX_PORT"
        )
        if table.queuing is not None:
            max_msg, depth = table.queuing
            port = port._replace(max_msg=max_msg, queue_depth=depth, mode=td.QUEUING)
        header = td.header(1, table.speed, vls, [port], entries)
        with open(self.table, "wb") as table_file:
            table_file.write(td.build(header, vls, [port], entries))
        args = cross.target_args(dict(td.SABRELITE, speeds=7, r0=[0, 0, 0], rf=[0, 0, 0]), 4096)
        for option, values in form.items():
            args[args.index(option) + 1] = option_text(values)
        proc = self.run_prog([*args, self.table])
        self.assertEqual(0, proc.returncode, proc.stderr)
        fields = proc.stdout.split()
        self.assertEqual(7, len(fields), proc.stdout)
        if fields[1] != "0x00000000":
            self.assertEqual(["0x00000000"] * 3, fields[4:], "K and J of a rejected table")
        return proc.stdout

    def run_single(
        self,
        speed: int,
        form: Form,
        lmax: int = 64,
        rx_vl: bool = False,
        queuing: tuple[int, int] | None = None,
    ) -> str:
        """Check one TX + RX entry (D = P = 384000 ticks at tpm 3000), see SingleTable.

        Returns the output line without K and J (NAME RC RULE DETAIL).
        """
        fields = self.run_table(SingleTable(speed, lmax, rx_vl, queuing), form).split()
        return " ".join(fields[:4]) + "\n"

    def run_zero_t(self, speed: int, form: Form, rx_vl: bool = False) -> str:
        """run_single() with the T form ZERO_T and form on top of it."""
        return self.run_single(speed, {**ZERO_T, **form}, rx_vl=rx_vl)

    def test_zero_table_is_checked(self) -> None:
        """A table of zero bytes is checked and rejected, K and J 0."""
        proc = self.run_prog([*self.good_args(), self.table])
        self.assertEqual(0, proc.returncode, proc.stderr)
        self.assertRegex(
            proc.stdout,
            r"^t\.bin 0xffffffff 0x[0-9a-f]{8} 0x[0-9a-f]{8} 0x00000000 0x00000000 0x00000000\n$",
        )

    def test_usage_errors(self) -> None:
        """No file, options out of order, bad region sizes and capacities out of range."""
        good = self.good_args()
        swapped = list(good)
        swapped[0], swapped[2] = swapped[2], swapped[0]
        swapped[1], swapped[3] = swapped[3], swapped[1]
        for args, needle in (
            (good, "too few arguments"),
            ([*swapped, self.table], "not in the stated order"),
            ([*self.good_args("0"), self.table], "--region-bytes 0"),
            *(
                ([*self.good_args(region), self.table], "not a number")
                for region in ("4294967296", "-1", "0x", "0x-1", "64k", " 64", "010")
            ),
        ):
            with self.subTest(needle=needle, args=args[-3:]):
                self.assert_usage(args, needle)
        for option, top in (
            ("--max-vl", 65534),
            ("--max-port", 65535),
            ("--max-sched", 65535),
            ("--max-msg", 65535),
            ("--max-body", 65535),
        ):
            self.check_capacity_range(option, top)

    def check_capacity_range(self, option: str, top: int) -> None:
        """Capacity 0 and top + 1 are usage errors, top is checked."""
        for value in (0, top + 1):
            with self.subTest(opt=option, value=value):
                self.assert_usage(
                    [*self.good_args(caps=((option, str(value)),)), self.table],
                    "a capacity not 1 to 65535 (--max-vl 1 to 65534)",
                )
        with self.subTest(opt=option, value=top):
            proc = self.run_prog([*self.good_args(caps=((option, str(top)),)), self.table])
            self.assertEqual(0, proc.returncode, proc.stderr)

    def test_element_options(self) -> None:
        """--max-msg and --max-body reach the check as msg_cap and body_cap of the storage.

        A queuing port of depth 3 and 18 bytes on Lmax 64 (two frames a message) needs 4 messages
        and 4 x 2 + 1 bodies: passes at both, one less of each fails 0x19A with detail 0 and 1.
        """
        for msg, body, result in (
            (4, 9, "0x00000000 0x00000000 0x00000000"),
            (3, 9, "0xffffffff 0x0000019a 0x00000000"),
            (4, 8, "0xffffffff 0x0000019a 0x00000001"),
        ):
            with self.subTest(msg=msg, body=body):
                out = self.run_single(100, {"--max-msg": msg, "--max-body": body}, queuing=(18, 3))
                self.assertEqual(f"t.bin {result}", out.strip())

    def test_count_options(self) -> None:
        """--max-vl, --max-port and --max-sched reach the check as vl_cap, port_cap, entry_cap.

        A table of 2 VLs, 1 port and 1 entry passes with exactly these; one VL less fails 0x140.
        Port and entry capacity one below the counts: good.bin (3 VLs, 3 ports, 130 entries)
        fails 0x141 and 0x142.
        """
        for cap, result in (
            (2, "0x00000000 0x00000000 0x00000000"),
            (1, "0xffffffff 0x00000140 0x00000000"),
        ):
            out = self.run_single(
                100, {"--max-vl": cap, "--max-port": 1, "--max-sched": 1}, rx_vl=True
            )
            self.assertEqual(f"t.bin {result}", out.strip())
        good = os.path.join(self.directory, "good.bin")
        with open(good, "wb") as good_file:
            good_file.write(td.good())
        for counts, rule in (
            ((3, 3, 130), 0),
            ((2, 2, 129), 0x140),
            ((3, 2, 129), 0x141),
            ((3, 3, 129), 0x142),
        ):
            with self.subTest(counts=counts):
                caps = [(option, str(counts[i])) for i, option in enumerate(COUNT_OPTIONS)]
                proc = self.run_prog([*self.good_args("4096", caps), good])
                self.assertEqual(0, proc.returncode, proc.stderr)
                self.assertEqual(f"0x{rule:08x}", proc.stdout.split()[2])

    def test_list_options(self) -> None:
        """The form options take exactly SPEED_COUNT (3) values, the others one number.

        --t0, --tk-num, --tk-den, --tn, --tm, --r0 and --rf: comma separated, each a number 0 to
        2^32 - 1 (decimal or 0x); other lists are usage errors.
        """
        for option in (
            "--rx-ring-total",
            "--rx-dma-bytes",
            "--max-vl",
            "--max-port",
            "--max-sched",
            "--max-msg",
            "--max-body",
        ):
            for value in ("1,2,3", "-1", "4294967296", ""):
                with self.subTest(opt=option, value=value):
                    self.assert_usage(self.with_value(option, value), "not a number")
        for option in ("--t0", "--tk-num", "--tk-den", "--tn", "--tm", "--r0", "--rf"):
            for value in (
                *("1,2", "1,2,3,4", "1,,3", "1, 2,3", ",1,2,3", "1,2,3,"),
                *("1,2,4294967296", "1,2,-3", "", "1;2;3"),
            ):
                with self.subTest(opt=option, value=value):
                    self.assert_usage(self.with_value(option, value), "not 3 numbers")
            for value in ("0,0,0", "0x10,16,4294967295"):
                with self.subTest(opt=option, value=value):
                    proc = self.run_prog(self.with_value(option, value))
                    self.assertEqual(0, proc.returncode, proc.stderr)

    def with_value(self, option: str, value: str) -> list[str]:
        """Return the good command line with value for option, then the table."""
        args = self.good_args()
        args[cross.target_args(td.SABRELITE, 64).index(option) + 1] = value
        return [*args, self.table]

    def test_derived_values(self) -> None:
        """K and J of es_config_global() after a pass, equal to the generator's model.

        One TX entry (Lmax 64) at 100 Mb/s: K 0 (no receive VL), J_A 40000 + 84 x 80 = 46720, J_B
        40000; with a receive VL and --rx-ring-total 64 (R 0 ns): K 64; at 10 Mb/s J_A 40000 + 84
        x 800 = 107200.
        """
        for speed, k, j_a, rx_vl in (
            (100, 0, 46720, False),
            (100, 64, 46720, True),
            (10, 64, 107200, True),
        ):
            line = self.run_table(SingleTable(speed, rx_vl=rx_vl), {})
            self.assertEqual(
                f"t.bin 0x00000000 0x00000000 0x00000000 0x{k:08x} 0x{j_a:08x} 0x{40000:08x}\n",
                line,
            )
            with open(self.table, "rb") as table:
                data = table.read()
            target = dict(td.SABRELITE, speeds=7, r0=[0, 0, 0], rf=[0, 0, 0])
            self.assertEqual((k, j_a, 40000), td.derived(data, target))

    def test_list_options_speed_index_order(self) -> None:
        """The T form reaches T(x) in speed index order (0, 1, 2 = 10, 100, 1000 Mb/s).

        A single TX entry (Lmax 64, D = P = 384000 ticks at tpm 3000) at each speed: at the index
        of the table speed T(64) = tm 128000000 ns (= P) and T(0) 0, at the other two indexes T(0)
        all ones and tk-den 0 (BOARD_NS_NONE); tm one more fails with rule 0x192 (0, 0), T(0)
        128000001 with 0x193 (0, 0).
        """
        for index, speed in enumerate((10, 100, 1000)):

            def form(t0: int, tm: int, index: int = index) -> Form:
                return {
                    "--t0": [t0 if i == index else NS_NONE for i in range(3)],
                    "--tk-num": [0] * 3,
                    "--tk-den": [1 if i == index else 0 for i in range(3)],
                    "--tn": [0] * 3,
                    "--tm": [tm if i == index else 0 for i in range(3)],
                }

            with self.subTest(speed=speed):
                self.assertEqual(OK_LINE, self.run_zero_t(speed, form(0, 128000000)))
                self.assertEqual(
                    "t.bin 0xffffffff 0x00000192 0x00000000\n",
                    self.run_zero_t(speed, form(0, 128000001)),
                )
                self.assertEqual(
                    "t.bin 0xffffffff 0x00000193 0x00000000\n",
                    self.run_zero_t(speed, form(128000001, 0)),
                )

    def test_t_form(self) -> None:
        """T(x) = ceil(tk-num x x / tk-den) + tn + tm for x = 64 to 1518 (the board form).

        At 100 Mb/s (index 1), tk-num 1022, tk-den 10, tn 4790: Lmax 1518 gives ceil(155139.6) +
        4790 = 159930 ns, with tm = 128000000 - 159930 equal to P (passes), one more fails 0x192;
        tk-num 1 and tk-den 3 rounds up (Lmax 64: 22 ns); a sum above 2^32 - 1 gives BOARD_NS_NONE
        (fails, no wrap).
        """

        def form(tk_num: int, tk_den: int, tn: int, tm: int) -> Form:
            return {
                "--t0": [0, 0, 0],
                "--tk-num": [0, tk_num, 0],
                "--tk-den": [0, tk_den, 0],
                "--tn": [0, tn, 0],
                "--tm": [0, tm, 0],
            }

        bad = "t.bin 0xffffffff 0x00000192 0x00000000\n"
        self.assertEqual(
            OK_LINE, self.run_single(100, form(1022, 10, 4790, 128000000 - 159930), 1518)
        )
        self.assertEqual(bad, self.run_single(100, form(1022, 10, 4790, 128000000 - 159929), 1518))
        self.assertEqual(OK_LINE, self.run_single(100, form(1, 3, 0, 128000000 - 22)))
        self.assertEqual(bad, self.run_single(100, form(1, 3, 0, 128000000 - 21)))
        self.assertEqual(bad, self.run_single(100, form(0, 1, 0xFFFFFFFF, 1)))

    def test_r_form(self) -> None:
        """R(k) = r0 + rf x k for k = 0 to --rx-ring-total, in speed index order.

        BOARD_NS_NONE above it and for a sum above 2^32 - 1 (the form of the board's R(k)); T(x) 0
        ns; one TX + RX entry (room P = 384000 ticks at tpm 3000). Without a receive VL R(0) = r0
        at the table speed index: 127999666 ns (383999 ticks) passes, 127999667 ns fails 0x194
        (0, 0), BOARD_NS_NONE at the other indexes.
        """
        room = "t.bin 0xffffffff 0x00000194 0x00000000\n"
        for index, speed in enumerate((10, 100, 1000)):

            def r0(value: int, index: int = index) -> Form:
                return {"--r0": [value if i == index else NS_NONE for i in range(3)]}

            with self.subTest(speed=speed):
                self.assertEqual(OK_LINE, self.run_zero_t(speed, r0(127999666)))
                self.assertEqual(room, self.run_zero_t(speed, r0(127999667)))
        self.check_r_form_receive_vl(room)

    def check_r_form_receive_vl(self, room: str) -> None:
        """R(k) with a receive VL, K and the RX load, the receive buffers.

        R(1) = r0 + rf: r0 127999000 and rf 666 pass, rf 667 fails; --rx-ring-total 0 fails (no
        k); rf 0xFFFFFFFF overflows to BOARD_NS_NONE (fails). One RX entry, the receive VL of BAG
        128 has 1 frame in G = 128000 us, K = rx-ring-total 1 (R 0 ns) passes. --rx-dma-bytes 1536
        x 1 (the ring) passes, 1535 fails 0x196 (0, 0).
        """
        for form, line in (
            ({"--r0": [0, 127999000, 0], "--rf": [0, 666, 0]}, OK_LINE),
            ({"--r0": [0, 127999000, 0], "--rf": [0, 667, 0]}, room),
            ({"--rx-ring-total": 0}, room),
            ({"--r0": [0, 1, 0], "--rf": [0, NS_NONE, 0]}, room),
            ({"--rx-ring-total": 1, "--rx-dma-bytes": 1536}, OK_LINE),
            (
                {"--rx-ring-total": 1, "--rx-dma-bytes": 1535},
                "t.bin 0xffffffff 0x00000196 0x00000000\n",
            ),
        ):
            self.assertEqual(line, self.run_zero_t(100, form, rx_vl=True))

    def test_decimal_and_hexadecimal_values(self) -> None:
        """The region size in decimal and in hexadecimal with 0x or 0X."""
        for region in ("64", "0x40", "0X40"):
            with self.subTest(region=region):
                proc = self.run_prog([*self.good_args(region), self.table])
                self.assertEqual(0, proc.returncode, proc.stderr)

    def test_example_table_with_a_wrong_vl(self) -> None:
        """The table of apps/tx_example passes; with a wrong BAG or Lmax core/ refuses it.

        BAG 3 ms (no power of two) in VL 1: rule 0x162; Lmax 63 and 1519 in VL 2: rule 0x161.
        """
        speed, vls, ports, entries = td.parse(td.example_table(td.EXAMPLE))
        for changed, result in (
            ({}, "0x00000000 0x00000000 0x00000000"),
            ({1: {"bag_ms": 3}}, "0xffffffff 0x00000162 0x00010000"),
            ({2: {"lmax": 63}}, "0xffffffff 0x00000161 0x00020000"),
            ({2: {"lmax": 1519}}, "0xffffffff 0x00000161 0x00020000"),
        ):
            with self.subTest(changed=changed):
                records = [vl._replace(**changed.get(i, {})) for i, vl in enumerate(vls)]
                header = td.header(1, speed, records, ports, entries)
                with open(self.table, "wb") as table_file:
                    table_file.write(td.build(header, records, ports, entries))
                proc = self.run_prog([*self.good_args("4096"), self.table])
                self.assertEqual(0, proc.returncode, proc.stderr)
                self.assertTrue(proc.stdout.startswith(f"t.bin {result} "), proc.stdout)

    def test_file_errors(self) -> None:
        """A file larger than the region, a missing file and a directory are refused."""
        big = os.path.join(self.directory, "big.bin")
        with open(big, "wb") as big_file:
            big_file.write(bytes(65))
        self.assert_usage([*self.good_args(), big], "larger than 64 bytes")
        self.assert_usage(
            [*self.good_args(), os.path.join(self.directory, "none.bin")], "cannot open"
        )
        self.assert_usage([*self.good_args(), self.directory], "read error")


class LoaderTest(unittest.TestCase):
    """load_generator() and the comparer names the driver exports."""

    def test_loaded_generator_is_reused(self) -> None:
        """The generator file already registered gives the registered module object."""
        with mock.patch.dict(sys.modules, {cross.GENERATOR_NAME: cross.td}):
            self.assertIs(cross.td, cross.load_generator(cross.TESTDATA))

    def test_not_a_module_file_is_refused(self) -> None:
        """A path that no loader takes (no .py suffix) raises ImportError."""
        with mock.patch.dict(sys.modules), self.assertRaises(ImportError):
            cross.load_generator(os.path.join(tempfile.gettempdir(), "generator.txt"))

    def test_comparer_names_exported(self) -> None:
        """The entry exports the comparer's names as the same objects (callers use cross.*)."""
        for name in ("Entry", "Result", "TARGET_OF", "PASSING", "judge", "failures", "report"):
            with self.subTest(name=name):
                self.assertIs(getattr(judging, name), getattr(cross, name))
        self.assertIn("es_table_cross_judge", sys.modules)

    def test_load_by_path_from_another_directory(self) -> None:
        """Loaded by its path, without its folder on the path, the tool still finds its siblings."""
        code = (
            "import importlib.util, sys\n"
            f"spec = importlib.util.spec_from_file_location('loaded', {SCRIPT!r})\n"
            "module = importlib.util.module_from_spec(spec)\n"
            "spec.loader.exec_module(module)\n"
            "print(module.td.__name__, sorted(module.TARGETS), module.judge.__module__)\n"
        )
        with tempfile.TemporaryDirectory() as directory:
            proc = subprocess.run(
                [sys.executable, "-I", "-B", "-c", code],
                cwd=directory,
                capture_output=True,
                text=True,
                check=False,
            )
        self.assertEqual(0, proc.returncode, proc.stderr)
        self.assertEqual(
            "es_table_testdata ['max', 'sabrelite'] es_table_cross_judge\n", proc.stdout
        )

    def test_help_names_the_tool(self) -> None:
        """--help as a script: exit 0, usage and the first line of the module docstring."""
        proc = subprocess.run(
            [sys.executable, SCRIPT, "--help"], capture_output=True, text=True, check=False
        )
        self.assertEqual(0, proc.returncode, proc.stderr)
        self.assertTrue(proc.stdout.startswith("usage: es_table_cross.py "), proc.stdout)
        # argparse wraps the description: compared with the blanks collapsed.
        self.assertIn((cross.__doc__ or "").splitlines()[0], " ".join(proc.stdout.split()))


if __name__ == "__main__":
    unittest.main()
