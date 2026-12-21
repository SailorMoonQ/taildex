# taildex

A headless engine for viewing large, growing log files, with an optional Qt
adapter on top.

You give it a set of log files that are still being written. It answers
"what are rows 4,000,000 to 4,000,040", "how many rows pass this filter" and
"how many records are there at each level", and it does so without keeping the
text of the log in memory. Drawing the rows is yours.

**Status: before 1.0.** Everything below is written, tested and measured, and
the interface is installed. Until 1.0 a new minor version may change it.
`taildex::Version()` in `<taildex/version.h>` says which version was linked
in, and the CMake package carries the same number.

## Why

A log viewer that holds every line it has read pays for the whole log in
memory, and a process that prints in a tight loop makes that log arbitrarily
large. An hour of the flood taildex tests with is 1.8 million short lines,
and keeping each one as a `std::string` holds about 56 bytes a line, two and
a half times the text itself.

taildex keeps an index instead: where each line starts, a byte of facts about
it, and which rows pass each filter. The text stays on disk and is read a
screen at a time. On one desktop, for a day of that flood (43.6 million
lines, 924 MiB):

| | |
| --- | --- |
| Memory for the index | 2.2 bytes a line, 90 MiB |
| From opening the file to the last row on the screen | under 2 s |
| A filter by level, over the whole day | 0.4 s |
| A filter by a word, over the whole day | 0.7 to 1.3 s |
| A screen of rows after a jump to anywhere | 62 microseconds |
| Items a Qt Quick page makes | the rows that fit the window, 35 |

