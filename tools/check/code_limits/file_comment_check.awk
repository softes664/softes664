# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
# File comment check of make code-limits: every .c, .h, .S and linker script file starts with a purpose
# comment of at most max (default 20) lines, and every exception from a coding rule has its one form.
# Usage: awk -f tools/check/code_limits/file_comment_check.awk [-v max=N] [-v counts=1] FILE...
# The file comment is the leading region of lines that hold only comment text (/* */, //, and @ in .S
# files) or blanks, up to the first other line. First lines that are exactly the three header lines
# (`/* SPDX-FileCopyrightText: ...`, ` * SPDX-License-Identifier: ...`, ` * softes664: ... */`, HDR
# below) are passed over (not counted, not a purpose comment); any other form is counted. One
# include guard (`#ifndef X` directly followed by `#define X`) is passed over, not counted; after it
# the region goes on, counted up to its last comment line. No comment line in the region: "no leading
# purpose comment". Above max lines: a finding, unless a counted line holds the exception
# `Exception (file comment): <reason>`: then a notice. A counted line that ends in a backslash (line
# splice) is a finding. counts=1 prints `<file> <lines> <commented>`.
# Exceptions, in the comments of the whole file: `Exception (<topic>): <reason>`, the topic one of TOPICS,
# the reason with a letter or digit on the same line before any next exception; another form is a finding,
# and so is the number of a rule of the coding standard with a colon in place of the topic.
# An empty file gives no line to awk: tools/check/code_limits/code_limits.sh refuses it before.
# Output: one line per finding or notice, then a summary. Exit 0 no finding, 1 finding(s).
BEGIN { if (max == "") max = 20; HDR[1] = "/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich"
  HDR[2] = " * SPDX-License-Identifier: Apache-2.0"; HDR[3] = " * softes664: ARINC 664 Part 7 End System */"
  TOPICS = "^(unbounded loop|wait in an interrupt handler|console output in an interrupt handler|" \
    "module files|file comment|function length|inline assembly|constant)[)][[:space:]]*:" }
FNR == 1 { if (NR > 1) finish(); file = FILENAME; n = 0; inblock = 0; asm = (file ~ /\.S$/) }
{ n++; raw[n] = $0; split_line($0); code[n] = c_out; ctext[n] = c_text; check_exceptions(c_text) }
END { if (NR > 0) finish()
  printf "file-comment: %d file(s), file comments at most %d lines, %d accepted by an exception, %d finding(s)\n", files, max, accepted, found
  exit (found > 0) }

# Sets c_out (the line with its comments blanked) and c_text (the comment text of the line).
function split_line(line,    p, q, a, best, kind) {
  c_out = ""; c_text = ""
  while (line != "") {
    if (inblock) {
      p = index(line, "*/")
      if (p == 0) { c_text = c_text line; line = "" }
      else { c_text = c_text substr(line, 1, p + 1); line = substr(line, p + 2); inblock = 0 }
      continue
    }
    best = 0; kind = ""
    p = index(line, "/*"); if (p) { best = p; kind = "block" }
    q = index(line, "//"); if (q && (best == 0 || q < best)) { best = q; kind = "line" }
    a = asm ? index(line, "@") : 0; if (a && (best == 0 || a < best)) { best = a; kind = "line" }
    if (best == 0) { c_out = c_out line; line = ""; continue }
    c_out = c_out substr(line, 1, best - 1)
    if (kind == "block") { inblock = 1; c_text = c_text "/*"; line = substr(line, best + 2) }
    else { c_text = c_text substr(line, best); line = "" }
  }
}

function blank(s) { return s ~ /^[[:space:]]*$/ }
function region_end(from,    i) { for (i = from; i <= n && blank(code[i]); i++); return i }
function has_comment(i) { return ctext[i] ~ /[^[:space:]]/ }
# Reads the exceptions of one line of comment text: a finding for each one not in the form above, and
# file_reason set for the topic `file comment`.
function check_exceptions(t,    topic, rest) {
  file_reason[n] = 0
  if (t ~ /(^|[^A-Za-z0-9_-])CS-[0-9]+[[:space:]]*:/) {
    print file ":" n ": exception comment: a rule number, not the form Exception (<topic>): <reason>"; found++ }
  while (match(t, /Exception [(]/)) {
    t = substr(t, RSTART + RLENGTH)
    if (!match(t, TOPICS)) { print file ":" n ": exception comment: no topic of the list"; found++; continue }
    topic = substr(t, 1, RLENGTH); rest = substr(t, RLENGTH + 1)
    if (match(rest, /Exception [(]/)) rest = substr(rest, 1, RSTART - 1)
    if (rest !~ /[A-Za-z0-9]/) { print file ":" n ": exception comment: no reason on its line"; found++ }
    else if (topic ~ /^file comment[)]/) file_reason[n] = 1
  }
}

function finish(    start, end, i, count, commented, last, guard, marker, after, splice) {
  files++
  start = (raw[1] == HDR[1] && raw[2] == HDR[2] && raw[3] == HDR[3]) ? 4 : 1
  end = region_end(start); count = end - start; commented = 0; marker = 0
  for (i = start; i < end; i++) { if (has_comment(i)) commented = 1; if (file_reason[i]) marker = 1; if (raw[i] ~ /\\$/) splice = 1 }
  if (end + 1 <= n && match(code[end], /^[[:space:]]*#[[:space:]]*ifndef[[:space:]]+[A-Za-z_][A-Za-z0-9_]*[[:space:]]*$/)) {
    guard = code[end]; sub(/^[[:space:]]*#[[:space:]]*ifndef[[:space:]]+/, "", guard); sub(/[[:space:]]*$/, "", guard)
    if (code[end + 1] ~ ("^[[:space:]]*#[[:space:]]*define[[:space:]]+" guard "[[:space:]]*$")) {
      after = end + 2; last = after - 1
      for (i = after; i < region_end(after); i++) if (has_comment(i)) last = i
      for (i = after; i <= last; i++) { count++; if (has_comment(i)) commented = 1
        if (file_reason[i]) marker = 1; if (raw[i] ~ /\\$/) splice = 1 }
    }
  }
  if (counts) print file, count, commented
  if (splice) { print file ": file comment: a line splice (backslash at the end)"; found++ }
  if (!commented) { print file ": file comment: no leading purpose comment"; found++ }
  else if (count > max && marker) { print file ": file comment: " count " lines, accepted by its exception"; accepted++ }
  else if (count > max) { print file ": file comment: " count " lines (at most " max ")"; found++ }
  delete raw; delete code; delete ctext; delete file_reason
}
