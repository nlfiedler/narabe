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
| `burstsort` | cache-conscious | done (P-burstsort, 2004) |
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

Best of 3 runs on 64 MiB generated data sets (Apple M6, 20 MiB L2, one thread), in seconds:

| Data set | lines | qsort | mkqsort | burstsort | burstsort-sb |
|----------|------:|------:|--------:|----------:|-------------:|
| random   | 5.8 M | 0.797 | 0.350 | 0.161 | 0.266 |
| genome   | 6.7 M | 1.119 | 0.385 | 0.216 | 0.267 |
| words    | 11.4 M | 0.809 | 0.386 | 0.196 | 0.249 |
| unique   | 6.9 M | 1.147 | 0.446 | 0.251 | 0.321 |
| url      | 2.0 M | 0.495 | 0.137 | 0.123 | 0.164 |
| records  | 0.7 M | 0.088 | 0.037 | 0.025 | 0.035 |

Burstsort is close to twice as fast as multikey quicksort, as the 2004 paper found, except on
URLs. The string buffer, which the 2010 paper found 30% faster, is slower on every data set
here, even at 1 GiB. Its gain comes from fewer cache misses while sorting a bucket. With a
20 MiB L2 cache a bucket's strings stay cached after the first read, so the copy is pure
overhead. Raising the burst threshold (compile with `-DTHRESHOLD=32768`) made both slower.

On an older x86_64 machine (Xeon E5-2697 v3, 256 KiB L2 per core, 256 MiB data sets), the
buffer behaves more as the paper describes:

| Data set | mkqsort | burstsort | burstsort-sb |
|----------|--------:|----------:|-------------:|
| url      | 3.040 | 2.206 | 2.112 |
| random   | 6.719 | 3.402 | 3.855 |
| genome   | 7.971 | 5.199 | 5.177 |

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
