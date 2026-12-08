/*
 * Copyright 2026 Nathan Fiedler. All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 *
 * Lazy Funnelsort, the cache-oblivious merge sort of Brodal and Fagerberg,
 * "Cache Oblivious Distribution Sweeping" (2002; extended version 2009),
 * section 2, with the implementation choices and parameters of Brodal,
 * Fagerberg and Vinther, "Engineering a Cache-Oblivious Sorting Algorithm"
 * (2007).  It descends from the Funnelsort of Frigo, Leiserson, Prokop and
 * Ramachandran, "Cache-Oblivious Algorithms" (1999).
 *
 * To sort n strings: sort n^(1/d) segments of about n^(1 - 1/d) strings
 * each, recursively, then merge them with a k-merger (k = n^(1/d)).
 *
 * A k-merger is a balanced binary tree of two-way mergers.  Its leaves are
 * the k sorted segments; each edge between two mergers holds a buffer,
 * which is the lower merger's output and one of the upper merger's inputs.
 * Merging is driven from the root: a merger merges until its output buffer
 * is full, and whenever one of its input buffers runs empty, it first
 * refills it by calling the merger below (FILL, figure 3 of the 2009
 * paper).  Nothing here depends on the cache size.  The analysis rests
 * only on the buffer sizes, which are defined recursively: cut the tree at
 * its middle level, give each edge crossing the cut a buffer of
 * ALPHA * k^(d/2) elements, and size the top tree and each bottom tree the
 * same way.  Large buffers deep in the tree amortize the cost of loading a
 * subtree into cache, whatever size the cache is.
 *
 * Unlike the burstsorts this is a comparison sort: it compares whole
 * strings with strcmp.
 */

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "alloc.h"
#include "mkqsort.h"
#include "narabe.h"

/*
 * Section 4.6 and 5 of the 2007 paper: (alpha, d) = (16, 2), and a base
 * sort below 400 elements, which keeps every k-merger at least two levels
 * high.  The paper's base sort is std::sort; here it is multikey quicksort.
 */
#ifndef ALPHA
#define ALPHA 16.0
#endif
#ifndef D
#define D 2.0
#endif
#ifndef BASE_SIZE
#define BASE_SIZE 400
#endif

typedef unsigned char uchar;

/*
 * Plain Lazy Funnelsort: the elements are the string pointers, compared
 * with strcmp.
 */
typedef uchar *ptr_elem;
#define ELEM ptr_elem
#define LESS(a, b) (strcmp((const char *)(a), (const char *)(b)) < 0)
#define BASE_SORT(p, n) mkqsort((p), (n), 0)
#define NAME(x) ptr_##x
#include "funnel.inc"
#undef ELEM
#undef LESS
#undef BASE_SORT
#undef NAME

/*
 * funnelsort-prefix: each element carries the first 8 bytes of its string
 * as a number, alongside the pointer, so that most comparisons are settled
 * without following the pointer.  This is the idea of CPL-burstsort in
 * Sinha, Ring and Zobel (2006), section 8: copy "a record pointer and a
 * short fixed-length tail segment".  Funnelsort's cache efficiency applies
 * to the elements it moves; with bare pointers every comparison still
 * reads two strings from wherever they are in memory.
 */
typedef struct {
	uint64_t key; /* first 8 bytes, big-endian, zero-filled after the end */
	uchar *s;
} prefix_elem;

static uint64_t prefix_key(const uchar *s) {
	uint64_t key = 0;
	int ended = 0;
	for (int i = 0; i < 8; i++) {
		unsigned c = ended ? 0 : s[i];
		ended = c == 0;
		key = key << 8 | c;
	}
	return key;
}

static inline int prefix_less(prefix_elem a, prefix_elem b) {
	if (a.key != b.key) {
		return a.key < b.key;
	}
	/* Equal keys whose last byte is 0 are whole, equal strings. */
	if ((a.key & 0xff) == 0) {
		return 0;
	}
	return strcmp((const char *)a.s + 8, (const char *)b.s + 8) < 0;
}

/* The base case: quicksort (median of three) with insertion sort for
 * short runs.  Inputs are below BASE_SIZE, so recursion stays shallow. */
static int prefix_base_sort(prefix_elem *p, size_t n) {
	while (n > 12) {
		prefix_elem *a = p, *m = p + n / 2, *z = p + n - 1, t;
		if (prefix_less(*m, *a)) { t = *m; *m = *a; *a = t; }
		if (prefix_less(*z, *m)) { t = *z; *z = *m; *m = t; }
		if (prefix_less(*m, *a)) { t = *m; *m = *a; *a = t; }
		prefix_elem pivot = *m;
		size_t i = 0, j = n - 1;
		for (;;) {
			while (prefix_less(p[i], pivot)) {
				i++;
			}
			while (prefix_less(pivot, p[j])) {
				j--;
			}
			if (i >= j) {
				break;
			}
			t = p[i];
			p[i] = p[j];
			p[j] = t;
			i++;
			j--;
		}
		/* p[0..j] <= pivot <= p[j+1..n); recurse on the smaller side. */
		size_t left = j + 1;
		if (left < n - left) {
			prefix_base_sort(p, left);
			p += left;
			n -= left;
		} else {
			prefix_base_sort(p + left, n - left);
			n = left;
		}
	}
	for (size_t i = 1; i < n; i++) {
		prefix_elem x = p[i];
		size_t j = i;
		for (; j > 0 && prefix_less(x, p[j - 1]); j--) {
			p[j] = p[j - 1];
		}
		p[j] = x;
	}
	return 0;
}

#define ELEM prefix_elem
#define LESS(a, b) prefix_less((a), (b))
#define BASE_SORT(p, n) prefix_base_sort((p), (n))
#define NAME(x) prefix_##x
#include "funnel.inc"
#undef ELEM
#undef LESS
#undef BASE_SORT
#undef NAME

int narabe_funnelsort(uchar **strings, size_t n) {
	if (n < 2) {
		return 0;
	}
	uchar **tmp = nb_malloc(n * sizeof *tmp);
	if (!tmp) {
		return -1;
	}
	int rc = ptr_sort(strings, tmp, n);
	nb_free(tmp);
	return rc;
}

int narabe_funnelsort_prefix(uchar **strings, size_t n) {
	if (n < 2) {
		return 0;
	}
	prefix_elem *e = nb_malloc(2 * n * sizeof *e);
	if (!e) {
		return -1;
	}
	for (size_t i = 0; i < n; i++) {
		e[i] = (prefix_elem){prefix_key(strings[i]), strings[i]};
	}
	/* Even if the sort fails, e holds every pointer once. */
	int rc = prefix_sort(e, e + n, n);
	for (size_t i = 0; i < n; i++) {
		strings[i] = e[i].s;
	}
	nb_free(e);
	return rc;
}
