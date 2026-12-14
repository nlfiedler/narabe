/*
 * Copyright 2026 Nathan Fiedler. All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 *
 * Runs every algorithm in narabe_algorithms over a set of inputs and
 * compares the result with qsort + strcmp.  Each input is a list of
 * strings; the cases aim at the edges string sorts get wrong: empty input,
 * empty strings, duplicates, keys that are prefixes of other keys, bytes
 * above 0x7F (which must sort after ASCII), and long shared prefixes.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alloc.h"
#include "narabe.h"
#include "test.h"

/* A set of strings stored back to back in one buffer. */
typedef struct {
	unsigned char *text;
	size_t len, cap;
	size_t *offsets;
	size_t n, ncap;
} input;

static void input_add(input *in, const unsigned char *s, size_t len) {
	if (in->len + len + 1 > in->cap) {
		in->cap = (in->len + len + 1) * 2;
		in->text = realloc(in->text, in->cap);
	}
	if (in->n == in->ncap) {
		in->ncap = in->ncap ? in->ncap * 2 : 64;
		in->offsets = realloc(in->offsets, in->ncap * sizeof *in->offsets);
	}
	if (!in->text || !in->offsets) {
		fprintf(stderr, "out of memory\n");
		exit(2);
	}
	memcpy(in->text + in->len, s, len);
	in->text[in->len + len] = '\0';
	in->offsets[in->n++] = in->len;
	in->len += len + 1;
}

static void input_add_str(input *in, const char *s) {
	input_add(in, (const unsigned char *)s, strlen(s));
}

static void input_free(input *in) {
	free(in->text);
	free(in->offsets);
	memset(in, 0, sizeof *in);
}

static int compare(const void *a, const void *b) {
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Pointers to the strings of `in`, in input order. */
static unsigned char **pointers(const input *in) {
	unsigned char **p = malloc((in->n ? in->n : 1) * sizeof *p);
	if (!p) {
		fprintf(stderr, "out of memory\n");
		exit(2);
	}
	for (size_t i = 0; i < in->n; i++) {
		p[i] = in->text + in->offsets[i];
	}
	return p;
}

/*
 * Whether `got` holds each pointer of `in` exactly once.  Pointers in input
 * order are in increasing address order, so a binary search finds each
 * one's input index, and `seen` catches a second visit.
 */
static int is_permutation(const input *in, unsigned char **got) {
	unsigned char **orig = pointers(in);
	unsigned char *seen = calloc(in->n ? in->n : 1, 1);
	int ok = 1;
	for (size_t i = 0; i < in->n && ok; i++) {
		size_t lo = 0, hi = in->n;
		while (lo < hi) {
			size_t mid = lo + (hi - lo) / 2;
			if (orig[mid] < got[i]) {
				lo = mid + 1;
			} else {
				hi = mid;
			}
		}
		if (lo == in->n || orig[lo] != got[i] || seen[lo]) {
			ok = 0;
		} else {
			seen[lo] = 1;
		}
	}
	free(seen);
	free(orig);
	return ok;
}

/* Every block an algorithm allocates must be freed before it returns. */
static void check_no_leak(const char *what, const char *name) {
	if (narabe_alloc_live != 0) {
		fprintf(stderr, "%s: %s: %s: %ld blocks not freed\n", test_current,
		        what, name, narabe_alloc_live);
		test_failures++;
		narabe_alloc_live = 0;
	}
}

/*
 * Sort `in` with every algorithm and check the result against qsort.  The
 * strings must come out equal in order; pointers to equal strings may be
 * permuted, but every pointer must appear exactly once.
 */
static void check_all(const input *in, const char *what) {
	unsigned char **expect = pointers(in);
	qsort(expect, in->n, sizeof *expect, compare);
	for (const narabe_algorithm *a = narabe_algorithms; a->name; a++) {
		unsigned char **got = pointers(in);
		int rc = a->sort(got, in->n);
		check_no_leak(what, a->name);
		if (rc != 0) {
			fprintf(stderr, "%s: %s: %s failed\n", test_current, what, a->name);
			test_failures++;
			free(got);
			continue;
		}
		size_t bad = in->n;
		for (size_t i = 0; i < in->n; i++) {
			if (strcmp((char *)got[i], (char *)expect[i]) != 0) {
				bad = i;
				break;
			}
		}
		if (bad != in->n) {
			fprintf(stderr, "%s: %s: %s: wrong string at index %zu of %zu\n",
			        test_current, what, a->name, bad, in->n);
			test_failures++;
		} else if (!is_permutation(in, got)) {
			fprintf(stderr, "%s: %s: %s: output pointers are not a "
			        "permutation of the input\n", test_current, what, a->name);
			test_failures++;
		}
		free(got);
	}
	free(expect);
}

static uint64_t rng_state = 1;

static uint64_t rng(void) {
	uint64_t z = (rng_state += 0x9E3779B97F4A7C15ull);
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
	return z ^ (z >> 31);
}

/* n random strings of length 0..maxlen over bytes lo..hi (lo >= 1). */
static void random_input(input *in, size_t n, size_t maxlen, int lo, int hi) {
	unsigned char buf[4096];
	for (size_t i = 0; i < n; i++) {
		size_t len = (size_t)(rng() % (maxlen + 1));
		for (size_t j = 0; j < len; j++) {
			buf[j] = (unsigned char)(lo + (int)(rng() % (uint64_t)(hi - lo + 1)));
		}
		input_add(in, buf, len);
	}
}

TEST(empty) {
	input in = {0};
	check_all(&in, "no strings");
	input_add_str(&in, "");
	check_all(&in, "one empty string");
	input_free(&in);
}

TEST(small) {
	input in = {0};
	const char *words[] = {"pear", "apple", "fig", "banana", "apple", "",
	                       "app", "applesauce", "a", "fig", "Zebra", "zebra"};
	for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
		input_add_str(&in, words[i]);
	}
	check_all(&in, "words");
	input_free(&in);
}

