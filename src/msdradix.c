/*
 * Copyright 2026 Nathan Fiedler. All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 *
 * MSD radix sort, as engineered by Kärkkäinen and Rantala, "Engineering
 * Radix Sort for Strings" (SPIRE 2008, LNCS 5280).  Each step distributes
 * a range of strings into 256 buckets by the byte at `depth`; each bucket
 * is then sorted the same way at depth + 1, and ranges below INSERT_BELOW
 * strings are insertion sorted (§3).  Three of the paper's variants:
 *
 * msd-ce2 (§5): count the bucket sizes, then move the pointers into a
 * scratch array and copy them back.  Reading s[depth] is the expensive
 * part (a likely cache and TLB miss per string), so the counting pass
 * copies each byte into the `oracle` array and the moving pass reads that
 * array in order instead (CE1).  The counting pass is also split in two,
 * one loop that only reads bytes and one that only counts ("loop fission",
 * CE2): in a single loop, each count update is a store to an address that
 * depends on a slow load, and the processor holds later loads back until
 * it knows that store doesn't change them, so the misses don't overlap.
 * -DLOOP_FISSION=0 builds CE1 instead, to see how much fission matters.
 *
 * msd-ce2s (§7): CE2 over a "superalphabet" of two bytes, 65,536 buckets,
 * so one step consumes two bytes.  Walking 65,536 buckets is expensive for
 * small ranges, so ranges below SUPER_MIN use the one-byte step.
 *
 * msd-db (§6): no counting pass.  Each bucket is a "block-list", a list of
 * fixed-size blocks of BLOCK pointers, and the blocks come mostly from the
 * input array itself: once every pointer in a BLOCK-aligned stretch of the
 * input has been distributed, that stretch is free and becomes a block (the
 * almost in-place distribution of Kärkkäinen, Sanders and Burkhardt,
 * "Linear Work Suffix Array Construction", JACM 2006, Appendix B,
 * Theorem 5).  The extra memory is a pool of POOL blocks and some small
 * tables, a few MB however large the input.  Ranges below DB_MIN use the
 * CE2 step, as in the paper.  The loop that distributes is split as CE2's
 * is, over chunks of 32 strings (§6).
 *
 * msd-mce: CE2 whose key is a group of several bytes packed into one
 * number below MCE_RADIX, by the order-preserving Enhanced Multi-Character
 * Encoding (EMCE) of Jin, Qian and Zhou, "Efficient String Sort with
 * Multi-Character Encoding and Adaptive Sampling" (SIGMOD 2021, §3.3-4),
 * built from every string of the range.  msd-amce builds it from a sample
 * (AMCE, §5), and puts the strings the sample doesn't cover in buckets of
 * their own between the others, which are sorted again.  See mce_step.
 *
 * Pending ranges are kept on an explicit stack instead of recursing, as in
 * aqs.c; each range is sorted in place, so their order doesn't matter.
 */

#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "alloc.h"
#include "narabe.h"

/* §3: "if |R| < t then InsertionSort", t = 32 in the experiments. */
#ifndef INSERT_BELOW
#define INSERT_BELOW 32
#endif

/* §5: 1 for CE2, 0 for CE1 (oracle without loop fission). */
#ifndef LOOP_FISSION
#define LOOP_FISSION 1
#endif

/* §7: back to the one-byte alphabet below 2^16 strings. */
#ifndef SUPER_MIN
#define SUPER_MIN 65536
#endif

/* §6: DB switches to CE2 below 2^16 strings, and uses B = 1024. */
#ifndef DB_MIN
#define DB_MIN 65536
#endif
#ifndef BLOCK
#define BLOCK 1024
#endif

/*
 * The pool of blocks outside the input.  Not given in either paper (Theorem
 * 5 starts with 2k + 2 blocks, but aligns its buckets differently); this is
 * the least that can't run out.  While distributing, after r strings, the
 * buckets fill at most floor(r/B) + 256 blocks (each has at most one
 * partial block), and floor(r/B) stretches of the input are free, so 256
 * pool blocks suffice.  While copying back, when the copy reaches stretch
 * s, the strings not yet copied fill at most S - s + 257 blocks (the bucket
 * being copied can have two partial blocks), and S - s stretches plus the
 * pool are not yet overwritten, so with 258 pool blocks one is free to move
 * a block into.  take() asserts this.
 */
