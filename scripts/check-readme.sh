#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors
#
# Hold the code the README shows to the files it is from.
#
#   scripts/check-readme.sh
#
# A block of code in README.md that follows a line
#
#   <!-- from path/to/file -->
#
# must be in that file, line for line. Those files are the examples, which
# scripts/check-consumer.sh builds and runs, so what the README shows is code
# that works. A README with no such block at all fails too.
set -eu

source_dir=$(cd "$(dirname "$0")/.." && pwd)
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT

# Each marked block goes to a file of its own, and its source to a list.
awk -v dir="$scratch" '
    /^<!-- from .* -->$/ { path = $3; next }
    /^```/ {
        if (inside) {
            close(out)
            inside = 0
        } else if (path != "") {
            count += 1
            out = dir "/block." count
            print path > (dir "/from." count)
            close(dir "/from." count)
            printf "" > out
            inside = 1
        }
        path = ""
        next
    }
    inside { print > out; next }
    NF { path = "" }
' "$source_dir/README.md"

count=0
failed=0
for from in "$scratch"/from.*; do
    [ -e "$from" ] || break

    count=$((count + 1))
    path=$(cat "$from")
    block=$scratch/block.${from##*.}
    if [ ! -f "$source_dir/$path" ]; then
        echo "FAIL: the README shows code from $path, which is not there" >&2
        failed=1
        continue
    fi

    if ! awk -v block_file="$block" '
        BEGIN { while ((getline line < block_file) > 0) block = block line "\n" }
        { text = text $0 "\n" }
        END { exit index(text, block) > 0 && block != "" ? 0 : 1 }
    ' "$source_dir/$path"; then
        echo "FAIL: the README's code from $path is not what the file holds:" >&2
        sed 's/^/    /' "$block" | head -n 12 >&2
        failed=1
    fi
done

if [ "$count" -eq 0 ]; then
    echo "FAIL: the README marks no code as coming from a file" >&2
    exit 1
fi
[ "$failed" -eq 0 ] || exit 1

echo "README: $count blocks of code are what their files hold"
