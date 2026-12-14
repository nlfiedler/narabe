# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Overview

narabe is a hobby project: in-memory string sorting algorithms in C11 (burstsort, funnelsort,
with multikey quicksort as the baseline), compared on speed. It revisits the user's old Java
project `../burstsort4j`, which is useful for what was tried but is old and not authoritative.
The user is not fluent in C; explain C-specific reasoning in plain terms when reporting changes.

Implement from the papers, not from other people's code. The PDFs (not in the repo, for
copyright reasons) are in `/Volumes/shared/Research/Sorting/`; the README's References section
lists them. Name the paper and section a piece of code follows in a comment near it.

Results differ by machine: on Apple silicon, plain P-burstsort beats the copying variants; on
the x86_64 Xeon (`yubaba`), CP-burstsort wins as the papers report. Benchmark on both before
drawing conclusions about an optimization.

## Commands

```sh
make                 # build/bench, build/gendata
make test            # unit tests
make sanitize        # unit tests with ASan + UBSan (build/sanitize)
make bench           # env: SIZE, TYPES, REPEAT, ALGS, DATA_DIR
build/unit_tests NAME...   # run only the named tests (names as in RUN(...))
```

Warnings are strict; keep the build warning-free with GCC and Clang. Linux check, on the
`colima` (arm64, default) or `yubaba` (x86_64, bind mounts don't work there) Docker context;
the image is built from `.devcontainer/` (it is the same image as bdsort's, `bdsort-dev`):

```sh
tar --no-xattrs --exclude=./build --exclude=./.git -cf - . | docker [--context yubaba] run --rm -i \
  bdsort-dev bash -c 'mkdir /tmp/w && cd /tmp/w && tar -xf - &&
  for cc in gcc clang; do make CC=$cc BUILD=build/$cc test sanitize; done'
```

## Architecture

- `src/narabe.h`: every algorithm is a `narabe_sort_fn` (sort `unsigned char **` pointers to
  NUL-terminated strings in unsigned byte order; return 0, or -1 on allocation failure).
- `src/algorithms.c`: the table `narabe_algorithms`. Adding an entry makes the unit tests and
  the benchmark cover the new algorithm.
- `src/alloc.c`: `nb_malloc`/`nb_realloc`/`nb_free`. Algorithms allocate only through these,
  so the tests can check for leaks (`narabe_alloc_live`) and fail the k-th allocation
  (`narabe_alloc_fail_at`). On failure an algorithm must return -1 with every pointer still in
  the array once and nothing leaked; test `alloc_failure` tries every k.
- `src/burstsort.c`: P-burstsort (2004). Trie nodes: `count[c]` is a bucket's size or -1 for a
  child node; slot 0 is unused for buckets (the end-of-string bucket is `eos`), so the
  traversal and `free_trie` reuse slot 0/count 0 as parent link and resume index and need no
  memory. `THRESHOLD` can be overridden with `-D` for experiments. `burstsort-sb` uses the same
  trie and sorts each bucket via `sort_buffered` (suffixes copied, each after its original
  pointer).
- `src/cpburstsort.c`: CP-burstsort with free bursts (2006). Buckets are byte arrays of
  `[pointer][tail\0]` entries (pointer stored unaligned via memcpy); a slot is `{base, used,
  cap}` with `cap == IS_NODE` marking a child node. `BUCKET_START`, `CACHE_SIZE` and
  `FREE_BURSTS` can be overridden with `-D`. At traversal the caller's array is the scratch for
  tail pointers, so the walk allocates nothing beyond mkqsort's stack.
- `src/funnelsort.c` + `src/funnel.inc`: Lazy Funnelsort (2002/2009 paper §2, parameters from
  the 2007 paper). `funnel.inc` is a template (macros `ELEM`, `LESS`, `BASE_SORT`, `NAME`)
  included once for bare pointers (`ptr_*`, `funnelsort`) and once for `{8-byte big-endian
  prefix, pointer}` elements (`prefix_*`, `funnelsort-prefix`). `ELEM` must be a typedef name,
  not `uchar *`, or `ELEM *a, *b` declares the wrong types. Buffer sizes are set by
  `size_tree`/`size_cut` (recursive middle-level cut) and laid out in that order in one
  arena; the assert that every non-root merger got a buffer guards against a merge that
  never ends. `ALPHA`, `D`, `BASE_SIZE` can be overridden with `-D`.
- `src/aqs.c`: adaptive quicksort from Oracle's US patent 7,680,791 (expired; the patent is the
  source, cited by column). Elements are `{pointer, 8 cached bytes from offset co}`; pending
  ranges are an explicit stack of tasks (quicksort or radix step), sorted in place, so their
  order doesn't matter. `CACHE_BYTES`, `RADIX_ALWAYS` (patent text vs pseudo-code) and
  `INSERT_MAX` can be overridden with `-D`.
- `src/mkqsort_cache.c`: caching multikey quicksort (Bingmann et al. 2017, §6.2): elements
  `{pointer, 8 bytes at depth}` partitioned by whole 64-bit values; only the equal set reloads
  its cache. Same explicit task stack as `aqs.c`. `INSERT_MAX` can be overridden with `-D`.
- `src/msdradix.c`: MSD radix sort (Kärkkäinen and Rantala, SPIRE 2008): `msd-ce2` (count,
  oracle, loop fission; §5), `msd-ce2s` (two-byte keys from 2^16 strings up; §7) and `msd-db`
  (block-list buckets whose blocks come from the consumed front of the input plus a pool of
  `POOL` blocks; §6 and JACM 2006 Appendix B). In `msd-db` a block is a number: below `S` a
  stretch of the input, from `S` on a pool block; `owner`/`loc` let the copy back move a bucket
  block out of a stretch it is about to overwrite. `INSERT_BELOW`, `LOOP_FISSION` (0 = CE1),
  `SUPER_MIN`, `DB_MIN`, `BLOCK` and `POOL` can be overridden with `-D`; tiny `BLOCK`/`DB_MIN`
  (e.g. 4) make the unit tests stress the block code.
- `src/msdradix.c` also has `msd-mce` (Jin, Qian and Zhou, SIGMOD 2021, §3.3–4): from
  `MCE_MIN` strings up, the key is a group of bytes packed by EMCE (Algorithm 1) into a number
  below `MCE_RADIX`, kept in the uint16 oracle. Statistics (`nmin`/`nmax` = the paper's
  c_ch-/c_ch+) come from every string, `MCE_BATCH` positions per pass; a common prefix is
  skipped first; `done[key]` marks buckets whose strings ended in the group. `msd-amce`
  (§5) gathers them from a sample instead (`mce_step(..., sampled)`), with keys below
  `MCE_RADIX / 2`: `amce_slot` puts a covered string with key k in bucket 2k + 1 and an
  uncovered one in the even bucket next to it (not the paper's way; the comment has the
  proof), and even buckets are pushed with `exact` set, to be sorted again from the step's
  depth with statistics from every string. `MCE_MIN`, `MCE_RADIX` (>= 513), `MCE_BATCH`,
  `MCE_GROUP_MAX`, `MCE_SAMPLE_MIN` and `MCE_SAMPLE_MAX` can be overridden with `-D`;
  `-DMCE_MIN=32 -DMCE_RADIX=600 -DMCE_BATCH=2 -DMCE_GROUP_MAX=3 -DMCE_SAMPLE_MIN=3
  -DMCE_SAMPLE_MAX=10` makes the unit tests stress both, uncovered strings included.
- `src/mkqsort.c`: multikey quicksort, copied from bdsort (David B. Ring's copyright).
- `tests/unit_tests.c`: runs each algorithm over edge cases and random inputs and checks the
  output against qsort, including that the output is a permutation of the input pointers.
- `bench/bench.c`: loads a file of lines into memory and times each algorithm (best of
  `-r` runs), verifying every result. `bench/gendata.c` (from bdsort) makes the data sets.