#ifndef POOL
#define POOL 258
#endif

/*
 * msd-mce.  Jin et al. §6.5: MCE only for ranges of 50K strings or more
 * (CE2 below), and at most 65,536 buckets.  MCE_BATCH is how many positions
 * each pass over the strings gathers statistics for (§4.2, Algorithm 3's
 * b; no value is given; 4 did best of 2, 4, 8 and 16 here on most data).
 * MCE_GROUP_MAX caps the bytes in one key (not in the paper, which reports
 * groups of 3 to 25 bytes, §6.3).
 *
 * msd-amce samples 0.2% of a range, at least MCE_SAMPLE_MIN and at most
 * MCE_SAMPLE_MAX strings (§6.5: "no difference once the sample rate hit
 * 0.2% ... keeping a minimum of 500", and 40,000 for large data sets).
 */
#ifndef MCE_MIN
#define MCE_MIN 50000
#endif
#ifndef MCE_RADIX
#define MCE_RADIX 65536
#endif
#ifndef MCE_BATCH
#define MCE_BATCH 4
#endif
#ifndef MCE_GROUP_MAX
#define MCE_GROUP_MAX 32
#endif
#ifndef MCE_SAMPLE_MIN
#define MCE_SAMPLE_MIN 500
#endif
#ifndef MCE_SAMPLE_MAX
#define MCE_SAMPLE_MAX 40000
#endif
#define MCE_SAMPLE_RATE 500     /* 1 in 500 strings */

#if MCE_RADIX < 513 || MCE_RADIX > 65536
#error "MCE_RADIX must be from 513 to 65536 (msd-amce: 256 keys in half)"
#endif
#if MCE_MIN < INSERT_BELOW || MCE_BATCH < 1 || MCE_GROUP_MAX < 1
#error "bad MCE_MIN, MCE_BATCH or MCE_GROUP_MAX"
#endif
#if MCE_SAMPLE_MIN < 1 || MCE_SAMPLE_MAX < MCE_SAMPLE_MIN
#error "bad MCE_SAMPLE_MIN or MCE_SAMPLE_MAX"
#endif

#if POOL < 258
#error "POOL must be at least 258"
#endif
#if DB_MIN < BLOCK || DB_MIN < INSERT_BELOW
#error "DB_MIN must be at least BLOCK and INSERT_BELOW"
#endif

#if LOOP_FISSION
#define CHUNK 32
#else
#define CHUNK 1
#endif

typedef unsigned char uchar;

enum variant { CE2, CE2S, DB, MCE, AMCE };

/*
 * msd-mce's statistics, by position p from the start of the range's
 * unsettled bytes (see mce_step), and its encoding.  For each byte c seen
 * at p, nmin[p][c] and nmax[p][c] are the smallest and largest byte that
 * follows it at p + 1 (the paper's c_ch- and c_ch+; 0 if a string ends
 * there); nmin[p][c] is ABSENT if c is not seen at p.  ul[p] lists the
 * bytes seen at p in order (the paper's UL_p), nul[p] of them; byte 0
 * means some string ends at p.  G[j][c] is the translation function G of
 * the j-th byte of the group (§3.3), and lo[j][c] and hi[j][c] the least
 * and greatest key of the group's suffixes from there that start with c
 * (Ω and O).
 */
#define MCE_ROWS (MCE_GROUP_MAX + 2 * MCE_BATCH)
#define ABSENT 0x100

typedef struct {
	uint16_t nmin[MCE_ROWS][256];
	uint8_t nmax[MCE_ROWS][256];
	uint8_t ul[MCE_ROWS][256];
	uint16_t nul[MCE_ROWS];
	int32_t G[MCE_GROUP_MAX][256];
	int32_t lo[MCE_GROUP_MAX][256], hi[MCE_GROUP_MAX][256];
	uint8_t done[MCE_RADIX];     /* keys of strings that end in the group */
} mce_tables;

/* Strings a[0, n), whose first `depth` bytes are all equal.  For
 * msd-amce, `exact` asks for statistics from every string (see mce_step). */
typedef struct {
	uchar **a;
	size_t n, depth;
	int exact;
} task;

