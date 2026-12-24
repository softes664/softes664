# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the include whitelist of core/ and lib/ (include_check.py).

Run by `make test-tools` (unittest discover in this folder, which puts it on the import path).
Fixtures are written by each test into a temporary tree: inc/ and inc2/ (allowed headers a.h and
b.h), other/ (a header c.h outside the allowed directories) and the checked files. Each test
calls the tool's main() with stdout captured (`Case.run_tool()`) and judges its exit status and
output. Exit statuses as documented by the tool: 0 pass, 1 findings, 2 input error.
"""

import io
import os
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from typing import Final, NamedTuple

import include_check

ROOT: Final = str(Path(__file__).resolve().parents[3])
# The exit statuses of the tool, as its module docstring gives them.
EXIT_PASS: Final = 0
EXIT_FINDINGS: Final = 1
EXIT_INPUT_ERROR: Final = 2


class ToolRun(NamedTuple):
    """The exit status and the stdout of one run of the tool."""

    status: int
    stdout: str


def write_empty(path: str) -> None:
    """Create the empty file path (a header of the fixture tree)."""
    with open(path, "w", encoding="utf-8"):
        pass


def c_sources(top: str) -> list[str]:
    """Return every .c and .h file under ROOT/top, found recursively as `find` does, sorted."""
    return sorted(
        os.path.join(directory, name)
        for directory, _, names in os.walk(os.path.join(ROOT, top))
        for name in names
        if name.endswith((".c", ".h"))
    )


class Case(unittest.TestCase):
    """Base of the tests: the fixture tree, a source writer and the tool runner."""

    fixture_root: str
    first_headers: str
    second_headers: str

    def setUp(self) -> None:
        """Write the fixture tree: inc/a.h, inc2/b.h and other/c.h in a temporary directory."""
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.fixture_root = temporary.name
        self.first_headers = os.path.join(self.fixture_root, "inc")
        self.second_headers = os.path.join(self.fixture_root, "inc2")
        other = os.path.join(self.fixture_root, "other")
        for directory in (self.first_headers, self.second_headers, other):
            os.mkdir(directory)
        for directory, name in (
            (self.first_headers, "a.h"),
            (self.second_headers, "b.h"),
            (other, "c.h"),
        ):
            write_empty(os.path.join(directory, name))

    def source(self, text: str, name: str = "x.c") -> str:
        """Write text as the source file name of the fixture tree; returns its path."""
        path = os.path.join(self.fixture_root, name)
        with open(path, "w", encoding="utf-8") as source_file:
            source_file.write(text)
        return path

    def run_tool(self, *arguments: str) -> ToolRun:
        """Run the tool's main() on arguments; returns its exit status and its stdout."""
        output = io.StringIO()
        with redirect_stdout(output):
            status = include_check.main(list(arguments))
        return ToolRun(status, output.getvalue())

    def check(self, line: str, *directories: str) -> ToolRun:
        """Run the tool on line placed as line 2 of a source, with directories (default inc/).

        Returns the exit status and the stdout of the tool.
        """
        path = self.source("/* file */\n" + line + "\nint x;\n")
        arguments: list[str] = []
        for directory in directories or (self.first_headers,):
            arguments += ["--dir", directory]
        return self.run_tool(*(arguments + [path]))