TEST(all_equal) {
	input in = {0};
	for (int i = 0; i < 10000; i++) {
		input_add_str(&in, "same");
	}
	check_all(&in, "10000 equal strings");
	input_free(&in);
}

TEST(prefixes) {
	/* Every prefix of a long string, in descending then shuffled order. */
	input in = {0};
	unsigned char buf[2000];
	memset(buf, 'x', sizeof buf);
	for (size_t len = sizeof buf; len-- > 0;) {
		input_add(&in, buf, len);
	}
	check_all(&in, "descending prefixes");
	input_free(&in);
}

TEST(high_bytes) {
	/* Bytes 0x80-0xFF sort after ASCII; a signed char compare gets it wrong. */
	input in = {0};
	random_input(&in, 20000, 8, 1, 255);
	input_add_str(&in, "\x7f");
	input_add_str(&in, "\x80");
	input_add_str(&in, "\xff");
	check_all(&in, "all byte values");
	input_free(&in);
}

TEST(deep_bursts) {
	/* More strings than a bucket holds, all sharing a 1000-byte prefix:
	 * each burst moves every string into one child bucket, which bursts
	 * again, a thousand levels deep. */
	input in = {0};
	unsigned char buf[1010];
	memset(buf, 'q', 1000);
	for (int i = 0; i < 20000; i++) {
		size_t len = 1000 + (size_t)(rng() % 6);
		for (size_t j = 1000; j < len; j++) {
			buf[j] = (unsigned char)('a' + rng() % 3);
		}
		input_add(&in, buf, len);
	}
	check_all(&in, "20000 strings, shared prefix");
	input_free(&in);
}

TEST(alloc_failure) {
	/* Make each allocation fail in turn, from the first until a sort
	 * succeeds.  A failed sort must return -1, leave every pointer in the
	 * array exactly once, and free everything. */
	input in = {0};
	random_input(&in, 70000, 12, 'a', 'c');
	for (const narabe_algorithm *a = narabe_algorithms; a->name; a++) {
		for (long k = 1;; k++) {
			unsigned char **got = pointers(&in);
			narabe_alloc_fail_at = k;
			int rc = a->sort(got, in.n);
			int injected = narabe_alloc_fail_at == 0;
			narabe_alloc_fail_at = 0;
			char what[64];
			snprintf(what, sizeof what, "failing allocation %ld", k);
			check_no_leak(what, a->name);
			if (rc != 0 && !injected) {
				fprintf(stderr, "%s: %s: %s failed without an injected "
				        "failure\n", test_current, what, a->name);
				test_failures++;
			}
			if (!is_permutation(&in, got)) {
				fprintf(stderr, "%s: %s: %s: pointers lost\n", test_current,
				        what, a->name);
				test_failures++;
			}
			free(got);
			if (rc == 0 || test_failures > 0) {
				break;
			}
		}
	}
	input_free(&in);
}

TEST(radix_blocks) {
	/* Over 2^16 strings, so msd-db distributes into blocks and msd-ce2s
	 * uses two-byte keys: sizes around a multiple of the block size, a
	 * shared prefix that keeps every string in one bucket for 20 levels,
	 * then a small alphabet that leaves most buckets empty. */
	static const size_t sizes[] = {65536, 66559, 66560, 66561, 100003};
	for (size_t c = 0; c < sizeof sizes / sizeof sizes[0]; c++) {
		input in = {0};
		unsigned char buf[40];
		memset(buf, 'r', 20);
		for (size_t i = 0; i < sizes[c]; i++) {
			size_t len = 20 + (size_t)(rng() % 13);
			for (size_t j = 20; j < len; j++) {
				buf[j] = (unsigned char)(j % 2 ? 'a' + rng() % 3 : 0xfe);
			}
			input_add(&in, buf, len);
		}
		char what[64];
		snprintf(what, sizeof what, "n=%zu, shared prefix", sizes[c]);
		check_all(&in, what);
		input_free(&in);
	}
	input in = {0};
	for (int i = 0; i < 70000; i++) {
		input_add_str(&in, "same");
	}
	check_all(&in, "70000 equal strings");
	input_free(&in);
}

