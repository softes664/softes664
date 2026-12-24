#!/bin/sh
# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
# Source layout of the airborne folders and of the host tools, run by make source-layout (part of make check).
# Usage: tools/check/source_layout/source_layout.sh [ROOT]   (default: the current folder)
# Every C, header, assembly, linker script and make file (.c .h .s .ld .lds .mk, upper case too, Makefile) below
# core/, bsp/ and lib/ of ROOT must lie in one of these places; NAME is a module name (letters, digits, _):
#   core/NAME.c       core/include/NAME.h    core/NAME_priv.h (internal header, next to its part files)
#   lib/NAME.c        lib/include/NAME.h
#   bsp/include/NAME.h (the same for every board)
#   bsp/common/PART/NAME.c (the code of every board; decided first: every file in bsp/common/, of any
#     kind, must be one of these, so no header, assembly, link.ld or target.mk there)
#   bsp/BOARD/include/NAME.h (internal headers too)
#   bsp/BOARD/PART/NAME.c, .S with PART cpu, clock, console, enet or board
#   bsp/BOARD/link.ld, bsp/BOARD/target.mk (the build values of the board)
# Every file below tools/ (but __pycache__/, *.pyc, .DS_Store) must lie in one of these places; a folder TOOL has
# a script named after it, TOOL.py, TOOL.sh or TOOL_*.sh (names of a-z, 0-9, _):
#   tools/GROUP/TOOL/FILE, tools/GROUP/TOOL/testdata/... with GROUP check, bench or tables
#   tools/config/NAME.txt, NAME.toml (settings)    tools/hooks/pre-push, tools/hooks/test_*.py
# A test_*.py or test_*.sh lies in no testdata/ (make check would not run it), pre-push only in tools/hooks/, a module name is there once in tools/ (but
# testdata/). No *.py and no *.sh file lies in tests/ (the C tests): it is a tool.
# Which part a source belongs to, and which group a tool, is review; files of other kinds in core/, bsp/ and
# lib/ (but bsp/common/) are not looked at.
# A symbolic link there and a name with a line break are findings of their own. Output: `<path>: source layout: <reason>`
# or `<path>: tool layout: <reason>` per file elsewhere and a summary line for each of the two.
# Exit 0 every file in its place, 1 finding(s), 2 input error (a folder missing or not listable, no source file at all).
set -u
root=${1:-.}
for d in core bsp lib tests tools; do
  [ -d "$root/$d" ] || { echo "source_layout: no folder $d in $root" >&2; exit 2; }; done
links=$(CDPATH='' cd -- "$root" && find core bsp lib tools -type l 2>/dev/null) ||
  { echo "source_layout: cannot list every folder of $root" >&2; exit 2; }
[ -z "$links" ] || { printf '%s\n' "$links" | sed -e '/^tools/s/$/: tool layout:/' -e '/^tools/!s/$/: source layout:/' \
  -e 's/$/ a symbolic link (not followed by this check)/'; exit 1; }
# A name with a line break would be split or cut by the line lists below: a finding of its own, the
# break shown as ?.
nl='
'
breaks=$(CDPATH='' cd -- "$root" && find core bsp lib tools -name "*$nl*" \
  -exec sh -c 'for f; do printf "%s" "$f" | tr "\n" "?"; echo; done' sh {} + 2>/dev/null) ||
  { echo "source_layout: cannot list every folder of $root" >&2; exit 2; }
[ -z "$breaks" ] || { printf '%s\n' "$breaks" | sed -e '/^tools/s/$/: tool layout:/' -e '/^tools/!s/$/: source layout:/' \
  -e 's/$/ a name with a line break (not listed by this check)/'; exit 1; }
files=$(CDPATH='' cd -- "$root" && find core bsp lib ! -type d \
  \( -name '*.[cChHsS]' -o -name '*.[lL][dD]' -o -name '*.[lL][dD][sS]' \
     -o -name '*.[mM][kK]' -o -name '[mM]akefile' -o -name GNUmakefile \) 2>/dev/null) ||
  { echo "source_layout: cannot list every folder of $root" >&2; exit 2; }
[ -n "$files" ] || { echo "source_layout: no source file in $root" >&2; exit 2; }
common=$(CDPATH='' cd -- "$root" && { [ ! -e bsp/common ] || find bsp/common ! -type d; } 2>/dev/null) ||
  { echo "source_layout: cannot list every folder of $root" >&2; exit 2; }
files=$(printf '%s\n%s\n' "$files" "$common" | sed '/^$/d' | LC_ALL=C sort -u) ||
  { echo "source_layout: sort failed" >&2; exit 2; }
