/*
 * Copyright 2026 Nathan Fiedler. All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 *
 * Adaptive quicksort (AQS) of Callaghan, Li and Waddington, "Method for
 * sorting data using common prefix bytes", US patent 7,680,791 B2 (Oracle,
 * filed 2005, expired).  Column numbers below refer to that patent.  It
 * combines three ideas:
 *
 * - Common prefix skipping quicksort (CPS-QS, cols. 3-5): a three-way
 *   quicksort whose comparison also reports where the two keys first
 *   differ.  The smallest such position over the keys put in the "less"
 *   set is a prefix that all of them share, and likewise for "greater", so
 *   later comparisons in those sets skip it.  Unlike multikey quicksort,
 *   one partitioning pass can skip many bytes at once.
 *
 * - Key substring caching (cols. 5-8): each element carries, beside its
 *   pointer, CACHE_BYTES bytes of its key starting at some offset at or
 *   before the known common prefix.  Comparisons look at those bytes first
 *   and follow the pointer only when they are equal.  The cache is
 *   reloaded only once the common prefix has moved CACHE_BYTES past it.
 *
 * - Adaptive quicksort (cols. 8-12): when a partition's common prefix has
 *   grown, it is distributed into buckets on the byte at that prefix (one
 *   MSD radix step), and each bucket goes back to the quicksort.
 *
 * Where this departs from the patent:
 * - The patent stores each key's length because database keys may contain
 *   zero bytes.  C strings end at their first zero byte, so the cache is
 *   zero-filled past the end and a zero byte means "ended"; no length.
 * - The patent appends rows to lists and a result list.  Here the sort is
 *   in place on an array of elements (with a scratch array for the radix
 *   step), and the pending work is an explicit stack of ranges, so the
 *   order in which the ranges are sorted does not matter.
 * - It gives no cutoff for small partitions and no sample size beyond "no
 *   more than 20"; INSERT_MAX and pivot_sample are my choices.
 */

#include <stdint.h>
#include <string.h>

#include "alloc.h"
#include "narabe.h"

/*
 * Col. 6: "the number of bytes used for the key substring cache is two
 * bytes" in their implementation, configurable.  An element is a pointer
 * plus a uint64_t either way, so up to 8 bytes cost no space here, and 8
 * was the fastest (2 is 1.1-1.3x slower, 4 up to 1.3x, on an M6).
 */
#ifndef CACHE_BYTES
#define CACHE_BYTES 8
#endif
#if CACHE_BYTES < 1 || CACHE_BYTES > 8
#error "CACHE_BYTES must be 1 to 8"
#endif

/*
 * Cols. 11-12 say the radix step is "only invoked when the common prefix
 * for the 'less than' partition or the 'greater than' partition is greater
 * than the input common prefix"; the pseudo-code (col. 12) invokes it
 * always.  The pseudo-code's way is much faster: otherwise a range whose
 * prefix did not grow is quicksorted again, and near the root that is most
 * of them, so the sort does O(n log n) comparisons before any radix step
 * (2.7x slower on random strings, 1.2-1.7x on the others, on an M6).
 * -DRADIX_ALWAYS=0 selects the text's way.
 */
#ifndef RADIX_ALWAYS
#define RADIX_ALWAYS 1
#endif

/* Ranges this small are insertion sorted (not in the patent; 32 was a
 * little faster than 8, 16 or 64). */
#ifndef INSERT_MAX
#define INSERT_MAX 32
#endif

typedef unsigned char uchar;

/*
 * An element: the string, and CACHE_BYTES of it starting at the offset
 * `co` that every element of a range shares, as a big-endian number (the
 * first byte in the top 8 bits), zero-filled after the end of the string.
 * Comparing two caches as numbers compares those bytes in order.
 */
typedef struct {
	uchar *s;
	uint64_t cache;
} elem;

/*
 * A range of pending work: elements [lo, lo + n), sharing their first `cp`
 * bytes, with caches starting at offset `co` (co <= cp).  A radix range is
 * to be distributed on the byte at offset cp.
 */
typedef struct {
	size_t lo, n, cp, co;
	int radix;
} task;

