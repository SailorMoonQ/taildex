#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors
#
# Use taildex as another project does, the two ways the README offers, and
# hold what it installs to its word.
#
#   scripts/check-consumer.sh <build directory> [qt]
#
# The build directory is a built taildex without sanitizers (a sanitized
# static library needs a sanitized consumer). With `qt` it is one built with
# -DTAILDEX_BUILD_QT=ON, and the Qt adapter and the example page are checked
# as well; that needs Qt Quick. CMAKE names the cmake to use, when it is not
# the one on PATH. The example matcher is made of RE2, so RE2 has to be
# there for pkg-config to find (Debian and Ubuntu: libre2-dev).
#
# What is checked:
#
#   installed, then found     the examples build as the projects they are,
#                             from their own CMakeLists.txt, against a scratch
#                             install; every installed header compiles alone;
#                             the programs run and say what they should; the
#                             library and its package say the same version.
#   added as a subdirectory   the same sources build against the source tree,
#                             and nothing but the library came along.
set -eu

[ $# -ge 1 ] && [ $# -le 2 ] || { echo "usage: $0 <build directory> [qt]" >&2; exit 2; }

cmake=${CMAKE:-cmake}
build=$(cd "$1" && pwd)
with_qt=OFF
[ "${2:-}" = "qt" ] && with_qt=ON
source_dir=$(cd "$(dirname "$0")/.." && pwd)

scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT

# Runs a command quietly; what it said is shown only when it fails.
quietly() {
    if ! "$@" > "$scratch/said.txt" 2>&1; then
        cat "$scratch/said.txt" >&2
        echo "FAIL: $*" >&2
        exit 1
    fi
}

# A log of three streams' worth of lines in the format the examples read.
cat > "$scratch/a.log" <<'LOG'
[INFO] [1700000000.000000000] [planner]: starting
[WARN] [1700000002.000000000] [planner]: the camera is slow
[ERROR] [1700000004.000000000] [planner]: the camera timed out
  while waiting for a frame
[INFO] [1700000006.000000000] [planner]: recovered
LOG
cat > "$scratch/b.log" <<'LOG'
[INFO] [1700000001.000000000] [driver]: camera opened
[ERROR] [1700000003.000000000] [driver]: frame dropped
[INFO] [1700000005.000000000] [driver]: camera reopened
LOG

cat > "$scratch/letters.log" <<'LOG'
printed before the logger was set up
2023-11-14T22:13:20.5Z I starting
2023-11-14T22:13:21Z W the camera is slow
2023-11-14T22:13:22+01:00 E the camera timed out
  while waiting for a frame
2023-11-14T22:13:23Z X no such level, so this carries on the record above
LOG

{
    printf '[INFO] [1700000000.000000000] [planner]: '
    head -c 32000 /dev/zero | tr '\0' 'a'
    printf '\n'
} > "$scratch/long.log"

# What the examples must say of those files.
check_programs() {
    programs=$1

    said=$("$programs/tail" "$scratch/a.log" "$scratch/b.log" -- camera)
    wanted="[INFO] [1700000001.000000000] [driver]: camera opened
[WARN] [1700000002.000000000] [planner]: the camera is slow
[ERROR] [1700000004.000000000] [planner]: the camera timed out
  while waiting for a frame
[INFO] [1700000005.000000000] [driver]: camera reopened
5 of 8 rows; 2 records at error, 1 at warning"
    if [ "$said" != "$wanted" ]; then
        printf 'FAIL: tail said:\n%s\nand not:\n%s\n' "$said" "$wanted" >&2
        exit 1
    fi

    said=$("$programs/own_format" "$scratch/letters.log")
    wanted="1 at error, 1 at warning, 1 at info, 0 at debug, 1 of no level"
    if [ "$said" != "$wanted" ]; then
        printf 'FAIL: own_format said:\n%s\nand not:\n%s\n' "$said" "$wanted" >&2
        exit 1
    fi

    said=$("$programs/regex_filter" "$scratch/a.log" 'timed out|frame$')
    wanted="[ERROR] [1700000004.000000000] [planner]: the camera timed out
  while waiting for a frame"
    if [ "$said" != "$wanted" ]; then
        printf 'FAIL: regex_filter said:\n%s\nand not:\n%s\n' "$said" "$wanted" >&2
        exit 1
    fi

    # Patterns with text every match holds, which the view looks for before
    # the pattern is asked: as written, and in another case than the log's.
    for pattern in 'camera is s.ow' '(?i)THE CAMERA IS SLOW$'; do
        said=$("$programs/regex_filter" "$scratch/a.log" "$pattern")
        wanted="[WARN] [1700000002.000000000] [planner]: the camera is slow"
        if [ "$said" != "$wanted" ]; then
            printf 'FAIL: regex_filter said of %s:\n%s\nand not:\n%s\n' "$pattern" "$said" "$wanted" >&2
            exit 1
        fi
    done

    # What the example takes from RE2 as text every match holds is held
    # against the RE2 it was built with.
    quietly "$programs/required_text_check"

    # A line as long as a line may be with a pattern that takes all of it, and
    # a pattern that keeps an engine that tries every way busy without end:
    # what the standard library's regular expressions fall over on.
    for pattern in '.*no such thing' '(a*)*b$'; do
        said=$(timeout 20 "$programs/regex_filter" "$scratch/long.log" "$pattern") || {
            echo "FAIL: regex_filter did not come back from '$pattern' on a long line" >&2
            exit 1
        }
        if [ -n "$said" ]; then
            echo "FAIL: regex_filter found '$pattern' in a long line that does not hold it" >&2
            exit 1
        fi
    done

    status=0
    "$programs/regex_filter" "$scratch/a.log" 'an (unclosed group' > /dev/null 2> "$scratch/said.txt" || status=$?
    if [ "$status" -ne 1 ] || ! grep -q '^not a pattern: ' "$scratch/said.txt"; then
        echo "FAIL: regex_filter did not say that a pattern is none (status $status)" >&2
        exit 1
    fi

    said=$("$programs/two_ends" "$scratch/a.log")
    wanted="[WARN] [1700000002.000000000] [planner]: the camera is slow
[ERROR] [1700000004.000000000] [planner]: the camera timed out
  while waiting for a frame"
    if [ "$said" != "$wanted" ]; then
        printf 'FAIL: two_ends said:\n%s\nand not:\n%s\n' "$said" "$wanted" >&2
        exit 1
    fi
}

# The page has no way to say what it drew. It is run without a screen for a
# few seconds: one that could not load its QML quits at once, and one that
# loaded is still there when the time is up.
check_page() {
    page=$1

    status=0
    QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software \
        timeout 5 "$page" "$scratch/a.log" "$scratch/b.log" > "$scratch/page.txt" 2>&1 || status=$?
    if [ "$status" -ne 124 ] || grep -q 'Main.qml' "$scratch/page.txt"; then
        cat "$scratch/page.txt" >&2
        echo "FAIL: the example page did not load and stay up (status $status)" >&2
        exit 1
    fi
}

# ---------------------------------------------------- installed, then found

quietly "$cmake" --install "$build" --prefix "$scratch/prefix"

quietly "$cmake" -S "$source_dir/examples/core" -B "$scratch/core" -DCMAKE_PREFIX_PATH="$scratch/prefix"
quietly "$cmake" --build "$scratch/core"
quietly "$cmake" -S "$source_dir/examples/matcher" -B "$scratch/matcher" -DCMAKE_PREFIX_PATH="$scratch/prefix"
quietly "$cmake" --build "$scratch/matcher"
cp "$scratch/matcher/regex_filter" "$scratch/matcher/required_text_check" "$scratch/core/"
check_programs "$scratch/core"

quietly "$cmake" -S "$source_dir/tests/consumer" -B "$scratch/found" \
    -DCMAKE_PREFIX_PATH="$scratch/prefix" \
    -DTAILDEX_HEADER_DIRS="$scratch/prefix/include" \
    -DTAILDEX_EXAMPLES_DIR="$source_dir/examples" \
    -DCONSUMER_QT=$with_qt
headers=$(sed -n 's/^-- taildex headers compiled alone: //p' "$scratch/said.txt")
quietly "$cmake" --build "$scratch/found"
check_programs "$scratch/found"

# The library and its package say the same version.
linked=$("$scratch/found/version")
packaged=$(sed -n 's/^set(PACKAGE_VERSION "\(.*\)")$/\1/p' "$scratch"/prefix/lib*/cmake/taildex/taildexConfigVersion.cmake)
if [ -z "$linked" ] || [ "$linked" != "$packaged" ]; then
    echo "FAIL: the library says it is version '$linked' and its package '$packaged'" >&2
    exit 1
fi

if [ "$with_qt" = ON ]; then
    quietly "$cmake" -S "$source_dir/examples/page" -B "$scratch/page" -DCMAKE_PREFIX_PATH="$scratch/prefix"
    quietly "$cmake" --build "$scratch/page"
    check_page "$scratch/page/log_page"
fi

echo "find_package: an installed taildex $linked builds and runs the examples; $headers headers compile alone (Qt adapter: $with_qt)"

# ------------------------------------------------- added as a subdirectory
#
# Only the library may come along: no tests, no tools, and so no Catch2
# fetched into somebody else's build.

quietly "$cmake" -S "$source_dir/tests/consumer" -B "$scratch/added" \
    -DTAILDEX_SOURCE_DIR="$source_dir" \
    -DTAILDEX_HEADER_DIRS="$source_dir/include;$source_dir/qt/include" \
    -DTAILDEX_EXAMPLES_DIR="$source_dir/examples" \
    -DCONSUMER_QT=$with_qt
quietly "$cmake" --build "$scratch/added"
check_programs "$scratch/added"
[ "$with_qt" = ON ] && check_page "$scratch/added/log_page"

if [ -e "$scratch/added/_deps" ] || [ -n "$(find "$scratch/added" -name 'taildex-loggen' -o -name 'taildex_tests')" ]; then
    echo "FAIL: add_subdirectory built more than the library" >&2
    exit 1
fi
echo "add_subdirectory: taildex builds and runs the examples, and nothing else came along (Qt adapter: $with_qt)"
