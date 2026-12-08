/*
 * Copyright 2026 Nathan Fiedler. All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 *
 * The Lazy Funnelsort merger and recursion, written once for any element
 * type (see funnelsort.c for the algorithm).  C has no generics, so this
 * file is a template: funnelsort.c defines these macros and includes it,
 * once per element type.
 *
 *   ELEM             the element type (a typedef name)
 *   LESS(a, b)       whether element a sorts before element b
 *   BASE_SORT(p, n)  sort n < BASE_SIZE elements; returns 0 or -1
 *   NAME(x)          prefixes x, so each inclusion has its own names
 *
 * The result is NAME(sort)(elements, scratch, n).
 */

/*
 * A run of sorted elements: base[head..tail) are waiting to be read, and
 * there is room up to cap.  A buffer is emptied completely before it is
 * refilled, so it need not be circular (2009 paper, section 2).  A buffer
 * is exhausted when the merger feeding it has nothing more to give; an
 * input segment is exhausted from the start.
 */
typedef struct {
	ELEM *base;
	size_t head, tail, cap;
	int exhausted;
} NAME(buffer);

/* A two-way merger.  child[i] is the merger feeding in[i], or NULL if
 * in[i] is an input segment. */
typedef struct NAME(merger) {
	struct NAME(merger) *child[2];
	NAME(buffer) *in[2];
	NAME(buffer) out;
} NAME(merger);

/* State for building one k-merger. */
typedef struct {
	NAME(merger) *nodes;   /* the k - 1 mergers, root first */
	size_t used;
	NAME(buffer) *streams; /* the k input segments */
	NAME(merger) **order;  /* non-root mergers in the order their buffers were sized */
	size_t ordered;
} NAME(builder);

/* Build a balanced tree over streams[lo..hi), hi - lo >= 2. */
static NAME(merger) *NAME(build)(NAME(builder) *b, size_t lo, size_t hi) {
	NAME(merger) *m = &b->nodes[b->used++];
	size_t mid = lo + (hi - lo + 1) / 2;
	size_t range[2][2] = {{lo, mid}, {mid, hi}};
	for (int i = 0; i < 2; i++) {
		if (range[i][1] - range[i][0] == 1) {
			m->child[i] = NULL;
			m->in[i] = &b->streams[range[i][0]];
		} else {
			m->child[i] = NAME(build)(b, range[i][0], range[i][1]);
			m->in[i] = &m->child[i]->out;
		}
	}
	m->out = (NAME(buffer)){NULL, 0, 0, 0, 0};
	return m;
}

/* Number of edges leaving the subtree of m cut off below level h (m is
 * level 1): its leaves, when viewed as a merger of its own. */
static size_t NAME(leaves)(const NAME(merger) *m, int h) {
	size_t n = 0;
	for (int i = 0; i < 2; i++) {
		n += m->child[i] && h > 1 ? NAME(leaves)(m->child[i], h - 1) : 1;
	}
	return n;
}

static int NAME(height)(const NAME(merger) *m) {
	int h = 0;
	for (int i = 0; i < 2; i++) {
		if (m->child[i]) {
			int c = NAME(height)(m->child[i]);
			h = c > h ? c : h;
		}
	}
	return h + 1;
}

static void NAME(size_tree)(NAME(builder) *b, NAME(merger) *m, int h);

/* Give each merger below level `level` of m's subtree whose parent is at
 * that level a buffer of `size`, and size the bottom trees they root. */
static void NAME(size_cut)(NAME(builder) *b, NAME(merger) *m, int level, int h, size_t size) {
	for (int i = 0; i < 2; i++) {
		NAME(merger) *c = m->child[i];
		if (!c) {
			continue;
		}
		if (level == 1) {
			c->out.cap = size;
			b->order[b->ordered++] = c;
			NAME(size_tree)(b, c, h);
		} else {
			NAME(size_cut)(b, c, level - 1, h, size);
		}
	}
}

/*
 * Set the output buffer sizes inside the subtree of m cut off below level
 * h (2009 paper, section 2): the edges below the middle level D0 =
 * ceil(h / 2) get ALPHA * k^(D / 2), for the subtree's k leaves; the top
 * tree (levels 1..D0) and each bottom tree are sized recursively.  The
 * order of recursion (top tree, then each bottom tree after the buffer
 * above it) is the van Emde Boas order the buffers are laid out in.
 */
static void NAME(size_tree)(NAME(builder) *b, NAME(merger) *m, int h) {
	if (h <= 1) {
		return;
	}
	int top = (h + 1) / 2;
	double k = (double)NAME(leaves)(m, h);
	size_t size = (size_t)ceil(ALPHA * pow(k, D / 2));
	NAME(size_tree)(b, m, top);
	NAME(size_cut)(b, m, top, h - top, size);
}

/*
 * FILL(m), figure 3 of the 2009 paper: merge until m's output buffer is
 * full or both inputs are exhausted, refilling an input buffer from the
 * merger below whenever it runs empty.
 */
