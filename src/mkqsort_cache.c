/*
 * Copyright 2026 Nathan Fiedler. All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 *
 * Caching multikey quicksort, as described by Bingmann, Eberle and Sanders,
 * "Engineering Parallel String Sorting" (Algorithmica, 2017), section 6.2,
 * after Tommi Rantala's "mkqs cache8", the fastest sequential string sort
 * in their experiments (appendix A).
 *
 * It is the multikey quicksort of Bentley and Sedgewick (1997) with a
 * "super-alphabet" of 8 bytes: each element carries, beside its pointer,
 * the 8 bytes of its string that follow the range's common prefix, as one
 * 64-bit number.  A range is split into less, equal and greater than a
 * pivot's 8 bytes, comparing numbers only.  The less and greater sets keep
 * their cached bytes; the equal set shares 8 more bytes, so it reloads its
 * cache from the strings 8 bytes further on, unless the pivot's 8 bytes
 * include the end of the string, in which case the equal set is a run of
 * identical strings and is done.  Partitioning never follows a pointer:
 * each string is read at most once per 8 bytes of its distinguishing
 * prefix, plus once more (Theorem 6: at most D/w + n string accesses).
 *
 * Ranges of up to INSERT_MAX strings are insertion sorted.  Pending ranges
 * are kept on an explicit stack, as in aqs.c.
 */

#include <stdint.h>
#include <string.h>

#include "alloc.h"
#include "narabe.h"

/* Not given in the paper (its parallel sort switches to insertion sort
 * below 64); 32 was the fastest of 16, 32 and 64 here. */
#ifndef INSERT_MAX
#define INSERT_MAX 32
#endif

typedef unsigned char uchar;

/*
 * An element: the string, and its 8 bytes from offset `depth` (shared by
 * every element of a range) as a big-endian number, so that comparing
 * numbers compares the bytes in order, zero-filled after the end.
 */
typedef struct {
	uchar *s;
	uint64_t cache;
} elem;

/* Elements [lo, lo + n), whose first `depth` bytes are all equal. */
typedef struct {
	size_t lo, n, depth;
} task;

typedef struct {
	elem *e;
	task *stack;
	size_t top, cap;
} context;

static uint64_t load(const uchar *s) {
	uint64_t c = 0;
	for (int i = 0; i < 8 && s[i]; i++) {
		c |= (uint64_t)s[i] << (56 - 8 * i);
	}
	return c;
}

/* The cache's last byte is zero only if the string ended inside it. */
static inline int ended(uint64_t c) {
	return (c & 0xff) == 0;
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

static inline int less(const elem *a, const elem *b, size_t depth) {
	if (a->cache != b->cache) {
		return a->cache < b->cache;
	}
	if (ended(a->cache)) {
		return 0;
	}
	return strcmp((const char *)a->s + depth + 8,
	              (const char *)b->s + depth + 8) < 0;
}

static void insertion(elem *e, size_t n, size_t depth) {
	for (size_t i = 1; i < n; i++) {
		elem x = e[i];
		size_t j = i;
		for (; j > 0 && less(&x, &e[j - 1], depth); j--) {
			e[j] = e[j - 1];
		}
		e[j] = x;
	}
}

static inline uint64_t median3(uint64_t a, uint64_t b, uint64_t c) {
	if (a < b) {
		return b < c ? b : a < c ? c : a;
	}
	return a < c ? a : b < c ? c : b;
}

/* Bentley and Sedgewick's pivot: the median of three, or for larger
 * ranges the median of three medians of three ("ninther"). */
static uint64_t pivot(const elem *e, size_t n) {
	size_t m = n / 2, z = n - 1;
	if (n < 128) {
		return median3(e[0].cache, e[m].cache, e[z].cache);
	}
	size_t d = n / 8;
	return median3(median3(e[0].cache, e[d].cache, e[2 * d].cache),
	               median3(e[m - d].cache, e[m].cache, e[m + d].cache),
	               median3(e[z - 2 * d].cache, e[z - d].cache, e[z].cache));
}

static int sort_range(context *ctx, task t) {
	elem *e = ctx->e + t.lo, tmp;
	if (t.n <= INSERT_MAX) {
		insertion(e, t.n, t.depth);
		return 0;
	}
	uint64_t p = pivot(e, t.n);
	/* Dijkstra's three-way partition: [0, lt) < p, [lt, i) == p,
	 * [gt, n) > p. */
	size_t lt = 0, i = 0, gt = t.n;
	while (i < gt) {
		uint64_t c = e[i].cache;
		if (c < p) {
			tmp = e[lt]; e[lt] = e[i]; e[i] = tmp;
			lt++;
			i++;
		} else if (c > p) {
			gt--;
			tmp = e[gt]; e[gt] = e[i]; e[i] = tmp;
		} else {
			i++;
		}
	}
	if (lt > 1 && push(ctx, (task){t.lo, lt, t.depth})) {
		return -1;
	}
	if (t.n - gt > 1 && push(ctx, (task){t.lo + gt, t.n - gt, t.depth})) {
		return -1;
	}
	/* The equal set: done if the strings ended, else 8 bytes deeper. */
	size_t neq = gt - lt;
	if (neq > 1 && !ended(p)) {
		size_t depth = t.depth + 8;
		for (size_t k = lt; k < gt; k++) {
			e[k].cache = load(e[k].s + depth);
		}
		if (push(ctx, (task){t.lo + lt, neq, depth})) {
			return -1;
		}
	}
	return 0;
}

int narabe_mkqsort_cache8(uchar **strings, size_t n) {
	if (n < 2) {
		return 0;
	}
	if (n > SIZE_MAX / sizeof(elem)) {
		return -1;
	}
	context ctx = {0};
	ctx.e = nb_malloc(n * sizeof(elem));
	if (!ctx.e) {
		return -1;
	}
	for (size_t i = 0; i < n; i++) {
		ctx.e[i] = (elem){strings[i], load(strings[i])};
	}
	int rc = push(&ctx, (task){0, n, 0});
	while (rc == 0 && ctx.top > 0) {
		rc = sort_range(&ctx, ctx.stack[--ctx.top]);
	}
	/* Even if a push failed, ctx.e holds every pointer once. */
	for (size_t i = 0; i < n; i++) {
		strings[i] = ctx.e[i].s;
	}
	nb_free(ctx.stack);
	nb_free(ctx.e);
	return rc;
}
