#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors
#
# Runs the example without a screen over a log of known length and checks
# what it measured: every line is a row, the page made items for a screenful
# and not for the log, and the page loaded with nothing to complain of.
#
#   smoke_test.sh <taildex-example-logview> <taildex-loggen>
set -eu

example=$1
loggen=$2

dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT

"$loggen" --shape flood --seconds 600 > "$dir/flood.log"
lines=$(wc -l < "$dir/flood.log")

# The example quits by itself once the log is read; two minutes is for a
# machine that is very slow, and running out of them is a failure.
#
# Qt and the font library keep what they allocated until the process ends,
# which a leak checker reports; the example's own code is checked by the
# adapter's tests.
if ! ASAN_OPTIONS=detect_leaks=0 QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software \
    timeout 120 "$example" --quit-when-read "$dir/flood.log" > "$dir/measured.txt" 2> "$dir/said.txt"; then
    cat "$dir/said.txt" >&2
    echo "smoke_test: the example did not read the log and quit" >&2
    exit 1
fi

if grep -q 'Main.qml' "$dir/said.txt"; then
    cat "$dir/said.txt" >&2
    echo "smoke_test: the page complained" >&2
    exit 1
fi

last=$(tail -n 1 "$dir/measured.txt")
rows=$(printf '%s\n' "$last" | sed -n 's/^rows \([0-9]*\) .*/\1/p')
items=$(printf '%s\n' "$last" | sed -n 's/^rows [0-9]*  items \([0-9]*\) .*/\1/p')

if [ "$rows" != "$lines" ]; then
    echo "smoke_test: the log has $lines lines and the example shows $rows rows: $last" >&2
    exit 1
fi

if [ -z "$items" ] || [ "$items" -lt 10 ] || [ "$items" -gt 100 ]; then
    echo "smoke_test: the page made $items items for rows, not a screenful: $last" >&2
    exit 1
fi

echo "smoke_test: $rows rows, $items items"
