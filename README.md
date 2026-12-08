# narabe

*narabe* (並べ, from 並べる "to arrange in a row") is a collection of in-memory string sorting
algorithms in C11, built to compare cache-conscious and cache-oblivious designs on modern
hardware. It follows [burstsort4j](https://github.com/nlfiedler/burstsort4j), an earlier
Java version of the same experiment.

Every algorithm sorts an array of pointers to NUL-terminated strings into unsigned byte order
(the order of `strcmp` in the C locale), and is checked against `qsort` with `strcmp`.

## Algorithms

| Name      | Kind            | Status  |
|-----------|-----------------|---------|
| `mkqsort` | baseline        | done    |
| `burstsort`, `burstsort-sb`, `cpburstsort` | cache-conscious | done |
| `funnelsort`, `funnelsort-prefix` | cache-oblivious | done |

- **Multikey quicksort** (Bentley and Sedgewick, 1997) is the baseline that the burstsort
  papers measure against, and burstsort uses it to sort its buckets. This implementation comes
  from David B. Ring's [bdsort](../bdsort).
- **Burstsort** builds a trie of the strings' leading bytes whose leaves are buckets; a bucket
  that grows too large *bursts* into a new trie node. Its thresholds are tuned to the cache
  size, so it is cache-*conscious*. `burstsort` is the original pointer-based version (Sinha
  and Zobel, 2004): buckets of pointers start at 16, grow 8×, and burst at 8,192.
  `burstsort-sb` adds the *string buffer* of Sinha and Wirth (2010): before a bucket is
  sorted, its suffixes are copied next to each other so the sort reads memory in order.
  `cpburstsort` is CP-burstsort (Sinha, Ring and Zobel, 2006) with 100 free bursts: buckets
  hold each string's pointer followed by a copy of its unconsumed tail, so bursting and
  sorting never touch the original strings.
- **Funnelsort** is a merge sort whose merger (a *k-funnel*) is a tree of two-way mergers with
  buffers between them. The buffer sizes are defined recursively, so it uses every level of
  the cache well without knowing their sizes: it is cache-*oblivious*. `funnelsort` is Lazy
  Funnelsort (Brodal and Fagerberg, 2002) with the parameters of Brodal, Fagerberg and
  Vinther (2007): α = 16, d = 2, base case below 400. `funnelsort-prefix` sorts elements that
  carry the first 8 bytes of each string next to its pointer, as CPL-burstsort does (Sinha et
  al., 2006), so most comparisons don't have to follow the pointer.

## Building

```sh
make            # build/bench and build/gendata
make test       # unit tests
make sanitize   # unit tests with AddressSanitizer and UndefinedBehaviorSanitizer
make bench      # time every algorithm; env: SIZE, TYPES, REPEAT, ALGS, DATA_DIR
build/bench [-r REPEAT] [-a NAME,...] FILE   # time algorithms on any file of lines
```

`.devcontainer/` has a Debian image with GCC, Clang, gdb and valgrind for testing on Linux.

## Performance

Best of 3 runs, in seconds, one thread. Apple M6 (20 MiB L2), 64 MiB generated data sets:

| Data set | lines | qsort | mkqsort | burstsort | burstsort-sb | cpburstsort | funnelsort | funnelsort-prefix |
|----------|------:|------:|--------:|----------:|-------------:|------------:|-----------:|------------------:|
| random   | 5.8 M | 0.793 | 0.355 | **0.161** | 0.266 | 0.256 | 1.017 | 0.369 |
| genome   | 6.7 M | 1.120 | 0.390 | **0.218** | 0.267 | 0.255 | 1.613 | 0.559 |
| words    | 11.4 M | 0.805 | 0.389 | **0.195** | 0.248 | 0.246 | 2.031 | 0.611 |
| unique   | 6.9 M | 1.161 | 0.452 | **0.250** | 0.320 | 0.298 | 1.337 | 0.429 |
| url      | 2.0 M | 0.498 | 0.139 | **0.123** | 0.163 | 0.154 | 0.585 | 0.385 |
| records  | 0.7 M | 0.089 | 0.037 | **0.025** | 0.035 | 0.035 | 0.125 | 0.037 |

Intel Xeon E5-2697 v3 (256 KiB L2 per core), 256 MiB data sets, one run:

| Data set | qsort | mkqsort | burstsort | cpburstsort | funnelsort | funnelsort-prefix |
|----------|------:|--------:|----------:|------------:|-----------:|------------------:|
| url      | 4.432 | 3.330 | 2.459 | **1.986** | 3.000 | 3.578 |
| random   | 10.706 | 6.547 | 3.434 | **3.220** | 8.023 | 3.799 |
| genome   | 11.169 | 7.912 | 5.144 | **2.916** | 9.282 | 8.193 |
| words    | 15.358 | 7.551 | 4.905 | **2.930** | 11.712 | 7.317 |

Burstsort is close to twice as fast as multikey quicksort on both machines, as the 2004
paper found. The later refinements both aim to cut cache misses by copying strings next to
each other. The string buffer (2010) and CP-burstsort (2006) help on the Xeon, as their
papers report (CP-burstsort is up to 1.8× faster than burstsort there). On the M6 both are
slower than plain burstsort, even at 1 GiB: its large caches and fast memory make following
pointers cheap enough that copying costs more than it saves. Changing the thresholds didn't
change that (`-DTHRESHOLD=` for burstsort; `-DCACHE_SIZE=` from 64 KiB to 8 MiB for
cpburstsort). Free bursts are worth 5–25% to cpburstsort (`-DFREE_BURSTS=0` to compare).

Funnelsort beats glibc's `qsort` on the Xeon by 1.2–1.5×, in line with the 2007 paper's
finding that it can beat quicksort on large inputs, but loses to Apple's `qsort` on the M6.
Either way it trails the string sorts. It is a comparison sort, and each comparison follows
two pointers to strings scattered through memory. Its cache-obliviousness covers the pointers
it moves, not the strings they point to. Carrying an 8-byte prefix with each pointer helps
most where 8 bytes usually settle a comparison (random, unique: 2.2–3.1×). It helps least on
URLs, whose first 8 bytes are nearly always `http://w`. On the Xeon, moving 16-byte elements
instead of 8-byte pointers makes URLs slower.

## References

- J. L. Bentley and R. Sedgewick. *Fast Algorithms for Sorting and Searching Strings.* SODA 1997.
- R. Sinha and J. Zobel. *Cache-Conscious Sorting of Large Sets of Strings with Dynamic Tries.*
  ACM JEA 9, 2004.
- R. Sinha, J. Zobel and D. Ring. *Cache-Efficient String Sorting Using Copying.* ACM JEA 11, 2006.
- R. Sinha and A. Wirth. *Engineering Burstsort: Toward Fast In-Place String Sorting.*
  ACM JEA 15, 2010.
- M. Frigo, C. E. Leiserson, H. Prokop and S. Ramachandran. *Cache-Oblivious Algorithms.*
  FOCS 1999 (and ACM TALG 8, 2012).
- H. Prokop. *Cache-Oblivious Algorithms.* Master's thesis, MIT, 1999.
- G. S. Brodal and R. Fagerberg. *Cache Oblivious Distribution Sweeping.* ICALP 2002
  (extended version 2009): lazy funnelsort.
- G. S. Brodal, R. Fagerberg and K. Vinther. *Engineering a Cache-Oblivious Sorting
  Algorithm.* ACM JEA 12, 2007.

## License

BSD 3-clause; see [LICENSE](LICENSE).
