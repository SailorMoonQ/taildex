#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors
#
# Build tests/consumer against taildex the two ways the README offers:
# find_package() on a scratch install of a built taildex, and
# add_subdirectory() on this source tree.
#
#   scripts/check-consumer.sh <build directory>
#
# CMAKE names the cmake to use, when it is not the one on PATH. The build must
# be one without sanitizers: a sanitized static library needs a sanitized
# consumer.
set -eu

[ $# -eq 1 ] || { echo "usage: $0 <build directory>" >&2; exit 2; }

cmake=${CMAKE:-cmake}
build=$(cd "$1" && pwd)
source_dir=$(cd "$(dirname "$0")/.." && pwd)

scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT

# Installed, then found.
"$cmake" --install "$build" --prefix "$scratch/prefix" >/dev/null
"$cmake" -S "$source_dir/tests/consumer" -B "$scratch/found" \
    -DCMAKE_PREFIX_PATH="$scratch/prefix" >/dev/null
"$cmake" --build "$scratch/found" >/dev/null

version=$("$scratch/found/consumer")
echo "find_package: an installed taildex $version builds and links a consumer"

# Pulled in as a subdirectory. Only the library may come along: no tests, no
# tools, and so no Catch2 fetched into somebody else's build.
"$cmake" -S "$source_dir/tests/consumer" -B "$scratch/added" \
    -DTAILDEX_SOURCE_DIR="$source_dir" >/dev/null
"$cmake" --build "$scratch/added" >/dev/null

version=$("$scratch/added/consumer")
if [ -e "$scratch/added/_deps" ] || [ -n "$(find "$scratch/added" -name 'taildex-loggen' -o -name 'taildex_tests')" ]; then
    echo "FAIL: add_subdirectory built more than the library" >&2
    exit 1
fi
echo "add_subdirectory: taildex $version builds and links a consumer, and nothing else"
