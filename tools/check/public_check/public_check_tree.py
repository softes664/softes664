# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Reading the repository for the public check (public_check.py): git index or disk.

With .git the files the check reads (the allowlist and tools/config/leak-patterns.txt) and the
files it scans come from the index: the staged blobs, read by
`git cat-file --batch`, the bytes git publishes, also of a file changed or deleted in the work
tree; one snapshot for the rules and the scanned files. Without .git (as after an rsync without
it) they come from the disk, never through a symbolic link: a folder entry is walked
(`__pycache__/` and `*.pyc` left out), a linked folder met by the walk is one link entry, not
descended, a folder or file that cannot be read is refused. A symbolic link (index mode 120000)
is its stored target text, never followed. A file the check reads that is missing or a link is
refused. git runs without the caller's GIT_DIR, GIT_WORK_TREE and GIT_INDEX_FILE.
"""

from __future__ import annotations

import os
import subprocess
from collections.abc import Iterable, Mapping, Sequence
from functools import partial
from pathlib import Path
from typing import Final, NamedTuple, NoReturn

from public_check_findings import RefusalError, hidden

# git index entry modes (gitformat-index): regular file, symbolic link, submodule (gitlink).
MODE_FILE: Final = "100644"
MODE_LINK: Final = "120000"
MODE_SUBMODULE: Final = "160000"
# The index stage of a merged entry (git ls-files --stage); any other stage is a conflict.
STAGE_MERGED: Final = "0"
# git cat-file --batch: each object is `<id> <type> <size>`, LF, the bytes, LF.
BATCH_HEADER_FIELDS: Final = 3
# Variables of the caller that would point git at another repository or index.
GIT_LOCATION_VARIABLES: Final = ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE")
SKIPPED_FOLDER: Final = "__pycache__"
SKIPPED_SUFFIX: Final = ".pyc"


class IndexEntry(NamedTuple):
    """One tracked path of the index: its mode and its staged blob id."""

    mode: str
    blob_id: str


class OpenedFile(NamedTuple):
    """One path the allowlist opens: its mode and its staged blob id (None without .git)."""

    mode: str
    blob_id: str | None


class FileData(NamedTuple):
    """The bytes the check scans of one path: a link's target text or the file's bytes."""

    is_link: bool
    data: bytes


def git(root: Path, args: Sequence[str], stdin: bytes | None = None) -> bytes:
    """Return the output of a git command in *root*; refuse one that cannot run or fails."""
    env = {name: value for name, value in os.environ.items() if name not in GIT_LOCATION_VARIABLES}
    try:
        result = subprocess.run(
            ["git", "-C", str(root), *args], input=stdin, capture_output=True, env=env, check=False
        )
    except OSError as error:
        raise RefusalError(f"cannot run git: {error}") from None
    if result.returncode != 0:
        raise RefusalError(f"git {args[0]} failed")
    return result.stdout


def parse_stage(output: bytes) -> dict[str, IndexEntry]:
    """Return the entries of `git ls-files -z --stage` output; refuse an unmerged one."""
    paths = {}
    for record in output.split(b"\0"):
        if record:
            meta, _, name = record.partition(b"\t")
            mode, blob_id, stage = meta.decode("ascii").split()
            path = name.decode("utf-8", "surrogateescape")
            if stage != STAGE_MERGED:
                raise RefusalError(f"unmerged index entry {hidden(path)}")
            paths[path] = IndexEntry(mode, blob_id)
    return paths


def tracked(root: Path) -> dict[str, IndexEntry]:
    """Return the tracked paths of the index of *root*; raise RefusalError for an unmerged entry."""
    return parse_stage(git(root, ["ls-files", "-z", "--stage"]))


def split_batch(output: bytes, blob_ids: Sequence[str]) -> dict[str, bytes]:
    """Return the blobs of `git cat-file --batch` output for *blob_ids*, in that order.

    Raises RefusalError when an object is not the blob asked for (missing or of another type).
    """
    blobs, position = {}, 0
    for blob_id in blob_ids:
        end = output.index(b"\n", position)
        header = output[position:end].decode("ascii", "replace").split()
        if len(header) != BATCH_HEADER_FIELDS or header[0] != blob_id or header[1] != "blob":
            raise RefusalError(f"git cat-file: blob {blob_id} not readable")
        size_bytes = int(header[2])
        blobs[blob_id] = output[end + 1 : end + 1 + size_bytes]
        position = end + 1 + size_bytes + 1
    return blobs


def index_blobs(root: Path, blob_ids: Iterable[str]) -> dict[str, bytes]:
    """Return the staged blobs by blob id, read by one `git cat-file --batch` (none: no git run)."""
    unique = sorted(set(blob_ids))
    if not unique:
        return {}
    request = "".join(blob_id + "\n" for blob_id in unique).encode("ascii")
    return split_batch(git(root, ["cat-file", "--batch"], request), unique)


def link_in_path(root: Path, entry: str) -> bool:
    """Return True when a folder above *entry*, or a folder entry itself, is a symbolic link."""
    segments = entry.rstrip("/").split("/")
    count = len(segments) if entry.endswith("/") else len(segments) - 1
    return any(root.joinpath(*segments[: index + 1]).is_symlink() for index in range(count))


def walk_refusal(root: Path, target: Path, error: OSError) -> NoReturn:
    """Raise the RefusalError of a folder the walk under *target* cannot read, its name hidden."""
    folder = Path(error.filename) if error.filename else target
    try:
        name = folder.relative_to(root).as_posix()
    except ValueError:
        name = str(folder)
    raise RefusalError(f"{hidden(name)}: cannot be read ({error.strerror or 'walk error'})")


def walk_folder(root: Path, target: Path) -> dict[str, str]:
    """Return the files and symbolic links under the folder *target* as {path: mode}."""
    found = {}
    for current, folders, names in os.walk(target, onerror=partial(walk_refusal, root, target)):
        here = Path(current)
        folders[:] = sorted(folder for folder in folders if folder != SKIPPED_FOLDER)
        for name in folders:
            if (here / name).is_symlink():
                found[(here / name).relative_to(root).as_posix()] = MODE_LINK
        for name in names:
            if not name.endswith(SKIPPED_SUFFIX):
                path = here / name
                found[path.relative_to(root).as_posix()] = (
                    MODE_LINK if path.is_symlink() else MODE_FILE
                )
    return found


def on_disk(root: Path, entry: str) -> dict[str, str]:
    """Return the files and links on disk under a folder entry, or the file entry, by path."""
    target = root / entry
    if not entry.endswith("/"):
        if target.is_symlink():
            return {entry: MODE_LINK}
        return {entry: MODE_FILE} if target.is_file() else {}
    if not target.is_dir():
        return {}
    return walk_folder(root, target)


def read_disk(root: Path, path: str, mode: str) -> bytes:
    """Return the bytes of a file on disk, or a link's target text; never through a link.

    Raises RefusalError for a link in the path or a file that cannot be read.
    """
    if link_in_path(root, path):
        raise RefusalError(f"{hidden(path)}: a symbolic link in its path (never followed)")
    target = root / path
    if mode == MODE_LINK:
        try:
            return os.fsencode(os.readlink(target))
        except OSError:
            raise RefusalError(f"{hidden(path)}: cannot be read") from None
    try:
        handle = os.open(target, os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0))
    except OSError:
        raise RefusalError(f"{hidden(path)}: cannot be read") from None
    with os.fdopen(handle, "rb") as stream:
        try:
            return stream.read()
        except OSError:
            raise RefusalError(f"{hidden(path)}: cannot be read") from None


def check_text(root: Path, index: Mapping[str, IndexEntry] | None, path: str) -> str:
    """Return the text of a file the check reads: the staged blob with .git, else the disk file.

    Raises RefusalError for a file that is missing or a symbolic link.
    """
    if index is not None:
        if path not in index:
            raise RefusalError(f"{path} is missing (not in the index)")
        mode, blob_id = index[path]
        if mode == MODE_LINK:
            raise RefusalError(f"{path} is a symbolic link")
        data = index_blobs(root, [blob_id])[blob_id]
    else:
        if (root / path).is_symlink():
            raise RefusalError(f"{path} is a symbolic link")
        if not (root / path).is_file():
            raise RefusalError(f"{path} is missing")
        data = read_disk(root, path, MODE_FILE)
    return data.decode("utf-8", "surrogateescape")


def contents(root: Path, opened: Mapping[str, OpenedFile]) -> dict[str, FileData]:
    """Return the bytes of the opened paths: index blobs with .git, else the disk files."""
    blobs = index_blobs(root, [blob_id for _, blob_id in opened.values() if blob_id is not None])
    return {
        path: FileData(
            mode == MODE_LINK,
            blobs[blob_id] if blob_id is not None else read_disk(root, path, mode),
        )
        for path, (mode, blob_id) in opened.items()
    }
