/*
 * Copyright 2026 Nathan Fiedler. All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 *
 * Allocation wrappers used by the sorting algorithms, so the unit tests
 * can count live allocations (to find leaks) and make an allocation fail
 * (to exercise the error paths).  These hooks are global and not thread
 * safe; they exist for the tests only.
 */

#ifndef NARABE_ALLOC_H
#define NARABE_ALLOC_H

#include <stddef.h>

void *nb_malloc(size_t size);
void *nb_realloc(void *p, size_t size);
void nb_free(void *p);

/* Number of blocks allocated and not yet freed. */
extern long narabe_alloc_live;
/* When positive, counts down on each allocation; the one that brings it
 * to zero fails.  Zero disables failure. */
extern long narabe_alloc_fail_at;

#endif