tools=$(CDPATH='' cd -- "$root" && find tools -name __pycache__ -prune -o ! -type d ! -name '*.pyc' ! -name .DS_Store \
  -print 2>/dev/null && find tests ! -type d \( -name '*.py' -o -name '*.sh' \) 2>/dev/null) ||
  { echo "source_layout: cannot list every folder of $root" >&2; exit 2; }
tools=$(printf '%s\n' "$tools" | LC_ALL=C sort) || { echo "source_layout: sort failed" >&2; exit 2; }
[ -n "$tools" ] || { echo "source_layout: no file in $root/tools" >&2; exit 2; }
rc=0
printf '%s\n' "$files" | awk '
  function found(reason) { print $0 ": source layout: " reason; findings++ }
  BEGIN {
    parts = "cpu|clock|console|enet|board"                 # the part folders, in one place
    n = split(parts, part, "|"); names = part[1]
    for (i = 2; i < n; i++) names = names ", " part[i]
    names = names " or " part[n] }
  /^bsp\/common(\/|$)/ {
    if ($0 !~ ("^bsp/common/(" parts ")/[A-Za-z0-9_]+\\.c$"))
      found("a file of bsp/common/ is a .c file in bsp/common/<part>/, part " names)
    next }
  /^(core|lib)\/[A-Za-z0-9_]+\.c$/ { next }
  /^core\/[A-Za-z0-9_]+_priv\.h$/ { next }
  /^(core|lib|bsp)\/include\/[A-Za-z0-9_]+\.h$/ && !/_priv\.h$/ { next }
  /^bsp\/[A-Za-z0-9_-]+\/include\/[A-Za-z0-9_]+\.h$/ && !/^bsp\/include\// { next }
  $0 ~ ("^bsp/[A-Za-z0-9_-]+/(" parts ")/[A-Za-z0-9_]+\\.[cS]$") && !/^bsp\/include\// { next }
  /^bsp\/[A-Za-z0-9_-]+\/(link\.ld|target\.mk)$/ && !/^bsp\/include\// { next }
  /\.[hH]$/ { found("a header lies in the include folder"); next }
  /\.[lL][dD][sS]?$/ { found("the linker script is bsp/<board>/link.ld"); next }
  /\.[mM][kK]$|\/(GNUm|[mM])akefile$/ { found("the build file of a board is bsp/<board>/target.mk"); next }
  /^bsp\// { found("a source of a board lies in bsp/<board>/<part>/, part " names); next }
  { found("a source of core/ and lib/ is a .c file in the folder itself") }
  END {
    if (findings) {
      print "source-layout: FAIL: " findings " of " NR " file(s) outside their place"; exit 1 }
    print "source-layout: " NR " file(s) of core/, bsp/ and lib/ in their place" }' || rc=1
printf '%s\n' "$tools" | awk -F/ '
  function found(reason) { print $0 ": tool layout: " reason; findings++ }
  /^tests\// { found("a Python or shell file lies in a folder of tools/, not in tests/"); next }
  /\.py$/ && $4 != "testdata" {
    if ($NF in module) { found("a second module of this name in tools/: " module[$NF]); next }
    module[$NF] = $0 }
  /^tools\/hooks\/(pre-push|test_[a-z0-9_]+\.py)$/ { next }
  /^tools\/hooks\// { found("tools/hooks/ holds pre-push and its test_*.py"); next }
  /^tools\/config\// {
    if (NF != 3 || !/\.(txt|toml)$/) found("tools/config/ holds settings only, .txt and .toml directly in it")
    next }
  !/^tools\/(check|bench|tables)\// { found("tools/ holds check/, bench/, tables/, config/ and hooks/ only"); next }
  NF < 4 || $3 !~ /^[a-z][a-z0-9_]*$/ { found("a tool lies in its own folder tools/" $2 "/<tool>/"); next }
  NF > 4 && $4 != "testdata" { found("a tool folder has no subfolder but testdata/"); next }
  $NF == "pre-push" { found("the push gate lies in tools/hooks/ (core.hooksPath)"); next }
  NF > 4 && $NF ~ /^test_.*\.(py|sh)$/ { found("a test lies in the tool folder itself, make check runs none in testdata/"); next }
  { folder = $2 "/" $3
    if (!(folder in named)) named[folder] = 0
    rest = substr($4, length($3) + 1)
    if (NF == 4 && index($4, $3) == 1 && rest ~ /^(\.py|\.sh|_[a-z0-9_]+\.sh)$/) named[folder] = 1 }
  END {
    for (folder in named) if (!named[folder]) {
      print "tools/" folder "/: tool layout: no script named after the folder"; findings++ }
    if (findings) { print "source-layout: FAIL: " findings " finding(s) on the place of the tools"; exit 1 }
    print "source-layout: " NR " file(s) of tools/ in their place" }' || rc=1
exit "$rc"
