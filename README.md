# taildex

A headless engine for viewing large, growing log files, with an optional Qt
adapter on top.

You give it a set of log files that are still being written. It answers
"what are rows 4,000,000 to 4,000,040", "how many rows pass this filter" and
"how many records are there at each level", and it does so without keeping the
text of the log in memory. Drawing the rows is yours.

**Status: the engine and the Qt adapter are written; their interface is not
settled.** Streams can be followed, merged by time, read by row, and filtered
by level, by stream and by words, with counts by level and by stream. A view
can be looked at from another process or another machine: what passes between
the two is plain data, and both ends are here. A Qt list model stands on
that. All of it is tested and measured. The session, the exchange and the
adapter are not installed yet, so there is nothing to link against beyond
the `Source` types: settling their interface is the next piece of work. See
[docs/design.md](docs/design.md) for what is planned and in what order.

## Why

A log viewer that holds every line it has read pays for the whole log in
memory, and a process that prints in a tight loop makes that log arbitrarily
large. Run `taildex-bench-naive` to see the cost on your machine: an hour of
the built-in flood is 1.8 million short lines, and keeping each one as a
`std::string` holds about 56 bytes a line, two and a half times the text
itself.

taildex keeps an index instead: where each line starts, a byte of facts about
it, and the positions that pass the current filter. The text stays on disk and
is read a screen at a time. Measured on the same flood, knowing where the
lines are, which begin a record and how severe each is takes 2.2 bytes a
line, is built at 1.3 to 2.5 GiB a second, and finds a line in about 40
nanoseconds. That is the part that exists; filter positions will add to it. `taildex-bench-index` prints the numbers
for your machine, and [docs/design.md](docs/design.md#measured) has the table.

## Who it is for

People who need a log page inside their own product: a device or robot
console, an operations tool, an IDE panel. It is a library, not an
application. If you want a program to open a log file with, use one of the
many good viewers that already exist.

## Two layers

- **core**: C++17, standard library only, no threads of its own, no clock, no
  output. You call it; it never calls you back from somewhere else.
- **Qt adapter** (optional, `-DTAILDEX_BUILD_QT=ON`, QtCore 6.2 or newer): a
  `QAbstractListModel` over a view, a second model of just the rows that are
  on the screen, and the timer that drives views in the same process. It
  starts no thread. Rows are all one height, and a page draws the window of
  them that fits: a Qt Quick `ListView` given millions of rows places them
  wrongly.

`examples/logview` is a log page made with the adapter, to read and copy
from:

```sh
cmake -S . -B build/example -DCMAKE_BUILD_TYPE=Release -DTAILDEX_BUILD_EXAMPLES=ON
cmake --build build/example
build/example/examples/logview/taildex-example-logview some.log another.log
```

It needs Qt Quick 6.2 or newer.

## Building

Needs CMake 3.22 or newer and a C++17 compiler (GCC 11 and Clang 14 are what
CI uses), on Linux.

```sh
cmake --preset ci
cmake --build --preset ci
ctest --preset ci
```

`--preset dev` is a Debug build with AddressSanitizer and UBSan.

To use it from another CMake project, either install it and
`find_package(taildex)`, or add this directory with `add_subdirectory()`.
Both give you the `taildex::taildex` target. Tests, tools and benchmarks are
only built when taildex is the top-level project.

## Synthetic logs

No recorded log is checked in. `taildex-loggen` writes one from a seed, and
the same options give the same bytes on every machine:

```sh
build/ci/tools/loggen/taildex-loggen --shape flood --seconds 3600 > flood.log
build/ci/tools/loggen/taildex-loggen --format spdlog --seconds 10
```

`--help` lists the shapes and the four line formats (rcutils, Python
`logging`, ISO timestamp with level and name, spdlog).

## License

Apache-2.0. See [LICENSE](LICENSE).
