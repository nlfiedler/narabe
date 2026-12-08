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
| burstsort | cache-conscious | planned |
| funnelsort| cache-oblivious | planned |

- **Multikey quicksort** (Bentley and Sedgewick, 1997) is the baseline that the burstsort
  papers measure against, and burstsort uses it to sort its buckets. This implementation comes
  from David B. Ring's [bdsort](../bdsort).
- **Burstsort** builds a trie of the strings' leading bytes whose leaves are buckets; a bucket
  that grows too large *bursts* into a new trie node. Its thresholds are tuned to the cache
  size, so it is cache-*conscious*.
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