typedef struct {
	enum variant variant;
	uchar **tmp;         /* CE2's scratch for the pointers */
	void *oracle;        /* n bytes, or n uint16_t for CE2-S */
	size_t *end16;       /* CE2-S, MCE: 65,536 bucket counts */
	mce_tables *mce;
	uchar **sample;      /* AMCE: MCE_SAMPLE_MAX pointers */
	uint64_t rng;
	task *stack;
	size_t top, cap;
	/* DB: the pool, and tables indexed by block (see db_step). */
	uchar **pool;
	size_t *loc, *owner, *next, *freestk;
} context;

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

static void insertion(uchar **a, size_t n, size_t depth) {
	for (size_t i = 1; i < n; i++) {
		uchar *x = a[i];
		size_t j = i;
		for (; j > 0 && strcmp((const char *)x + depth,
		                       (const char *)a[j - 1] + depth) < 0; j--) {
			a[j] = a[j - 1];
		}
		a[j] = x;
	}
}

/* Push every bucket but the ones whose strings ended.  end[c] is where
 * bucket c ends; bucket c starts where bucket c - 1 ends. */
static int push_buckets(context *ctx, uchar **a, const size_t *end,
                        size_t nb, int bits, size_t depth) {
	for (size_t c = 1; c < nb; c++) {
		size_t lo = end[c - 1], k = end[c] - lo;
		/* The last byte of the key is 0 if the string ended in it. */
		if (k > 1 && (c & 0xff) != 0 &&
		    push(ctx, (task){a + lo, k, depth + (size_t)bits / 8, 0})) {
			return -1;
		}
	}
	return 0;
}

/* §5, CE2: one distribution by the byte at depth. */
static int ce2_step(context *ctx, uchar **a, size_t n, size_t depth) {
	uchar *o = ctx->oracle;
	size_t end[256] = {0};
#if LOOP_FISSION
	for (size_t i = 0; i < n; i++) {        /* Loop A1 */
		o[i] = a[i][depth];
	}
	for (size_t i = 0; i < n; i++) {        /* Loop A2 */
		end[o[i]]++;
	}
#else
	for (size_t i = 0; i < n; i++) {        /* Loop A, CE1 */
		end[o[i] = a[i][depth]]++;
	}
#endif
	/* Bucket sizes to starts; Loop B moves each start to the end. */
	for (size_t c = 0, sum = 0; c < 256; c++) {
		size_t k = end[c];
		end[c] = sum;
		sum += k;
	}
	for (size_t i = 0; i < n; i++) {        /* Loop B */
		ctx->tmp[end[o[i]]++] = a[i];
	}
	memcpy(a, ctx->tmp, n * sizeof *a);
	return push_buckets(ctx, a, end, 256, 8, depth);
}

/* §7, CE2-S: as ce2_step, by the two bytes at depth.  A string that ends
 * at depth has key 0, and its second byte is not read. */
static int ce2s_step(context *ctx, uchar **a, size_t n, size_t depth) {
	uint16_t *o = ctx->oracle;
	size_t *end = ctx->end16;
	memset(end, 0, 65536 * sizeof *end);
	for (size_t i = 0; i < n; i++) {
		const uchar *s = a[i] + depth;
		o[i] = s[0] ? (uint16_t)(s[0] << 8 | s[1]) : 0;
	}
	for (size_t i = 0; i < n; i++) {
		end[o[i]]++;
	}
	for (size_t c = 0, sum = 0; c < 65536; c++) {
		size_t k = end[c];
		end[c] = sum;
		sum += k;
	}
	for (size_t i = 0; i < n; i++) {
		ctx->tmp[end[o[i]]++] = a[i];
	}
	memcpy(a, ctx->tmp, n * sizeof *a);
	return push_buckets(ctx, a, end, 65536, 16, depth);
}

/*
 * DB's blocks.  A block is named by a number p: below S, the stretch
 * a[p * BLOCK, (p + 1) * BLOCK) of the input (S = n / BLOCK, so a partial
 * stretch at the end is never a block); from S on, pool block p - S.
 * owner[p] says what block p holds: FREE, WRITING (a stretch of the input
 * being refilled with sorted pointers, never free again), or the bucket
 * block it holds (see db_step).  freestk is a stack of free blocks; a block
 * may stay on it after it is marked WRITING, and take skips it then.
 */
