#!/bin/sh
# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
# Fixture cases of source_layout.sh, run by make source-layout: a small tree with one
# file in every allowed place must pass; the same tree with one file in a wrong place must fail with exactly
# the line of that file; a tree without the folders, with a folder that cannot be
# listed or without any source file is an input error.
# Usage: tools/check/source_layout/test_source_layout.sh
set -u
script=$(CDPATH='' cd -- "$(dirname "$0")" && pwd)/source_layout.sh; rc=0
tmp=$(mktemp -d) || exit 2
trap 'chmod -R u+rwx "$tmp"; rm -rf "$tmp"' EXIT
good="core/es_a.c core/es_a_io.c core/es_a_priv.h core/include/es_a.h lib/udiv.c lib/include/udiv.h
bsp/include/console.h bsp/brd-1/link.ld bsp/brd-1/include/regs.h bsp/brd-1/include/enet_priv.h
bsp/brd-1/cpu/startup.S bsp/brd-1/cpu/irq.c bsp/brd-1/clock/timer.c bsp/brd-1/console/uart.c
bsp/brd-1/enet/enet.c bsp/brd-1/board/bsp.c bsp/brd2/include/regs2.h bsp/brd2/cpu/start2.S bsp/brd2/link.ld
bsp/brd-1/target.mk bsp/brd2/target.mk bsp/common/console/console.c bsp/common/board/store.c"
count=$(echo "$good" | wc -w | tr -d ' ')
good_tools="tools/check/a_check/a_check.py tools/check/a_check/a_check_part.py tools/check/a_check/test_a_check.py
tools/check/a_check/a_reference.txt tools/check/a_check/testdata/good/core/a.c tools/check/b2/b2.sh tools/bench/runs/runs_one.sh
tools/tables/gen/gen.py tools/config/ruff.toml tools/config/list.txt tools/hooks/pre-push tools/hooks/test_hook.py"
tools_count=$(echo "$good_tools" | wc -w | tr -d ' ')
air_ok="source-layout: $count file(s) of core/, bsp/ and lib/ in their place"
tools_ok="source-layout: $tools_count file(s) of tools/ in their place"
place() { mkdir -p "$(dirname "$tmp/tree/$1")" && : > "$tmp/tree/$1"; }
fresh() { rm -rf "$tmp/tree" && for f in $good core/.gitkeep core/es_a.c.dump $good_tools \
  tests/core/test_a.c tools/.DS_Store tools/check/a_check/__pycache__/x.pyc tools/y.pyc; do place "$f" || exit 2; done; }
# expect <label> <exit status> <whole expected output>
expect() {
  out=$(sh "$script" "$tmp/tree" 2>&1); got=$?
  if [ "$got" -ne "$2" ] || [ "$out" != "$3" ]; then
    printf '%s\n' "$out"; echo "source-layout fixture $1: FAIL: exit $got, expected $2 with '$3'"; rc=1
  else echo "source-layout fixture $1: exit $got"; fi
}
# wrong <path> <reason>: the good tree and this one file more
wrong() {
  fresh; place "$1"
  expect "$1" 1 "$1: source layout: $2
source-layout: FAIL: 1 of $((count + 1)) file(s) outside their place
$tools_ok"
}
fresh; expect "good tree" 0 "$air_ok
$tools_ok"
header="a header lies in the include folder"
for f in bsp/brd-1/mmu.h bsp/brd-1/enet/enet.h bsp/brd-1/cpu/irq_priv.h bsp/brd-1/cpu/include/irq.h bsp/console.h \
  bsp/brd-1/include/sub/a.h core/es_a.h core/include/es_a_priv.h core/include/sub/a.h lib/udiv.h lib/udiv_priv.h lib/include/udiv_priv.h \
  bsp/include/console_priv.h core/es_a.H; do wrong "$f" "$header"; done
board="a source of a board lies in bsp/<board>/<part>/, part cpu, clock, console, enet or board"
for f in bsp/brd-1/bsp.c bsp/brd-1/startup.S bsp/x.c bsp/include/console.c bsp/brd-1/include/regs.c \
  bsp/include/cpu/x.c bsp/brd-1/net/x.c bsp/brd-1/cpu/sub/x.c bsp/brd-1/cpu/start.s bsp/brd-1/enet/mac.C \
  "bsp/brd-1/cpu/a b.c"; do wrong "$f" "$board"; done
common="a file of bsp/common/ is a .c file in bsp/common/<part>/, part cpu, clock, console, enet or board"
for f in bsp/common/x.c bsp/common/include/console.h bsp/common/console/console.h bsp/common/board/store_priv.h \
  bsp/common/link.ld bsp/common/target.mk bsp/common/board/target.mk bsp/common/cpu/start.S bsp/common/cpu/start.s \
  bsp/common/board/notes.txt bsp/common/.gitkeep bsp/common/net/x.c bsp/common/console/sub/x.c bsp/common/console/a.C \
  "bsp/common/console/a b.c" bsp/common/include/sub/x.c; do wrong "$f" "$common"; done
plain="a source of core/ and lib/ is a .c file in the folder itself"
for f in core/include/es_a.c core/sub/es_b.c core/start.S lib/include/udiv.c lib/sub/x.c lib/x.s; do wrong "$f" "$plain"; done
script_place="the linker script is bsp/<board>/link.ld"
for f in bsp/link.ld bsp/include/link.ld core/link.ld bsp/brd-1/cpu/link.ld bsp/brd-1/ram.ld bsp/brd-1/link.lds; do
  wrong "$f" "$script_place"; done
build_place="the build file of a board is bsp/<board>/target.mk"
for f in bsp/target.mk bsp/include/target.mk core/target.mk lib/x.mk bsp/brd-1/cpu/target.mk bsp/brd-1/include/target.mk \
  bsp/brd-1/brd.mk bsp/brd2/Board.MK bsp/brd2/Makefile core/GNUmakefile lib/makefile; do wrong "$f" "$build_place"; done
