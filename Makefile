#
# Copyright 2026 Nathan Fiedler. All rights reserved.
# Use of this source code is governed by a BSD-style
# license that can be found in the LICENSE file.
#

CC ?= cc
CFLAGS ?= -O2 -g
WARNINGS = -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes \
	-Wmissing-prototypes -Wpointer-arith -Wcast-qual -Wformat=2
ALL_CFLAGS = -std=c11 $(WARNINGS) $(CFLAGS)
SANITIZE = -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
	-fno-sanitize-recover=undefined

# Build output; override to keep several builds side by side.
BUILD ?= build

LIB_SRC = src/algorithms.c src/alloc.c src/aqs.c src/burstsort.c src/cpburstsort.c src/funnelsort.c src/mkqsort.c src/mkqsort_cache.c src/msdradix.c
LIB_OBJ = $(LIB_SRC:src/%.c=$(BUILD)/%.o)
HEADERS = src/funnel.inc src/alloc.h src/narabe.h src/mkqsort.h

.PHONY: all test sanitize bench clean

all: $(BUILD)/bench $(BUILD)/gendata

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.o: src/%.c $(HEADERS) | $(BUILD)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(BUILD)/unit_tests: tests/unit_tests.c tests/test.h $(LIB_OBJ) $(HEADERS) | $(BUILD)
	$(CC) $(ALL_CFLAGS) -Isrc $(LDFLAGS) -o $@ tests/unit_tests.c $(LIB_OBJ) -lm

$(BUILD)/bench: bench/bench.c $(LIB_OBJ) $(HEADERS) | $(BUILD)
	$(CC) $(ALL_CFLAGS) -Isrc $(LDFLAGS) -o $@ bench/bench.c $(LIB_OBJ) -lm

$(BUILD)/gendata: bench/gendata.c | $(BUILD)
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $<

test: $(BUILD)/unit_tests
	$(BUILD)/unit_tests

# Run the tests built with AddressSanitizer and UndefinedBehaviorSanitizer.
sanitize:
	$(MAKE) BUILD=$(BUILD)/sanitize CFLAGS="$(SANITIZE)" \
		LDFLAGS="-fsanitize=address,undefined" test

# Time every algorithm on generated data; see bench/bench.sh for settings.
bench: $(BUILD)/bench $(BUILD)/gendata
	sh bench/bench.sh $(BUILD)

clean:
	rm -rf $(BUILD)
