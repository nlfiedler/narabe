/*
 * Copyright 2026 Nathan Fiedler. All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 *
 * The table of algorithms that the tests and the benchmark run.  Adding an
 * algorithm here is all it takes for both to cover it.
 */

#include <string.h>

#include "mkqsort.h"
#include "narabe.h"

int narabe_mkqsort(unsigned char **strings, size_t n) {
	return mkqsort(strings, n, 0);
}

const narabe_algorithm narabe_algorithms[] = {
	{"mkqsort", narabe_mkqsort},
	{"mkqsort-cache8", narabe_mkqsort_cache8},
	{"burstsort", narabe_burstsort},
	{"burstsort-sb", narabe_burstsort_sb},
	{"cpburstsort", narabe_cpburstsort},
	{"funnelsort", narabe_funnelsort},
	{"funnelsort-prefix", narabe_funnelsort_prefix},
	{"aqs", narabe_aqs},
	{"msd-ce2", narabe_msd_ce2},
	{"msd-ce2s", narabe_msd_ce2s},
	{"msd-db", narabe_msd_db},
	{"msd-mce", narabe_msd_mce},
	{"msd-amce", narabe_msd_amce},
	{NULL, NULL},
};

const narabe_algorithm *narabe_find(const char *name) {
	for (const narabe_algorithm *a = narabe_algorithms; a->name; a++) {
		if (strcmp(a->name, name) == 0) {
			return a;
		}
	}
	return NULL;
}