#define NONE SIZE_MAX
#define FREE (SIZE_MAX - 1)
#define WRITING (SIZE_MAX - 2)

typedef struct {
	uchar **a, **pool;
	size_t S, nfree;
	size_t *owner, *freestk;
} blocks;

static inline uchar **block_at(const blocks *b, size_t p) {
	return p < b->S ? b->a + p * BLOCK : b->pool + (p - b->S) * BLOCK;
}

static inline size_t take(blocks *b) {
	for (;;) {
		assert(b->nfree > 0);
		size_t p = b->freestk[--b->nfree];
		if (b->owner[p] != WRITING) {
			return p;
		}
	}
}

static inline void release(blocks *b, size_t p) {
	b->owner[p] = FREE;
	b->freestk[b->nfree++] = p;
}

/*
 * The copy back is about to write stretch s of the input.  If a bucket
 * block still lives there, move it to a free block first.
 */
static void enter(blocks *b, size_t *loc, size_t s) {
	if (s >= b->S) {
		return;
	}
	size_t id = b->owner[s];
	if (id != FREE) {
		size_t f = take(b);
		memcpy(block_at(b, f), block_at(b, s), BLOCK * sizeof(uchar *));
		loc[id] = f;
		b->owner[f] = id;
	}
	b->owner[s] = WRITING;
}

/*
 * §6, DB: one distribution by the byte at depth, into block-lists.
 *
 * Distributing reads the input from the front, so the stretches it has
 * finished are free blocks; with POOL more, there are always enough
 * (see POOL).  A bucket block is named by the block it was first put in,
 * id; loc[id] is where it is now, next[id] the bucket's next block.
 *
 * Then the buckets are copied back to the input in order.  Theorem 5
 * counts the buckets first, so its blocks can be aligned with where they
 * go and moved there whole; without a count they are not aligned, so this
 * copies pointers instead.  The copy writes the input from the front too,
 * so it can catch up with stretches that still hold bucket blocks: before
 * it writes a stretch, `enter` moves such a block to a free one.  A block
 * that has been copied back is free.
 */
static int db_step(context *ctx, uchar **a, size_t n, size_t depth) {
	blocks b = {a, ctx->pool, n / BLOCK, 0, ctx->owner, ctx->freestk};
	size_t *loc = ctx->loc, *next = ctx->next;
	for (size_t e = POOL; e-- > 0;) {
		release(&b, b.S + e);
	}
	size_t head[256], tail[256], count[256] = {0};
	uchar **cur[256] = {0}, **lim[256] = {0};
	for (int c = 0; c < 256; c++) {
		head[c] = NONE;
	}
	for (size_t i = 0; i < n;) {
		size_t m = n - i < CHUNK ? n - i : CHUNK;
		uchar o[CHUNK];
		for (size_t j = 0; j < m; j++) {
			o[j] = a[i + j][depth];
		}
		for (size_t j = 0; j < m; j++, i++) {
			uchar c = o[j];
			if (cur[c] == lim[c]) {
				size_t p = take(&b);
				b.owner[p] = loc[p] = p;
				next[p] = NONE;
				if (head[c] == NONE) {
					head[c] = p;
				} else {
					next[tail[c]] = p;
				}
				tail[c] = p;
				cur[c] = block_at(&b, p);
				lim[c] = cur[c] + BLOCK;
			}
			*cur[c]++ = a[i];
			count[c]++;
			if ((i + 1) % BLOCK == 0) {
				release(&b, i / BLOCK);
			}
		}
	}
	size_t end[256], w = 0;
	for (int c = 0; c < 256; c++) {
		size_t rem = count[c];
		for (size_t id = head[c]; id != NONE; id = next[id]) {
			size_t k = rem < BLOCK ? rem : BLOCK;
			for (size_t off = 0; off < k;) {
				if (w % BLOCK == 0) {
					enter(&b, loc, w / BLOCK);
				}
				size_t run = BLOCK - w % BLOCK;
				if (run > k - off) {
					run = k - off;
				}
				memcpy(a + w, block_at(&b, loc[id]) + off, run * sizeof *a);
				w += run;
				off += run;
			}
			rem -= k;
			release(&b, loc[id]);
		}
		end[c] = w;
	}
	return push_buckets(ctx, a, end, 256, 8, depth);
}