The benchmarks that print these for your machine are built with the source
tree (see [Working on taildex](#working-on-taildex)), and
[docs/design.md](docs/design.md#measured) has the rest of the numbers.

## Who it is for

People who need a log page inside their own product: a device or robot
console, an operations tool, an IDE panel. It is a library, not an
application. If you want a program to open a log file with, use one of the
many good viewers that already exist.

## What is in it

- **core**: C++17, standard library only. Streams of lines merged by time,
  records that keep their continuation lines, filters by level, by stream and
  by words, counts by level and by stream. It starts no thread, reads no
  clock and prints nothing: you call it, each call does a bounded piece of
  work and returns.
- **two ends for looking from somewhere else**: the files may be on one
  machine and the screen on another. What passes between them is plain data,
  and both ends are here.
- **Qt adapter** (optional, QtCore 6.2 or newer): a `QAbstractListModel` over
  a view, a second model of just the rows that are on the screen, and the
  timer that keeps them up to date. No thread, no visual components: colours,
  columns and every other pixel are yours.

Linux, amd64 and arm64. GCC 11 and Clang 14 are what CI uses.

## Getting it

taildex is built with CMake 3.22 or newer. Install it and find it; the
`install` preset builds the library alone, in `build/install`:

```sh
cd taildex
cmake --preset install -DTAILDEX_BUILD_QT=ON
cmake --build --preset install
cmake --install build/install --prefix /where/you/keep/libraries
```

```cmake
find_package(taildex REQUIRED)                    # taildex::taildex
find_package(taildex REQUIRED COMPONENTS qt)      # and taildex::qt
```

or add the source tree to your build, where only the library is built:

```cmake
set(TAILDEX_BUILD_QT ON)                          # when you want taildex::qt
add_subdirectory(third_party/taildex)
```

Leave `TAILDEX_BUILD_QT` out and nothing of taildex needs Qt.

## The words

- A **stream** is one log file, or anything else bytes come from.
- A **row** is one physical line. A view's size is its number of rows.
- A **record** is a line a format recognises as the start of one, with the
  lines under it that it does not: a stack trace, a message of several
  lines. Those lines take their record's level. Filters and counts work on
  records: a filter takes or leaves a record whole.
- A **session** is some streams and one view of all their rows, in order of
  time. A **view** with a filter shows some of them, in the same order.
- A **level** is one of seven, with fixed numbers:
  `kNone` 0 (the record names no level), `kTrace` 1, `kDebug` 2, `kInfo` 3,
  `kWarn` 4, `kError` 5, `kFatal` 6 (which is also what a logger's
  "critical" is).
- A **filter** (`taildex::Filter`) has five parts, and a record must pass
  all of them. `levels` is a `std::array<bool, 7>` by level number, all true
  unless told: `LevelsFrom(Level::kWarn)` is warnings and worse, and
  `levels.fill(false)` followed by `levels[LevelIndex(Level::kError)] = true`
  is errors alone. `streams_left_out` lists streams by the number
  `AddStream()` gave them. `stream_names` chooses streams by the name they
  were added under, every stream of a name and ones added later too: with
  `names_are` at `StreamNames::kLeftOut`, which it is unless told, those
  names are left out, and at `StreamNames::kOnly` only those names are
  shown, which with no name at all is nothing. `words` must each be somewhere in the record's
  text: plain substrings of the whole line, its timestamp and name included,
  with the case of ASCII letters ignored. Cutting what somebody typed into
  words is yours. `matcher` names a rule of your own, with one string of
  argument for it; see [A filter rule of your own](#a-filter-rule-of-your-own).
- A view only changes at its ends: rows are added at the end and never moved,
  so a row number goes on meaning the same line. When that cannot hold (a
  file was cut or replaced, the filter was changed) the view starts another
  **generation**, empty, and fills again.

## A log page with Qt Quick

Five files make a window that shows log files of any length, follows them as
they grow, scrolls anywhere in them at once, filters by level and says what
it holds. They are [examples/page](examples/page), which builds as it
stands:

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=/where/you/keep/libraries
cmake --build build
build/log_page some.log another.log
```

`CMakeLists.txt`:

<!-- from examples/page/CMakeLists.txt -->
```cmake
cmake_minimum_required(VERSION 3.22)

project(taildex_page_example LANGUAGES CXX)

find_package(Qt6 6.2 REQUIRED COMPONENTS Quick)
find_package(taildex REQUIRED COMPONENTS qt)

# page.h declares a QObject, so moc has to see it.
set(CMAKE_AUTOMOC ON)

add_executable(log_page
    main.cpp
    page.cpp
    page.h)
qt_add_resources(log_page "page" PREFIX "/" FILES Main.qml)
target_link_libraries(log_page PRIVATE
    taildex::qt
    Qt6::Quick)
```

`main.cpp`:

<!-- from examples/page/main.cpp -->
```cpp
#include <memory>

#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QString>
#include <QUrl>

#include "page.h"

#include <taildex/file_source.h>
#include <taildex/format.h>
#include <taildex/qt/local_views.h>
#include <taildex/qt/row_window_model.h>
#include <taildex/qt/view_list_model.h>
#include <taildex/responder.h>
#include <taildex/session.h>

int main(int argc, char** argv) {
    QGuiApplication application(argc, argv);

    // The streams: one for each file, read as what a ROS 2 node prints. The
    // other formats are in taildex/format.h.
    taildex::Session session;
    for (const QString& path : QGuiApplication::arguments().mid(1)) {
        taildex::StreamOptions options;
        options.format = taildex::RcutilsFormat();
        session.AddStream(path.toStdString(), std::make_unique<taildex::FileSource>(path.toStdString()), options);
    }

    // A view of them as a list model, kept up to date by a timer on this
    // thread: nothing here starts another.
    taildex::Responder responder(session);
    taildex::qt::LocalViews views(responder);
    taildex::qt::ViewListModel* model = views.NewModel(&views);

    // The rows of the view that are on the screen, which is what the page
    // draws: a list of every row of a long log cannot be laid out.
    taildex::qt::RowWindowModel rows(*model);

    // What QML cannot do itself: the filter and the line of status.
    Page page(*model);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("logRows"), &rows);
    engine.rootContext()->setContextProperty(QStringLiteral("page"), &page);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    if (engine.rootObjects().isEmpty()) return 1;

    views.Start();
    return QGuiApplication::exec();
}
```

`page.h`:

<!-- from examples/page/page.h -->
```cpp
#include <QObject>
#include <QString>

#include <taildex/qt/view_list_model.h>

class Page final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)

 public:
    // `model` is borrowed and must outlive the page.
    explicit Page(taildex::qt::ViewListModel& model, QObject* parent = nullptr);

    // Shows the records of this level and of the worse ones. The level is a
    // taildex::Level as a number; 0 shows everything.
    Q_INVOKABLE void showFrom(int lowestLevel);

    [[nodiscard]] QString status() const;

 signals:
    void statusChanged();

 private:
    void RefreshStatus();

    taildex::qt::ViewListModel& model_;
    QString status_;
};
```

`page.cpp`:

<!-- from examples/page/page.cpp -->
```cpp
#include "page.h"

#include <optional>
#include <vector>

#include <taildex/format.h>
#include <taildex/rows.h>
#include <taildex/source.h>

Page::Page(taildex::qt::ViewListModel& model, QObject* parent) : QObject(parent), model_(model) {
    // The model says heard() each time it is brought up to date.
    connect(&model_, &taildex::qt::ViewListModel::heard, this, &Page::RefreshStatus);
}

void Page::showFrom(int lowestLevel) {
    if (lowestLevel < 0 || lowestLevel >= static_cast<int>(taildex::kLevelCount)) return;

    // A filter takes or leaves a record whole, the lines under its first
    // included. The model empties and fills again with what passes.
    taildex::Filter filter;
    filter.levels = taildex::LevelsFrom(static_cast<taildex::Level>(lowestLevel));
    model_.SetFilter(filter);
}

QString Page::status() const { return status_; }

void Page::RefreshStatus() {
    // caughtUp: everything the files held at the last tick is in the view.
    QString status = QStringLiteral("%1 rows").arg(model_.viewRowCount());
    if (!model_.caughtUp()) status += QStringLiteral(", reading");

    // The counts are of every record that was read, whatever the filter
    // shows, as the model last heard them: nothing until it has, and reading
    // them is what asks for them again.
    if (const std::optional<taildex::Counts> counts = model_.CountsSoFar()) {
        status += QStringLiteral("   %1 errors, %2 warnings")
                      .arg(counts->by_level[taildex::LevelIndex(taildex::Level::kError)])
                      .arg(counts->by_level[taildex::LevelIndex(taildex::Level::kWarn)]);
    }

    // A file that cannot be read never catches up, and says why.
    const std::optional<std::vector<taildex::StreamState>> streams = model_.Streams();
    for (const taildex::StreamState& stream : streams.value_or(std::vector<taildex::StreamState>{})) {
        if (stream.condition != taildex::SourceCondition::kUnreadable) continue;

        status += QStringLiteral("   cannot read %1: %2")
                      .arg(QString::fromStdString(stream.name), QString::fromStdString(stream.error));
    }

    if (status == status_) return;

    status_ = status;
    emit statusChanged();
}
```

`Main.qml`:

<!-- from examples/page/Main.qml -->
```qml
import QtQuick
import QtQuick.Controls

ApplicationWindow {
    width: 1000
    height: 600
    visible: true
    title: "log"

    header: ToolBar {
        CheckBox {
            text: "warnings and worse only"
            // taildex::Level: 4 is a warning, 0 lets everything through.
            onToggled: page.showFrom(checked ? 4 : 0)
        }
    }

    footer: Label {
        padding: 6
        text: page.status
    }

    Item {
        id: list

        // Every row is this high, so which row is at the top is arithmetic.
        readonly property int rowHeight: 18
        // The last row a window can begin at.
        readonly property int lastFirstRow: Math.max(0, logRows.sourceRows - logRows.windowRows)

        anchors.fill: parent
        clip: true

        // As many rows as fit.
        Binding {
            target: logRows
            property: "windowRows"
            value: Math.floor(list.height / list.rowHeight)
        }

        Column {
            anchors.left: parent.left
            anchors.right: scroll.left

            Repeater {
                model: logRows

                delegate: Item {
                    id: row

                    required property var text
                    required property var level

                    width: parent.width
                    height: list.rowHeight

                    Text {
                        // Held by its baseline, so that a row drawn in
                        // another font sits on the same line as the rest.
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: 8
                        anchors.baseline: parent.top
                        anchors.baselineOffset: 13
                        // One line: never wrapped, cut at the right edge.
                        elide: Text.ElideRight
                        textFormat: Text.PlainText
                        font.family: "monospace"
                        font.pixelSize: 13
                        // A row whose text has not arrived has no roles yet.
                        text: row.text === undefined ? "" : row.text
                        // taildex::Level: 4 is a warning, 5 and 6 are worse.
                        color: row.level >= 5 ? "#b3261e" : row.level === 4 ? "#8a5a00" : "#1c1b1f"
                    }
                }
            }
        }

        ScrollBar {
            id: scroll

            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.right: parent.right
            orientation: Qt.Vertical
            policy: ScrollBar.AlwaysOn
            minimumSize: 0.04
            size: logRows.sourceRows > 0 ? Math.min(1, logRows.windowRows / logRows.sourceRows) : 1

            // The bar goes over rows, not pixels: where it is says which row
            // is at the top.
            onPositionChanged: {
                if (pressed)
                    logRows.firstRow = Math.round(position / Math.max(1e-9, 1 - size) * list.lastFirstRow);
            }

            Binding {
                target: scroll
                property: "position"
                value: list.lastFirstRow > 0 ? logRows.firstRow / list.lastFirstRow * (1 - scroll.size) : 0
                when: !scroll.pressed
            }
        }

        // Three rows a notch of the wheel.
        WheelHandler {
            onWheel: event => logRows.scrollBy(-Math.round(event.angleDelta.y / 40))
        }
    }
}
```

What to know when you make it yours:

- **The format has to be the one your logger writes.** `RcutilsFormat()` is
  one of four that are built in; see [Formats](#formats), where there is
  also one written from scratch. A format that does not fit the file is not
  an error: every line is then a record by itself with no level and no time,
  so nothing is coloured, a level filter shows nothing, and files are not
  merged by time. `Counts::by_level` with everything under `kNone` is the
  sign.
- **Rows are one height, and the page draws a window of them.** A Qt Quick
  `ListView` given every row of a long log places rows wrongly: with rows 18
  pixels high it is exact up to about 1.8 million rows and not beyond
  (measured with Qt 6.2; the table is in
  [docs/design.md](docs/design.md#a-view-as-a-qt-list-model)). So the page
  shows a `RowWindowModel`, which holds only the rows on the screen. Its
  properties are the scrolling: `sourceRows` (how many rows the view has),
  `windowRows` (how many fit, which the page sets), `firstRow` (the row at
  the top), `followsEnd` (stay at the end as rows arrive; true to begin
  with, and moving away from the end clears it), and `scrollBy(rows)`. Each
  is a C++ accessor of the same name too. It scrolls by whole rows.
- **What a row says.** In a delegate: `text`, `level` (a level's number),
  `name`, `time` (nanoseconds since the epoch), `messageStart` (where in
  `text` the message begins, counted as a QML string counts),
  `startsRecord`, `stream` (the number `AddStream()` gave), `line`, `cut`,
  `error`, and `here` (false while a row's text is on its way, which only
  happens when the view is in another process). A line that carries a record
  on has `startsRecord` false and its record's `level`, and no `name`,
  `time` or `messageStart` of its own: those are on the record's first row.
  From C++ the same is `model.data(model.index(row), ViewListModel::TextRole)`
  and the other roles, for any row of the view and not only the ones on the
  screen.
- **There are two models, and each has its part.** The `ViewListModel` is
  the view: the filter (`SetFilter()`), the counts (`CountsSoFar()`), the
  state of each stream (`Streams()`), and `viewRowCount`. The
  `RowWindowModel` is what the page draws.
- **Whole records.** `ViewListModel::RecordOf(row)` gives a
  `std::optional<taildex::RecordRows>`: `first_row` and `row_count`, in the
  model's rows, of the record the row is in. That is what a page that
  selects or copies whole records asks. It is empty for a row the view does
  not have, and, when the view is in another process, until the answer has
  come.
- **After `SetFilter()`** the model is empty until the next tick and then
  holds what passes. The window does not go empty with it: it keeps the rows
  that were on the screen, and `holdsRows` is true, until the new view has
  a screen of rows to put in their place (or has caught up, or two answers
  have come, or the window is moved), so a page does not blink at every
  word typed. The window is at the end of the model when it follows the end.
  When it does not, it stays on the line its first row was: it has no rows
  of the new view and `seeksItsLine` is true until the view says where that line is now,
  and then it is there, or at the row after where the line would be when
  the filter leaves it out. `ShowFromLine(line)` puts a window on a line
  you kept the same way, and `FirstLine()` is the line to keep.
  `ViewListModel::RowOf(line)` is the question itself: a
  `std::optional<taildex::RowOfLine>`, `row` and `is_in_view`, empty until
  the view has come to the line. A filter that lets through no more
  than the one before, as a word with one more letter typed does, is filled
  from what that one let through and not from the whole log: over a day of
  the flood, 0.01 s in place of 0.7 s once the word is rare.
- **Counts and streams are as the model last heard them.** They are an empty
  `std::optional` until it has, reading them is what asks for them again,
  and `heard()` says when to read again. They are of every record that was
  read, whatever the filter shows, and can be a tick behind the rows:
  `Counts::end_row` says how far they go.
- **When it has all been read.** `caughtUp` on the model is true when
  everything the files held at the last tick is in the view. A file that
  cannot be read never catches up, so a program that waits for the reading
  to be over asks `LocalViews::HasNothingToDo()` when `LocalViews::ticked()`
  is sent, and looks at `Streams()` for the reason. When it is true every
  model holds all of its view, a filter set before that tick included, and a
  page that reads the counts on every `heard()`, as `page.cpp` does, holds
  the last ones.
- **The tick** is a tenth of a second when there is nothing to do, and works
  for eight milliseconds at a time while there is. Both are set when the
  `LocalViews` is made, as [examples/logview](examples/logview) does:

<!-- from examples/logview/main.cpp -->
```cpp
    taildex::qt::LocalViewsOptions options;
    options.tick = std::chrono::milliseconds(100);
    options.work_for = std::chrono::milliseconds(8);
    taildex::qt::LocalViews views(responder, options);
```

  A longer tick looks at the files less often, and new lines show that much
  later; catching up with a log that was just opened is not slowed, because
  ticks follow one another while there is something to do. All of it can be
  changed while the page runs: `SetTick()`, `SetWorkFor()`, `SetBudget()`
  (how much one drive reads) and `SetTicking()` (pause and resume). Without
  Qt there is no interval at all: `Poll()` runs when your own loop calls it.
- **A last line with no newline yet is not a row.** It becomes one when its
  newline is written.
- **Lifetimes.** The session outlives the responder, the responder outlives
  the `LocalViews` and the models, and all of them live on one thread.
- **Pausing.** `LocalViews::SetTicking(taildex::qt::Ticking::kPaused)` stops
  the timer while the page is hidden; nothing is read meanwhile, and the
  first tick after `kRunning` brings the page up to date in one step.

[examples/logview](examples/logview) is a fuller page, with a field for
words, one for a regular expression, a choice of lowest level and keys to
move by. It is built in the source tree and needs RE2 as well
(`libre2-dev`), for the matcher of [examples/matcher](examples/matcher):

```sh
cmake -S . -B build/example -DCMAKE_BUILD_TYPE=Release -DTAILDEX_BUILD_EXAMPLES=ON
cmake --build build/example
build/example/examples/logview/taildex-example-logview some.log another.log
```

## Without Qt

The same engine from a program with no Qt in it: the last rows of some
files, merged by time, whose record holds every word given. From
[examples/core](examples/core).

`CMakeLists.txt`:

<!-- from examples/core/CMakeLists.txt -->
```cmake
cmake_minimum_required(VERSION 3.22)

project(taildex_core_examples LANGUAGES CXX)

find_package(taildex REQUIRED)

add_executable(tail tail.cpp)
target_link_libraries(tail PRIVATE taildex::taildex)
```

`tail.cpp`:

<!-- from examples/core/tail.cpp -->
```cpp
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>

#include <taildex/file_source.h>
#include <taildex/format.h>
#include <taildex/rows.h>
#include <taildex/session.h>
#include <taildex/view.h>

int main(int argc, char** argv) {
    // A session is the streams: here one for each file, read as what a ROS 2
    // node prints. The other formats are in taildex/format.h.
    taildex::Session session;
    taildex::Filter filter;
    bool is_word = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--") {
            is_word = true;
        } else if (is_word) {
            filter.words.push_back(argument);
        } else {
            taildex::StreamOptions options;
            options.format = taildex::RcutilsFormat();
            session.AddStream(argument, std::make_unique<taildex::FileSource>(argument), options);
        }
    }

    // A view is the rows a filter chooses, in the session's order.
    taildex::View view(session, filter);

    // Nothing here runs by itself. Poll() reads what is new in the files and
    // Advance() looks at what was read, each up to a budget, and returns: a
    // program with other things to do calls them from its own loop.
    while (!session.HasNothingToRead() || !view.HasLookedAtAll()) {
        session.Poll(1024 * 1024);
        view.Advance(1024 * 1024);
    }

    // Rows are read by number, a screenful at a time: the text is on disk and
    // nowhere else.
    const taildex::ViewState state = view.State();
    const std::uint64_t row_count = state.end_row - state.first_row;
    const std::uint64_t first_row = state.end_row - std::min<std::uint64_t>(row_count, 10);
    for (const taildex::Row& row : view.ReadRows(state.generation, first_row, 10).rows) {
        std::cout << row.text << '\n';
    }

    // The counts are of every record in the session, whatever the view shows.
    const taildex::Counts counts = session.CountsSoFar();
    std::cout << row_count << " of " << counts.end_row << " rows; "
              << counts.by_level[taildex::LevelIndex(taildex::Level::kError)] << " records at error, "
              << counts.by_level[taildex::LevelIndex(taildex::Level::kWarn)] << " at warning\n";

    // A file that is not there is an empty stream; one that cannot be read
    // says why.
    for (const taildex::StreamState& stream : session.Streams()) {
        if (stream.condition != taildex::SourceCondition::kUnreadable) continue;

        std::cerr << stream.name << ": " << stream.error << '\n';
        return 1;
    }

    return 0;
}
```

More of what a session and a view answer, all by row number:

- `RecordOf(generation, row)` gives the first row and the number of rows of
  the record a row is in, on a session and on a view alike.
- `RecordRows` is `first_row` and `row_count`; `RecordOf()` gives an empty
  `std::optional` for a generation that is over or a row the view lacks.
- `RowOf(generation, LineOfStream{stream, line})` gives where a line is: a
  `RowOfLine`, whose `row` is the line's row when `is_in_view`, and
  otherwise the first row after where the line would be. It is empty for a
  line that is not a row, and on a view for one it has not looked as far as
  yet. A line is the same line under every filter, so this is how to find
  in one view what you were looking at in another.
- `Row` carries what the model's roles do: `text`, `level`, `starts_record`,
  `time_nanos` (a `std::optional`), `name`, `message_offset` (in bytes of
  `text`), `stream`, `line`, `cut`, `error`.
- `AddStream(name, source, options)` returns the stream's number, 0 for the
  first. The name is yours to choose and comes back in `StreamState::name`.
- Streams are merged a record at a time: the earlier time first, and of two
  with the same time the one whose stream was added first. A record that
  gave no time goes with the record before it in its stream. Once the files
  are read up and still growing, a line that turns up late goes at the end:
  a view only changes at its ends.

A session and everything that stands on it are used from one thread at a
time. Nothing in core locks, and nothing in it needs another thread: it never
waits.

## From another process or machine

The index belongs beside the files. When the screen is somewhere else, the
far side runs a `Responder` and the near side a `ViewMirror` for each view it
shows. A mirror answers at once from what it holds and asks for what it
lacks; what it asks and what it is told are two plain structs,
`taildex::Question` and `taildex::Answer`
([taildex/exchange.h](include/taildex/exchange.h)). Turning those into bytes
and carrying them is yours, by whatever you already have. Questions may be
lost, repeated or arrive out of order, either end may be restarted, and
neither end trusts what comes off the wire.

Both ends in one program, with two queues standing for the wire:
[examples/core/two_ends.cpp](examples/core/two_ends.cpp), which builds with
the `CMakeLists.txt` above and one more `add_executable`.

<!-- from examples/core/two_ends.cpp -->
```cpp
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iostream>
#include <memory>
#include <optional>