typedef struct {
	elem *e, *scratch;
	uint16_t *keys; /* radix bucket of each element */
	task *stack;
	size_t top, cap;
} context;

static uint64_t load(const uchar *s) {
	uint64_t c = 0;
	for (int i = 0; i < CACHE_BYTES && s[i]; i++) {
		c |= (uint64_t)s[i] << (56 - 8 * i);
	}
	return c;
}

static inline unsigned cache_byte(uint64_t c, size_t i) {
	return (unsigned)(c >> (56 - 8 * i)) & 0xff;
}

/*
 * Compare a with the pivot p, whose first cp bytes are equal and whose
 * caches start at offset co.  Returns <0, 0 or >0, and sets *diff to the
 * offset of the first byte where they differ (the "CP" result of col. 3).
 */
static inline int compare(const elem *a, const elem *p, size_t cp, size_t co,
                          size_t *diff) {
	uint64_t x = a->cache ^ p->cache;
	if (x) {
		*diff = co + (size_t)__builtin_clzll(x) / 8;
		return a->cache < p->cache ? -1 : 1;
	}
	if (cache_byte(a->cache, CACHE_BYTES - 1) == 0) {
		return 0; /* both ended inside the cache */
	}
	size_t i = co + CACHE_BYTES > cp ? co + CACHE_BYTES : cp;
	const uchar *s = a->s, *t = p->s;
	while (s[i] == t[i] && s[i]) {
		i++;
	}
	*diff = i;
	return (int)s[i] - (int)t[i];
}

static int push(context *ctx, task t) {
	if (ctx->top == ctx->cap) {
		size_t cap = ctx->cap ? ctx->cap * 2 : 256;
		task *s = nb_realloc(ctx->stack, cap * sizeof *s);
		if (!s) {
			return -1;
		}
		ctx->stack = s;
		ctx->cap = cap;
	}
	ctx->stack[ctx->top++] = t;
	return 0;
}

static void insertion(elem *e, size_t n, size_t cp, size_t co) {
	size_t d;
	for (size_t i = 1; i < n; i++) {
		elem x = e[i];
		size_t j = i;
		for (; j > 0 && compare(&x, &e[j - 1], cp, co, &d) < 0; j--) {
			e[j] = e[j - 1];
		}
		e[j] = x;
	}
}

/*
 * Col. 10: "choosing a sample of key values from the input and using the
 * median of the sample as the pivot, where the size of the sample is small
 * (e.g., no more than 20 key values)".  The sample grows with n.
 */
static elem pivot_sample(const elem *e, size_t n, size_t cp, size_t co) {
	elem s[19];
	size_t k = n < 256 ? 3 : n < 4096 ? 9 : 19, d;
	for (size_t i = 0; i < k; i++) {
		elem x = e[i * (n - 1) / (k - 1)];
		size_t j = i;
		for (; j > 0 && compare(&x, &s[j - 1], cp, co, &d) < 0; j--) {
			s[j] = s[j - 1];
		}
		s[j] = x;
	}
	return s[k / 2];
}

/*
 * The quicksort step, aqs-qs (cols. 10-11): split into less, equal and
 * greater than the pivot, tracking the common prefix of the less and
 * greater sets.  The equal set is finished.
 */
static int quick(context *ctx, task t) {
	elem *e = ctx->e + t.lo;
	if (t.n <= INSERT_MAX) {
		insertion(e, t.n, t.cp, t.co);
		return 0;
	}
	elem pivot = pivot_sample(e, t.n, t.cp, t.co), tmp;
	size_t lt = 0, i = 0, gt = t.n, d;
	size_t lt_cp = SIZE_MAX, gt_cp = SIZE_MAX;
	/* Dijkstra's three-way partition: [0, lt) < pivot, [lt, i) ==,
	 * [gt, n) >.  Each element is compared once. */
	while (i < gt) {
		int r = compare(&e[i], &pivot, t.cp, t.co, &d);
		if (r < 0) {
			tmp = e[lt]; e[lt] = e[i]; e[i] = tmp;
			lt++;
			i++;
			lt_cp = d < lt_cp ? d : lt_cp;
		} else if (r > 0) {
			gt--;
			tmp = e[gt]; e[gt] = e[i]; e[i] = tmp;
			gt_cp = d < gt_cp ? d : gt_cp;
		} else {
			i++;
		}
	}
	size_t lo[2] = {t.lo, t.lo + gt}, n[2] = {lt, t.n - gt};
	size_t cp[2] = {lt_cp, gt_cp};
	for (int k = 0; k < 2; k++) {
		if (n[k] < 2) {
			continue;
		}
		task sub = {lo[k], n[k], cp[k], t.co, 0};
		sub.radix = n[k] > INSERT_MAX && (RADIX_ALWAYS || cp[k] > t.cp);
		if (push(ctx, sub)) {
			return -1;
		}
	}
	return 0;
}