/*
 * Gather msd-mce's statistics for positions [from, to) of the strings
 * a[0, n) from depth on, reading each string once (Jin et al. §4.2,
 * Algorithm 3, line 6).  A string that ends before `from` is skipped; the
 * bytes before `from` are read again to find that out.
 */
static void mce_scan(mce_tables *t, uchar **a, size_t n, size_t depth,
                     size_t from, size_t to) {
	for (size_t p = from; p < to; p++) {
		for (int c = 0; c < 256; c++) {
			t->nmin[p][c] = ABSENT;
		}
		memset(t->nmax[p], 0, sizeof t->nmax[p]);
	}
	for (size_t i = 0; i < n; i++) {
		const uchar *s = a[i] + depth;
		size_t j = 0;
		while (j < from && s[j]) {
			j++;
		}
		if (j < from) {
			continue;
		}
		for (; j < to; j++) {
			uchar c = s[j];
			if (!c) {
				t->nmin[j][0] = 0;
				break;
			}
			uchar next = s[j + 1];
			if (next < t->nmin[j][c]) {
				t->nmin[j][c] = next;
			}
			if (next > t->nmax[j][c]) {
				t->nmax[j][c] = next;
			}
		}
	}
	for (size_t p = from; p < to; p++) {
		uint16_t k = 0;
		for (int c = 0; c < 256; c++) {
			if (t->nmin[p][c] != ABSENT) {
				t->ul[p][k++] = (uchar)c;
			}
		}
		t->nul[p] = k;
	}
}

/*
 * EMCE, Jin et al. §3.3, Algorithm 1, for the group of positions
 * [g0, g0 + m): fill G[0, m) and return the radix, the largest key + 1
 * (Corollary 4.1), or limit + 1 if that would exceed limit.
 *
 * From the last position back, each byte c at a position gets lo and hi,
 * the least and greatest key of the group's suffixes that start with c
 * there (Ω and O, formulas 3 and 4): G(c) plus the lo of the least byte
 * that follows c, or the hi of the greatest.  The bytes of a position get
 * consecutive ranges: lo of the first is θ = 0, and each next lo is the
 * last hi + δ, δ = 1 (formula 5).  A string that ends at a position has
 * byte 0 there, which is first, so its suffix's key is 0.  At the last
 * position of the group nothing follows, so lo = hi = G(c).
 *
 * Giving up as soon as some hi reaches limit is safe: the keys of a
 * position's bytes cover at least as many values as those of the next
 * position.  (Every string reaching p + 1 has a byte c != 0 at p, so the
 * ranges of the bytes c at p together span all of p + 1's range [0, r),
 * and they don't overlap, so they are r values or more.)
 */
static uint32_t emce(mce_tables *t, size_t g0, size_t m, int32_t limit) {
	int32_t h = -1;
	for (size_t j = m; j-- > 0;) {
		size_t p = g0 + j;
		int32_t *L = t->lo[j], *H = t->hi[j];
		int last = j + 1 == m;
		const int32_t *nl = last ? NULL : t->lo[j + 1];
		const int32_t *nh = last ? NULL : t->hi[j + 1];
		h = -1;
		for (size_t k = 0; k < t->nul[p]; k++) {
			uchar c = t->ul[p][k];
			int32_t l = h + 1, g = l;
			if (c != 0 && !last) {
				g = l - nl[t->nmin[p][c]];           /* Algorithm 1, lines 6, 9 */
				h = g + nh[t->nmax[p][c]];           /* line 8, formula 4 */
			} else {
				h = l;
			}
			if (h >= limit) {
				return (uint32_t)limit + 1;
			}
			t->G[j][c] = g;
			L[c] = l;
			H[c] = h;
		}
	}
	return (uint32_t)(h + 1);
}

/*
 * Find the group for the strings a[0, n) from *depth on (Jin et al. §4.2,
 * Algorithm 3): positions whose only byte is the same non-zero byte in
 * every string (a common prefix) are skipped, and the group grows from the
 * next position one position at a time while EMCE's radix stays within
 * limit.  Statistics are gathered MCE_BATCH positions per pass; after
 * a whole batch of common prefix, *depth moves past it and they start over.
 * Sets *lcp and *m (the group is [*lcp, *lcp + *m) from *depth), leaves the
 * encoding in t and returns the radix, or 0 if every string ends at the
 * first position after the common prefix.
 */