fresh; place bsp/brd-1/b.c; place core/a.h
expect "two files" 1 "bsp/brd-1/b.c: source layout: $board
core/a.h: source layout: $header
source-layout: FAIL: 2 of $((count + 2)) file(s) outside their place
$tools_ok"
# wrong_tool <path> <reason> [<path in the finding>]: the good tree and this one file more
wrong_tool() {
  fresh; place "$1"
  expect "$1" 1 "$air_ok
${3:-$1}: tool layout: $2
source-layout: FAIL: 1 finding(s) on the place of the tools"
}
group="tools/ holds check/, bench/, tables/, config/ and hooks/ only"
for f in tools/a.py tools/.gitkeep tools/testdata/x.c tools/other/a/a.py tools/checks/a/a.py; do wrong_tool "$f" "$group"; done
for f in tools/check/a.py tools/check/notes.txt tools/check/a-check/a-check.py "tools/check/a b/a b.py"; do
  wrong_tool "$f" "a tool lies in its own folder tools/check/<tool>/"; done
wrong_tool tools/bench/a.sh "a tool lies in its own folder tools/bench/<tool>/"
for f in tools/check/a_check/sub/a.py tools/check/a_check/test/testdata/a.c; do
  wrong_tool "$f" "a tool folder has no subfolder but testdata/"; done
for f in tools/config/a.py tools/config/a.sh tools/config/a.awk tools/config/pre-push tools/config/sub/a.txt; do
  wrong_tool "$f" "tools/config/ holds settings only, .txt and .toml directly in it"; done
for f in tools/hooks/pre-commit tools/hooks/sub/pre-push tools/hooks/help.py; do
  wrong_tool "$f" "tools/hooks/ holds pre-push and its test_*.py"; done
for f in tests/board/gen.py tests/run.sh; do wrong_tool "$f" "a Python or shell file lies in a folder of tools/, not in tests/"; done
for f in test_b.py test_b.sh; do wrong_tool "tools/check/a_check/testdata/$f" "a test lies in the tool folder itself, make check runs none in testdata/"; done
wrong_tool tools/check/a_check/pre-push "the push gate lies in tools/hooks/ (core.hooksPath)"
fresh; place tools/tables/b/b.py; place tools/tables/b/a_check.py
expect "module twice" 1 "$air_ok
tools/tables/b/a_check.py: tool layout: a second module of this name in tools/: tools/check/a_check/a_check.py
source-layout: FAIL: 1 finding(s) on the place of the tools"
for f in test_new.py new.txt new_part.py renewed.py testdata/new.py; do
  wrong_tool "tools/check/new/$f" "no script named after the folder" tools/check/new/; done
fresh; place core/a.h; place tools/a.py
expect "both rules" 1 "core/a.h: source layout: $header
source-layout: FAIL: 1 of $((count + 1)) file(s) outside their place
tools/a.py: tool layout: $group
source-layout: FAIL: 1 finding(s) on the place of the tools"
fresh; rm -r "$tmp/tree/tools/bench" "$tmp/tree/tools/hooks"
expect "public copy" 0 "$air_ok
source-layout: $((tools_count - 3)) file(s) of tools/ in their place"
link=": source layout: a symbolic link (not followed by this check)"
fresh; mv "$tmp/tree/bsp/brd-1/include" "$tmp/tree/elsewhere"; ln -s ../../elsewhere "$tmp/tree/bsp/brd-1/include"
expect "linked folder" 1 "bsp/brd-1/include$link"
fresh; mv "$tmp/tree/lib" "$tmp/tree/elsewhere"; ln -s elsewhere "$tmp/tree/lib"; expect "linked lib/" 1 "lib$link"
fresh; ln -s es_a.c "$tmp/tree/core/es_b.c"; expect "linked file" 1 "core/es_b.c$link"
fresh; ln -s a_check.py "$tmp/tree/tools/check/a_check/b.py"
expect "linked tool" 1 "tools/check/a_check/b.py: tool layout: a symbolic link (not followed by this check)"
# A name with a line break: last of the list (the break would be cut off) and inside a name.
nl='
'
brk="a name with a line break (not listed by this check)"
fresh; place "bsp/common/board/probe.c$nl"; expect "line break at the end" 1 "bsp/common/board/probe.c?: source layout: $brk"
fresh; place "core/es_b${nl}x.c"; place "tools/check/a_check/b${nl}c.py"
expect "line break inside" 1 "core/es_b?x.c: source layout: $brk
tools/check/a_check/b?c.py: tool layout: $brk"
fresh; rm -r "$tmp/tree/lib"; expect "no lib/" 2 "source_layout: no folder lib in $tmp/tree"
fresh; rm -r "$tmp/tree/tools"; expect "no tools/" 2 "source_layout: no folder tools in $tmp/tree"
fresh; chmod 000 "$tmp/tree/bsp/brd-1/enet"
if ls "$tmp/tree/bsp/brd-1/enet" >/dev/null 2>&1; then echo "source-layout fixture not listable: SKIPPED (root)"
else expect "not listable" 2 "source_layout: cannot list every folder of $tmp/tree"; fi
chmod 755 "$tmp/tree/bsp/brd-1/enet"
rm -rf "$tmp/tree"; mkdir -p "$tmp/tree/core" "$tmp/tree/bsp" "$tmp/tree/lib" "$tmp/tree/tests" "$tmp/tree/tools"
expect "no source file" 2 "source_layout: no source file in $tmp/tree"
place core/es_a.c; expect "empty tools/" 2 "source_layout: no file in $tmp/tree/tools"
exit "$rc"