/*
 * The radix step, aqs-rdx (cols. 10-12): distribute on the byte at offset
 * cp into 256 "done" buckets of strings that end right after that byte
 * and 256 "more" buckets of strings that go on; bucket 0 holds the strings
 * that end at cp.  Only the "more" buckets need sorting, with a common
 * prefix one longer.  Col. 11: the byte comes from the cache when the
 * cache holds it, else from the string, and the cache is reloaded only if
 * the new prefix has moved CACHE_BYTES past it, in which case the string
 * was being read anyway.
 */
static int radix(context *ctx, task t) {
	elem *e = ctx->e + t.lo, *out = ctx->scratch + t.lo;
	uint16_t *keys = ctx->keys + t.lo;
	size_t pos = t.cp - t.co, cp = t.cp + 1;
	int reload = pos + 1 >= CACHE_BYTES;
	size_t co = reload ? cp : t.co;
	size_t count[512] = {0};
	for (size_t i = 0; i < t.n; i++) {
		const uchar *s = e[i].s;
		unsigned b = pos < CACHE_BYTES ? cache_byte(e[i].cache, pos) : s[t.cp];
		unsigned k = 0;
		if (b) {
			unsigned next = pos + 1 < CACHE_BYTES
			                    ? cache_byte(e[i].cache, pos + 1) : s[cp];
			k = 2 * b + (next != 0);
			if (next && reload) {
				e[i].cache = load(s + cp);
			}
		}
		keys[i] = (uint16_t)k;
		count[k]++;
	}
	size_t start[512], sum = 0;
	for (int k = 0; k < 512; k++) {
		start[k] = sum;
		sum += count[k];
	}
	for (size_t i = 0; i < t.n; i++) {
		out[start[keys[i]]++] = e[i];
	}
	memcpy(e, out, t.n * sizeof *e);
	/* start[k] is now the end of bucket k. */
	for (int k = 3; k < 512; k += 2) {
		if (count[k] > 1) {
			task sub = {t.lo + start[k] - count[k], count[k], cp, co, 0};
			if (push(ctx, sub)) {
				return -1;
			}
		}
	}
	return 0;
}

int narabe_aqs(uchar **strings, size_t n) {
	if (n < 2) {
		return 0;
	}
	if (n > SIZE_MAX / (2 * sizeof(elem) + sizeof(uint16_t))) {
		return -1;
	}
	context ctx = {0};
	ctx.e = nb_malloc(n * (2 * sizeof(elem) + sizeof(uint16_t)));
	if (!ctx.e) {
		return -1;
	}
	ctx.scratch = ctx.e + n;
	ctx.keys = (uint16_t *)(ctx.scratch + n);
	for (size_t i = 0; i < n; i++) {
		ctx.e[i] = (elem){strings[i], load(strings[i])};
	}
	int rc = push(&ctx, (task){0, n, 0, 0, 0});
	while (rc == 0 && ctx.top > 0) {
		task t = ctx.stack[--ctx.top];
		rc = t.radix ? radix(&ctx, t) : quick(&ctx, t);
	}
	/* Even if a push failed, ctx.e holds every pointer once. */
	for (size_t i = 0; i < n; i++) {
		strings[i] = ctx.e[i].s;
	}
	nb_free(ctx.stack);
	nb_free(ctx.e);
	return rc;
}
