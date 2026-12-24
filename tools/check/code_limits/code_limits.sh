#!/bin/sh
# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
# Limits of a function and of the file comment, run by make code-limits.
# Usage: tools/check/code_limits/code_limits.sh LIZARD WHITELIST FILE...   (LIZARD '-': the function limits are not checked)
# File comment and exception comments of every FILE (.c, .h, .S, linker script): file_comment_check.awk
# beside this script. Function limits of the .c and .h files by lizard with WHITELIST (an empty file: no
# whitelist) in place of ./whitelizard.txt: every function definition at most CCN 10 (-C 10), length 60
# lines (-L 60: name line to closing brace) and 5 parameters (-a 5); a path below apps/ of the tree
# (bench images; no '..') parameters only.
# Nesting depth is review (no lizard measure fits C: NS counts an else-if chain, ND misses levels).
# An exception is the comment `/* #lizard forgives: <reason> */` on its own line in column 1 (lizard drops
# the warnings of the next function that ends; printed as accepted). Refused (lizard would pass them
# silently): any other line that names lizard (`#lizard forgive`, `forgives(...)`, `forgive global`, no
# reason, indented) and the marker `GENERATED CODE` (lizard stops reading the file there).
# Exit 0 no finding, 1 finding(s).
set -u
[ "$#" -ge 3 ] || { echo "usage: code_limits.sh LIZARD WHITELIST FILE..." >&2; exit 2; }
lizard=$1; whitelist=$2; shift 2
for f in "$@"; do case "$f" in *[!A-Za-z0-9_./-]*)
  echo "code_limits: $f: a file name of A-Z a-z 0-9 _ . / - only (the lists are split at blanks)" >&2; exit 2;; esac; done
rc=0
for f in "$@"; do [ -s "$f" ] || { echo "$f: file comment: no leading purpose comment (empty file)"; rc=1; }; done
awk -f "$(dirname "$0")/file_comment_check.awk" "$@" || rc=1
cfiles=""; full=""; apps=""
for f in "$@"; do case "$f" in
  *..*.[ch]) cfiles="$cfiles $f"; full="$full $f";;
  apps/*.[ch]) cfiles="$cfiles $f"; apps="$apps $f";;
  *.c | *.h) cfiles="$cfiles $f"; full="$full $f";; esac; done
[ -n "$cfiles" ] || exit "$rc"
allowed='^[^:]*:[0-9]+:/\* #lizard forgives: [^*]*[A-Za-z0-9][^*]* \*/[[:space:]]*$'
# shellcheck disable=SC2086
if grep -H -n -F 'GENERATED CODE' $cfiles; then echo "code-limits: FAIL: GENERATED CODE stops lizard"; rc=1; fi
# shellcheck disable=SC2086
named=$(grep -H -n -i 'lizard' $cfiles)
bad=$(printf '%s\n' "$named" | grep -v -E -e "$allowed" -e '^$')
if [ -n "$bad" ]; then printf '%s\n' "$bad"
  echo "code-limits: FAIL: a lizard comment other than /* #lizard forgives: <reason> */"; rc=1; fi
printf '%s\n' "$named" | grep -E "$allowed" | sed 's/$/ (exception, accepted)/'
if [ "$lizard" = - ]; then exit "$rc"; fi
[ -f "$whitelist" ] && [ ! -s "$whitelist" ] || { echo "code_limits: whitelist $whitelist not an empty file" >&2; exit 2; }
# shellcheck disable=SC2086
if [ -n "$full" ] && ! "$lizard" -w -C 10 -L 60 -a 5 -W "$whitelist" $full; then
  echo "code-limits: FAIL: a function definition above CCN 10, length 60 or 5 parameters"; rc=1; fi
# shellcheck disable=SC2086
if [ -n "$apps" ] && ! "$lizard" -w -a 5 -C 100000 -L 1000000 -W "$whitelist" $apps; then
  echo "code-limits: FAIL: a function definition with more than 5 parameters"; rc=1; fi
[ "$rc" -eq 0 ] && echo "code-limits: every definition in $(echo $full | wc -w | tr -d ' ') .c/.h file(s) at most CCN 10, length 60, 5 parameters, in $(echo $apps | wc -w | tr -d ' ') of apps/ at most 5 parameters (lizard)"
exit "$rc"
