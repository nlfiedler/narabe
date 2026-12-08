/*
 * Copyright 2026 Nathan Fiedler. All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 *
 * P-burstsort: the original, pointer-based burstsort of Sinha and Zobel,
 * "Cache-Conscious Sorting of Large Sets of Strings with Dynamic Tries"
 * (2004), section 3.
 *
 * Strings are inserted one at a time into a burst trie.  A trie node has
 * one slot per byte value; a slot holds a child node or a bucket, which is
 * an array of pointers to the strings that reached it.  A bucket that
 * grows to THRESHOLD strings is *burst*: a new node replaces it and its
 * strings are distributed by their next byte.  Every string in a bucket
 * shares the prefix spelled by the path to it, so when all strings are in,
 * an in-order walk of the trie sorts each bucket with multikey quicksort,
 * starting at the first byte that is not shared, and writes the pointers
 * back to the caller's array.
 *
 * Strings that end inside the trie go to the node's end-of-string bucket,
 * slot 0.  They are all equal (to the node's prefix), so that bucket never
 * bursts and is never sorted.
 */

#include <stdint.h>
#include <string.h>

#include "alloc.h"
#include "mkqsort.h"
#include "narabe.h"

/*
 * Bucket sizes from section 3: a bucket starts with room for 16 pointers,
 * grows by a factor of 8, and bursts when it holds 8192.  (The paper notes
 * results are "highly insensitive to the exact values".)
 */
#define BUCKET_START 16
#define BUCKET_GROWTH 8
#define THRESHOLD 8192

#define ALPHABET 256

typedef unsigned char uchar;

/* The end-of-string bucket can hold any number of strings. */
typedef struct {
	size_t n, cap;
	uchar *strings[];
} eos_bucket;

/*
 * count[c] is the number of strings in bucket c, or -1 if slot c holds a
 * child node; the paper's implementation uses the same encoding.  A
 * bucket's capacity follows from its count (see bucket_capacity), so it
 * needs no field of its own.  Slot 0 uses `eos` instead.
 */
typedef struct node {
	int32_t count[ALPHABET];
	void *slot[ALPHABET];
	eos_bucket *eos;
} node;

static node *node_new(void) {
	node *t = nb_malloc(sizeof *t);
	if (t) {
		memset(t->count, 0, sizeof t->count);
		for (int c = 0; c < ALPHABET; c++) {
			t->slot[c] = NULL;
		}
		t->eos = NULL;
	}
	return t;
}

/* Capacity of a bucket holding `count` strings: 16, 128, 1024, or 8192. */
static size_t bucket_capacity(int32_t count) {
	size_t cap = BUCKET_START;
	while (cap < (size_t)count) {
		cap *= BUCKET_GROWTH;
	}
	return cap;
}

/* Append s to bucket c of t, growing it first if it is full.  The caller
 * ensures the bucket holds fewer than THRESHOLD strings. */
static int bucket_add(node *t, int c, uchar *s) {
	int32_t n = t->count[c];
	uchar **b = t->slot[c];
	if (n == 0 || (size_t)n == bucket_capacity(n)) {
		size_t cap = n == 0 ? BUCKET_START : (size_t)n * BUCKET_GROWTH;
		b = nb_realloc(b, cap * sizeof *b);
		if (!b) {
			return -1;
		}
		t->slot[c] = b;
	}
	b[n] = s;
	t->count[c] = n + 1;
	return 0;
}

