<!-- SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
SPDX-License-Identifier: Apache-2.0
softes664: ARINC 664 Part 7 End System -->
# Contributing to softes664

Help is welcome. This page says how a change gets into softes664, and how to build and test the code.
How to run the example on a board is in [README.md](README.md).

## Pull requests are off, issues are open

This repository is a copy. The work happens in another repository, which also holds the requirements,
the reviews and the test records that DO-178C, the standard for software in civil aircraft, asks for.
Every change of the code has to go through them. Each release arrives here as one commit, so a pull
request would have nowhere to land.

Please open an [issue](https://github.com/softes664/softes664/issues) for:

- **a fault**: what you did, what you expected and what happened. Add the version (the file `VERSION`; the
  board also prints it below the logo), the text of the serial console and, if you changed it, the
  configuration table;
- **a question or a suggestion**: what you want to do and what stops you;
- **an offer to help**: describe the change before you start, so that nobody works on something that
  cannot be taken.

## How an agreed change gets in

1. You put the change into the issue as a patch, or link a branch of your fork.
2. The maintainer takes it into the work repository with you as its author. Requirements and tests are
   changed with it, and it passes the same checks as every other change.
3. It arrives here with a later release. The commit of that release names you as a co-author
   (`Co-authored-by:`), so GitHub shows you on the commit and among the contributors.

The address in that line is the no-reply address of your GitHub account, never another one. If you do not
want to be named, say so in the issue.

A contribution is under the Apache License 2.0, like the project (section 5 of the licence).

## Where things are

| Folder | Content |
|---|---|
| `core/` | the End System itself: table check, schedule, ports, frames. It knows no hardware |
| `lib/` | small functions used by `core/` and `bsp/` |
| `bsp/` | everything that belongs to a board: start, timer, interrupts, memory protection, console, Ethernet driver |
| `configs/` | which board, driver and network belong together |
| `apps/` | the programs: `hello` (does the board run?), `enet_probe` (prints the Ethernet registers), `tx_example` (sends frames) |
| `tests/` | tests in C that run on a PC, with replacements for the hardware |
| `tools/` | the generator of the configuration tables and the scripts of the checks |

`core/` reaches the hardware only through two interfaces, `core/include/board.h` and
`core/include/netif.h`. An application sends through `core/include/es_txport.h`. Limits and sizes of the
board are in `bsp/imx6q-sabrelite/include/board_config.h`.

## Build

On a Linux PC (x86-64), in the folder of the cloned repository, with the compiler installed as in the
README. Another folder for the compiler:
add `TOOLCHAIN=FOLDER`.

```sh
make
make APP=enet_probe
make APP=tx_example
```

The first command builds `hello`. The results are `build/<name>.elf` and `build/<name>.bin`. A warning of the
compiler stops the build. `make clean` removes `build/`.

## Tests and checks

| Command | What it does | Where it runs |
|---|---|---|
| `make test` | the tests in C, then every test table through the table check | Linux x86-64 with `gcc` |
| `make test-tools` | the tests of the Python tools | Linux or macOS with Python 3 |
| `make check` | both and the checks below | Linux x86-64 with `gcc`, Python 3 and `cppcheck` |

`make test` does not run on macOS or on an ARM computer: some tests use x86-64 instructions. None of the
three commands needs the compiler for the board or a board. `make CHECK_JOBS=8 check` runs up to
8 checks at the same time.

Besides the tests, `make check` looks at:

- wrong settings: the build must refuse them;
- the MISRA C:2012 rules, with `cppcheck`; tried with version 2.13;
- `core/` and `lib/`: they compile with the PC compiler alone, without any header of a board;
- the place of every file, and the length of the comment at its top;
- private data and references to documents that are not public.

Some checks need files that are not public, for example the requirements, or a program that is not
installed. They print a line with `SKIPPED` and count as passed. The maintainer runs all of them before
a release.

## Rules for code and text

- C99 without compiler extensions in `core/` and `lib/`. No dynamic memory, no recursion, no
  floating point.
- Every loop that waits for hardware has a time limit.
- A comment says why the code is as it is.
- The line `/* Implements: LLR-... */` above a function names the requirements it fulfils. Leave it as it
  is; for a new function the maintainer adds it.
- An exception from a rule stands in a comment beside the code, in the form
  `Exception (<topic>): <reason>` on one line. The topics for C code are listed in
  `tools/check/code_limits/file_comment_check.awk`.
- Everything is in English, in short and plain sentences.
- A new file starts with the same three lines (copyright, licence, project) as the others.