#include <taildex/exchange.h>
#include <taildex/file_source.h>
#include <taildex/format.h>
#include <taildex/mirror.h>
#include <taildex/responder.h>
#include <taildex/rows.h>
#include <taildex/session.h>

int main(int argc, char** argv) {
    if (argc != 2) return 2;

    std::deque<taildex::Question> to_the_far_side;
    std::deque<taildex::Answer> to_the_near_side;

    // The far side: the stream, and a responder that keeps a view for each
    // asker it hears from.
    taildex::Session session;
    taildex::StreamOptions options;
    options.format = taildex::RcutilsFormat();
    session.AddStream(argv[1], std::make_unique<taildex::FileSource>(argv[1]), options);
    taildex::Responder responder(session);

    // The near side: a mirror of one view. The number is its name at the far
    // side; no two mirrors of one responder may have the same at one time.
    taildex::ViewMirror mirror(1);
    taildex::Filter filter;
    filter.levels = taildex::LevelsFrom(taildex::Level::kWarn);
    mirror.SetFilter(filter);

    const std::size_t rows_on_screen = 5;
    taildex::RowsHere screen;
    bool is_all_here = false;
    while (!is_all_here) {
        // Near, on its tick: read what the screen shows. A mirror never
        // waits, so a row whose text it does not hold comes back empty, and
        // reading it is what asks for it.
        const taildex::ViewState state = mirror.State();
        const std::uint64_t row_count = state.end_row - state.first_row;
        const std::uint64_t first_row = state.end_row - std::min<std::uint64_t>(row_count, rows_on_screen);
        screen = mirror.Rows(state.generation, first_row, rows_on_screen);
        if (const std::optional<taildex::Question> question = mirror.TakeQuestion()) {
            to_the_far_side.push_back(*question);
        }

        // Far, on its tick: read what is new and bring every view up to
        // date, answer what was asked, and drop the views of askers that
        // went away without a word.
        responder.Drive({1024 * 1024, 1024 * 1024});
        for (; !to_the_far_side.empty(); to_the_far_side.pop_front()) {
            to_the_near_side.push_back(responder.Reply(to_the_far_side.front()));
        }
        for (const taildex::ViewHeld& held : responder.Views()) {
            if (held.drives_since_asked > 600) responder.Drop(held.asker);
        }

        // Near, when an answer comes.
        for (; !to_the_near_side.empty(); to_the_near_side.pop_front()) {
            mirror.Accept(to_the_near_side.front());
        }

        // Done once the far side has read the file and no row on the screen
        // is still on its way.
        is_all_here = state.caught_up;
        for (const std::optional<taildex::Row>& row : screen.rows) {
            if (!row) is_all_here = false;
        }
    }

    for (const std::optional<taildex::Row>& row : screen.rows) std::cout << row->text << '\n';
    return 0;
}
```

A mirror is a view for whoever looks: `SetFilter()`, `State()`, `Rows()`
(which gives a `taildex::RowsHere`), `RecordOf()`, `RowOf()`,
`CountsSoFar()` and `Streams()`, none of which waits.

What a responder will do for one question is bounded: how many views it
holds, how large a filter and an answer may be. `ResponderOptions` has the
limits, given when it is made or later with `Responder::SetOptions()`.

In Qt the near side is a `ViewListModel` you construct yourself,
`taildex::qt::ViewListModel model(7);`, where the number is its name at the
far side as a mirror's is. It has the same `TakeQuestion()` and `Accept()`,
and the page on top of it does not change.

## Formats

A format says of one line whether it begins a record, and when, how severe,
from whom, saying what. Four are built in
([taildex/format.h](include/taildex/format.h)):

| | A line it reads |
| --- | --- |
| `RcutilsFormat()` | `[INFO] [1700000000.123456789] [planner]: message` |
| `PythonLoggingFormat(utc_offset)` | `2023-11-14 22:13:20,123 - planner - INFO - message` |
| `IsoLevelNameFormat(utc_offset)` | `2023-11-14T22:13:20.123+00:00 INFO planner message` |
| `SpdlogFormat(utc_offset)` | `[2023-11-14 22:13:20.123] [planner] [info] message` |

`utc_offset` is a `std::chrono::seconds`: how far ahead of UTC the clock that
wrote the log was, for timestamps that name no zone. `FirstOf()` tries
several formats in order, for a file more than one logger writes to.

The formats built in guess nothing. A line one of them does not recognise
is not split into fields: it carries on the record above it, or is a record
by itself when there is none. A line that names no level has none, and a
word like "error" in a message is not a level.

A format of your own may say more of a line that begins no record. The
`level` it gives such a line is the line's when the line is a record by
itself, and is not used when the line carries a record on. That is for a
program that prints outside its logger and whose failures you know how to
tell.

A format for another logger is a class with one function. This one reads
lines like `2023-11-14T22:13:20.5Z W the camera is slow`, from
[examples/core/own_format.cpp](examples/core/own_format.cpp):

<!-- from examples/core/own_format.cpp -->
```cpp
class LetterFormat final : public taildex::Format {
 public:
    taildex::ParsedLine Parse(std::string_view line) const override {
        // What is returned for a line that is not the start of a record: all
        // of it is message. Nothing is guessed.
        taildex::ParsedLine parsed;
        parsed.message = line;

        // The time: as written when it names its zone, and UTC when not.
        const std::optional<taildex::ParsedTime> time = taildex::ParseCalendarTime(line, std::chrono::seconds(0));
        if (!time) return parsed;

        // Then " W ": a space, the letter, a space.
        const std::string_view rest = line.substr(time->length);
        if (rest.size() < 3 || rest[0] != ' ' || rest[2] != ' ') return parsed;

        const taildex::Level level = LevelOf(rest[1]);
        if (level == taildex::Level::kNone) return parsed;

        parsed.starts_record = true;
        parsed.time_nanos = time->nanos;
        parsed.level = level;
        parsed.message = rest.substr(3);
        return parsed;
    }
};
```

It is given to a stream with `options.format = std::make_shared<LetterFormat>();`.

## How it reads the disk

taildex only ever reads. It opens a log read-only, never writes to it, never
locks it and never asks the kernel to flush anything, so it cannot corrupt a
log or get in its writer's way, and it adds no wear to a disk: wear comes
from writing.

**Opening a log** reads it once, front to back, in reads of up to a megabyte,
to find where the lines are. The text is not kept. That is the one time the
whole file is read: a day of the flood, 924 MiB, takes under a second from
the page cache and as long as the disk needs otherwise.

**Following it** is a look at each file every tick, a tenth of a second
apart unless you choose otherwise. A look is:

- one `stat()` of the path and one `fstat()` of the open file: how long it is
  now, and whether the path still names the same file;
- two small reads, 64 bytes at the start and 16 just below where it has read
  to, which is how a log that was cut to nothing and written again is told
  from one that only grew;
- when the file has grown, one read of the bytes that are new, from where the
  last one ended. Nothing already read is read again.

So a file with nothing new costs four system calls and 80 bytes a tick,
whatever its size. There is no watcher thread and no `inotify`: the same
loop works for any `Source`, a file or not.

**Showing rows** reads the text of the rows on the screen, a few kilobytes,
when they are first shown or scrolled to. The Qt model keeps the last
thousand or so rows it read, so moving about nearby reads nothing.

**None of this is the disk being hit ten times a second.** A read goes to the
kernel's page cache first, and what a logger has just written is there
already, so following a growing log is copying memory. The device is read
only for what is not cached: when a log is first opened, or when somebody
scrolls far back in one that has left the cache. Measured on one desktop, a
page following a log that grows by 500 lines a second uses about 1% of one
core.

One thing a read can do to a disk is not taildex's but the filesystem's:
recording when a file was last read. On Linux the default (`relatime`) does
that only when the file has been written since it was last read, so for a
growing log it rides along with what the log's own writer changes anyway,
and a filesystem mounted `noatime` does not record it at all.

While nobody is looking, stop the tick (`LocalViews::SetTicking()`, or
simply do not call `Poll()`): then nothing is read at all, and the first
tick afterwards reads what was written meanwhile in one go.

## A filter rule of your own

Levels, streams and words are what taildex decides by itself. Anything else
that can be said of a record's text is a **matcher**, a class of yours
([taildex/matcher.h](include/taildex/matcher.h)): a regular expression, a
field of a structured line, a rule about how many lines a record has. This
one is a regular expression, with [RE2](https://github.com/google/re2), from
[examples/matcher](examples/matcher):

<!-- from examples/matcher/regex_matcher.h -->
```cpp
// Passes a record at the first of its lines the pattern is found in.
class RegexMatcher final : public taildex::Matcher {
 public:
    explicit RegexMatcher(std::unique_ptr<re2::RE2> pattern) : pattern_(std::move(pattern)) {}

