# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the tree reading of public_check.py: index or disk, links, the closed file.

Run by `make test-tools` (unittest discover in this folder); fixture tree and runner in
test_public_check_base.py.
"""

from __future__ import annotations

import contextlib
import os
import shutil
import subprocess
import unittest
from pathlib import Path
from typing import Final
from unittest import mock

import public_check
import public_check_tree
from public_check_findings import RefusalError
from public_check_patterns import OPEN_PATTERNS
from test_public_check_base import (
    CLOSED_HIT,
    CLOSED_RULE,
    DEFAULT_LIST,
    OPEN_HIT,
    OPEN_RULE,
    SPDX,
    TreeCase,
    running_as_root,
)

TEN_FILES: Final = "public-check: 10 files scanned, 0 binary skipped, 0 findings"
SKIPPED_DEFAULT: Final = "public-check: closed patterns SKIPPED (no local/public-closed.txt)"
# Folder and file modes the test takes away to make them unreadable, and gives back.
NO_ACCESS: Final = 0
FOLDER_MODE: Final = 0o755
FILE_MODE: Final = 0o644
# git options of a test commit or merge: an identity of the test (a host may have none), no
# signing whatever the user's config.
IDENTITY: Final = (
    "-c", "user.name=test", "-c", "user.email=test@example.invalid", "-c", "commit.gpgsign=false",
)  # fmt: skip
COMMIT: Final = (*IDENTITY, "commit", "--quiet", "-m")


class IndexBytes(TreeCase):
    """With .git the bytes checked are the staged blobs, the bytes git publishes."""

    def test_hit_removed_only_in_work_tree(self) -> None:
        """Find a hit that is staged though removed from the work tree."""
        self.make_tree(files={"src/a.c": SPDX + OPEN_HIT + "\n"})
        (self.root / "src" / "a.c").write_text(SPDX + "int a;\n")
        self.assert_finding(f"src/a.c:4 {OPEN_RULE}")

    def test_hit_only_in_work_tree_not_published(self) -> None:
        """Pass a hit that is only in the work tree."""
        self.make_tree()
        (self.root / "src" / "a.c").write_text(SPDX + OPEN_HIT + "\n")
        self.assert_passes()

    def test_spdx_line_only_in_work_tree(self) -> None:
        """Find missing header lines that are added only in the work tree."""
        self.make_tree(files={"src/b.c": "int b;\n"})
        (self.root / "src" / "b.c").write_text(SPDX + "int b;\n")
        self.assert_finding("src/b.c header-missing (the 3 header lines do not start the file)")

    def test_tracked_file_deleted_from_disk_scanned(self) -> None:
        """Scan and stage for gitleaks a tracked file deleted from the disk."""
        self.make_tree(files={"src/a.c": SPDX + CLOSED_HIT + "\n"})
        (self.root / "src" / "a.c").unlink()
        self.assert_finding(f"src/a.c:4 {CLOSED_RULE}")
        self.assertIn("./src/a.c", self.staged_files())

    def test_symlink_target_from_index(self) -> None:
        """Scan the staged link target, not the one in the work tree."""
        self.make_tree(git=False)
        os.symlink(f"../{OPEN_HIT}/x", self.root / "src" / "link")
        self.stage_all()
        (self.root / "src" / "link").unlink()
        os.symlink("clean", self.root / "src" / "link")
        self.assert_finding(f"src/link link-target {OPEN_RULE}")

    def test_symlink_to_folder_tracked_not_followed(self) -> None:
        """Take a tracked link to a folder as one link, never followed."""
        self.make_tree(git=False)
        os.symlink("../secret", self.root / "src" / "dirlink")
        self.stage_all()
        self.assertIn(TEN_FILES, self.assert_passes())
        staged = self.staged_files()
        self.assertIn("./src/dirlink", staged)
        self.assertNotIn("./src/dirlink/private.txt", staged)


class IndexSnapshot(TreeCase):
    """With .git the list and the open patterns are the staged blobs too, as the scanned files."""

    def test_unstaged_rule_drop(self) -> None:
        """Keep a staged rule dropped only in the work tree."""
        self.make_tree(files={"src/a.c": SPDX + OPEN_HIT + "\n"})
        (self.root / OPEN_PATTERNS).write_text("# open patterns\n")
        self.assert_finding(f"src/a.c:4 {OPEN_RULE}")

    def test_unstaged_rule_added(self) -> None:
        """Ignore a rule added only in the work tree."""
        self.make_tree(files={"src/a.c": SPDX + "zqnew-1\n"})
        (self.root / OPEN_PATTERNS).write_text("# open patterns\nzqopen-[0-9]+\nzqnew-[0-9]\n")
        self.assert_passes()

    def test_unstaged_entry_drop(self) -> None:
        """Keep a staged entry dropped only in the work tree."""
        self.make_tree(files={"src/a.c": SPDX + OPEN_HIT + "\n"})
        (self.root / "public-paths.txt").write_text("tests/\ntools/\nLICENSE\nNOTICE\n")
        self.assert_finding(f"src/a.c:4 {OPEN_RULE}")

    def test_list_deleted_from_disk(self) -> None:
        """Read the list and the patterns from the index when deleted from the disk."""
        self.make_tree(files={"src/a.c": SPDX + OPEN_HIT + "\n"})
        (self.root / "public-paths.txt").unlink()
        (self.root / OPEN_PATTERNS).unlink()
        self.assert_finding(f"src/a.c:4 {OPEN_RULE}")

    def test_patterns_not_in_index(self) -> None:
        """Refuse open patterns that are on disk but not in the index."""
        self.make_tree()
        self.git("rm", "--cached", "--quiet", "--", "tools/config/leak-patterns.txt")
        self.assert_refused("tools/config/leak-patterns.txt is missing")


class TextAndWalk(TreeCase):
    """Bytes that are not UTF-8, and folders or files that cannot be read."""

    def test_not_utf8(self) -> None:
        """Find a file that is not UTF-8 by its path only, not line by line."""
        cp1251 = "".join(chr(code) for code in (0x0416, 0x0443, 0x043A)).encode("cp1251")
        self.make_tree(files={"src/b.txt": b"line one\n" + cp1251 + b"\n"})
        output = self.assert_finding("src/b.txt NOT-UTF8")
        self.assertNotIn("src/b.txt:", output)

    def test_not_utf8_without_git(self) -> None:
        """Find a file on disk that is not UTF-8."""
        self.make_tree(files={"src/b.txt": b"\xff\xfe x\n"}, git=False)
        self.assert_finding("src/b.txt NOT-UTF8")

    @unittest.skipIf(running_as_root(), "root reads a folder of mode 000")
    def test_walk_error_refused(self) -> None:
        """Refuse a folder the walk cannot read, its name hidden."""
        self.make_tree(files={"src/sub/c.txt": "x\n"}, git=False)
        folder = self.root / "src" / "sub"
        folder.chmod(NO_ACCESS)
        self.addCleanup(folder.chmod, FOLDER_MODE)
        self.assert_refused(f"{public_check.hidden('src/sub')}: cannot be read")

    @unittest.skipIf(running_as_root(), "root reads a file of mode 000")
    def test_unreadable_file_refused(self) -> None:
        """Refuse a file that cannot be read, its name hidden."""
        self.make_tree(files={"src/c.txt": "x\n"}, git=False)
        target = self.root / "src" / "c.txt"
        target.chmod(NO_ACCESS)
        self.addCleanup(target.chmod, FILE_MODE)
        self.assert_refused(f"{public_check.hidden('src/c.txt')}: cannot be read")


class GitRefusals(TreeCase):
    """An index or object store git cannot give, or git that cannot run, refuses the run."""

    def test_unmerged_entry_refused(self) -> None:
        """Refuse an index with a merge conflict, the path hidden."""
        self.make_tree()
        self.git(*COMMIT, "base")
        self.git("checkout", "--quiet", "-b", "other")
        (self.root / "src" / "a.c").write_text(SPDX + "int a = 1;\n")
        self.git("add", "src/a.c")
        self.git(*COMMIT, "other")
        self.git("checkout", "--quiet", "-")
        (self.root / "src" / "a.c").write_text(SPDX + "int a = 2;\n")
        self.git("add", "src/a.c")
        self.git(*COMMIT, "main")
        merge = ["git", "-C", str(self.root), *IDENTITY, "merge", "--quiet", "other"]
        self.assertNotEqual(subprocess.run(merge, capture_output=True, check=False).returncode, 0)
        self.assert_refused(f"unmerged index entry {public_check.hidden('src/a.c')}")

    def test_missing_blob_refused(self) -> None:
        """Refuse a staged blob that the object store no longer holds."""
        self.make_tree()
        show = ["git", "-C", str(self.root), "rev-parse", ":src/a.c"]
        blob = subprocess.run(show, capture_output=True, text=True, check=True).stdout.strip()
        (self.root / ".git" / "objects" / blob[:2] / blob[2:]).unlink()
        self.assert_refused(f"git cat-file: blob {blob} not readable")

    def test_git_fails(self) -> None:
        """Refuse a .git folder that is no repository."""
        self.make_tree(git=False)
        (self.root / ".git").mkdir()
        with mock.patch.dict(os.environ, {"GIT_CEILING_DIRECTORIES": str(self.tmp)}):
            self.assert_refused("git ls-files failed")

    def test_git_cannot_run(self) -> None:
        """Refuse a tree with .git when git cannot be found."""
        self.make_tree()
        with mock.patch.dict(os.environ, {"PATH": str(self.tmp / "empty")}):
            self.assert_refused("cannot run git: ")

    def test_list_is_a_link(self) -> None:
        """Refuse a list that is a symbolic link, in the index and on disk."""
        self.make_tree(git=False)
        lists = self.root / "lists.txt"
        lists.write_text((self.root / "public-paths.txt").read_text())
        (self.root / "public-paths.txt").unlink()
        os.symlink("lists.txt", self.root / "public-paths.txt")
        self.stage_all()
        self.assert_refused("public-paths.txt is a symbolic link")
        shutil.rmtree(self.root / ".git")
        self.assert_refused("public-paths.txt is a symbolic link")

    def test_file_entry_is_a_link(self) -> None:
        """Scan the target text of a file entry that is a link on disk."""
        self.make_tree(listed=(*DEFAULT_LIST, "filelink"), git=False)
        os.symlink(f"../{OPEN_HIT}", self.root / "filelink")
        self.assert_finding(f"filelink link-target {OPEN_RULE}")


class DiskReads(TreeCase):
    """Defensive refusals of the disk reader that a tree at rest does not reach."""

    def test_walk_refusal_names(self) -> None:
        """Hide a name outside the root as given; without a name use the walked folder."""
        self.make_tree(git=False)
        cases = (
            (OSError(13, "Permission denied", "/elsewhere/y"), "/elsewhere/y", "Permission denied"),
            (OSError(), "src", "walk error"),
        )
        for error, name, cause in cases:
            with self.subTest(name=name), self.assertRaises(RefusalError) as caught:
                public_check_tree.walk_refusal(self.root, self.root / "src", error)
            expected = f"{public_check.hidden(name)}: cannot be read ({cause})"
            self.assertEqual(str(caught.exception), expected)

    def test_read_below_a_link(self) -> None:
        """Refuse to read a file below a linked folder."""
        self.make_tree(git=False)
        os.symlink("src", self.root / "linked")
        with self.assertRaisesRegex(RefusalError, "a symbolic link in its path"):
            public_check_tree.read_disk(self.root, "linked/a.c", public_check_tree.MODE_FILE)

    def test_link_target_unreadable(self) -> None:
        """Refuse a link whose target text cannot be read (not a link any more)."""
        self.make_tree(git=False)
        with self.assertRaisesRegex(RefusalError, "cannot be read"):
            public_check_tree.read_disk(self.root, "src/a.c", public_check_tree.MODE_LINK)

    def test_read_error(self) -> None:
        """Refuse a file whose read fails after it was opened."""
        self.make_tree(git=False)
        stream = mock.MagicMock()
        stream.__enter__.return_value.read.side_effect = OSError(5, "Input/output error")
        # Python 3.9 has no parenthesized context managers: the patches go on a stack.
        with contextlib.ExitStack() as patches:
            patches.enter_context(mock.patch.object(os, "open", return_value=-1))
            patches.enter_context(mock.patch.object(os, "fdopen", return_value=stream))
            with self.assertRaisesRegex(RefusalError, "cannot be read"):
                public_check_tree.read_disk(self.root, "src/a.c", public_check_tree.MODE_FILE)


class SymlinkParents(TreeCase):
    """Without .git no file is read through a symbolic link."""

    def outside(self) -> Path:
        """Return a folder outside the listed paths with a planted hit in nested/x.c."""
        folder = self.tmp / "outside" / "nested"
        folder.mkdir(parents=True)
        (folder / "x.c").write_text(SPDX + OPEN_HIT + "\n")
        return folder.parent

    def test_folder_entry_below_a_link(self) -> None:
        """Refuse a folder entry below a linked folder."""
        self.make_tree(
            files={"src/a.c": None, "src/run.sh": None},
            listed=["src/nested/", "LICENSE"],
            git=False,
        )
        os.symlink(self.outside(), self.root / "src")
        self.assert_refused("public-paths.txt:3: a symbolic link in its path")

    def test_file_entry_below_a_link(self) -> None:
        """Refuse a file entry below a linked folder."""
        self.make_tree(
            files={"src/a.c": None, "src/run.sh": None},
            listed=["src/nested/x.c", "LICENSE"],
            git=False,
        )
        os.symlink(self.outside(), self.root / "src")
        self.assert_refused("public-paths.txt:3: a symbolic link in its path")

    def test_folder_entry_is_a_link(self) -> None:
        """Refuse a folder entry that is itself a link."""
        self.make_tree(files={"src/a.c": None, "src/run.sh": None}, git=False)
        os.symlink(self.outside(), self.root / "src")
        self.assert_refused("public-paths.txt:3: a symbolic link in its path")

    def test_walk_does_not_descend_a_linked_folder(self) -> None:
        """Take a linked folder met by the walk as one link entry."""
        self.make_tree(git=False)
        os.symlink(self.outside(), self.root / "src" / "dirlink")
        self.assertIn(TEN_FILES, self.assert_passes())
        staged = self.staged_files()
        self.assertIn("./src/dirlink", staged)
        self.assertFalse(any(name.startswith("./src/dirlink/") for name in staged), staged)

    def test_walk_reports_a_linked_folder_target(self) -> None:
        """Scan the target text of a linked folder met by the walk."""
        self.make_tree(git=False)
        os.symlink(f"../{OPEN_HIT}", self.root / "src" / "dirlink")
        self.assert_finding(f"src/dirlink link-target {OPEN_RULE}")


class ClosedFile(TreeCase):
    """A missing or empty closed pattern file: a notice, with --required a finding."""

    def test_missing_closed_skips_only_closed_scan(self) -> None:
        """Skip only the closed scan without the closed file; show no path of the machine."""
        self.make_tree(files={"src/a.c": SPDX + OPEN_HIT + "\n" + CLOSED_HIT + "\n"})
        output = self.assert_finding(f"src/a.c:4 {OPEN_RULE}", closed=False)
        self.assertIn(SKIPPED_DEFAULT, output)
        self.assertNotIn("closed-pattern", output)
        self.assertNotIn(str(self.root), output)

    def test_missing_closed_clean_tree_passes_with_notice(self) -> None:
        """Pass a clean tree without the closed file, with the notice."""
        self.make_tree()
        self.assertIn(SKIPPED_DEFAULT, self.assert_passes(closed=False))

    def test_missing_closed_required(self) -> None:
        """Find the missing closed file with --required, without the notice."""
        self.make_tree()
        output = self.assert_finding(
            "local/public-closed.txt closed-missing (--required)", "--required", closed=False
        )
        self.assertNotIn("SKIPPED (no", output)

    def test_empty_closed_required(self) -> None:
        """Find a closed file without a pattern with --required, else a notice."""
        self.make_tree()
        for text in ("", "# only a comment\n\n"):
            with self.subTest(text=text):
                self.closed.write_text(text)
                self.assert_finding("closed.txt closed-empty (--required)", "--required")
                output = self.assert_passes()
                self.assertIn(
                    "public-check: closed patterns SKIPPED (no pattern in closed.txt)", output
                )

    def test_default_closed_file_used(self) -> None:
        """Use local/public-closed.txt under the root by default."""
        self.make_tree(files={"src/a.c": SPDX + CLOSED_HIT + "\n"})
        (self.root / "local").mkdir()
        shutil.copyfile(self.closed, self.root / "local" / "public-closed.txt")
        self.assert_finding(
            "src/a.c:4 closed-pattern (public-closed.txt:2)", "--required", closed=False
        )


if __name__ == "__main__":
    unittest.main()
