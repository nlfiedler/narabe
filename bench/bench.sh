#!/bin/sh
#
# Generate data sets with gendata (once; they are kept in DATA_DIR) and run
# bench on each.
#
#   SIZE     bytes per data set (default 64M)
#   TYPES    data sets (default: all that gendata knows)
#   REPEAT   runs per algorithm; the best is reported (default 3)
#   ALGS     comma-separated algorithms (default: all)
#   DATA_DIR where data sets are kept (default: BUILD/data)
#
set -eu
BUILD=${1:-build}
SIZE=${SIZE:-64M}
TYPES=${TYPES:-"random genome words unique url records"}
REPEAT=${REPEAT:-3}
DATA_DIR=${DATA_DIR:-$BUILD/data}
mkdir -p "$DATA_DIR"
for type in $TYPES; do
	file="$DATA_DIR/$type-$SIZE.txt"
	if [ ! -f "$file" ]; then
		"$BUILD/gendata" "$type" "$SIZE" > "$file"
	fi
	echo "== $type ($SIZE)"
	if [ -n "${ALGS:-}" ]; then
		"$BUILD/bench" -r "$REPEAT" -a "$ALGS" "$file"
	else
		"$BUILD/bench" -r "$REPEAT" "$file"
	fi
done
