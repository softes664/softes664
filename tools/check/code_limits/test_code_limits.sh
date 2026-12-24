#!/bin/sh
# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
# Fixture cases of tools/check/code_limits/code_limits.sh, run by make code-limits: each fixture of
# tests/limits/ alone must give its expected line and exit status (bounds: CCN 10 and length 60 pass,
# 11 and 61 fail; a copy below apps/: parameters only, also in one run with a file of the full check).
# Usage: tools/check/code_limits/test_code_limits.sh LIZARD WHITELIST   (LIZARD '-': the cases that need lizard are skipped)
set -u
lizard=$1; here=$(cd "$(dirname "$0")" && pwd) || exit 2; fix=$here/../../../tests/limits; rc=0
whitelist=$(cd "$(dirname "$2")" && pwd)/$(basename "$2") || exit 2
# case <fixture(s), blank separated, below $fix (empty: the current dir)> <exit status> <expected text> [lizard]
check() {
  if [ "${4:-}" = lizard ] && [ "$lizard" = - ]; then echo "code-limits fixture $1: SKIPPED (no lizard)"; return; fi
  files=""; for n in $1; do files="$files ${fix:+$fix/}$n"; done
  # shellcheck disable=SC2086
  out=$(sh "$here/code_limits.sh" "$lizard" "$whitelist" $files 2>&1); got=$?
  if [ "$got" -ne "$2" ] || ! printf '%s\n' "$out" | grep -q -F -- "$3"; then
    printf '%s\n' "$out"; echo "code-limits fixture $1: FAIL: exit $got, expected $2 with '$3'"; rc=1
  else echo "code-limits fixture $1: exit $got: $(printf '%s\n' "$out" | grep -m1 -F -- "$3")"; fi
}
check params6.c 1 "fixture_six has" lizard
check ccn11.c 1 "fixture_ccn11 has 35 NLOC, 11 CCN" lizard
check ccn10.c 0 "in 1 .c/.h file(s) at most CCN 10, length 60, 5 parameters" lizard
check long61.c 1 "fixture_long61 has 5 NLOC, 1 CCN, 15 token, 1 PARAM, 61 length" lizard
check long60.c 0 "in 1 .c/.h file(s) at most CCN 10, length 60, 5 parameters" lizard
check forgive_reason.c 0 "(exception, accepted)" lizard
check forgive_noreason.c 1 "a lizard comment other than"
check forgive_bare.c 1 "a lizard comment other than"
check forgive_metric.c 1 "a lizard comment other than"
check generated.c 1 "GENERATED CODE stops lizard"
check comment20.c 0 "file comments at most 20 lines, 0 accepted by an exception, 0 finding(s)"
check comment21.c 1 "file comment: 21 lines (at most 20)"
check nocomment.c 1 "file comment: no leading purpose comment"
check exception_file_comment.c 0 "file comment: 21 lines, accepted by its exception"
check exception_other_topic.c 1 "file comment: 21 lines (at most 20)"
check splice.c 1 "file comment: a line splice"
check forgive_indented.c 1 "a lizard comment other than"
tmp=$(mktemp -d) || exit 2
mkdir "$tmp/apps" && cp "$fix/ccn11.c" "$fix/long61.c" "$fix/params6.c" "$tmp/apps/" && cp "$fix/ccn11.c" "$tmp/" \
  && : > "$tmp/empty.c" || exit 2
# Exceptions from a coding rule in a comment after the file comment: a rule number in place of the topic (in two
# parts, so that this file holds none), a topic that is not in the list, no reason, two on one line of which the
# first has no reason, and one in the right form.
exception() { { cat "$fix/comment20.c"; printf 'int fixture;  /* %s */\n' "$2"; } > "$tmp/$1.c" || exit 2; }
exception number "CS""-14: a reason"
exception topic "Exception (weather): a reason"
exception noreason "Exception (constant):"
exception two "Exception (constant): Exception (module files): a reason"
exception good "Exception (constant): an address of the manual"
# comment21.c as a header, the exception in the part of the file comment after its include guard
awk '$0 == " * line 1" { print " */\n#ifndef GUARD_H\n#define GUARD_H\n/* Exception (file comment): a reason"; next } 1' \
  "$fix/comment21.c" > "$tmp/guard.h" || exit 2
# comment20.c with another header form than the three lines: counted in the file comment
h1='/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich'; h2=' * SPDX-License-Identifier: Apache-2.0'
h3=' * softes664: ARINC 664 Part 7 End System'
{ echo '/* SPDX-License-Identifier: Apache-2.0 */'; sed 1,3d "$fix/comment20.c"; } > "$tmp/oneline.c" &&
  { printf '%s\n' "$h1" "$h3" "$h2 */"; sed 1,3d "$fix/comment20.c"; } > "$tmp/order.c" &&
  { printf '%s\n' "$h1" "$h2 */"; sed 1,3d "$fix/comment20.c"; } > "$tmp/twolines.c" || exit 2
fix=$tmp; check empty.c 1 "file comment: no leading purpose comment (empty file)"
check oneline.c 1 "file comment: 21 lines (at most 20)"
check order.c 1 "file comment: 23 lines (at most 20)"
check twolines.c 1 "file comment: 22 lines (at most 20)"
check number.c 1 "exception comment: a rule number, not the form Exception (<topic>): <reason>"
check topic.c 1 "exception comment: no topic of the list"
check noreason.c 1 "exception comment: no reason on its line"
check two.c 1 "exception comment: no reason on its line"
check guard.h 0 "lines, accepted by its exception"
check good.c 0 "0 accepted by an exception, 0 finding(s)"
# a path below apps/ of the tree (bench images, as make passes it, run in $tmp): parameters only
cd "$tmp" || exit 2; fix=
check apps/ccn11.c 0 "in 1 of apps/ at most 5 parameters" lizard
check apps/long61.c 0 "in 1 of apps/ at most 5 parameters" lizard
check apps/params6.c 1 "fixture_six has" lizard
check apps/../ccn11.c 1 "fixture_ccn11 has 35 NLOC, 11 CCN" lizard
check "ccn11.c apps/long61.c" 1 "fixture_ccn11 has 35 NLOC, 11 CCN" lizard
cd / && rm -r "$tmp"
exit "$rc"
