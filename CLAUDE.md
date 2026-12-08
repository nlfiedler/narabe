# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Overview

narabe is a hobby project: in-memory string sorting algorithms in C11 (burstsort, funnelsort,
with multikey quicksort as the baseline), compared on speed. It revisits the user's old Java
project `../burstsort4j`, which is useful for what was tried but is old and not authoritative.
The user is not fluent in C; explain C-specific reasoning in plain terms when reporting changes.

Implement from the papers, not from other people's code. The PDFs (not in the repo, for
copyright reasons) are in `~/Downloads/sorting/`; the README's References section lists them.
Name the paper and section a piece of code follows in a comment near it.

## Commands

```sh
make                 # build/bench, build/gendata
make test            # unit tests
make sanitize        # unit tests with ASan + UBSan (build/sanitize)
make bench           # env: SIZE, TYPES, REPEAT, ALGS, DATA_DIR
build/unit_tests NAME...   # run only the named tests (names as in RUN(...))
```

Warnings are strict; keep the build warning-free with GCC and Clang. `../bdsort`'s CLAUDE.md
describes Docker contexts for Linux testing (colima arm64, yubaba x86_64), which work here too.

## Architecture

- `src/narabe.h`: every algorithm is a `narabe_sort_fn` (sort `unsigned char **` pointers to
  NUL-terminated strings in unsigned byte order; return 0, or -1 on allocation failure).
- `src/algorithms.c`: the table `narabe_algorithms`. Adding an entry makes the unit tests and
  the benchmark cover the new algorithm.
- `src/mkqsort.c`: multikey quicksort, copied from bdsort (David B. Ring's copyright).
- `tests/unit_tests.c`: runs each algorithm over edge cases and random inputs and checks the
  output against qsort, including that the output is a permutation of the input pointers.
- `bench/bench.c`: loads a file of lines into memory and times each algorithm (best of
  `-r` runs), verifying every result. `bench/gendata.c` (from bdsort) makes the data sets.