class Allowed(Case):
    """Sources whose include lines pass, and lines that are no include directive."""

    def test_own_header_and_system_headers_pass(self) -> None:
        """The three system headers and the headers of the given directories pass."""
        status, output = self.run_tool(
            "--dir",
            self.first_headers,
            "--dir",
            self.second_headers,
            self.source(
                "#include <stdint.h>\n#include <stdbool.h>\n#include <stddef.h>\n"
                '#include "a.h"\n#include "b.h"\n'
            ),
        )
        self.assertEqual(status, EXIT_PASS, output)
        self.assertIn("5 include line(s)", output)

    def test_blanks_and_trailing_comment_pass(self) -> None:
        """Blanks around `#` and `include` and a comment after the header name pass."""
        for line in (
            '  #  include "a.h"',
            '#include "a.h" /* why */',
            "#include <stdint.h> // c",
            '#\tinclude\t"a.h"',
        ):
            with self.subTest(line=line):
                status, output = self.check(line)
                self.assertEqual(status, EXIT_PASS, output)

    def test_other_lines_are_not_judged(self) -> None:
        """An include in a comment or a string literal on its own line is not judged."""
        status, output = self.check(
            '/* #include <string.h> in a comment */\nconst char *s = "#include";'
        )
        self.assertEqual(status, EXIT_PASS, output)

    def test_include_inside_comment_not_judged(self) -> None:
        """A line of a block comment or a // comment is no directive."""
        for text in (
            "/*\n#include <stdlib.h>\n*/",
            "/* a\n * b\n   #include <stdio.h>\n */",
            "// #include <stdlib.h>",
            "// comment \\\n#include <stdlib.h>",
            'const char *s = "/*";\n#include "a.h"\nconst char *t = "*/";',
            "char c = '\"';\n#include \"a.h\"\nchar d = '\"';",
        ):
            with self.subTest(text=text):
                status, output = self.check(text)
                self.assertEqual(status, EXIT_PASS, output)

    def test_comment_after_header_spanning_lines_passes(self) -> None:
        """A block comment after the header name that ends on a later line is one blank.

        The directive is reported at its first line.
        """
        status, output = self.check('#include "a.h" /* first\n second */')
        self.assertEqual(status, EXIT_PASS, output)
        status, output = self.check('#include "c.h" /* first\n second */')
        self.assertEqual(status, EXIT_FINDINGS, output)
        self.assertIn('x.c:2: #include "c.h"', output)

    def test_block_comment_spanning_lines_before_hash(self) -> None:
        r"""C99 phase 3: a block comment over several lines is one blank, its newlines go.

        `#` after it starts a directive only if no other token precedes it on the logical line
        (arm-none-eabi-gcc 15.2 -E -std=c99: `int x; /* c\n*/ #include <stdlib.h>` stays text,
        -fsyntax-only "stray '#'"; `/* c\n*/ #include "nonexist.h"` is processed, "No such
        file").
        """
        status, output = self.check("int y; /* comment\n*/ #include <stdlib.h>")
        self.assertEqual(status, EXIT_PASS, output)
        self.assertIn("0 include line(s)", output)
        status, output = self.check("/* comment\n*/ #include <stdlib.h>")
        self.assertEqual(status, EXIT_FINDINGS, output)
        self.assertIn("x.c:2: #include <stdlib.h>", output)

    def test_include_counted_in_string_not(self) -> None:
        """Text in a string or character literal is neither a comment nor a directive."""
        status, output = self.check('const char *s = "// x";\n#include <stdlib.h>')
        self.assertEqual(status, EXIT_FINDINGS, output)
        self.assertIn("x.c:3:", output)

    def test_project_layers(self) -> None:
        """The core/ and lib/ files of this checkout pass with the core-portable directories.

        Every .c and .h file of both trees, found recursively as its `find` does, so that no
        file is left out.
        """
        core, lib = c_sources("core"), c_sources("lib")
        self.assertIn(os.path.join(ROOT, "lib", "count64.c"), lib)
        self.assertIn(os.path.join(ROOT, "lib", "include", "count64.h"), lib)
        status, output = self.run_tool(
            "--dir",
            os.path.join(ROOT, "core", "include"),
            "--dir",
            os.path.join(ROOT, "lib", "include"),
            "--dir",
            os.path.join(ROOT, "core"),
            *core,
        )
        self.assertEqual(status, EXIT_PASS, output)
        status, output = self.run_tool("--dir", os.path.join(ROOT, "lib", "include"), *lib)
        self.assertEqual(status, EXIT_PASS, output)

    def test_last_line_without_newline_passes(self) -> None:
        """An allowed include on a last line without a newline is a counted directive, passed."""
        status, output = self.run_tool(
            "--dir", self.first_headers, self.source('int y;\n#include "a.h"')
        )
        self.assertEqual(status, EXIT_PASS, output)
        self.assertIn("1 include line(s)", output)


