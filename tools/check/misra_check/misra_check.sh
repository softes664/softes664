#!/bin/sh
# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
# MISRA check step of `make misra`: runs one cppcheck command and fails on any finding.
#
# Usage: tools/check/misra_check/misra_check.sh CPPCHECK [ARGS...]
#   Runs "CPPCHECK ARGS..." (the Makefile passes --quiet, so a clean run prints nothing), shows its
#   output and exits 1 when cppcheck exited non-zero OR printed anything (stdout or stderr).
#
# Why the output counts and not only the exit status: cppcheck 2.13 sets --error-exitcode only for
# findings of the per-file stage. The MISRA addon reports its whole-program rules (for example
# 2.3, 2.4, 2.5, 5.6..5.9, 8.4..8.6) after all files are checked, and those findings leave the exit
# status 0 (seen with rules 5.9 and 2.5). Every line printed by a --quiet run is a finding (or an
# error of the tool), so non-empty output fails the step.
set -u

if [ "$#" -lt 1 ]; then
    echo "usage: misra_check.sh CPPCHECK [ARGS...]" >&2
    exit 2
fi

out=$("$@" 2>&1)
rc=$?
if [ -n "$out" ]; then
    printf '%s\n' "$out"
fi
if [ "$rc" -ne 0 ]; then
    echo "misra: FAIL (cppcheck exit status $rc)"
    exit 1
fi
if [ -n "$out" ]; then
    echo "misra: FAIL (cppcheck printed findings, exit status 0)"
    exit 1
fi
exit 0
