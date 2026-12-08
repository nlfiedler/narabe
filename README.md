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
| funnelsort| cache-oblivious | planned |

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
- **Funnelsort** is a merge sort whose merger (a *k-funnel*) is laid out recursively so that
  it uses any cache well without knowing its size: it is cache-*oblivious*.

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

| Data set | lines | qsort | mkqsort | burstsort | burstsort-sb | cpburstsort |
|----------|------:|------:|--------:|----------:|-------------:|------------:|
| random   | 5.8 M | 0.792 | 0.353 | **0.161** | 0.267 | 0.256 |
| genome   | 6.7 M | 1.123 | 0.384 | **0.217** | 0.269 | 0.253 |
| words    | 11.4 M | 0.811 | 0.389 | **0.194** | 0.248 | 0.248 |
| unique   | 6.9 M | 1.149 | 0.448 | **0.251** | 0.320 | 0.297 |
| url      | 2.0 M | 0.494 | 0.139 | **0.123** | 0.163 | 0.154 |
| records  | 0.7 M | 0.088 | 0.037 | **0.025** | 0.034 | 0.035 |

Intel Xeon E5-2697 v3 (256 KiB L2 per core), 256 MiB data sets, best of 2:

| Data set | mkqsort | burstsort | burstsort-sb | cpburstsort |
|----------|--------:|----------:|-------------:|------------:|
| url      | 2.941 | 2.125 | 2.042 | **1.704** |
| random   | 6.646 | 3.356 | 3.807 | **3.240** |
| genome   | 7.770 | 5.039 | 4.944 | **2.979** |
| words    | 7.423 | 4.789 | 4.952 | **2.850** |

Burstsort is close to twice as fast as multikey quicksort on both machines, as the 2004
paper found. The later refinements both aim to cut cache misses by copying strings next to
each other. The string buffer (2010) and CP-burstsort (2006) help on the Xeon, as their
papers report (CP-burstsort is up to 1.7× faster than burstsort there). On the M6 both are
slower than plain burstsort, even at 1 GiB: its large caches and fast memory make following
pointers cheap enough that copying costs more than it saves. Changing the thresholds didn't
change that (`-DTHRESHOLD=` for burstsort; `-DCACHE_SIZE=` from 64 KiB to 8 MiB for
cpburstsort). Free bursts are worth 5–25% to cpburstsort (`-DFREE_BURSTS=0` to compare).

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
