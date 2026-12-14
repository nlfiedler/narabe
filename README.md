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
| `mkqsort-cache8` | multikey quicksort with caching | done |
| `burstsort`, `burstsort-sb`, `cpburstsort` | cache-conscious | done |
| `funnelsort`, `funnelsort-prefix` | cache-oblivious | done |
| `aqs`     | radix/quicksort hybrid | done |
| `msd-ce2`, `msd-ce2s`, `msd-db` | MSD radix sort | done |
| `msd-mce`, `msd-amce` | MSD radix sort, multi-byte keys | done |

- **Multikey quicksort** (Bentley and Sedgewick, 1997) is the baseline that the burstsort
  papers measure against, and burstsort uses it to sort its buckets. This implementation comes
  from David B. Ring's [bdsort](https://github.com/nlfiedler/bdsort).
- **Caching multikey quicksort** (`mkqsort-cache8`, Bingmann, Eberle and Sanders, 2017,
  §6.2, after Tommi Rantala's implementation) compares 8 bytes at a time instead of one. Each
  element carries the 8 bytes of its string after the range's common prefix, as a 64-bit
  number, and a range is split three ways by a pivot's 8 bytes, comparing only those numbers.
  Only the equal set moves on to the next 8 bytes and reloads them from its strings, so the
  strings themselves are read about once per 8 bytes needed to tell them apart.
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
- **Adaptive quicksort** (Callaghan, Li and Waddington, Oracle, US patent 7,680,791, 2005)
  alternates two steps. A three-way quicksort partition records where each string first
  differs from the pivot, so each side knows how many leading bytes its strings share and
  later comparisons skip them (*common prefix skipping*). Then each side is distributed on its
  next byte into 256 buckets (one MSD radix step), and each bucket is partitioned again. Each
  element carries 8 bytes of its string from near the common prefix (*key substring
  caching*), refreshed only when the prefix moves past them. `aqs` follows the patent's
  pseudo-code, which runs the radix step after every partition; the text's alternative, a
  radix step only when the prefix grew, is 1.2–2.7× slower here (`-DRADIX_ALWAYS=0`).
- **MSD radix sort** (Kärkkäinen and Rantala, 2008) splits the strings into 256 buckets by
  their first byte, then each bucket by its second byte, and so on, with insertion sort below
  32 strings. Nearly all the time goes into reading each string's next byte, which is likely a
  cache miss. `msd-ce2` counts the bucket sizes first, then moves the pointers through a scratch
  array. While counting it saves each byte in an array (the *oracle*), so the moving pass reads
  that array in order instead of the strings. It also reads the bytes in one loop and counts
  in another (*loop fission*), so that the processor can wait on several cache misses at
  once (`-DLOOP_FISSION=0` keeps one loop). `msd-ce2s` uses two bytes at a time (65,536
  buckets) for ranges of 2^16 strings or more. `msd-db` doesn't count: each bucket is a list of
  blocks of 1,024 pointers, and once a block-sized stretch at the front of the input has been
  distributed, it becomes a block (Kärkkäinen, Sanders and Burkhardt, 2006, Appendix B). So it
  needs about 2 MiB beyond the input however many strings there are, where `msd-ce2` needs 9
  bytes per string.
- **Multi-character encoding** (Jin, Qian and Zhou, 2021) is MSD radix sort whose key is a
  group of several bytes packed into one number below 65,536. The packing preserves order and
  is built from which bytes occur at each position, and which follow each byte: with four
  letters, 8 bytes fit; for one letter that is always followed by a single other letter, the
  next byte costs nothing. `msd-mce` builds the packing (the paper's EMCE) from every string
  of a range of 50,000 or more, so it reads the strings twice per step, once to gather the
  statistics and once to make the keys. `msd-amce` builds it from a sample of 0.2% of the
  strings, as the paper's AMCE does. A string the sample doesn't cover gets a bucket of its
  own kind next to the nearest covered keys, and only those buckets are sorted again. (The
  paper puts it in the covered key's bucket and sorts that again; on `words`, where a rare
  word can land next to a bucket of many copies of a common one, that re-sorted a fifth of
  the input.) The extra buckets cost a bit of each key, so `msd-amce`'s keys stay below
  32,768.

### Multi-character encoding

`msd-mce` and `msd-amce` against `msd-ce2s`, 64 MiB data sets, best of 3 runs:

| Data set | M6 `ce2s` | M6 `mce` | M6 `amce` | Xeon `ce2s` | Xeon `mce` | Xeon `amce` |
|----------|------:|------:|------:|------:|------:|------:|
| random   | 0.068 | 0.083 | 0.075 | 0.606 | 0.686 | 0.646 |
| genome   | 0.122 | 0.119 | **0.101** | 0.741 | 0.892 | **0.726** |
| words    | 0.154 | 0.183 | 0.155 | **0.621** | 0.869 | 0.723 |
| unique   | **0.104** | 0.109 | 0.107 | **0.695** | 0.814 | 0.781 |
| url      | 0.114 | 0.104 | **0.091** | 0.414 | 0.455 | **0.359** |

Sampling is what makes multi-character keys pay: gathering statistics from every string takes
10–30% of `msd-mce`'s time on both machines. `msd-amce` is 1.2–1.25× faster than `msd-ce2s`
on genome and URLs on the M6 and ties it on words and unique. On the Xeon it is 1.15× faster
on URLs, ties on genome, and is 1.1–1.15× slower on words and unique. On random strings
both are slower than `msd-ce2s`: about 94 printable bytes means 2 bytes per key, no more
than `msd-ce2s` takes. The paper reports 1.47× over CE2-S on average, on a Haswell like the
Xeon, but on data sets where its groups were 3–25 bytes long. On
genome a step of `msd-mce` packs 8 bytes into one key (4^8 = 65,536) and `msd-amce` 7; on
the other data sets groups are 2–8 bytes. A smaller limit on the number of buckets (4,096
or 16,384) is slower on both machines, except URLs on the Xeon.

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

| Data set | lines | qsort | mkqsort | mkqsort-cache8 | burstsort | burstsort-sb | cpburstsort | funnelsort | funnelsort-prefix | aqs | msd-ce2 | msd-ce2s | msd-db |
|----------|------:|------:|--------:|---------------:|----------:|-------------:|------------:|-----------:|------------------:|----:|----:|----:|----:|
| random   | 5.8 M | 0.793 | 0.355 | 0.347 | 0.161 | 0.266 | 0.256 | 1.017 | 0.369 | 0.119 | 0.074 | **0.068** | 0.075 |
| genome   | 6.7 M | 1.120 | 0.390 | 0.371 | 0.218 | 0.267 | 0.255 | 1.613 | 0.559 | 0.410 | 0.156 | **0.121** | 0.164 |
| words    | 11.4 M | 0.805 | 0.389 | 0.381 | 0.195 | 0.248 | 0.246 | 2.031 | 0.611 | 0.235 | 0.201 | **0.153** | 0.195 |
| unique   | 6.9 M | 1.161 | 0.452 | 0.413 | 0.250 | 0.320 | 0.298 | 1.337 | 0.429 | 0.214 | 0.116 | **0.103** | 0.116 |
| url      | 2.0 M | 0.498 | 0.139 | 0.139 | 0.123 | 0.163 | 0.154 | 0.585 | 0.385 | 0.131 | 0.145 | **0.113** | 0.117 |
| records  | 0.7 M | 0.089 | 0.037 | 0.035 | 0.025 | 0.035 | 0.035 | 0.125 | 0.037 | 0.016 | **0.007** | 0.008 | 0.008 |

Intel Xeon E5-2697 v3 (256 KiB L2 per core), 256 MiB data sets, one run:

| Data set | qsort | mkqsort | mkqsort-cache8 | burstsort | cpburstsort | funnelsort | funnelsort-prefix | aqs | msd-ce2 | msd-ce2s | msd-db |
|----------|------:|--------:|---------------:|----------:|------------:|-----------:|------------------:|----:|----:|----:|----:|
| url      | 4.432 | 3.330 | 2.065 | 2.459 | 1.986 | 3.000 | 3.578 | **1.947** | 2.757 | 2.061 | 2.356 |
| random   | 10.706 | 6.547 | 2.947 | 3.434 | 3.220 | 8.023 | 3.799 | **2.476** | 3.468 | 3.665 | 3.325 |
| genome   | 11.169 | 7.912 | 3.367 | 5.144 | **2.916** | 9.282 | 8.193 | 6.886 | 3.873 | 3.355 | 3.922 |
| words    | 15.358 | 7.551 | 3.338 | 4.905 | **2.930** | 11.712 | 7.317 | 3.394 | 3.826 | 3.081 | 3.677 |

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

Adaptive quicksort (`aqs`) and `mkqsort-cache8` were timed in later runs than the other
columns; between runs their times moved by up to 8% on the M6 and 12% on the Xeon. It is the fastest sort here on
random, unique and records on the M6, and on random on the Xeon, by 1.2–1.6× over the best of
the others. In those data sets strings differ early: one partition and one radix step, both
working from the cached bytes, separate most of them without following the pointers. It is
close to the best on words and URLs, and much slower on genome (1.9× burstsort on the M6, 2.4×
cpburstsort on the Xeon), probably because genome strings use only four letters: a radix step
makes at most four buckets and consumes one byte, so it takes many more rounds of partitioning
than text does. (I haven't measured that.)

MSD radix sort (`msd-*`, timed in a later run than the other columns) is the fastest sort
here on the M6, on every data set. It is 1.75–2.3× faster than the next best (`aqs` or
burstsort) on random, genome, unique and records, and 1.1–1.3× faster on words and URLs. On
the Xeon at 256 MiB it isn't: compared in one run, `msd-ce2s` ties cpburstsort on genome and
is 1.07× slower on words, and the best radix variant is 1.16× slower than cpburstsort on URLs
and 1.29× slower than `aqs` on random. At 64 MiB on the Xeon it does better: `msd-db` is
fastest on random and records and `msd-ce2s` on words; the best variant is within 7% of the
best sort on genome and unique, and 14% behind on URLs. The paper found much the same on a Core 2: about as fast as burstsort, and a small
gain from two-byte keys. Here `msd-ce2s` is 1.1–1.35× faster than `msd-ce2` on genome, words,
unique and URLs on both machines. On random strings it is a little slower on the Xeon: one
byte already splits them well, so 65,536 buckets don't pay. `msd-db` is about as fast as
`msd-ce2` on the M6 (1.24× faster on URLs) and 1.0–1.2× faster on the Xeon, and it needs
2 MiB of extra memory where `msd-ce2` needs 9 bytes per string.

On the Xeon, loop fission matters as much as the paper says; on the M6 it hardly matters. Built
with `-DLOOP_FISSION=0` (the oracle with a single counting loop, the paper's CE1), `msd-ce2`
takes 1.6–2.2× as long on the Xeon at 64 MiB; the paper measured about 2× on a Core 2. On the
M6 it takes 0.9–1.3× as long, and it is a little faster on words and URLs. My guess, not
measured, is that the M6 predicts that a count update won't change the next string's address
and lets the loads overlap anyway.

Caching multikey quicksort shows the same split between the machines as the copying
burstsorts. On the Xeon it is 1.6–2.4× faster than `mkqsort` and faster than burstsort on every
data set; it is second fastest on all but URLs, where it is third. On the M6 it is at most 9%
faster than `mkqsort`, and plain burstsort beats it everywhere. Bingmann et al. found it the
fastest sequential string sort overall (appendix A), on machines from 2012. It sorts `genome`
in half the time `aqs` takes on the Xeon, though both carry the same 8 bytes per string.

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
- J. Kärkkäinen and T. Rantala. *Engineering Radix Sort for Strings.* SPIRE 2008, LNCS 5280,
  pp. 3–14.
- J. Kärkkäinen, P. Sanders and S. Burkhardt. *Linear Work Suffix Array Construction.*
  JACM 53(6), 2006: Appendix B, almost in-place distribution.
- G. S. Brodal and R. Fagerberg. *Cache Oblivious Distribution Sweeping.* ICALP 2002
  (extended version 2009): lazy funnelsort.
- G. S. Brodal, R. Fagerberg and K. Vinther. *Engineering a Cache-Oblivious Sorting
  Algorithm.* ACM JEA 12, 2007.
- T. Bingmann, A. Eberle and P. Sanders. *Engineering Parallel String Sorting.*
  Algorithmica 77(1), 2017: §6.2, caching multikey quicksort.
- W. Jin, W. Qian and A. Zhou. *Efficient String Sort with Multi-Character Encoding and
  Adaptive Sampling.* SIGMOD 2021, pp. 872–884.
- M. D. Callaghan, W. Z. Li and W. H. Waddington. *Method for Sorting Data Using Common
  Prefix Bytes.* US patent 7,680,791 B2 (Oracle), filed 2005, granted 2010, expired 2025.

## License

BSD 3-clause; see [LICENSE](LICENSE).