static uint32_t mce_group(mce_tables *t, uchar **a, size_t n, size_t *depth,
                          int32_t limit, size_t *lcp_out, size_t *m_out) {
	size_t lcp = 0, scanned = 0, m = 0;
	while (m < MCE_GROUP_MAX) {
		if (lcp + m == scanned) {
			mce_scan(t, a, n, *depth, scanned, scanned + MCE_BATCH);
			scanned += MCE_BATCH;
		}
		size_t p = lcp + m;
		if (t->nul[p] == 0) {
			break;                  /* every string ended before p */
		}
		if (m == 0 && t->nul[p] == 1) {
			if (t->ul[p][0] == 0) {
				return 0;           /* every string ends at p */
			}
			if (++lcp == scanned) {
				*depth += scanned;
				lcp = scanned = 0;
			}
			continue;
		}
		if (emce(t, lcp, m + 1, limit) > (uint32_t)limit) {
			break;
		}
		m++;
	}
	/* m >= 1: a single position has at most 256 bytes. */
	uint32_t radix = emce(t, lcp, m, limit);
	assert(m >= 1 && radix <= (uint32_t)limit);
	*lcp_out = lcp;
	*m_out = m;
	return radix;
}

/*
 * msd-amce: the bucket of a string s whose bytes from the common prefix on
 * are g, when the encoding came from a sample and may not cover s.  A
 * covered string with key k goes in bucket 2k + 1; one that is not goes in
 * an even bucket, next to the covered strings it lies between.
 *
 * The encoding orders correctly every string whose bytes, at each position
 * of the group, are in UL there and within [c_ch-, c_ch+] of the byte
 * before (for the first byte, of UL; Lemmas 3.2-3.5 use nothing else).  At
 * the first byte x that is not, with c the byte before (Encoding Filling,
 * §5.2.2):
 *   x < c_ch-:            the least covered string with s's bytes so far
 *                         has key lo(c_ch-) and is greater than s;
 *   x > c_ch+:            the greatest has key hi(c_ch+) and is less;
 *   in between, not in UL: the greatest covered string with s's bytes so
 *                         far and then c', the greatest byte in UL below x,
 *                         has key hi(c') and is less than s, and the next
 *                         covered string is greater.
 * In each case s is greater than every covered string with a smaller key
 * and less than every one with a greater key, so it goes just below (2k)
 * or above (2k + 2) the bucket of key k.  Common prefix bytes are
 * positions with one byte, so a string that leaves the prefix goes before
 * or after every covered string.
 *
 * Two uncovered strings in different buckets are in order too: if s is
 * after the greatest covered string z with key k and t before the least
 * covered string z' with key k' > k, both are between z and z'.  z and z'
 * differ first at a position d; z is the greatest covered string with s's
 * bytes before its filled position, so z' doesn't share them, and d is
 * before that position, and likewise before t's.  So s has z's bytes up to
 * d and t has z''s, and s < t.
 *
 * The paper instead puts s in the bucket of k itself, which is then sorted
 * again (and makes the gaps between keys an option, §5.3); here a few rare
 * strings next to a large bucket of a common one made that costly.  Sets
 * *ended if s is covered and ended in the group.
 */
static uint32_t amce_slot(const mce_tables *t, const uchar *s,
                          const uchar *pre, size_t skip, size_t g0, size_t m,
                          uint32_t radix, int *ended) {
	for (size_t k = 0; k < skip; k++) {
		if (s[k] != pre[k]) {
			return s[k] < pre[k] ? 0 : 2 * radix;
		}
	}
	const uchar *g = s + skip;
	int least = t->ul[g0][0], most = t->ul[g0][t->nul[g0] - 1];
	int32_t key = 0;
	for (size_t j = 0; j < m; j++) {
		size_t p = g0 + j;
		uchar x = g[j];
		if (x < least) {
			return 2 * (uint32_t)(key + t->lo[j][least]);
		}
		if (x > most) {
			return 2 * (uint32_t)(key + t->hi[j][most]) + 2;
		}
		if (t->nmin[p][x] == ABSENT) {
			int c = x - 1;          /* least is in UL and below x */
			while (t->nmin[p][c] == ABSENT) {
				c--;
			}
			return 2 * (uint32_t)(key + t->hi[j][c]) + 2;
		}
		key += t->G[j][x];
		if (!x) {
			*ended = 1;
			break;
		}
		least = t->nmin[p][x];
		most = t->nmax[p][x];
	}
	return 2 * (uint32_t)key + 1;
}