    void Begin() override {}

    bool Take(std::string_view line) override {
        return re2::RE2::PartialMatch(re2::StringPiece(line.data(), line.size()), *pattern_);
    }

 private:
    std::unique_ptr<re2::RE2> pattern_;
};

// Makes one from a filter's argument, or says why the argument is no pattern.
inline taildex::MatcherMade MakeRegexMatcher(std::string_view argument) {
    // A pattern that does not compile is said to whoever asked, not printed.
    re2::RE2::Options options;
    options.set_log_errors(false);
    auto pattern = std::make_unique<re2::RE2>(re2::StringPiece(argument.data(), argument.size()), options);

    taildex::MatcherMade made;
    if (pattern->ok()) {
        made.matcher = std::make_unique<RegexMatcher>(std::move(pattern));
        made.required_text = TextEveryMatchHolds(argument);
    } else {
        made.error = pattern->error();
    }

    return made;
}
```

The session is given it under a name, and a filter asks for it by that name:

<!-- from examples/matcher/main.cpp -->
```cpp
    session.AddMatcher("regex", MakeRegexMatcher);
    taildex::Filter filter;
    filter.matcher = "regex";
    filter.matcher_argument = argv[2];

    // A pattern that does not compile is not an exception and not a crash:
    // the session says what is wrong with the filter.
    if (const std::optional<taildex::FilterProblem> problem = session.ProblemWith(filter)) {
        std::cerr << "not a pattern: " << problem->detail << '\n';
        return 1;
    }

    taildex::View view(session, filter);
