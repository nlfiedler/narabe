/*
 * Copyright 2026 Nathan Fiedler. All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 */

#include <stdlib.h>

#include "alloc.h"

long narabe_alloc_live;
long narabe_alloc_fail_at;

static int should_fail(void) {
	return narabe_alloc_fail_at > 0 && --narabe_alloc_fail_at == 0;
}

void *nb_malloc(size_t size) {
	if (should_fail()) {
		return NULL;
	}
	void *p = malloc(size);
	if (p) {
		narabe_alloc_live++;
	}
	return p;
}

void *nb_realloc(void *p, size_t size) {
	if (should_fail()) {
		return NULL;
	}
	void *q = realloc(p, size);
	if (q && !p) {
		narabe_alloc_live++;
	}
	return q;
}

void nb_free(void *p) {
	if (p) {
		narabe_alloc_live--;
		free(p);
	}
}