class Findings(Case):
    """Include lines that the whitelist refuses, each reported as a finding."""

    def test_other_system_header_fails(self) -> None:
        """Only stdint.h, stdbool.h, stddef.h of the system headers."""
        for header in ("string.h", "stdlib.h", "stdio.h", "stdint.h "):
            with self.subTest(header=header):
                status, output = self.check(f"#include <{header}>")
                self.assertEqual(status, EXIT_FINDINGS, output)
                self.assertIn("FAIL", output)

    def test_header_of_another_directory_fails(self) -> None:
        """A header outside the allowed directories (e.g. a BSP header for core/)."""
        status, output = self.check('#include "c.h"')
        self.assertEqual(status, EXIT_FINDINGS, output)
        self.assertIn('x.c:2: #include "c.h"', output)

    def test_header_of_a_directory_not_given_fails(self) -> None:
        """lib/ is checked with lib/include only, a core/include header fails."""
        status, output = self.check('#include "b.h"', self.first_headers)
        self.assertEqual(status, EXIT_FINDINGS, output)
        status, output = self.check('#include "b.h"', self.first_headers, self.second_headers)
        self.assertEqual(status, EXIT_PASS, output)

    def test_source_file_in_allowed_directory_fails(self) -> None:
        """A quoted include names a header (.h); a .c file of an allowed directory fails.

        So no source file includes a part file of a module.
        """
        for name in ("p.c", "p.H", "p"):
            write_empty(os.path.join(self.first_headers, name))
            with self.subTest(name=name):
                status, output = self.check(f'#include "{name}"')
                self.assertEqual(status, EXIT_FINDINGS, output)
                self.assertIn(f'#include "{name}"', output)

    def test_path_fails(self) -> None:
        r"""A header name with a path (`/` or `\`) fails, quoted or angled."""
        for line in (
            '#include "../other/c.h"',
            '#include "inc/a.h"',
            '#include "sub\\a.h"',
            "#include <inc/a.h>",
        ):
            with self.subTest(line=line):
                status, output = self.check(line)
                self.assertEqual(status, EXIT_FINDINGS, output)

    def test_macro_or_malformed_header_fails(self) -> None:
        """A macro-named header, text after the name, an open quote or no name fails."""
        for line in ("#include HEADER", '#include "a.h" x', '#include "a.h', "#include"):
            with self.subTest(line=line):
                status, output = self.check(line)
                self.assertEqual(status, EXIT_FINDINGS, output)

    def test_comment_inside_directive_fails(self) -> None:
        """A comment is one blank (C99 5.1.1.2 phase 3), the directive stays.

        So a comment between `#` and `include` or before the header name still makes an include
        directive.
        """
        for line in (
            "#/**/include <stdlib.h>",
            "/* x */ #include <stdlib.h>",
            "#/* a\n b */include <stdlib.h>",
            "#include /**/ <stdlib.h>",
        ):
            with self.subTest(line=line):
                status, output = self.check(line)
                self.assertEqual(status, EXIT_FINDINGS, output)
                self.assertIn("FAIL", output)

    def test_line_splice_inside_directive_fails(self) -> None:
        """Backslash-newline joins lines before comments are removed (phase 2)."""
        for line in ("#inc\\\nlude <stdlib.h>", "#include \\\n<stdlib.h>", '#\\\ninclude "c.h"'):
            with self.subTest(line=line):
                status, output = self.check(line)
                self.assertEqual(status, EXIT_FINDINGS, output)
                self.assertIn("x.c:2:", output)

    def test_digraph_and_trigraph_directive_fails(self) -> None:
        """`%:` (digraph) and `??=` (trigraph) spell `#`."""
        for line in ("%:include <stdlib.h>", "??=include <stdlib.h>"):
            with self.subTest(line=line):
                status, output = self.check(line)
                self.assertEqual(status, EXIT_FINDINGS, output)

    def test_every_finding_reported(self) -> None:
        """Every refused include line of a file is reported, with the count in the summary."""
        status, output = self.run_tool(
            "--dir",
            self.first_headers,
            self.source('#include <string.h>\n#include "a.h"\n#include "c.h"\n'),
        )
        self.assertEqual(status, EXIT_FINDINGS, output)
        self.assertEqual(output.count("FAIL "), 2, output)
        self.assertIn("2 finding(s)", output)

    def test_last_line_without_newline_fails(self) -> None:
        """A refused include on a last line without a newline is reported at its line."""
        path = self.source("int y;\n#include <stdlib.h>")
        status, output = self.run_tool("--dir", self.first_headers, path)
        self.assertEqual(status, EXIT_FINDINGS, output)
        self.assertIn("FAIL", output)
        self.assertIn("x.c:2: #include <stdlib.h>", output)


class InputErrors(Case):
    """Inputs the tool refuses with an ERROR line and exit status 2."""

    def test_no_file(self) -> None:
        """No file to check is an input error."""
        status, output = self.run_tool("--dir", self.first_headers)
        self.assertEqual(status, EXIT_INPUT_ERROR, output)
        self.assertIn("ERROR", output)

    def test_missing_file(self) -> None:
        """A file that does not exist is an input error."""
        status, output = self.run_tool(
            "--dir", self.first_headers, os.path.join(self.fixture_root, "none.c")
        )
        self.assertEqual(status, EXIT_INPUT_ERROR, output)
        self.assertIn("ERROR", output)

    def test_missing_directory(self) -> None:
        """A --dir that is not a directory is an input error."""
        status, output = self.run_tool(
            "--dir", os.path.join(self.fixture_root, "none"), self.source("int x;\n")
        )
        self.assertEqual(status, EXIT_INPUT_ERROR, output)
        self.assertIn("ERROR", output)


if __name__ == "__main__":
    unittest.main()
