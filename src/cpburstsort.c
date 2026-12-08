/*
 * Copyright 2026 Nathan Fiedler. All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 *
 * CP-burstsort: copy-based burstsort of Sinha, Ring and Zobel,
 * "Cache-Efficient String Sorting Using Copying" (2006), section 3, with
 * the free bursts of section 4 (their CPF-burstsort).
 *
 * The trie is the same as in P-burstsort (burstsort.c), but a bucket is a
 * byte array, and inserting a string appends its pointer followed by the
 * part of the string the trie has not consumed (its tail):
 *
 *     [pointer][tail\0][pointer][tail\0]...
 *
 * So bursting and sorting a bucket read only the bucket, in order, never
 * the original strings scattered through memory.  Buckets double in size
 * from BUCKET_START bytes and burst rather than grow past CACHE_SIZE.
 *
 * The paper's C-burstsort copies only the tails and throws the original
 * strings away, producing sorted text rather than sorted pointers; CP is
 * the variant that fits narabe's interface.  Its pointer per entry is also
 * what makes it stable, but stability needs a stable helper sort, and
 * multikey quicksort is not, so this version is not stable.
 */

#include <stdint.h>
#include <string.h>

#include "alloc.h"
#include "mkqsort.h"
#include "narabe.h"

/*
 * Section 4: "a new bucket of size, say 2048 bytes" (section 3), growth by
 * a factor of two, a limit C equal to the cache size (512 KB in their
 * experiments), and F = 100 free bursts.  Each can be overridden with -D.
 */
#ifndef BUCKET_START
#define BUCKET_START 2048
#endif
#ifndef CACHE_SIZE
#define CACHE_SIZE (512 * 1024)
#endif
#ifndef FREE_BURSTS
#define FREE_BURSTS 100
#endif

#define ALPHABET 256
#define PTR sizeof(uchar *)
/* Marks a slot holding a child node instead of a bucket. */
#define IS_NODE UINT32_MAX

typedef unsigned char uchar;

/* Pointers of strings that ended at a node: all equal, never sorted. */
typedef struct {
	size_t n, cap;
	uchar *strings[];
} eos_bucket;

/*
 * A trie slot: a bucket of `used` bytes in an allocation of `cap`, or, if
 * cap is IS_NODE, a child node.  The paper keeps the same information in
 * the node (its "PPL" element, figure 4), so that checking whether a bucket
 * is full touches only the node.
 */
typedef struct {
	void *base;
	uint32_t used, cap;
} slot;

typedef struct node {
	slot slots[ALPHABET]; /* slots[0] is used only by traverse */
	eos_bucket *eos;
} node;

typedef struct {
	long free_bursts;
} context;

static node *node_new(void) {
	node *t = nb_malloc(sizeof *t);
	if (t) {
		for (int c = 0; c < ALPHABET; c++) {
			t->slots[c] = (slot){NULL, 0, 0};
		}
		t->eos = NULL;
	}
	return t;
}

static int eos_add(node *t, uchar *s) {
	eos_bucket *e = t->eos;
	if (!e || e->n == e->cap) {
		size_t cap = e ? e->cap * 2 : 16;
		e = nb_realloc(e, sizeof *e + cap * sizeof e->strings[0]);
		if (!e) {
			return -1;
		}
		if (!t->eos) {
			e->n = 0;
		}
		e->cap = cap;
		t->eos = e;
	}
	e->strings[e->n++] = s;
	return 0;
}

/* Make room for `need` more bytes in bucket b by doubling it. */
static int grow(slot *b, size_t need) {
	size_t cap = b->cap ? b->cap : BUCKET_START;
	while (cap < b->used + need) {
		cap *= 2;
	}
	if (cap >= IS_NODE) {
		return -1; /* a bucket is limited to 4 GiB */
	}
	uchar *base = nb_realloc(b->base, cap);
	if (!base) {
		return -1;
	}
	b->base = base;
	b->cap = (uint32_t)cap;
	return 0;
}

/* Append an entry: the string's pointer, then `len` bytes of tail
 * (including its terminating NUL). */
static int bucket_add(slot *b, uchar *s, const uchar *tail, size_t len) {
	if (b->used + PTR + len > b->cap && grow(b, PTR + len) != 0) {
		return -1;
	}
	uchar *p = (uchar *)b->base + b->used;
	/* memcpy, because entries are packed and the pointer need not be
	 * aligned; on current CPUs this compiles to one unaligned store. */
	memcpy(p, &s, PTR);
	memcpy(p + PTR, tail, len);
	b->used += (uint32_t)(PTR + len);
	return 0;
}

static void free_trie(node *t) {
	/* As in burstsort.c: slot 0 links the nodes still to be freed. */
	t->slots[0].base = NULL;
	node *pending = t;
	while (pending) {
		node *x = pending;
		pending = x->slots[0].base;
		for (int c = 1; c < ALPHABET; c++) {
			if (x->slots[c].cap == IS_NODE) {
				node *child = x->slots[c].base;
				child->slots[0].base = pending;
				pending = child;
			} else {
				nb_free(x->slots[c].base);
			}
		}
		nb_free(x->eos);
		nb_free(x);
	}
}