static void NAME(fill)(NAME(merger) *m) {
	NAME(buffer) *out = &m->out;
	NAME(buffer) *a = m->in[0], *b = m->in[1];
	while (out->tail < out->cap) {
		if (a->head == a->tail && !a->exhausted) {
			a->head = a->tail = 0;
			NAME(fill)(m->child[0]);
		}
		if (b->head == b->tail && !b->exhausted) {
			b->head = b->tail = 0;
			NAME(fill)(m->child[1]);
		}
		int a_empty = a->head == a->tail, b_empty = b->head == b->tail;
		if (a_empty || b_empty) {
			if (a_empty && b_empty) {
				out->exhausted = 1;
				return;
			}
			/* One input is exhausted: copy from the other. */
			NAME(buffer) *src = a_empty ? b : a;
			size_t n = src->tail - src->head;
			size_t room = out->cap - out->tail;
			n = n < room ? n : room;
			memcpy(out->base + out->tail, src->base + src->head, n * sizeof(ELEM));
			out->tail += n;
			src->head += n;
			continue;
		}
		/* The merge steps, until an input runs empty or the output fills. */
		ELEM *ap = a->base + a->head, *aend = a->base + a->tail;
		ELEM *bp = b->base + b->head, *bend = b->base + b->tail;
		ELEM *op = out->base + out->tail, *oend = out->base + out->cap;
		while (ap < aend && bp < bend && op < oend) {
			if (LESS(*bp, *ap)) {
				*op++ = *bp++;
			} else {
				*op++ = *ap++;
			}
		}
		a->head = (size_t)(ap - a->base);
		b->head = (size_t)(bp - b->base);
		out->tail = (size_t)(op - out->base);
	}
	/* Full; whether it is also exhausted is found on the next call. */
}

/*
 * Merge the k sorted segments strings[start[i]..start[i+1]) into out,
 * k >= 2.  Returns -1, with nothing changed, if the merger cannot be
 * allocated.
 */
static int NAME(merge)(ELEM *strings, const size_t *start, size_t k, ELEM *out) {
	NAME(builder) b;
	b.nodes = nb_malloc((k - 1) * sizeof *b.nodes);
	b.streams = nb_malloc(k * sizeof *b.streams);
	b.order = nb_malloc(k * sizeof *b.order);
	if (!b.nodes || !b.streams || !b.order) {
		nb_free(b.nodes);
		nb_free(b.streams);
		nb_free(b.order);
		return -1;
	}
	for (size_t i = 0; i < k; i++) {
		b.streams[i] = (NAME(buffer)){strings + start[i], 0, start[i + 1] - start[i],
		                        start[i + 1] - start[i], 1};
	}
	b.used = 0;
	b.ordered = 0;
	NAME(merger) *root = NAME(build)(&b, 0, k);
	NAME(size_tree)(&b, root, NAME(height)(root));
	/* Every merger but the root has a buffer; one without would never
	 * fill, and its parent would wait for it forever. */
	assert(b.ordered == k - 2);

	/* All buffers in one block, in the order they were sized. */
	size_t total = 0;
	for (size_t i = 0; i < b.ordered; i++) {
		total += b.order[i]->out.cap;
	}
	ELEM *arena = nb_malloc((total ? total : 1) * sizeof *arena);
	if (!arena) {
		nb_free(b.nodes);
		nb_free(b.streams);
		nb_free(b.order);
		return -1;
	}
	for (size_t i = 0, pos = 0; i < b.ordered; i++) {
		b.order[i]->out.base = arena + pos;
		pos += b.order[i]->out.cap;
	}
	/* The root writes straight to the destination, which holds all. */
	root->out = (NAME(buffer)){out, 0, 0, start[k] - start[0], 0};
	NAME(fill)(root);

	nb_free(arena);
	nb_free(b.nodes);
	nb_free(b.streams);
	nb_free(b.order);
	return 0;
}

/*
 * Sort strings[0..n), using tmp[0..n) as scratch.  On failure the array
 * still holds the same pointers: merging is the only step that moves them
 * out of the array, and it allocates everything before it starts.
 */
static int NAME(sort)(ELEM *strings, ELEM *tmp, size_t n) {
	if (n < BASE_SIZE) {
		return BASE_SORT(strings, n);
	}
	size_t k = (size_t)ceil(pow((double)n, 1 / D));
	size_t seg = (n + k - 1) / k;
	k = (n + seg - 1) / seg; /* no empty segments */
	size_t start_local[64];
	size_t *start = k + 1 <= 64 ? start_local : nb_malloc((k + 1) * sizeof *start);
	if (!start) {
		return -1;
	}
	int rc = 0;
	for (size_t i = 0; i < k; i++) {
		start[i] = i * seg;
		if (rc == 0) {
			size_t len = i + 1 < k ? seg : n - i * seg;
			rc = NAME(sort)(strings + start[i], tmp + start[i], len);
		}
	}
	start[k] = n;
	if (rc == 0) {
		rc = NAME(merge)(strings, start, k, tmp);
		if (rc == 0) {
			memcpy(strings, tmp, n * sizeof *strings);
		}
	}
	if (start != start_local) {
		nb_free(start);
	}
	return rc;
}
