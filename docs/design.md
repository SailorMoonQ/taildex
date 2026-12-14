# Design

This is the plan taildex is being built to. It says what the library will do
and in what order; where a point is still open it says so instead of guessing.

## What it is

Two layers in one repository.

- **core** is headless. It is handed log files that are still growing and
  answers questions about them by row number: what a range of rows holds, how
  many rows pass a filter, how many records there are at each level and from
  each stream. What it keeps in memory grows with the number of lines by a
  small constant and not with the size of their text.
- **Qt adapter** is a thin, optional module that turns a core view into a Qt
  list model. Colours, columns and every other pixel stay the caller's.

## Constraints

| | |
| --- | --- |
| Language | C++17 |
| Dependencies | core: the standard library only. A regular expression engine, if one is ever used, is optional. |
| Qt | None in core, which builds on a machine with no Qt. The adapter needs Qt 6.2 or newer and only QtCore. |
| Platforms | Linux, amd64 and arm64 |
| Threads and time | core starts no thread, reads no clock and never sleeps. The adapter starts no thread either; its tick is a timer on the caller's thread. |
| I/O | Through one seam, so tests and fuzzers run on memory. |
| Output | None. Errors are returned. |

## Rows and records

A **row** is one physical line of a log. A view's size is its number of rows,
so every scroll position is arithmetic and a list control can place any row
without measuring the ones before it.

A **record** is a line that carries a timestamp together with the lines after
it that do not: a stack trace, a message that runs over several lines.
Filtering, counting and selecting work on records. When any line of a record
matches a text filter, all of its rows stay. Counts by level and by stream
count records, over everything that was read and not only over what the
filter left, so a level that is switched off still says how much it would put
back.

A continuation row takes the level, time and name of its record and is marked
as not being its first line. Whether those cells are drawn again is the
caller's choice.

## Modules

```
     Qt Quick ListView (the caller's)
                 |
           Qt adapter              optional: list model and tick
                 |
  ---------------+---------------  no Qt below this line
                 |
             Session               the interface of core
            /    |    \
    LineIndex  Format  View
        |
      Source                       where bytes come from
```

**Source** answers two questions about one stream: what it is now (there or
not, how long, and which incarnation, a number that changes when the file
under the name is another file) and what bytes a range holds. It is never
asked to wait. A file on disk and a block of memory are the two that ship; a
caller can supply its own. The file source asks the path, not a descriptor it
kept, which file it is, so a log rotated away by renaming is seen as replaced;
and it refuses anything that is not a regular file without blocking on it.

**LineIndex** maps a line number to a span of bytes over one source. It is
driven: each call reads what is new, up to a budget, and returns. The text is
not kept. It stores, for every line, the distance to the next line and a byte
of flags, packed in blocks with the narrowest width that fits; see
[Measured](#measured). Later phases add to the flag byte (level, first line of
a record) and keep a timestamp for the first line of each record.

When the stream is not the one that was indexed, the index starts over and
says so once: the incarnation changed, the stream is shorter than what was
read, it is gone, or the last 16 bytes that were read are no longer what is
there. The last of these catches a log cut to nothing and written again past
its old length between two looks. It does not catch one whose bytes at that
place are the same again; that is caught as soon as they differ.

**Format** reads one line and says whether it starts a record and where its
timestamp, level, name and message are. A line it does not recognise is all
message. The formats planned for the first release are rcutils, Python
`logging`, an ISO timestamp followed by level and name, and spdlog's default
pattern; a caller can add its own.

**View** is the rows of several streams merged into one sequence, with a
filter. It holds positions, not lines.

**Session** is what a caller uses: add a stream, call `Poll` on every tick,
ask for rows by number. Index encoding, truncation, merging and incremental
filtering sit behind it.

**Qt adapter** translates what one `Poll` changed into as few model signals as
possible: rows appended at the end, rows dropped at the start, rows that grew
in the middle. Only a change of filter is a reset, because a reset throws
away the scroll position and the selection. It fetches text only for the rows
a view asks for.

## What a line is

In bytes; the index knows nothing about characters.

- A line ends at `\n`. The `\n` is not part of it, and neither is a `\r`
  right before it.
- Bytes after the last `\n` are not a line yet, and are not handed out until
  their `\n` is written.
- No line is longer than a limit (32 KiB unless told otherwise). A longer run
  with no `\n` is cut into pieces of exactly the limit, each marked as cut,
  with the remainder as the last piece. A cut can fall inside a multi-byte
  character; the code that turns a span into text repairs that by reading a
  few bytes either side.
- The lines of the first N bytes of a stream are the same however those bytes
  arrived: all at once or a byte at a time, with any budget.

## Promises