/*
 * Burst bucket c of t: a new node takes its place, and each entry moves to
 * the child bucket named by the first byte of its tail, losing that byte
 * (or to the end-of-string bucket if the tail is empty).  Section 3: when
 * every entry lands in the same child bucket, that bucket is burst at once,
 * until a burst branches or a string ends; such bursts cost no free burst.
 * On failure the trie is left consistent (bursts already done stand).
 */
static int burst(context *cx, node *t, int c) {
	for (;;) {
		node *u = node_new();
		if (!u) {
			return -1;
		}
		slot *b = &t->slots[c];
		uchar *p = b->base, *end = p + b->used;
		while (p < end) {
			uchar *s;
			memcpy(&s, p, PTR);
			uchar *tail = p + PTR;
			size_t len = strlen((char *)tail) + 1;
			int cc = tail[0];
			int rc = cc == 0 ? eos_add(u, s)
			                 : bucket_add(&u->slots[cc], s, tail + 1, len - 1);
			if (rc != 0) {
				free_trie(u);
				return -1;
			}
			p = tail + len;
		}
		nb_free(b->base);
		*b = (slot){u, 0, IS_NODE};

		int buckets = 0, only = 0;
		for (int cc = 1; cc < ALPHABET; cc++) {
			if (u->slots[cc].base) {
				buckets++;
				only = cc;
			}
		}
		if (buckets == 1 && !u->eos) {
			t = u;
			c = only;
			continue;
		}
		if (cx->free_bursts > 0 && buckets + (u->eos != NULL) > 1) {
			cx->free_bursts--;
		}
		return 0;
	}
}

/* Whether bucket b, too full for the next entry, should burst rather than
 * grow (section 4, "Fullness and burst testing").  A bucket holding one
 * entry never bursts: that would only peel bytes off one long string. */
static int should_burst(const context *cx, const slot *b) {
	if (!b->base) {
		return 0;
	}
	size_t first = PTR + strlen((char *)b->base + PTR) + 1;
	if (first == b->used) {
		return 0;
	}
	return (size_t)b->cap * 2 > CACHE_SIZE || cx->free_bursts > 0;
}

static int insert(context *cx, node *root, uchar *s) {
	node *t = root;
	size_t d = 0;
	for (;;) {
		int c = s[d];
		if (c == 0) {
			return eos_add(t, s);
		}
		slot *b = &t->slots[c];
		if (b->cap == IS_NODE) {
			t = b->base;
			d++;
			continue;
		}
		const uchar *tail = s + d + 1;
		size_t len = strlen((const char *)tail) + 1;
		if (b->used + PTR + len > b->cap && should_burst(cx, b)) {
			if (burst(cx, t, c) != 0) {
				return -1;
			}
			continue; /* slot c is now a node; descend into it */
		}
		return bucket_add(b, s, tail, len);
	}
}

/*
 * Write the pointers of one bucket to out, sorted if `sort`.  The caller's
 * array is free to use as scratch, as every pointer is in the trie: first
 * out[i] points at the i-th tail, then the tails are sorted, then each is
 * replaced by the string pointer stored in front of it.  Returns the
 * number of pointers written, and sets *failed if the sort failed.
 */
static size_t write_bucket(const slot *b, uchar **out, int sort, int *failed) {
	size_t n = 0;
	uchar *p = b->base, *end = p + b->used;
	while (p < end) {
		out[n++] = p + PTR;
		p += PTR + strlen((char *)p + PTR) + 1;
	}
	if (sort && n > 1 && mkqsort(out, n, 0) != 0) {
		*failed = 1;
	}
	for (size_t i = 0; i < n; i++) {
		memcpy(&out[i], out[i] - PTR, PTR);
	}
	return n;
}

/*
 * In-order walk, as in burstsort.c: writes every pointer to out and frees
 * the trie, needing no memory of its own.  slots[0] of a node holds its
 * parent (base) and the next slot to visit (used).
 */
static int traverse(node *root, uchar **out, int sort) {
	node *t = root;
	size_t pos = 0;
	int failed = 0;
	root->slots[0] = (slot){NULL, 0, 0};
	while (t) {
		int c = (int)t->slots[0].used;
		if (c == 0) {
			if (t->eos) {
				memcpy(out + pos, t->eos->strings, t->eos->n * sizeof *out);
				pos += t->eos->n;
				nb_free(t->eos);
				t->eos = NULL;
			}
			c = 1;
		}
		for (; c < ALPHABET && t->slots[c].cap != IS_NODE; c++) {
			if (t->slots[c].base) {
				pos += write_bucket(&t->slots[c], out + pos, sort, &failed);
				nb_free(t->slots[c].base);
			}
		}
		if (c == ALPHABET) {
			node *parent = t->slots[0].base;
			nb_free(t);
			t = parent;
			continue;
		}
		node *child = t->slots[c].base;
		t->slots[0].used = (uint32_t)c + 1;
		child->slots[0] = (slot){t, 0, 0};
		t = child;
	}
	return failed ? -1 : 0;
}

int narabe_cpburstsort(uchar **strings, size_t n) {
	if (n < 2) {
		return 0;
	}
	node *root = node_new();
	if (!root) {
		return -1;
	}
	context cx = {FREE_BURSTS};
	for (size_t i = 0; i < n; i++) {
		if (insert(&cx, root, strings[i]) != 0) {
			/* The trie holds exactly the first i pointers. */
			traverse(root, strings, 0);
			return -1;
		}
	}
	return traverse(root, strings, 1);
}