static int eos_add(node *t, uchar *s) {
	eos_bucket *e = t->eos;
	if (!e || e->n == e->cap) {
		size_t cap = e ? e->cap * 2 : BUCKET_START;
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

/* Free t and everything below it.  Iterative, because a trie may be as
 * deep as its longest shared prefix.  Each node's slot 0 pointer (unused,
 * since slot 0 is the eos bucket) links the nodes waiting to be freed. */
static void free_trie(node *t) {
	if (!t) {
		return;
	}
	t->slot[0] = NULL;
	node *pending = t;
	while (pending) {
		node *x = pending;
		pending = x->slot[0];
		for (int c = 1; c < ALPHABET; c++) {
			if (x->count[c] < 0) {
				node *child = x->slot[c];
				child->slot[0] = pending;
				pending = child;
			} else {
				nb_free(x->slot[c]);
			}
		}
		nb_free(x->eos);
		nb_free(x);
	}
}

/*
 * Burst bucket c of t, a node at depth d (its slots are chosen by byte d):
 * the bucket's strings, which share d + 1 bytes, move to a new node that
 * distributes them by byte d + 1.  On failure t is unchanged.
 */
static int burst(node *t, int c, size_t d) {
	node *u = node_new();
	if (!u) {
		return -1;
	}
	uchar **b = t->slot[c];
	int32_t n = t->count[c];
	for (int32_t i = 0; i < n; i++) {
		uchar *s = b[i];
		int cc = s[d + 1];
		if ((cc == 0 ? eos_add(u, s) : bucket_add(u, cc, s)) != 0) {
			free_trie(u);
			return -1;
		}
	}
	nb_free(b);
	t->slot[c] = u;
	t->count[c] = -1;
	return 0;
}

/* Insert one string: follow the trie to its bucket, bursting a full one. */
static int insert(node *root, uchar *s) {
	node *t = root;
	size_t d = 0;
	for (;;) {
		int c = s[d];
		if (c == 0) {
			return eos_add(t, s);
		}
		if (t->count[c] < 0) {
			t = t->slot[c];
			d++;
		} else if (t->count[c] == THRESHOLD) {
			/* Burst, then continue into the new node.  If every string
			 * went to the same child bucket it is full again, and the
			 * next pass bursts that one. */
			if (burst(t, c, d) != 0) {
				return -1;
			}
		} else {
			return bucket_add(t, c, s);
		}
	}
}

/*
 * Walk the trie in order, writing every string pointer to out and freeing
 * the trie as it goes.  With `sort`, each bucket is sorted after it is
 * written; without, buckets are written as they are (used to recover after
 * an error).  Returns 0, or -1 if a sort could not allocate its work space;
 * either way every pointer is written.
 *
 * The walk needs no memory of its own, so it cannot fail part way: slot 0
 * and count[0] of each node are otherwise unused (the end-of-string bucket
 * has its own field), so they hold the node's parent and the next slot to
 * visit.
 */
static int traverse(node *root, uchar **out, int sort) {
	node *t = root;
	size_t depth = 0, pos = 0;
	int failed = 0;
	root->slot[0] = NULL;
	root->count[0] = 0;
	while (t) {
		int c = t->count[0];
		if (c == 0) {
			/* Strings that end here are equal and precede the rest. */
			if (t->eos) {
				memcpy(out + pos, t->eos->strings, t->eos->n * sizeof *out);
				pos += t->eos->n;
				nb_free(t->eos);
				t->eos = NULL;
			}
			c = 1;
		}
		/* Write buckets up to the next child node. */
		for (; c < ALPHABET && t->count[c] >= 0; c++) {
			int32_t n = t->count[c];
			if (n > 0) {
				memcpy(out + pos, t->slot[c], (size_t)n * sizeof *out);
				nb_free(t->slot[c]);
				/* The bucket's strings share depth + 1 bytes. */
				if (sort && n > 1 && mkqsort(out + pos, (size_t)n, depth + 1) != 0) {
					failed = 1;
				}
				pos += (size_t)n;
			}
		}
		if (c == ALPHABET) {
			node *parent = t->slot[0];
			nb_free(t);
			t = parent;
			depth--;
			continue;
		}
		node *child = t->slot[c];
		t->count[0] = c + 1;
		child->slot[0] = t;
		child->count[0] = 0;
		t = child;
		depth++;
	}
	return failed ? -1 : 0;
}

int narabe_burstsort(uchar **strings, size_t n) {
	if (n < 2) {
		return 0;
	}
	node *root = node_new();
	if (!root) {
		return -1;
	}
	for (size_t i = 0; i < n; i++) {
		if (insert(root, strings[i]) != 0) {
			/* strings[i] was not placed, so the trie holds exactly the
			 * first i pointers; put them back in front of the rest. */
			traverse(root, strings, 0);
			return -1;
		}
	}
	return traverse(root, strings, 1);
}