1. One `Poll` reports one summary of what changed, however many lines came in.
2. Fetching a screen of rows costs the same on a small file and a huge one.
3. The text of the log is never held. The index, the per-line facts and the
   filtered positions are.
4. Filtering by level or stream reads no text. Filtering by text does, and is
   spread over several `Poll` calls within a budget; the view stays usable
   meanwhile and the summary reports progress.
5. A record takes a bounded number of continuation lines. A stream that never
   writes a timestamp is not one record with a very long message.
6. Nothing is guessed. A timestamp that cannot be read gives no time, a line
   that cannot be parsed is not split into fields, and a line that names no
   level has none.
7. Terminal escape sequences are removed once, where bytes become text.
8. A truncated or replaced file is a reset, not an error.
9. A last line with no newline yet is not handed out until it has one, up to
   a limit beyond which it is cut and marked.

## Open points

- **Order across streams.** Content already on disk should be merged by
  timestamp so that the result does not depend on how indexing was sliced into
  `Poll` calls. At the live edge, rows already handed out must not be
  reordered by a late timestamp. How the two meet is not settled.
- **Late continuation lines.** A record's continuation may arrive after rows
  of another stream were placed behind the record. Inserting it under its
  record moves row numbers; appending it at the end splits the record.
- **A bound on the index.** An index that runs for as long as the stream is
  written grows without end: a day of the built-in flood is 90 MiB for one
  stream. Three ways to bound it are on the table: forget the oldest lines,
  index only while somebody is looking, or keep only every 64th line start and
  find the rest by reading forward (measured below: about half the memory, and
  a read on every lookup). To be settled with the view, in phase 3.

## Settled

- **Views can be remote.** The first consumer indexes on the device that
  writes the logs and looks at them from another machine, over a wire it owns.
  So the Qt adapter talks to a view through an asynchronous seam and takes
  rows that arrive later; a view inside the same process answers at once
  through the same seam. Sources stay local and synchronous.

## Order of work

| Phase | What | Done when |
| --- | --- | --- |
| 0 (done) | Repository, CI, synthetic logs, a baseline benchmark | CI is green on amd64 and arm64 |
| 1 (done) | Source and LineIndex | Property tests and fuzzing pass; bytes per line and indexing speed are measured and published |
| 2 | Format, the built-in formats, levels and timestamps, record folding, text cleaning | The format tables pass; fuzzing passes |
| 3 | View over one stream, follow, the change summary; then merging streams | Memory under the flood grows only with the line count; a minimal list model accepts the change summary |
| 4 | Filters, counts, incremental rebuild | A text filter finishes in budgeted slices while rows stay readable |
| 5 | Qt adapter and an example program | The model passes Qt's model tester; the example stays flat in memory under the flood |
| 6 | Documentation, interface review, 0.1.0 | Someone can wire up a log page from the README alone |

## Not planned for the first release

Reusable visual components, a command line product, wire formats, directory
layouts and run detection, retention and rotation, collapsing repeated lines,
regular expression filters, compressed files as sources, a persistent index.

## Measured

On one amd64 desktop, a Release build with GCC 11, the file in the page cache.
The input is the built-in flood: 505 lines a second, 21 bytes a line on
average. Run `taildex-bench-index` and `taildex-bench-naive` for your own.

| Remembering where the lines are | Resident bytes a line | A day of the flood (43.6 million lines) |
| --- | --- | --- |
| every line as a `std::string` | 56 | 2.3 GiB |
| an 8-byte offset and a flag byte, in two vectors | 10.1 | 420 MiB |
| the index (a stride and a flag byte, in packed blocks) | 2.2 | 90 MiB |

- Indexing reads about 2.5 GiB a second, 120 million lines a second.
- Finding one line takes about 40 ns: its block's first offset plus up to 255
  strides.
- Reading the text of a screen of 40 lines takes about 8 microseconds.
- Keeping only every 64th line start instead, and reading forward from it,
  finds a line in about 0.8 microseconds. It would halve the memory once the
  flag byte is counted, at the price of a read, and so a possible failure, on
  every lookup. Not taken for now; it is one way to bound the index.

## Testing

Everything is tested over a memory source. The index is held to one property:
whatever is done to a stream (grown, cut, replaced, removed) and however its
bytes are fed in, the index of what has been read is the one worked out from
that text all at once. A script of such operations is checked after every
step; a random number generator writes the scripts in the test suite and
libFuzzer writes them in CI. The check was shown to fail when the index is
made wrong on purpose (a cut one byte early, a forgotten byte across a read, a
missed truncation, an ignored budget, a block sealed at the wrong offset).

Each built-in format will have a table of lines and the fields expected from
them. Benchmarks use `taildex-loggen`; no recorded log is ever checked in.