```

RE2 is the example's, not taildex's, and is found with pkg-config (Debian
and Ubuntu: `libre2-dev`):

<!-- from examples/matcher/CMakeLists.txt -->
```cmake
find_package(taildex REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(RE2 REQUIRED IMPORTED_TARGET re2)

add_executable(regex_filter
    main.cpp
    regex_matcher.h)
target_link_libraries(regex_filter PRIVATE
    taildex::taildex
    PkgConfig::RE2)
```

What to know:

- **A filter stays plain data**, a name and a string, so it crosses a wire
  like the rest of it. The matcher runs beside the session, where the text
  is, whichever machine the filter came from.
- **A matcher is one more condition.** A record is shown when its level, its
  stream, the words and the matcher all let it through. It is not asked
  about a record the others already leave out.
- **It is shown a record a line at a time**, as a row shows the line, and a
  pass is for good: once `Take()` says true the record is in the view and
  the matcher sees no more of it. A rule about the whole record ("no line
  says X") says false to every line and decides in `PassesAtItsEnd()`, which
  is asked once the record can no longer grow.
- **It must be a reading of the text and nothing else**: the same lines, the
  same answers. A view is filled a piece at a time and filled again after a
  file is replaced, and a matcher that looked at a clock would make a view
  that disagrees with itself.
- **A filter that cannot be applied is an answer, not a crash.**
  `Session::ProblemWith(filter)` and `View::Problem()` say that a matcher's
  name is not known or that it does not take the argument, with what its
  maker said; such a view shows nothing. Across a wire the question is
  refused with the same reason, and the Qt model's `WhyRefused()` has it.
- **Why RE2 and not `std::regex`.** A matcher is run on every line, with a
  pattern somebody typed or, across a wire, somebody sent, and taildex has
  no thread and no clock to cut one short with. `std::regex` tries every way
  a pattern might match: `(a*)*b` keeps it busy without end on a line of 256
  characters, and `.*x` runs it out of stack on a line of 32,000. RE2 takes
  time in proportion to the text whatever the pattern. Measured over 200 MiB
  of the flood, a line at a time: 470 to 650 MiB a second for RE2, 4 to 110
  for `std::regex`. A responder bounds the length of a matcher's argument
  and nothing else; what the argument may make a matcher do is the
  matcher's to bound.
- **What a matcher costs is yours.** It is run on every record the other
  conditions let through, over the whole log, each time the filter changes.
  With `LocalViews` a slow matcher makes a filter slow to finish, not the
  page slow to answer: a drive is given less to do while drives take long.
- **Say what a record must hold, and most records cost nothing.** A maker
  that knows text no record can pass without puts it in
  `MatcherMade::required_text`, as `TextEveryMatchHolds()` in the same file
  does for a pattern: `timeout after \d+ ms` passes nothing without
  `timeout after `. The view looks for that text as it looks for a filter's
  words, megabytes at a time, and the matcher is shown only the records
  that hold it. Over a day of the flood, 43.6 million rows, a pattern whose
  text no record holds took 4.7 s and takes 0.5 s; one whose text a quarter
  of the records hold, 3.9 s and 1.4 s; a pattern with no such text
  (`\d\d\d\d$`) takes the 4.8 s it took. Say one or two that are rare,
  not every one there is: each is looked for through the whole log. It is a promise the view holds
  the matcher to: a record that lacks the text is not shown, whatever the
  matcher would have said, and the case of ASCII letters is not looked at.
- **It should not throw.** What a matcher throws is caught: the view
  empties, in another generation, and `Problem()` says the matcher failed
  with what it threw. Setting the filter again fills the view again.

## Limits

- Rows are physical lines, all drawn at one height. Nothing wraps.
- Words in a filter are matched as written, ignoring the case of ASCII
  letters. There are no regular expressions in taildex itself; a matcher
  brings your own.
- What a session holds grows with the number of lines it has read, 2.2 bytes
  a line, and is given back when the session is destroyed: make one when
  somebody starts to look and drop it when they stop.
- A view merges tens of streams well, not hundreds.
- Compressed files, a persistent index and collapsing repeated lines are not
  there.

## Working on taildex

```sh
cmake --preset ci
cmake --build --preset ci
ctest --preset ci
```

`--preset dev` is a Debug build with AddressSanitizer and UBSan. Tests, tools
and benchmarks are built only when taildex is the top-level project.
[AGENTS.md](AGENTS.md) has the rules of the repository and
[docs/design.md](docs/design.md) the design and what was measured.

`build/ci/bench/taildex-bench-index` and `taildex-bench-naive` print the
numbers above for your machine. No recorded log is checked in:
`taildex-loggen` writes one from a seed, and the same options give the same
bytes on every machine:

```sh
build/ci/tools/loggen/taildex-loggen --shape flood --seconds 3600 > flood.log
build/ci/tools/loggen/taildex-loggen --format spdlog --seconds 10
```

## License

Apache-2.0. See [LICENSE](LICENSE).
