/*
 * Copyright 2026 Nathan Fiedler. All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 */

#ifndef NARABE_H
#define NARABE_H

#include <stddef.h>

/*
 * Every sorting algorithm in narabe has this shape: it sorts an array of
 * pointers to NUL-terminated strings into unsigned byte order (the order of
 * strcmp in the C locale).  Only the pointers move; the strings stay put.
 * Returns 0 on success, or -1 if it could not allocate working memory, in
 * which case the array holds the same pointers in some order.
 */
typedef int (*narabe_sort_fn)(unsigned char **strings, size_t n);

typedef struct {
	const char *name;
	narabe_sort_fn sort;
} narabe_algorithm;

/* All algorithms, ending with an entry whose name is NULL. */
extern const narabe_algorithm narabe_algorithms[];

/* The algorithm with this name, or NULL. */
const narabe_algorithm *narabe_find(const char *name);

int narabe_mkqsort(unsigned char **strings, size_t n);
int narabe_burstsort(unsigned char **strings, size_t n);
int narabe_burstsort_sb(unsigned char **strings, size_t n);
int narabe_cpburstsort(unsigned char **strings, size_t n);
int narabe_funnelsort(unsigned char **strings, size_t n);
int narabe_funnelsort_prefix(unsigned char **strings, size_t n);
int narabe_aqs(unsigned char **strings, size_t n);
int narabe_mkqsort_cache8(unsigned char **strings, size_t n);
int narabe_msd_ce2(unsigned char **strings, size_t n);
int narabe_msd_ce2s(unsigned char **strings, size_t n);
int narabe_msd_db(unsigned char **strings, size_t n);
int narabe_msd_mce(unsigned char **strings, size_t n);
int narabe_msd_amce(unsigned char **strings, size_t n);

#endif
