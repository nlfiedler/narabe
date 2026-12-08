/*
 * Copyright 2026 Nathan Fiedler. All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 *
 * bench: time the in-memory sorting algorithms on a file of lines.
 *
 *   bench [-r REPEAT] [-a NAME[,NAME...]] FILE
 *
 * The file is read into memory once and each newline becomes a NUL, so
 * the timings cover sorting only, not I/O.  Each algorithm sorts a fresh
 * copy of the pointers in file order REPEAT times (default 3); the best
 * time is reported, along with qsort+strcmp as a reference.  Every result
 * is checked against the qsort output.
 */

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "narabe.h"

static double now(void) {
	struct timespec ts;
	timespec_get(&ts, TIME_UTC);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static int compare(const void *a, const void *b) {
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static int qsort_strcmp(unsigned char **strings, size_t n) {
	qsort(strings, n, sizeof *strings, compare);
	return 0;
}

static void *xmalloc(size_t n) {
	void *p = malloc(n ? n : 1);
	if (!p) {
		fprintf(stderr, "bench: out of memory\n");
		exit(2);
	}
	return p;
}

/* Read the whole file; lines become NUL-terminated strings. */
static unsigned char **load(const char *path, size_t *count, unsigned char **text) {
	FILE *f = fopen(path, "rb");
	if (!f) {
		perror(path);
		exit(2);
	}
	size_t cap = 1 << 20, len = 0;
	unsigned char *buf = xmalloc(cap);
	size_t got;
	while ((got = fread(buf + len, 1, cap - len, f)) > 0) {
		len += got;
		if (len == cap) {
			cap *= 2;
			buf = realloc(buf, cap);
			if (!buf) {
				fprintf(stderr, "bench: out of memory\n");
				exit(2);
			}
		}
	}
	if (ferror(f)) {
		perror(path);
		exit(2);
	}
	fclose(f);
	if (len == cap) {
		buf = realloc(buf, cap + 1);
		if (!buf) {
			fprintf(stderr, "bench: out of memory\n");
			exit(2);
		}
	}
	if (len > 0 && buf[len - 1] != '\n') {
		buf[len++] = '\n'; /* supply a missing final newline */
	}
	size_t n = 0;
	for (size_t i = 0; i < len; i++) {
		n += buf[i] == '\n';
	}
	unsigned char **lines = xmalloc(n * sizeof *lines);
	size_t k = 0, start = 0;
	for (size_t i = 0; i < len; i++) {
		if (buf[i] == '\n') {
			buf[i] = '\0';
			lines[k++] = buf + start;
			start = i + 1;
		}
	}
	*count = n;
	*text = buf;
	return lines;
}

static void usage(void) {
	fprintf(stderr, "usage: bench [-r REPEAT] [-a NAME[,NAME...]] FILE\n"
	                "algorithms:");
	for (const narabe_algorithm *a = narabe_algorithms; a->name; a++) {
		fprintf(stderr, " %s", a->name);
	}
	fprintf(stderr, "\n");
	exit(2);
}

/* Time one algorithm; returns the best of `repeat` runs in seconds. */
static double run(const char *name, narabe_sort_fn sort, unsigned char **lines,
                  size_t n, unsigned char *const *expect, int repeat) {
	unsigned char **work = xmalloc(n * sizeof *work);
	double best = -1;
	for (int r = 0; r < repeat; r++) {
		memcpy(work, lines, n * sizeof *work);
		double t0 = now();
		if (sort(work, n) != 0) {
			fprintf(stderr, "bench: %s failed\n", name);
			exit(1);
		}
		double t = now() - t0;
		if (best < 0 || t < best) {
			best = t;
		}
		for (size_t i = 0; i < n; i++) {
			if (strcmp((char *)work[i], (char *)expect[i]) != 0) {
				fprintf(stderr, "bench: %s: wrong output at line %zu\n",
				        name, i + 1);
				exit(1);
			}
		}
	}
	free(work);
	return best;
}

int main(int argc, char *argv[]) {
	int repeat = 3;
	char *names = NULL;
	int i = 1;
	for (; i < argc && argv[i][0] == '-'; i++) {
		if (strcmp(argv[i], "-r") == 0 && i + 1 < argc) {
			repeat = atoi(argv[++i]);
		} else if (strcmp(argv[i], "-a") == 0 && i + 1 < argc) {
			names = argv[++i];
		} else {
			usage();
		}
	}
	if (i != argc - 1 || repeat < 1) {
		usage();
	}
	size_t n;
	unsigned char *text;
	unsigned char **lines = load(argv[i], &n, &text);

	unsigned char **expect = xmalloc(n * sizeof *expect);
	memcpy(expect, lines, n * sizeof *expect);
	qsort_strcmp(expect, n);
	double tq = run("qsort", qsort_strcmp, lines, n, expect, repeat);
	printf("%-16s %10.3f s  (%zu lines)\n", "qsort", tq, n);

	if (names) {
		for (char *name = strtok(names, ","); name; name = strtok(NULL, ",")) {
			const narabe_algorithm *a = narabe_find(name);
			if (!a) {
				fprintf(stderr, "bench: unknown algorithm: %s\n", name);
				usage();
			}
			double t = run(a->name, a->sort, lines, n, expect, repeat);
			printf("%-16s %10.3f s  %5.2fx qsort\n", a->name, t, tq / t);
		}
	} else {
		for (const narabe_algorithm *a = narabe_algorithms; a->name; a++) {
			double t = run(a->name, a->sort, lines, n, expect, repeat);
			printf("%-16s %10.3f s  %5.2fx qsort\n", a->name, t, tq / t);
		}
	}
	free(expect);
	free(lines);
	free(text);
	return 0;
}
