# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the allowlist of public_check.py: refused lists and the real list.

Run by `make test-tools` (unittest discover in this folder). The fixture tree and the runner are in
test_public_check_base.py; the scans, the tree reading, the licence check and gitleaks are tested
in the other test_public_check_*.py files. This file names the denied private paths, so it is one
of the check's own files that the open patterns skip.
"""

from __future__ import annotations

import contextlib
import importlib.util
import os
import shutil
import subprocess
import sys
import unittest
from unittest import mock

import public_check
from test_public_check_base import (
    EXIT_PASS,
    EXIT_USAGE,
    OPEN_HIT,
    OPEN_RULE,
    REAL_ROOT,
    TreeCase,
    running_as_root,
)


class ListRefusals(TreeCase):
    """A list entry the check cannot take refuses the run (exit 1)."""

    def test_not_canonical(self) -> None:
        """Refuse an entry that is not a canonical relative path."""
        for entry in (
            "./src/", "/src/", "src//a.c", "src/../src/a.c", " src/", "src/a.c ", "src\\a.c",
            "src/./a.c", "../x",
        ):  # fmt: skip
            with self.subTest(entry=entry):
                shutil.rmtree(self.root, True)
                self.make_tree(listed=[entry, "LICENSE"])
                self.assert_refused("public-paths.txt:3: not a canonical relative path")

    def test_duplicate(self) -> None:
        """Refuse a duplicate entry, naming the first line."""
        self.make_tree(listed=["src/", "LICENSE", "src/"])
        self.assert_refused("public-paths.txt:5: duplicates line 3")

    def test_inside_folder_entry(self) -> None:
        """Refuse an entry inside a folder entry."""
        self.make_tree(listed=["src/", "src/a.c"])
        self.assert_refused("public-paths.txt:4: inside the folder entry of line 3")

    def test_empty_list(self) -> None:
        """Refuse a list without an entry."""
        self.make_tree(listed=[])
        self.assert_refused("public-paths.txt: the list names no entry")

    def test_list_missing(self) -> None:
        """Refuse a list missing from the index (with .git) or the disk (without)."""
        self.make_tree()
        self.git("rm", "--cached", "--quiet", "--", "public-paths.txt")
        self.assert_refused("public-paths.txt is missing")
        shutil.rmtree(self.root)
        self.make_tree(git=False)
        (self.root / "public-paths.txt").unlink()
        self.assert_refused("public-paths.txt is missing")

    def test_other_list_name(self) -> None:
        """Take another list by --paths; refuse a missing one and a name that is not plain."""
        self.make_tree(
            files={
                "extra/x.txt": OPEN_HIT + "\n",
                "alt-paths.txt": "# other list\nextra/\ntools/\nLICENSE\nNOTICE\n",
            }
        )
        self.assert_passes()
        self.assert_finding(f"extra/x.txt:1 {OPEN_RULE}", "--paths", "alt-paths.txt")
        self.assert_refused("none-paths.txt is missing", "--paths", "none-paths.txt")
        for bad in ("sub/list.txt", "..", "", " x.txt"):
            with self.subTest(bad=bad):
                status, output = self.run_tool("--paths", bad)
                self.assertEqual(status, EXIT_USAGE, output)
        shutil.rmtree(self.root)
        self.make_tree(files={"alt-paths.txt": "# other list\nsrc/\nsrc/a.c\n"})
        self.assert_refused(
            "alt-paths.txt:3: inside the folder entry of line 2", "--paths", "alt-paths.txt"
        )

    def test_open_patterns_missing(self) -> None:
        """Refuse a tree without tools/config/leak-patterns.txt."""
        self.make_tree(files={"tools/config/leak-patterns.txt": None, "tools/other.txt": "x\n"})
        self.assert_refused("tools/config/leak-patterns.txt is missing")

    def test_closed_references_missing(self) -> None:
        """Refuse a tree without tools/config/closed-references.txt."""
        self.make_tree(files={"tools/config/closed-references.txt": None})
        self.assert_refused("tools/config/closed-references.txt is missing")

    def test_not_tracked(self) -> None:
        """Refuse a file entry that is not tracked."""
        self.make_tree(
            files={"extra.txt": "x\n"}, listed=["src/", "extra.txt"], untracked=("extra.txt",)
        )
        self.assert_refused("public-paths.txt:4: not tracked")

    def test_folder_not_tracked(self) -> None:
        """Refuse a folder entry without a tracked file."""
        self.make_tree(
            files={"new/x.txt": "x\n"}, listed=["src/", "new/"], untracked=("new/x.txt",)
        )
        self.assert_refused("public-paths.txt:4: not tracked")

    def test_not_on_disk(self) -> None:
        """Refuse a file or folder entry that is not on disk (without .git)."""
        self.make_tree(listed=["src/", "gone.txt"], git=False)
        self.assert_refused("public-paths.txt:4: not on disk")
        shutil.rmtree(self.root)
        self.make_tree(listed=["src/", "gone/"], git=False)
        self.assert_refused("public-paths.txt:4: not on disk")

    def test_deny_entries_any_depth(self) -> None:
        """Refuse an entry that is or lies in a denied path, at any depth."""
        for entry in (
            "docs/plans/", "x/docs/plans/" + "a.md", ".claude/", "sub/.claude/x.txt", "CLAUDE.md",
            "sub/CLAUDE.local.md", "local/", "a/local/b.txt",
        ):  # fmt: skip
            with self.subTest(entry=entry):
                shutil.rmtree(self.root, True)
                path = entry.rstrip("/") + ("/f.txt" if entry.endswith("/") else "")
                self.make_tree(files={path: "x\n"}, listed=[entry])
                self.assert_refused("public-paths.txt:3: a denied path")

    def test_folder_opens_deny_path(self) -> None:
        """Refuse a folder entry that opens a denied path."""
        for path in (
            "docs/plans/" + "p.md",
            "docs/.claude/s.json",
            "docs/CLAUDE.md",
            "docs/local/c.txt",
        ):
            with self.subTest(path=path):
                shutil.rmtree(self.root, True)
                self.make_tree(
                    files={path: "x\n", "docs/readme.md": "x\n"}, listed=["docs/", "LICENSE"]
                )
                self.assert_refused("public-paths.txt:3: opens a denied path")

    def test_folder_opens_deny_path_without_git(self) -> None:
        """Refuse a folder entry that opens a denied path on disk."""
        self.make_tree(files={"docs/plans/" + "p.md": "x\n"}, listed=["docs/"], git=False)
        self.assert_refused("public-paths.txt:3: opens a denied path")

    def test_closed_file_opened(self) -> None:
        """Refuse a list that opens the closed pattern file."""
        self.make_tree(files={"src/closed.txt": "zqclosed-[a-z]+\n"})
        self.assert_refused(
            "public-paths.txt:3: opens the closed pattern file",
            closed=self.root / "src" / "closed.txt",
        )

    def test_bad_closed_regex(self) -> None:
        """Refuse a closed pattern that does not compile."""
        self.make_tree()
        self.closed.write_text("# closed\nzq(\n")
        self.assert_refused("closed.txt:2: the pattern does not compile")

    def test_usage(self) -> None:
        """Exit 2 on an unknown option."""
        self.make_tree()
        status, output = self.run_tool("--no-such-option")
        self.assertEqual(status, EXIT_USAGE, output)


class EntryRefusals(TreeCase):
    """A submodule in the opened set and a closed file that cannot be read refuse the run."""

    def test_submodule_refused(self) -> None:
        """Refuse a folder entry that holds a submodule."""
        self.make_tree()
        self.git("update-index", "--add", "--cacheinfo", "160000," + "1" * 40 + ",src/sub")
        self.assert_refused("public-paths.txt:3: holds a submodule")

    @unittest.skipIf(running_as_root(), "root reads a file of mode 000")
    def test_closed_file_unreadable(self) -> None:
        """Refuse a closed pattern file that cannot be read, named by its base name."""
        self.make_tree()
        self.closed.chmod(0)
        self.addCleanup(self.closed.chmod, 0o644)
        self.assert_refused("pattern file closed.txt cannot be read")


class Script(TreeCase):
    """The tool runs as a script and loads by its path, its sibling modules found."""

    def test_script_run(self) -> None:
        """Run the script, also isolated (-I: its folder not on the module path)."""
        self.make_tree()
        script = os.path.abspath(public_check.__file__)
        for isolated in ((), ("-I", "-B")):
            with self.subTest(isolated=isolated):
                command = [sys.executable, *isolated, script, "--root", str(self.root)]
                command += ["--closed", str(self.closed), "--no-gitleaks"]
                result = subprocess.run(
                    command, capture_output=True, text=True, cwd=self.tmp, check=False
                )
                self.assertEqual(result.returncode, EXIT_PASS, result.stdout + result.stderr)
                self.assertIn("public-check: OK", result.stdout)

    def test_load_by_path(self) -> None:
        """Put the tool's folder on the module path when loaded by its path from elsewhere."""
        tools = os.path.dirname(os.path.abspath(public_check.__file__))
        spec = importlib.util.spec_from_file_location("public_check_by_path", public_check.__file__)
        assert spec is not None and spec.loader is not None
        module = importlib.util.module_from_spec(spec)
        others = [entry for entry in sys.path if os.path.abspath(entry) != tools]
        # Python 3.9 has no parenthesized context managers: the patches go on a stack. The module
        # is registered before it runs: its dataclasses look their module up.
        with contextlib.ExitStack() as patches:
            patches.enter_context(mock.patch.object(sys, "path", others))
            patches.enter_context(mock.patch.dict(sys.modules, {"public_check_by_path": module}))
            spec.loader.exec_module(module)
            self.assertEqual(sys.path[0], tools)
        self.assertEqual(module.LIST_NAME, "public-paths.txt")


class RealList(unittest.TestCase):
    """The repository's own list opens the tool and no denied path."""

    def test_repo_list(self) -> None:
        """Read public-paths.txt of this repository and check what it opens."""
        text = (REAL_ROOT / "public-paths.txt").read_text()
        entries = public_check.parse_list(text)
        paths = public_check.file_set(REAL_ROOT, entries, "local/public-closed.txt")
        self.assertIn("public-paths.txt", paths)
        self.assertIn("tools/check/public_check/public_check.py", paths)
        for path in paths:
            self.assertFalse(path.startswith(("docs/", "local/", ".claude/")), path)
            self.assertNotIn(path, ("CLAUDE.md", "CLAUDE.local.md"))


if __name__ == "__main__":
    unittest.main()