TEST(radix_groups) {
	/* Over MCE_MIN strings, so msd-mce packs several bytes into one key:
	 * correlated bytes (each follows from the one before, as in EMCE's
	 * examples), a common prefix longer than a batch of statistics, and
	 * short strings over every byte, many of which end inside a group. */
	input in = {0};
	unsigned char buf[64];
	for (int i = 0; i < 60000; i++) {
		size_t len = (size_t)(rng() % 41);
		unsigned c = 'a' + (unsigned)(rng() % 4);
		for (size_t j = 0; j < len; j++) {
			buf[j] = (unsigned char)c;
			c = 'a' + (c - 'a' + 5 * (unsigned)(rng() % 3)) % 26;
		}
		input_add(&in, buf, len);
	}
	check_all(&in, "correlated bytes");
	input_free(&in);
	memset(buf, 'x', 40);
	for (int i = 0; i < 60000; i++) {
		size_t len = 40 + (size_t)(rng() % 7);
		for (size_t j = 40; j < len; j++) {
			buf[j] = (unsigned char)(1 + rng() % 255);
		}
		input_add(&in, buf, len);
	}
	check_all(&in, "40-byte common prefix, then any byte");
	input_free(&in);
	for (int i = 0; i < 60000; i++) {
		size_t len = (size_t)(rng() % 4);
		for (size_t j = 0; j < len; j++) {
			buf[j] = (unsigned char)(1 + rng() % 255);
		}
		input_add(&in, buf, len);
	}
	check_all(&in, "short strings over every byte");
	input_free(&in);
}

TEST(long_common_prefix) {
	/* Strings differ only after a 1000-byte shared prefix. */
	input in = {0};
	unsigned char buf[1010];
	memset(buf, 'p', 1000);
	for (int i = 0; i < 5000; i++) {
		size_t len = 1000 + (size_t)(rng() % 9);
		for (size_t j = 1000; j < len; j++) {
			buf[j] = (unsigned char)('a' + rng() % 4);
		}
		input_add(&in, buf, len);
	}
	check_all(&in, "shared prefix");
	input_free(&in);
}

TEST(random) {
	/* Various sizes, alphabets, and lengths, including small alphabets
	 * that make many duplicates and deep tries. */
	static const struct {
		size_t n, maxlen;
		int lo, hi;
	} cases[] = {
		{1, 10, 'a', 'z'},       {2, 10, 'a', 'z'},
		{17, 10, 'a', 'z'},      {1000, 20, 'a', 'z'},
		{100000, 12, 'a', 'z'},  {100000, 30, 'a', 'b'},
		{100000, 4, 'a', 'd'},   {50000, 200, 'A', 'z'},
		{200000, 16, 1, 255},
	};
	for (size_t c = 0; c < sizeof cases / sizeof cases[0]; c++) {
		input in = {0};
		random_input(&in, cases[c].n, cases[c].maxlen, cases[c].lo, cases[c].hi);
		char what[80];
		snprintf(what, sizeof what, "n=%zu maxlen=%zu bytes %d-%d", cases[c].n,
		         cases[c].maxlen, cases[c].lo, cases[c].hi);
		check_all(&in, what);
		input_free(&in);
	}
}

TEST(sorted_and_reversed) {
	input in = {0};
	random_input(&in, 50000, 10, 'a', 'z');
	unsigned char **p = pointers(&in);
	qsort(p, in.n, sizeof *p, compare);
	input sorted = {0}, reversed = {0};
	for (size_t i = 0; i < in.n; i++) {
		input_add_str(&sorted, (char *)p[i]);
		input_add_str(&reversed, (char *)p[in.n - 1 - i]);
	}
	check_all(&sorted, "already sorted");
	check_all(&reversed, "reverse sorted");
	free(p);
	input_free(&in);
	input_free(&sorted);
	input_free(&reversed);
}

int main(int argc, char *argv[]) {
	TEST_INIT(argc, argv);
	RUN(empty);
	RUN(small);
	RUN(all_equal);
	RUN(prefixes);
	RUN(high_bytes);
	RUN(radix_blocks);
	RUN(radix_groups);
	RUN(long_common_prefix);
	RUN(random);
	RUN(sorted_and_reversed);
	RUN(deep_bursts);
	RUN(alloc_failure);
	return TEST_SUMMARY();
}