/*
 * One distribution of a[0, n) by a key made of several bytes from depth on
 * (Jin et al. §4.2).  The encoding comes from every string (msd-mce, and
 * msd-amce's `exact` tasks), or from a sample of them (msd-amce).
 * Encoding is order preserving (Lemma 3.5), so equal keys mean equal bytes
 * in the group, and a string's key orders it among the others.
 *
 * Then CE2 by key: the key of each string is the sum of G over its bytes
 * in the group, up to its end (formula 1), kept in the oracle.  A bucket
 * whose strings ended in the group is sorted; the others go on at the
 * byte after the group.  With a sample, the keys are limited to half of
 * MCE_RADIX and the buckets are amce_slot's.  A bucket of strings the
 * sample doesn't cover is sorted again from `depth`, with statistics from
 * all its strings, so that it can't come back here.  (The paper says such
 * a bucket is sorted by one byte or with an updated encoding, §5.2.1, but
 * not how.)
 */
static int mce_step(context *ctx, uchar **a, size_t n, size_t depth,
                    int sampled) {
	mce_tables *t = ctx->mce;
	size_t base = depth, lcp, m, ns = n;
	uchar **from = a;
	if (sampled) {
		/* Random strings, chosen with replacement. */
		ns = n / MCE_SAMPLE_RATE;
		ns = ns < MCE_SAMPLE_MIN ? MCE_SAMPLE_MIN
		   : ns > MCE_SAMPLE_MAX ? MCE_SAMPLE_MAX : ns;
		for (size_t i = 0; i < ns; i++) {
			ctx->rng ^= ctx->rng << 13;
			ctx->rng ^= ctx->rng >> 7;
			ctx->rng ^= ctx->rng << 17;
			ctx->sample[i] = a[ctx->rng % n];
		}
		from = ctx->sample;
	}
	int32_t limit = sampled ? (MCE_RADIX - 1) / 2 : MCE_RADIX;
	uint32_t radix = mce_group(t, from, ns, &depth, limit, &lcp, &m);
	if (radix == 0) {
		if (sampled) {
			return mce_step(ctx, a, n, base, 0);
		}
		return 0;                   /* all strings are equal */
	}
	size_t skip = depth + lcp - base;
	size_t after = depth + lcp + m;

	uint16_t *o = ctx->oracle;
	size_t *end = ctx->end16;
	if (sampled) {
		radix = 2 * radix + 1;      /* buckets, not keys */
		memset(t->done, 0, radix);
		const uchar *pre = from[0] + base;
		for (size_t i = 0; i < n; i++) {
			int ended = 0;
			uint32_t slot = amce_slot(t, a[i] + base, pre, skip, lcp, m,
			                          radix / 2, &ended);
			assert(slot < radix);
			o[i] = (uint16_t)slot;
			if (ended) {
				t->done[slot] = 1;
			}
		}
	} else {
		memset(t->done, 0, radix);
		for (size_t i = 0; i < n; i++) {
			const uchar *s = a[i] + depth + lcp;
			int32_t key = 0;
			size_t j = 0;
			for (; j < m; j++) {
				uchar c = s[j];
				key += t->G[j][c];
				if (!c) {
					break;
				}
			}
			assert(key >= 0 && (uint32_t)key < radix);
			o[i] = (uint16_t)key;
			if (j < m) {
				t->done[key] = 1;
			}
		}
	}
	memset(end, 0, radix * sizeof *end);
	for (size_t i = 0; i < n; i++) {
		end[o[i]]++;
	}
	for (size_t c = 0, sum = 0; c < radix; c++) {
		size_t k = end[c];
		end[c] = sum;
		sum += k;
	}
	for (size_t i = 0; i < n; i++) {
		ctx->tmp[end[o[i]]++] = a[i];
	}
	memcpy(a, ctx->tmp, n * sizeof *a);
	for (size_t c = 0, lo = 0; c < radix; lo = end[c++]) {
		size_t k = end[c] - lo;
		if (k < 2) {
			continue;
		}
		task next = {a + lo, k, after, 0};
		if (sampled && c % 2 == 0) {
			next.depth = base;
			next.exact = 1;
		} else if (t->done[c]) {
			continue;
		}
		if (push(ctx, next)) {
			return -1;
		}
	}
	return 0;
}

