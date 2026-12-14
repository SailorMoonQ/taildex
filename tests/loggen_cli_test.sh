#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors
#
# The command line of taildex-loggen, driven as a user drives it.
#
#   loggen_cli_test.sh <path to taildex-loggen>
set -eu

loggen=$1

fail() {
    echo "FAIL: $1" >&2
    exit 1
}

# A flood is 505 lines a second, and --seconds says how many seconds.
lines=$("$loggen" --shape flood --seconds 2 | wc -l)
[ "$lines" -eq 1010 ] || fail "a 2 s flood is 1010 lines, got $lines"

# The shape is the starting point wherever it is written.
before=$("$loggen" --raw 10 --shape flood --seconds 1 | wc -l)
after=$("$loggen" --shape flood --seconds 1 --raw 10 | wc -l)
[ "$before" -eq 15 ] || fail "--raw before --shape still counts, got $before lines"
[ "$after" -eq 15 ] || fail "--raw after --shape counts, got $after lines"

# The same options give the same bytes.
first=$("$loggen" --shape flood --seconds 3 --seed 7 | cksum)
second=$("$loggen" --shape flood --seconds 3 --seed 7 | cksum)
[ "$first" = "$second" ] || fail "two runs with one seed differ"

# The format is the one asked for.
"$loggen" --format spdlog --seconds 1 --stamped 1 | grep -q '^\[2023-11-14 22:13:20\.000\] \[' ||
    fail "--format spdlog does not write spdlog's layout"

# What cannot be read is a usage error: exit 2, and nothing on stdout.
refused() {
    status=0
    out=$("$loggen" "$@" 2>/dev/null) || status=$?

    [ "$status" -eq 2 ] || fail "'$*' should exit 2, got $status"
    [ -z "$out" ] || fail "'$*' wrote to stdout"
}

refused --nonsense 1
refused --seconds
refused --seconds many
refused --seconds 3x
refused --format csv
refused --shape tidal

"$loggen" --help | grep -q '^usage: taildex-loggen' || fail "--help prints the usage"

echo "ok"