static int step(context *ctx, task t) {
	if (t.n < INSERT_BELOW) {
		insertion(t.a, t.n, t.depth);
		return 0;
	}
	if (ctx->variant == DB && t.n >= DB_MIN) {
		return db_step(ctx, t.a, t.n, t.depth);
	}
	if ((ctx->variant == MCE || ctx->variant == AMCE) && t.n >= MCE_MIN) {
		return mce_step(ctx, t.a, t.n, t.depth,
		                ctx->variant == AMCE && !t.exact);
	}
	if (ctx->variant == CE2S && t.n >= SUPER_MIN) {
		return ce2s_step(ctx, t.a, t.n, t.depth);
	}
	return ce2_step(ctx, t.a, t.n, t.depth);
}

static int msd_sort(uchar **strings, size_t n, enum variant variant) {
	if (n < 2) {
		return 0;
	}
	if (n > SIZE_MAX / 4 / sizeof(uchar *)) {
		return -1;
	}
	context ctx = {.variant = variant};
	/* DB uses CE2 only below DB_MIN strings. */
	size_t ntmp = variant == DB && n > DB_MIN ? DB_MIN : n;
	int rc = -1;
	ctx.tmp = nb_malloc(ntmp * sizeof *ctx.tmp);
	int mce = variant == MCE || variant == AMCE;
	int wide = variant == CE2S || mce;
	ctx.oracle = nb_malloc(wide ? n * sizeof(uint16_t) : ntmp);
	if (!ctx.tmp || !ctx.oracle) {
		goto done;
	}
	if (variant == CE2S && n >= SUPER_MIN) {
		ctx.end16 = nb_malloc(65536 * sizeof *ctx.end16);
		if (!ctx.end16) {
			goto done;
		}
	}
	if (mce && n >= MCE_MIN) {
		ctx.end16 = nb_malloc(65536 * sizeof *ctx.end16);
		ctx.mce = nb_malloc(sizeof *ctx.mce);
		if (!ctx.end16 || !ctx.mce) {
			goto done;
		}
		if (variant == AMCE) {
			ctx.sample = nb_malloc(MCE_SAMPLE_MAX * sizeof *ctx.sample);
			if (!ctx.sample) {
				goto done;
			}
			ctx.rng = 0x9e3779b97f4a7c15u;
		}
	}
	if (variant == DB && n >= DB_MIN) {
		size_t m = n / BLOCK + POOL;
		ctx.pool = nb_malloc(POOL * BLOCK * sizeof *ctx.pool);
		ctx.loc = nb_malloc(4 * m * sizeof *ctx.loc);
		if (!ctx.pool || !ctx.loc) {
			goto done;
		}
		ctx.owner = ctx.loc + m;
		ctx.next = ctx.owner + m;
		ctx.freestk = ctx.next + m;
	}
	rc = push(&ctx, (task){strings, n, 0, 0});
	while (rc == 0 && ctx.top > 0) {
		rc = step(&ctx, ctx.stack[--ctx.top]);
	}
done:
	/* Each step leaves its range a permutation of what it was. */
	nb_free(ctx.stack);
	nb_free(ctx.loc);
	nb_free(ctx.pool);
	nb_free(ctx.sample);
	nb_free(ctx.mce);
	nb_free(ctx.end16);
	nb_free(ctx.oracle);
	nb_free(ctx.tmp);
	return rc;
}

int narabe_msd_ce2(uchar **strings, size_t n) {
	return msd_sort(strings, n, CE2);
}

int narabe_msd_ce2s(uchar **strings, size_t n) {
	return msd_sort(strings, n, CE2S);
}

int narabe_msd_db(uchar **strings, size_t n) {
	return msd_sort(strings, n, DB);
}

int narabe_msd_mce(uchar **strings, size_t n) {
	return msd_sort(strings, n, MCE);
}

int narabe_msd_amce(uchar **strings, size_t n) {
	return msd_sort(strings, n, AMCE);
}
