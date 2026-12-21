# Design

This is how taildex is made and why. How to use it is in the
[README](../README.md); where a point is still open this says so instead of
guessing.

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
| Threads and time | core starts no thread, reads no clock and never sleeps. The adapter starts no thread either; its tick is a timer on the caller's thread, and it reads a clock for one thing, to bound how long a tick works. |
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

A continuation row takes the level of its record and is marked as not being
its first line. The time and the name are on the record's first row, which
the row's record leads to; whether those cells are drawn again under it is
the caller's choice.

## Modules

```
     Qt Quick ListView (the caller's)
                 |
           Qt adapter              optional: list model and tick
                 |
  ---------------+---------------  no Qt below this line
                 |
            ViewMirror             beside whoever looks: never waits
                 :
        questions and answers      plain data; carrying them is the caller's
                 :
             Responder             beside the streams: a view for each asker
                 |
             Session               streams, and their rows in one order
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
kept, which file it is, so a log rotated away by renaming is seen as replaced.
It refuses anything that is not a regular file without opening it: opening
somebody's FIFO to look at it would let a waiting writer through and then
break its pipe. It holds a long read buffer only while long reads are being
made, so a stream that is merely watched costs a few kilobytes.

**LineIndex** maps a line number to a span of bytes over one source. It is
driven: each call reads what is new, up to a budget, and returns. The text is
not kept. It stores, for every line, the distance to the next line and a byte
of flags, packed in blocks with the narrowest width that fits; see
[Measured](#measured). Given a format, the flag byte also says whether the
line begins a record and how severe its record is; see
[Records](#what-a-record-is). No time is kept; whether one should be is an
open point below.

When the stream is not the one that was indexed, the index starts over and
says so once: the incarnation changed, the stream is shorter than what was
read, it is gone, or its bytes are not the ones that were read. For the last,
the index reads two places again on every look: the first 64 bytes of the
stream and the last 16 below where it has read to. That is what catches a log
cut to nothing and written again to its old length or past it between two
looks.

It has a blind spot, and it is not self-healing: a stream rewritten so that
both places hold the same bytes again, with other bytes between them, is taken
for the same stream, and the index goes on describing text that is no longer
there until the stream changes at one of the two places, gets shorter or is
replaced. Why two places: with one repeated line after a first line of some
length, the end alone missed the rewrite at 8 of 48 alignments; the start and
the end together missed none. A log that restarts with a different first
line, which is what cutting a log in place gives, is outside the blind spot.

**Format** reads one line and says whether it begins a record, and when, how
severe, from whom, saying what. It is a pure reading of the text: no state
between lines. A line it does not recognise is all message and begins no
record. Four are built in: rcutils' default console format, Python `logging`
with the format string of its HOWTO, an ISO timestamp followed by a level and
a name, and spdlog's default pattern. Several can be tried in order, for a
stream more than one logger writes to. A caller can add its own, and the
readers of the two usual spellings of a time are there for it to use.

Python's and spdlog's timestamps carry no zone: both write the local time of
the machine they ran on. Their formats are told how far ahead of UTC that
clock was, by whoever knows; this machine's zone is never consulted, because
the log may have been written on another. A zone changing in the middle of a
log is not followed.

**View** is the rows of several streams put in one order, with a filter. It
holds positions, not lines: which line of which stream each row is, kept as
runs of consecutive lines of one stream, packed in blocks. A view of one
stream is one run however long the stream grows and costs nothing on top of
its index; streams whose records alternate line by line cost about two bytes
a row more. Several streams are put in order of time; see
[Several streams in one view](#several-streams-in-one-view). A view with a
filter stands on the session's own; see [Filtered views](#filtered-views).

**Session** is what a caller uses: add a stream, call `Poll` on every tick,
ask for rows by number. Index encoding, truncation, merging and incremental
filtering sit behind it.

**Responder and ViewMirror** are the two ends of looking at a view from
somewhere else; see [Looking from somewhere else](#looking-from-somewhere-else).
A caller whose list is in the same process as its streams uses the same two,
with nothing in between.

**Qt adapter** is a list model that stands on a mirror, and the tick for
views that are in the same process; see
[A view as a Qt list model](#a-view-as-a-qt-list-model). It needs QtCore and
nothing else of Qt. Whether a list sticks to its last row is its own
business, not the view's.

## The interface

What is installed is what is promised, and it is small on purpose. A caller
sees streams, rows, filters, questions and answers; it does not see how a
line is found or how rows are kept in order, so those can change.

| Header | What it gives |
| --- | --- |
| `taildex/source.h`, `file_source.h`, `memory_source.h` | Where bytes come from: the seam, and the two sources that ship |
| `taildex/format.h`, `timestamp.h` | What a line says: the seam, the four formats that ship, and the time readers for whoever writes another |
| `taildex/rows.h` | A view as plain data: where it stands, rows, counts, the state of streams, a filter |
| `taildex/matcher.h` | A filter rule of the caller's own: the seam, and what makes one from a filter's argument |
| `taildex/session.h`, `view.h` | The engine: streams in one order, and filtered views of them |
| `taildex/exchange.h`, `responder.h`, `mirror.h` | Looking from somewhere else: questions and answers, and the two ends |
| `taildex/version.h` | Which taildex was linked in |
| `taildex/qt/view_list_model.h`, `row_window_model.h`, `local_views.h` | The Qt adapter |

Everything installed is in `namespace taildex`, and the adapter in
`taildex::qt`. Anything in another namespace under it (`taildex::index`,
`taildex::text`, `taildex::session`) is not installed and is no promise: the
line index, the timeline of rows and the cleaning of text live under `src/`.

**No installed header shows what a session or a view is made of.** Each
holds a pointer to its state, which is defined under `src/`. A header that
held an index by value would make the index a promise; and it costs nothing
that can be measured: the day of flood is in a view through a mirror in 1.2
seconds before and after.

**Whoever only looks at a view sees no engine.** `rows.h` and `exchange.h`
are all the near side of an exchange needs, and neither names `Session` or
`View`.

**What crosses a wire has fixed numbers.** A `Question` and an `Answer` are
turned into bytes by the caller, at both ends, and the two ends may be
different versions of taildex. So the enumerations that cross (`Level`,
`SourceCondition`, `Wanted`, `Refusal`) have their numbers written out, and
the protocol number in every question and answer changes when a field is
added, removed or given another meaning.

**The CMake package** gives `taildex::taildex`, and `taildex::qt` to whoever
asks for the `qt` component. Qt is looked for only then, so a project that
wants the core finds it on a machine with no Qt.

**Before 1.0 a minor version may change any of this.** The package's version
file says so to CMake: a project that asks for 0.1 is not given 0.2.

`scripts/check-consumer.sh` holds the interface to its word from outside. It
installs taildex into a scratch directory and compiles every installed
header by itself, in a source file that includes nothing else, with
warnings as errors: a header that needs something that was not installed
does not compile. Then it builds the examples as the projects they are and
runs them.

## A view only changes at its ends

Rows arrive at the end of a view and are never put between rows or moved. So
within a **generation** a row number names the same line for good, and where
a view stands is three numbers: its generation, its first row and its end
row. What has changed since somebody last looked is the difference between
two such states:

| | |
| --- | --- |
| another generation | forget every row; the view starts again |
| a larger end row | the rows in between were added at the end |
| a larger first row | the rows before it are gone |

Nothing is kept in a session for whoever is looking. Any number of them can
look at its view, each at its own pace, in the same process or across a wire,
and one that goes away leaves nothing behind. Every answer says which
generation it is of, so one that arrives late is known for what it is, and
rows asked for by a generation that is gone are not given. The one thing that
is kept for somebody is a filter's choice of rows, and that is an object of
their own; see [Filtered views](#filtered-views).

Everything that would change a view in the middle starts a new generation
instead: the view empties and fills again, every stream read from its start.
Today that is one thing, a stream found to be another stream than the one
that was read. Nothing removes rows from the start yet; the number is there
so that nothing has to change when something does.

A Qt list model that knows nothing but these states passes Qt's own checker
of item models, through growth, truncation and replacement, and a flood sends
it one insertion a poll however many lines the poll brought.

## Several streams in one view

Rows of several streams are put in order of time, a record at a time:

- A record and the lines under it stay together.
- A record goes before another when its time is earlier, or the same and its
  stream was added first.
- A stream keeps its own order, whatever its times say.
- A record that gave no time goes with the record before it in its stream. So
  a stream that never writes a time comes before the ones that do.

That is the order of what is there to be read. Whatever is on disk when a
session starts comes out in that order however the reading is cut into polls:
a row is placed only once every stream has been read far enough to know that
nothing of it belongs earlier. Once the streams are read up and still
growing, rows are placed as they come, and what turns up late goes at the
end, because a view only changes at its ends: a stream added after the others
were read, and the last lines of a record written a moment after its first.
The rest of a record is placed before anything else that waits, so it is next
to its record whenever that is still the last thing in the view; otherwise
its rows are a group of their own.

A stream that is far behind holds the others back: their rows wait until it
has been read up to their time. A stream that cannot be read, or has no file
yet, holds nobody back.

A poll spends its budget on the stream the order is waiting for, a slice at a
time. So a stream is read exactly as fast as its rows can be placed, and no
more than a slice of any stream is ever read ahead of the view, however far
apart the streams' times are. No time is kept: the index hands each record's
time on as it reads the line, and it is gone once the record is placed.

## Filtered views

A session shows every row of its streams. A filtered view shows the rows a
filter chooses, in the same order. Several can be made on one session; the
session does no extra work for them.

A filtered view remembers which rows it chose, so unlike a session it holds
something on behalf of one user. Whoever constructs it owns it and destroys it
when it is no longer needed. It is driven by calls that examine the session's
rows in order, up to a budget: one unit for each row examined and one for each
byte of text read. Until it has examined every row it is incomplete but
usable. Its budget is separate from the session's.

Rows are only added at its end, and it reports where it stands as a session
does. Changing the filter, and the session starting a new generation, each
give the view a new generation and empty it. Generation numbers come from the
session, which never repeats one, and the session says how far they have got
so that a session replacing it can start higher.

**Streams are chosen by number or by name.** A filter lists streams to leave
out by the number the session gave them, and it may choose by name as well:
leave out the streams of some names, or show only the streams of some names.
A stream's number is known only once the session has it, so a list of
numbers can leave out no stream it was made before, and a view that is to
show "these and no others" would let every later stream in until somebody
made its filter again, which starts the view over. A name is known before
the stream is: it is every stream that has it, one added later included, and
a writer that starts again under its name stays where its name is. "Only the
streams of no name" is no stream, which a list of numbers cannot say. A view
decides of a stream once, when it first looks at a record of it.

**Where a line is in a view.** A row number means a line only within one
generation, and a view starts another whenever its filter changes. What
stays the same is the line: which line of which stream. So a view answers,
for a line, the row it is, or when the filter leaves the line out the first
row after where it would be, which is the view's end when nothing comes
after. That is what lets whoever was looking at a line go on looking at it,
or at the nearest thing to it, in the view another filter made. A view that
is still filling has no answer for a line it has not come to, and says so by
giving none; whoever asks, asks again. The answer is read off what a view
already keeps of which rows it chose, so it costs no memory.

**A filter that lets through no more than the one before** is filled from
what that one let through. A view keeps which rows it chose, and when its
filter is changed to one that can only choose among those, with fewer
levels, more streams left out, fewer names shown or more left out, every
word it had now a part of one of the
new words, and the same matcher or one where there was none, the rows it
had left out are left out again without being looked at, as far as it had
looked. That is what typing a word is: each letter is a filter no wider
than the last. It is still a new generation filled from the front, and the
view is exactly the one a view made new with the filter would be: nothing
of this shows but the time. Filters set one after the other before any is
filled each keep what the ones before had found, so typing faster than the
view fills loses nothing. What a filter before left is let go of once the
view has looked as far as that filter had. It is not used after a filter
that could not be applied, across a start over of the session, when a
matcher was given or taken away since, or for another argument to the same
matcher: whether one pattern matches less than another is not taildex's to
know.

**A filter is applied to a record as a whole.** Either every row of the
record is in the view or none is. Three conditions must all hold:

| Condition | Holds when |
| --- | --- |
| levels | the record's level is switched on |
| streams left out | the record's stream is not in the list; streams not in the list are shown, including ones added afterwards |
| words | each entry occurs in the text of at least one row of the record |

Text means what reading a row returns. An entry is matched literally; the
comparison ignores the case of the letters A to Z and of no others.

**The record at the end.** The session may still add rows to its last record,
and a view cannot remove or insert rows. If that record already satisfies the
filter, its rows are in the view and later rows are added. If it does not,
the view does not decide yet: it decides when the record can no longer grow,
or when a new row makes it satisfy the filter, in which case all its rows are
added together. Rows of a record that the session placed away from the rest
of it are treated as a separate record.

**Counts belong to the session, not to a view.** The session counts records
by level and by stream as it places their first rows. They do not depend on
any filter, they include the last record, and each answer states which view
state it describes.

## A caller's own rule in a filter

Levels, streams and words are decided by taildex. Whatever else a caller
wants to choose records by, a regular expression, a field, is a **matcher**:
a class of the caller's that is shown a record's text and says whether the
record passes. It is a fourth condition beside the other three, which stay
as they are: a level and a stream are decided without reading text, and
words keep their own fast path.

**Only the deciding is the caller's.** That a record goes in whole, that a
view only changes at its ends, that the record at the end waits while it may
still grow, and what a view may spend in one call, stay taildex's. A caller
who could replace those could make a view that takes rows back.

**A filter stays plain data.** Code does not cross a wire. So a matcher is
given to the session under a name, and a filter carries the name and one
string of argument. The matcher runs beside the session, where the text is.

**A pass is for good, so a matcher is asked in two ways.** It is shown a
record's lines in order and may say "passes" at any of them; it is then
shown no more, and the record is in the view. A rule that needs the whole
record says no to every line and is asked once more when the record has
ended, which for the last record of a view is when another follows it. A
matcher is shown each line once: what it made of a record that waits is the
matcher's to keep, as the words found so far are the view's.

**It has to be a reading of the text and nothing else.** This cannot be
enforced, only said: a matcher whose answers depend on anything but the
lines makes two views of one filter differ.

**A filter that cannot be applied is a value.** A view of one shows nothing
and says why; a session says the same of a filter before a view is made; a
responder refuses the question with that reason and what the matcher's maker
said of the argument, cut to a length. A mirror that is refused has no view:
it empties, in another generation, and says why.

**A matcher's maker may say what a record must hold to pass**
(`MatcherMade::required_text`), and then most records are never shown to
the matcher. The text is looked for exactly as a filter's words are, in
both of the ways a view goes through records, and not only where records
are left out a stretch at a time. That makes it a promise the view holds
the matcher to, and that is the point: were it only a hint for the fast
way, a maker that said too much would make a view that depends on how it
was filled, on the budget, on whether the log has colour in it, on what
other streams lie between. Held to, a wrong word from a maker hides
records, the same ones every time. It is the maker that says it and not
the matcher: it is known when the matcher is made, it cannot change while
a view is filled, and a maker is already where an argument is refused and
what is thrown is caught. Nothing of it crosses a wire; the matcher is
beside the session, and so is its text.

**Protocol 2.** A filter gained two fields and a refusal gained two reasons
and a line of detail, so the number moved. Protocol 1 is not spoken any
more: there was nobody to speak it to.

**Protocol 3.** A filter gained streams chosen by name, a question gained
"which row is this line" and an answer the reply to it. Protocol 2 is not
spoken any more either, for the same reason.

## Looking from somewhere else

The index sits beside the files. Whoever looks at them may be in another
process or on another machine: a window on a desk, the logs on a device. What
passes between the two is plain data, a question one way and an answer back.
taildex defines that data and both ends of the exchange, and tests them
against each other. It does not turn the data into bytes or carry it; that is
the caller's, by whatever it already has.

- A **responder** stands on a session. It holds one filtered view for each
  asker and answers questions about it. It also drives: one call polls the
  session and advances every view.
- A **mirror** stands for one view at the other end. It says where the view
  stands and gives rows, at once and without waiting. A row whose text it
  does not hold comes back empty and is asked for; when the text arrives, the
  mirror says which rows did.

A mirror reports the same three numbers as any view and only changes at its
ends, so whatever draws a view draws a mirror. Its generations are its own:
it starts one when its filter is changed, which empties it at once, and when
the view at the other end turns out to be of another generation.

**There are two questions.** `Look` says who is asking, which filter they
want, what generation they believe the view is at, which rows they want the
text of, and whether they want the record of a row, the counts or the list of
streams. `Leave` says the asker is going. A `Look` says everything that is
wanted every time, so nothing depends on an earlier question having arrived,
and the responder keeps nothing for an asker but its view.

**What is looked at is what is asked for.** A mirror keeps the text of the
rows read last, a thousand by default, and nothing of the rest, so it costs
the same for a view of a hundred rows and of a hundred million. It asks for
the rows that were read and are not held, a block of 64 at a time. While the
end of the view is being read, it also asks for the rows at the end wherever
the end is by then: whoever follows a growing view gets new rows together
with the news that they exist, and sees no empty ones. The end is being read
from the moment a read takes in the view's last row until a question is asked
after reads that all stopped short of it, so a list that sits at the end and
reads nothing, because nothing is new, is still reading the end. A mirror
that holds the end it knows says so and is sent only what has come since, so
a tick with nothing new carries no rows.

**One question is on its way at a time.** The caller asks the mirror for its
next question on every tick; while one is unanswered there is none. So a view
is refreshed once a round trip at most, and a slow wire slows the looking
down without queueing anything.

**What a wire does wrong, and what comes of it.**

| What happens | What comes of it |
| --- | --- |
| A question or its answer is lost | The mirror asks again after a number of ticks, or at once when the caller says the question failed. The new question repeats everything still wanted. |
| A question arrives twice | The view is found under the asker's number and its filter is not applied again, so a view that was filling goes on filling. |
| An older question arrives after a newer one | Its filter is older than the view's and is left alone. |
| An answer arrives late, twice, or after a newer one | It says which asker, which filter and which generation it is of. Rows of the generation the mirror has are taken, and it may move the end forward. Only the answer to the question on its way can start another generation. |
| The responder no longer has the view, or is another responder | The next question makes the view, with the filter the question carries. It is never given the generation the asker says it holds, so the mirror starts over by itself. |
| An asker goes without a word | Its view stays until whoever made the responder drops it. |

**Who is asking.** An asker names itself with a number of its own choosing,
and the responder keeps one view under it. A view is made under that number,
so a question asked twice makes one view. Two askers must not have the same
number at the same time: a number drawn at random will do. Core has no source
of randomness and picks none. A number may be used again once its asker is
gone. The newcomer counts its filters from the start, and the view may have
been left at a filter with a higher number or with the same number: a
responder applies a filter that differs from the view's under the same
number, and a mirror told of a higher number than it ever asked for counts on
from there. Either way the newcomer's filter is the one applied.

**Views nobody looks at.** An asker can vanish without a word, and core reads
no clock, so a responder cannot tell a vanished asker from a quiet one. It
counts instead: for each view, how many drives have gone by since a question
last arrived about it. Whoever made the responder knows how often it drives
and how often an asker should be heard from, and drops the views that have
been quiet too long. A view dropped while its asker lives is made again by
the asker's next question.

**Neither end trusts what comes off a wire.** A responder bounds what one
question can make it do: the rows and the text in one answer, the words in a
filter, the number of views. What is over the limit is refused or left for
the next question. Each view is advanced with a budget of its own, so one
that is searching a whole log for a word takes nothing from another. A mirror
bounds what it keeps and leaves out what it did not ask for: rows outside the
view, rows it neither read nor finds at the end, lists longer than it takes.
A row larger than it keeps is kept as a row that says so.

**Different versions.** Every question and answer carries the number of the
protocol. A responder refuses a question of a protocol it does not speak and
a mirror takes nothing from such an answer. There is one protocol so far, and
no promise yet about how a later one will treat it.

**In one process** a mirror is given the means to have a question answered at
once. Then a row that is read and not held is fetched before the read
returns, and nothing is ever empty. It is the same mirror, the same responder
and the same questions, so what is tested for one is tested for the other.

**What stays true of the text.** A row's text is read from its stream when
the row is asked for. A stream that was cut short since the session last
looked gives what is left of the line, until the next poll finds the stream
changed and starts another generation. A mirror keeps the text it was given
for as long as that generation lasts.

**The responder's limits can be changed while it runs**, and changing them
drops nothing that is held. With fewer views allowed than are held, every
view stays and is answered, and no new asker gets one until fewer are held
than may be. With a smaller filter allowed than a held view has, that asker
is refused from then on, since every question repeats its filter; its view
counts as quiet and goes when the maker drops it. Smaller answers are what
the next answer is.

## A view as a Qt list model

One row of the model is one row of a view, and the model's roles are what a
row says: its text, whether the text is here, its level, which line of which
stream it is, whether it begins its record, whether it was cut, its time, who
it is from, where its message begins, and why it could not be read when it
could not. The model stands on a mirror, so the view may be in this process
or anywhere else and the model is the same.

**The model starts no thread and no timer.** Whoever owns it takes its next
question on a tick and hands it each answer. For a view in the same process
that owner is in the adapter too: an object that stands on a responder and,
on a timer of the thread it lives on, drives the responder and carries every
model's question across and back. Models made by it read straight through to
the responder, so no row of theirs is ever empty, and a model that is
destroyed has its view dropped. While nobody is looking the tick can be
paused; nothing is read meanwhile, and the first tick afterwards is one
insertion however many rows there are by then.

**A tick works for a while when there is something to do.** A log that is
opened has to be read, and a tick that read one budget's worth and then
waited a tenth of a second for the next took a minute and a half over a day
of the flood. So while driving again would still read or look at something,
a tick goes on driving for eight milliseconds and the next follows at once,
with the thread's other events in between; the same day is then in the list
in under two seconds. Once there is nothing to do the ticks are a tenth of a
second apart again. However many drives a tick makes, each model is told
once, at its end.

**A drive is as large as the time allows.** A tick stops driving once it
has worked for eight milliseconds, but one drive is not cut short, and a
budget is counted in bytes and rows: how long a megabyte takes depends on
the caller's formats and matchers. Measured over the flood, a megabyte of a
view's budget took 4 ms for a word, 10 ms for no filter, 15 ms for a plain
pattern through `std::regex` and 213 ms for one that begins with `.*`, which
is a page that answers a key five times a second. So the budget of a drive
follows the time drives take: one that took longer than a tick is to work
is followed by one with half the budget, one that took a quarter of that or
less by one with twice, up to the budget that was set, and work that begins
after a rest begins with a thousandth of it. A slow matcher makes a filter
slow to finish; it does not make the page stutter. Opening a day of the
flood takes what it took, 1.6 s.

**A filter that is set is taken across at once**, by a tick that follows as
the next thing the thread does, and not by whatever is left of a tenth of a
second.

How far apart ticks are, how long one works and how much one drive reads
can each be changed while the ticks run. A longer wait set while a log is
still being read does not hold the reading up: it is the wait of the tick
that finds nothing left to do.

"Something to do" is asked of the responder, and is not the same as "not
caught up". A view whose stream cannot be read has not caught up and never
will, and a model whose filter was refused has no view at all; neither leaves
anything to do, and a tick that kept working for them would work for ever.

**A list is told three things and no others:** rows inserted at the end, rows
removed at the start, and a reset when the view starts another generation.
One answer is at most one of each, however many rows it brought, so a flood
is one insertion a tick.

**Nothing is said from inside a read.** A list is in the middle of reading
when it asks a model for data, and a model that sent a signal there would be
changing under it. Every signal is sent when the owner hands over an answer
or changes the filter. When a read finds a row that is not here, the model
leaves a note for the event loop, and after the read is over it says once
that it wants to ask; an owner that would rather not wait for its next tick
listens for that.

**A row whose text has not arrived** has every role empty but the one that
says whether it is here. When the text comes the model says the row changed,
for the rows the list already had; rows that arrive together with the news
that they exist were never read as empty and are only inserted.

**Rows are the same height.** A row is one line of text, and whoever draws
it should not wrap it: equal rows can be placed by arithmetic, and rows that
have to be measured cannot be a hundred million.

**A Qt Quick list cannot be given all the rows.** It places each item by its
distance in pixels from the top of all the rows, and that distance loses
precision as it grows, as a 32-bit float does. Measured with Qt 6.2.4, a
plain `ListView` of numbered rows 18 pixels high, put at its end, drawing
with OpenGL and in software alike:

| Rows | Distance between rows that should be 18 pixels apart |
| --- | --- |
| up to 1.8 million | 18 |
| 2.5 million | 16 and 20 |
| 4 million | 16 and 24 |
| 8 million | 16 and 32 |
| 16 million | 32: two rows drawn in each place |
| 43.6 million, a day of the flood | 64 |

So the adapter has a second model, the **window**: it stands on the first and has
only the rows that are on the screen, from a first row that whoever draws it
sets. The page draws every row of the window, with no scrolling of its own,
and a scroll bar's position times the number of rows says which row is at
the top. Nothing on the page is ever as tall as the log. A window that
follows the end stays there as rows arrive; moving it away from the end
stops that and moving it back resumes it, as a terminal does. When the
window moves, every row of it is said to have changed, and no row is ever
inserted or removed except at its end, when the view has fewer rows than
fit. What is given up is the list's own pixel-smooth and flicked scrolling:
a window moves by whole rows.

**A window stays on its line when the view starts over.** After another
filter every row number means another row, and a window left at the number
it had, or put back at the view's start, shows somebody a part of the log
they were not reading. A window that follows the end goes on following it.
One that does not remembers which line its first row was, asks the view
where that line is now, and goes there, or to the row after where it would
be when the new view leaves it out. Until the view answers, which for a
view that is filling is when it has come as far as the line, the window has
no rows and says it is seeking: rows of some other part of the view are not
shown meanwhile. The same is offered to whoever kept a line while there was
no window, a page that was closed and is opened again. A view that has
everything and has no such line leaves the window at its start.

**A window keeps its rows until others can take their place.** A view that
starts over has no rows until the other end is heard, and a window that went
empty with it would blink at every filter typed. So when the view of another
filter is about to start over, the window keeps the rows on the screen as
they were, and says it holds them; meanwhile it says nothing about rows, and
its first row and its count of the source's rows are what they were. It lets
them go, in one reset, when the new view has a screen of rows here where the
window goes, or has caught up, or two answers have come, so that a view slow
to fill does not leave the old rows up for long; and at once when the window
is moved, made taller or shorter, put on a line, or told to follow the end.
A view that starts over because the other end has another one is not held:
its rows are gone before the window hears of it.

**More rows than Qt can count.** Qt counts rows in an `int`. A view with more
rows than that is shown up to its first 2,147,483,647, and the model says how
many the view has.

**Names.** The adapter's classes are Qt objects. What Qt or QML calls by
name (overrides, signals, properties, role names) is named as Qt names
things; the rest follows the names used everywhere else here.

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

## What a record is

A line a format takes for the start of a record begins one. A line it does not
carries on the record above it, a stack trace or a message of several lines,
and is as severe as that record, because it belongs to it. Two limits keep
that from running away:

- Only a record a format recognised is carried on, and only up to a number of
  lines (256 unless told otherwise). A line with no such record to join is a
  record by itself. So a stream that never writes a timestamp is one record
  a line, not one record without end. Such a line is as severe as its format
  says a line that begins no record is: the formats built in say nothing and
  it has no level, and a format of the caller's may read one off it, for a
  program whose output outside its logger the caller knows how to read.
- A piece after a cut never begins a record: it is the rest of a line.

This has a consequence worth saying plainly. Output a program prints with no
logger, straight after a line a logger wrote, is taken for more of that
record and is counted at its level. In one stream the two cannot be told
apart, and a stack trace is the case that must work. In the built-in flood
every stamped line is followed by a hundred raw ones, so the flood is five
records a second of 101 lines each; with records limited to 64 lines it would
be 38 records for each stamped line.

The formats built in read no level out of a message. A line saying "error"
somewhere is not an error to them, and nothing infers a stack trace from how
lines look.

The format is shown the beginning of a line, at most 512 bytes, with terminal
escape sequences removed. A level that lies past that is not seen: the line
still begins a record, because its beginning says so, and has no level. What
the index keeps is what the format said of that beginning, and it is the
index a row's level and place in a record come from, not a second reading of
the whole text.

## Text

A line's text is its bytes with terminal escape sequences removed and
anything that is not UTF-8 replaced by U+FFFD, one for each ill-formed
sequence as the Unicode standard recommends. So what is handed out is always
well-formed UTF-8 with no ESC in it. Offsets and lengths in the index stay in
the file's bytes; text is made when a line is fetched.

A cut may fall inside a character, because the index cuts by bytes. The
character goes whole to the piece it began in, which reads the few bytes it
lacks from the next piece, and that piece leaves them out: the texts of the
pieces, one after the other, are the text of the line. An escape sequence a
cut falls inside is not put back together.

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

- **A stream added late could be merged in properly.** Today it joins at the
  end. Starting a new generation instead would put its old rows where their
  times say, at the price of reading every stream again; whether that is
  wanted, and when, is for whoever uses it to say.

## Settled

- **Views can be remote, and the exchange is data.** The index sits beside
  the files, and whoever looks at them may be another process or another
  machine, asking over a wire the caller owns. Three shapes were weighed for
  what the Qt adapter stands on: an interface whose every question takes a
  completion, an interface that is asked without waiting and says "not here
  yet", and questions and answers as plain data with both ends shipped. The
  first makes a model emit signals from inside a read. The second leaves the
  hard part, what to keep, what to ask for and what to make of a late answer,
  to every caller. The third was taken; see
  [Looking from somewhere else](#looking-from-somewhere-else). Sources stay
  local and synchronous.
- **A row whose text has not arrived is an empty row, not a missing one.** A
  mirror's row count follows the view, so a scroll bar is right from the
  first answer, and a row is refreshed when its text comes.
- **No time is kept for a record.** The index is told every record's time at
  the one moment it is known, as the line is read, and hands it on to
  whoever merges; keeping it would cost twice the index for a log where every
  line is a record (4 bytes a record packed, 20 MiB a day on top of 10.5).
  Whatever needs the times again reads the streams again.
- **A session is told where its generations start.** Dropping a session and
  making another is what bounds memory, and somebody may go on looking across
  that with row numbers of the old one in hand. A generation tells the two
  apart only if they do not start at the same one, and core has no clock to
  pick one by, so whoever makes a session says: a counter they keep, or the
  time. Nothing is kept for whoever looks, so a session cannot know that
  nobody is looking any more; dropping an idle one is its maker's business
  too.
- **The index is bounded by how long somebody looks.** An index that runs for
  as long as its stream is written grows without end: 90 MiB for a day of the
  built-in flood. Forgetting the oldest lines would lose the beginning of a
  long run, which is the part most often wanted. So nothing is forgotten, and
  what bounds the memory is the life of the session: make one when somebody
  starts to look, drop it when they stop. That is paid for when a log is
  opened, and opening is fast: a day of the flood, 924 MiB, is in the view 0.7
  seconds after the session was made, 1.0 when the file had been dropped from
  the page cache first, and the first screen can be read after 1 to 4
  milliseconds (one desktop, NVMe; a slower disk is that much slower). Keeping
  only every 64th line start is still there to halve the memory if that is
  ever needed.

## Order of work

| Phase | What | Done when |
| --- | --- | --- |
| 0 (done) | Repository, CI, synthetic logs, a baseline benchmark | CI is green on amd64 and arm64 |
| 1 (done) | Source and LineIndex | Property tests and fuzzing pass; bytes per line and indexing speed are measured and published |
| 2 (done) | Format, the built-in formats, levels and timestamps, record folding, text cleaning | The format tables pass; fuzzing passes |
| 3 (done) | View over one stream, follow, the change summary; then merging streams | Memory under the flood grows only with the line count; a minimal list model accepts the change summary |
| 4 (done) | Filters, counts, incremental rebuild | A text filter finishes in budgeted slices while rows stay readable |
| 5 (done) | The exchange, the Qt adapter and an example program | The models pass Qt's model tester; under the flood the example makes items for a screenful and its memory grows with the index and nothing else |
| 6 (done) | The installed interface, its review, documentation, 0.1.0 | Someone can wire up a log page from the README alone |

## Not planned for the first release

Reusable visual components, a command line product, wire formats, directory
layouts and run detection, retention and rotation, collapsing repeated lines,
regular expression filters, compressed files as sources, a persistent index.

## Measured

On one amd64 desktop, a Release build with GCC 11, the file in the page cache.
Run `taildex-bench-index` and `taildex-bench-naive` for your own.

The first table is the cost of knowing where the lines are and nothing
more. What several streams, filters, mirrors and a page add is in the tables
after it.

On the built-in flood (505 lines a second, 21 bytes a line on average):

| Remembering where the lines are | Bytes a line | A day (43.6 million lines) |
| --- | --- | --- |
| every line as a `std::string` | 56 | 2.3 GiB |
| an 8-byte offset and a flag byte | 9 as sized, 10.1 resident in two growing vectors | 375 to 420 MiB |
| the index (a stride and a flag byte, in packed blocks) | 2.1 by its own count, 2.2 resident | 90 MiB |

On the built-in steady log (60 lines a second, 67 bytes a line), a day is 5.2
million lines and the index of it is 11 MiB, 2.2 bytes a line again: the cost
follows the number of lines, not their length.

A view of several streams costs what their indexes cost and, where their
records interleave, about two bytes a row more: four steady logs written over
the same seconds, which interleave as finely as records can, are 4.4 bytes a
row together, and four floods, whose records are a hundred lines long, 2.1.
Four steady logs of a day each, 1.3 GiB and 20.7 million rows, are in the
view 1.6 seconds after the session is made.

Filling a filtered view over a log that is already in a session, a megabyte
of budget a call:

| A day of | By level | By a word no record has | One in fifty have | One in four have |
| --- | --- | --- | --- | --- |
| the flood, 43.6 million rows, 924 MiB | 0.4 s | 0.7 s | 1.1 s | 1.3 s |
| the steady log, 5.2 million rows, 332 MiB | 0.1 s | 0.2 s | 0.3 s | 0.8 s |

**That is one stream, with no escape sequences in it.** Two other shapes
were measured, six hours of the steady log each, 1.3 million rows a stream:

| | By level | By a word |
| --- | --- | --- |
| One stream | 0.03 s | 0.05 to 0.2 s |
| The same stream with a colour on every line | 0.03 s | 0.7 s |
| Four such streams, their records alternating line by line | 0.1 s | 0.2 to 0.8 s |

A log with colour in it is gone through a record at a time, as every log
was before.

Four streams whose records alternate have four times the rows of one, and
take four times as long by level and by a word that one record in four
has. By a word no record has they take eight times as long: what is left
out at a time is within the run the view is in, so with runs of one line
the view still comes by once for every row, where in one stream it comes by
once for a megabyte. That took three things, each found by measuring. The
lines of each stream's index are kept for each stream: with one stream's
kept at a time they were fetched again, a thousand of them, for every
record, and the four streams took 49 s by a word. A view goes from one run
of the session's timeline to the next as it goes through the rows
(`Timeline::Walk`): every row is a run of its own there, and looking up the
run of each row from nothing was half a microsecond a row, 2.8 s by level.
And the bytes looked through for a word are a stretch of one stream's
lines as its file has them, whatever rows of other streams lie between
them, kept for each stream with the place the words were last found from
it: a stretch that ended where a run did was no stretch at all with runs of
one line, each record's text was read on its own, and a word took 2.0 s.

Setting a filter that lets through no more than the one before, the day of
the flood, against a view made new with the same filter:

| Filter before, and how much it let through | Filter set | Made new | From the one before |
| --- | --- | --- | --- |
| `ms 23`, one row in 550 | `ms 235` | 0.68 s | 0.01 s |
| `ms 2`, one row in 54 | `ms 23` | 0.80 s | 0.41 s |
| `step 22`, one row in five | `at step 22`, the same rows | 3.00 s | 1.77 s |
| `ca`, one row in four | `cam`, the same rows | 1.35 s | 0.88 s |
| `camera`, one row in four | `camera` and `cycle`, one row in 24 | 1.62 s | 1.00 s |
| `camera`, one row in four | `camera` and `zzzz`, none | 0.55 s | 0.55 s |
| errors, one row in 33 | the same | 0.40 s | 0.03 s |

How much faster depends on how little the filter before let through. Over
four streams whose records alternate it is the same or faster too, but for
one case measured: `ca` after `c`, which had let half the rows through,
0.84 s where a view made new takes 0.81 s, since every other row is asked
about in what the filter before left and nothing is saved by it. Where that is little the rows are gone through by
themselves and the rest of the log is not read at all. Where it is much,
going through its records one by one would be slower than looking through
the whole log a stretch at a time, which is several times faster a byte, so
the stretches are still looked through and only the rows are saved: the
view asks, of each run of rows the filter before let through, whether the
run it left out after them is eight times as long. A log with colour in it
is gone through a record at a time whatever is done, and gains the most:
six hours of the steady log by `reading 5` after `reading`, 0.69 s made new
and 0.15 s from the one before, and 0.04 s for the next letter.

A level filter reads no text, only what the index says of each line. A word
filter reads the log again each time the filter is changed, for each view,
but most records lack the word and are never made into lines: the bytes of
whole records, a megabyte at a time, are looked through for each word, and
every record that ends before the place where the last of the words is
first found is left out together. Only the record at that place is gone
through a line at a time. Bytes are not text, and the two differ about a
word in two cases: an escape sequence in the middle of it, which text has
lost, and a word that holds the character text has where bytes were not
UTF-8. A stretch with an escape in it, and a filter with such a word, are
gone through a record at a time as before, at 250 MiB a second; before this
every filter by a word was, and the flood took 3.7 s. While a view is being
filled it may hold the megabyte it is looking through from one call to the
next. With streams whose records alternate each has a stretch kept, and a
stretch is read no longer than the megabyte divided by how many streams
have one: four streams keep two megabytes between them at the most, and
sixty-four under five. Streams the view is not in the middle of take
nothing from it, so a log beside sixty-three quiet ones is filtered as fast
as alone. A view holds none of it once it has looked at everything. With the file dropped
from the page cache first the flood took 1.0 s instead of 0.7 (NVMe; a
slower disk will show).

A matcher is asked about every record the other conditions let through, a
line at a time, so a filter with a matcher and no word is not helped by any
of that. One that only looks for a run of characters in a line took 3.2 s
over the flood: asking a matcher costs little beside making lines into
text, and what one costs is what it does with a line.

Unless its maker says what a record must hold to pass. The example's
matcher of RE2 asks RE2 for that, and over the day of the flood:

| Pattern | Text every match holds | Asked of every record | With the text looked for first |
| --- | --- | --- | --- |
| `zzzz \d+` | `zzzz `, which no record holds | 4.7 s | 0.5 s |
| `camera.*\d+` | `camera`, which one record in four holds | 3.9 s | 1.4 s |
| `(?i)TIMEOUT` | `timeout`, which no record holds | 4.9 s | 0.9 s |
| `\d\d\d\d$` | none | 4.8 s | 4.8 s |

Each is what the same text takes as a filter's word. The third is slower
than its text is rare, as the word `timeout` is, 0.9 s: a word is looked
for by its first letter in either case, and a log is full of the letter t.
The example gives the longest two texts of a pattern and no more. Ten that
every line holds made a pattern that matches nothing a third slower than
asking it of every record, 0.49 s and 0.64 s over six hours of the steady
log; with two it is 0.52 s. Four streams whose
records alternate gain the same: 1.9 s and 0.24 s for the first pattern.
A log with colour on every line does not, since it is gone through a
record at a time and the matcher is still shown every line: there the
text is one more thing looked for, and six hours of the steady log took
0.65 s and take 0.72 s. What a filtered
view holds is small beside the indexes: under a megabyte in every case above,
twice that while it is filled from the filter before, whose choice of rows
it keeps until it has looked as far, and nothing to speak of when it lets
everything through or nothing.

Looking at a view through a mirror, with both ends in one process, over a
day of the flood:

| | |
| --- | --- |
| Until the mirror has the whole log | 1.2 s: 0.7 to read it and 0.4 to fill the view |
| A tick with nothing new | 1.6 microseconds |
| A screen of 40 rows at the end, which the tick brought | 1.1 microseconds |
| A screen of 40 rows after a jump to anywhere | 62 microseconds: a question, one or two blocks of 64 rows read, an answer |
| What the mirror holds | 160 KiB (230 for the steady log, whose lines are longer) |

A view that lets everything through is the same path as one filtered by
level: 0.4 s for the day, and 8 KiB held.

The example program, a page of rows on the adapter, without a screen and
drawing in software:

| | |
| --- | --- |
| A day of the flood, 43.6 million rows, from start to the last row shown | under 2 s |
| Items the page makes for rows | 35, the rows that fit a window 700 pixels high |
| Resident memory with that day open | 145 MiB: 91 for the session and 54 for the program and Qt Quick |
| A log growing by 50,500 lines a second for 45 s | 35 items throughout; 2.4 bytes resident for each new row |

Both the memory and the speed of a view depend on how many streams it has.
A block of the view carries eight bytes for every stream, and the next row is
found by looking at every stream. With every stream writing in step, so that
records alternate line by line:

| Streams | Bytes a row for the view | Rows placed a second |
| --- | --- | --- |
| 4 | 2.2 | 15 million |
| 16 | 2.6 | 11 million |
| 64 | 4.1 | 5.4 million |
| 300 | 12.5 | 1.3 million |

This is made for tens of streams. Hundreds would want the per-stream account
kept every so many blocks and the earliest record found with a heap; neither
is done.

A stream costs about 2 KiB before its first line. While a log is first being
indexed its file source also holds the read buffer, up to 256 KiB; two looks
after the last long read it has given that back. Measured with 100 streams of
3,600 lines: 246 KiB a stream just indexed, 9.5 KiB once idle, of which 7.6
are the index.

- Indexing reads about 2.5 GiB a second, 120 million lines a second, when
  it only finds lines. With a format reading every line into records it reads
  1.3 to 1.5 GiB a second: 68 million lines a second of the flood, 20 million
  of the steady log, whose every line is parsed in full.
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

The check cannot hold the index to the text inside the blind spot described
above, so the script steps around it and counts how often it had to: none in
14,801 advances of random text. The blind spot itself is pinned by a test of
its own, and so is the rewrite it does not cover.

Several streams in one view are held to the order worked out from the whole
of every text at once, by a merge written apart from the one under test, for
any number of streams up to four and any cutting of the reading into polls.
Streams that go on being written are held to what can be promised of them:
every line a row once, each stream in its own order, the view growing only at
its end. The timeline is held to the same order kept a row at a time.

A filtered view is held to its filter applied to all of the session's rows
at once, by a filter written apart from the one under test: 300 rounds of
random streams, filters and budgets, with streams growing, filters changing
and streams replaced along the way. While it fills, a view must be the
beginning of what it will be.

The Qt list model runs under Qt's own checker of item models, which fails
when a model's signals and its answers disagree, in its fatal mode. It is fed
two ways: with the view in the same process, through 3,000 random steps of
streams growing, being cut and replaced, filters changing and ticks of any
budget; and with the view somewhere else, through 4,000 steps across the
wire that loses, repeats and reorders. Each run ends with every row of the
model held to the view's. Thirty-nine bugs planted in the adapter: twenty-eight
caught as the tests stood, nine gaps now tested (a change said across a
reset; an index of a row that is gone; asking to ask a second time; a record
when the view no longer begins at its first row, and past the last row a
model can have; a row remembered from a generation that is gone; saying an
answer was heard; a tick's budget; the names of models), and two in code that
changed nothing, which was removed.

The window runs under the same checker, through 3,000 random steps of its
source changing and of being moved, resized and told to follow, and after
every step it must be the rows of its source from its first row on. Of
thirty-three bugs planted in it and in the tick's working time, twenty-five
were caught as the tests stood, seven showed gaps now tested, and one was in
code that changed nothing.

Every script above has one mirror, one responder and one session, and so
none could see what happens when either end is replaced. A review did: a
mirror that met another responder, on a session that gave out the same
generations, kept the rows of the first; and a mirror that took a name
another had used never had its own filter applied, or was shown the other's
rows under its own. Each has a test that failed first, and the script now
replaces the mirror by a new one of the same name as one of the things that
happen. The same review found a tick that never rested while a model could
not catch up. Twenty-two bugs planted in what mended these: nineteen caught
as the tests stood, three gaps now tested.

No test of a model can see rows drawn in the wrong place. That was found by
running the example on a virtual screen and looking at it, which is now a
rule of the project for anything that is drawn. The example itself is run
without a screen in CI over a log of known length: every line must be a row,
and the page must have made items for a screenful and not for the log.
The session's counts are checked against a recount from the rows at every
step, and must be the same whatever views exist.

A mirror is held against the view it mirrors across a wire that does
everything a wire can do wrong. A script says what happens: lines are
written, a stream is cut or replaced, the responder is driven with some
budget, the filter is changed, rows are read, a question sets out, a question
or an answer arrives (perhaps to arrive again), one is lost, the responder
drops the view, a stranger asks the responder for anything at all. After
every step the mirror must have changed only at its ends, and every row it
gives must be a row a view of those streams had at that number. Once the wire
is made to behave and all is quiet, the mirror must stand where a view with
its filter stands and every row read through it must be that view's. A second
script hands a mirror answers that were made up, well formed or not; there
nothing can be said of their truth, so what is held is that it changes only
at its ends, keeps no more than it said it would, gives nothing unsafe to
use, and gives for a row only a text it was told for that row. Both scripts
are run by a random number generator in the test suite and by libFuzzer in
CI. The fuzzer's first nine seconds showed that the second script asked too
much: that a row always read the same. A mirror that let a row go and is
then told another text for it cannot know.

A hundred bugs were planted in the responder and the mirror. Eighty-five
were caught as the tests stood. Eleven showed a gap that now has a test (a
mirror that had left still took answers; which block is asked for first; a
record that does not hold its row; a list of streams from a late answer;
where a mirror reads after starting over; rows asked for that nobody read;
the fewest rows kept; one row lacking at the end; reads remembered past a
question, or past a new filter; a read of no rows counted as a read). Four
were in code that changed nothing, which was removed or written so that it
does.

Two things were found by neither the tests nor the planting. The benchmark
showed a tick with nothing new costing 59 microseconds, because the rows at
the end were sent again every time. And fourteen million random scripts, run
by hand, found a mirror giving a record whose first rows had since gone from
the view; the six hundred in the suite had not.

Each built-in format is held to a table of lines and what they say. The lines
were written by the loggers themselves (Python 3.10 `logging`, spdlog 1.9.2,
rcutils 5.1) running a few made-up messages, and the times expected of them
are the ones the loggers reported or Python's `datetime` gives: the table does
not come from the parser it tests, nor from `taildex-loggen`, which was
written from the same beliefs. What replacing ill-formed UTF-8 should give
comes from Python's decoder and the Unicode standard's own example.

Which lines begin a record and how severe each is are part of the property
the index is held to, checked with a format made for the scripts. Two more
fuzz targets hold the formats (nothing they say lies outside the line) and
the cleaning (no escape left, well-formed, and unchanged by cleaning again).
Twenty-three bugs planted in the formats, the timestamps, the cleaning and
the record folding were each caught by a test.

Matchers are held three ways. The view's property test knows two of its
own, one that decides line by line and one that can only decide at a
record's end, and its independent filter says what each lets through, the
record that may still grow included. The exchange script plays filters with
matchers that are known, unknown and refused. And what a matcher or its
maker throws is thrown in tests: the view empties and says so, and so does a
model. Thirty-three bugs planted in all of it: thirty-one caught as the
tests stood, and two gaps now tested (a matcher shown lines after it had
passed, while words were still looked for; a filter taken for the same one
when only the matcher's name differs).

A soak of random scripts found what none of that had: a mirror refused its
filter and still holding rows, of a view another asker had left under its
name. Until refusals of a filter existed, the next answer always put that
right. A mirror that is refused now empties. Six million scripts held
afterwards.

The example matcher was run against what a stranger might send. It was
first made of the standard library's regular expressions: a pattern such as
`(a*)*b` kept them busy without end on a line of 256 characters, and `.*x`
ran them out of stack on a line of 32,000, which is what a line may be. It
is made of RE2 now, which takes time in proportion to the text, and the
consumer check runs both of those against it.

Leaving records out a stretch at a time is held by the view's property
test, whose lines now have escape sequences in the middle of words, bytes
that are not UTF-8 and letters that are not ASCII, and whose budgets are
now and then large enough to take records together. Sixteen bugs planted in
it and in the search under it: eleven caught as the tests stood, two gaps
now tested (bytes looked through and not paid for; the later lines of a
record that passed left out with what follows), two in code that changed
nothing, which was removed, and one that only made it slower. A test also
found that the megabyte looked through was kept by a view that had done
with it: a string assigned an empty one keeps its room.

Going from run to run, and a stretch for each stream, are held by a
property test of the walk against the order kept a row at a time, with the
timeline growing and cleared between questions, and by views of streams
written to in turn. Thirty-one bugs planted in the two: twenty caught as
the tests stood, one gap now tested (every stream keeping a megabyte),
three conditions that changed nothing, which were removed or made simpler,
and six that made it slower and no different, which no test sees. One more
no test tells from the code as it is: a stretch that takes lines the index
has and the session has not yet made rows of, which would go wrong only if
a session held back a part of a record, and no test makes one do that.

What only makes it slower is held by measuring, each time, every shape
there is a number for above against the build before, the best of five
runs. That found two things here that no test did. The stretch was at first
a share of the megabyte for every stream of the session, and a log beside
sixty-three quiet ones took half as long again by a word. And looking up
what the index says of a line, which is done for every line, had grown past
what the compiler puts in place of a call: a tenth slower for one stream.
It is a few lines now, with the fetching apart.

Filling a view from what the filter before let through is held by the
same property test, whose filters are now most often the one there is with
a little changed: a letter more on a word, a word more, a level less, a
stream left out, a matcher added, and what only looks like those, a letter
less, another argument, a level more. The view must still be what a view
made new would be. How much is looked at is held by counting calls of a
fixed budget against a view made new. Twenty-one bugs planted: sixteen
caught, four of those by tests added for them (a matcher kept and a word
added; leaving out not paid for; only the latest filter before kept; bytes
kept where the filter before let little through). One was not caught and
looked as if it changed nothing, a view filled from a filter that could not
be applied: a matcher nobody gave leaves everything out, and so does the
same filter set again. A review found where it does not hold: after a
matcher threw, the view leaves the later rows out without asking any
matcher, and the same filter set again has to ask one. That is tested now.
Two only make it slower. Two no test tells
from the code as it is: what a view remembers of the record it is at is
forgotten when rows are left out from before, and rows left out from
before never come after a record that is still open. The property test was
run for 1.2 million scripts by hand. The first measurement found what no
test had: where the filter before let much through, giving up the stretch
being looked through for each few rows and reading it again made the view
twice as slow as one made new. A stretch that is kept is now gone on with.

Text a record must hold is held by the view's property test, which has
two more matchers: one whose maker says what the matcher looks for, and one
that passes every record and whose maker says more than that, so that what
the view holds it to is all that decides. Their arguments are in both
cases, and among them the character put where bytes were not text and a
part of it. Seven bugs planted: five caught as the tests stood, one gap now
tested (only the first of several texts looked for), and one that changes
nothing, text kept for a filter that already shows nothing. The view's
property test was run for 600,000 scripts more by hand.

What the example takes from RE2 as such text is held against RE2 itself
(`examples/matcher/required_text_check.cpp`, run by the consumer check):
twenty thousand patterns made of alternation, parts that may be absent,
folded case, classes, anchors and letters that are not ASCII, each against
lines made of the same words, and every line a pattern matches must hold
the text given for the pattern, and no more than two may be given. Each
safeguard of the example was taken
out in turn to see the check fail: runs of ASCII only, "k" and "s" where
case may fold, the atoms that are not needed left in, each of the three
signs that a pattern may match more than ASCII, and the two at the most. One did not fail and
was dropped: RE2 does not make the dotted capital I into "i".

Two things the benchmark's own words did not show, and a review did. Looking
for a word cost the rest of the megabyte each time when the word's first
letter, written the other way, was nowhere near: a common word in lower case
took 8 s over the steady log where it had taken 2. It is looked for a piece
at a time now, pieces that double, so that finding a word costs the distance
to it, and the benchmark has such a word. And a word that is not UTF-8
itself can be a part of the character text has where bytes were not: such a
filter gave one view a little at a time and another all at once. It goes the
old way now, and the property test has such words.

The README tells a page how to know that everything has been read: a tick
that leaves nothing to do. What it promises of that moment is a test: with a
stream read a little at a time and a filter set meanwhile, and again with a
filter set when all was quiet, the model then holds all of its view and a
page that reads the counts each time the model has heard holds the last
ones. Three bugs planted against it were caught.

The budget that follows the time has four tests, with a matcher that
takes fifty microseconds over a line by the clock, so that it is as slow in
a checked build as in any. Five bugs planted in it: two caught as the tests
first stood, and three gaps now tested (a long drive not followed by a
smaller one, a budget that never grew back, a budget of nothing made into
one).

The interface is held from outside; see [The interface](#the-interface).
The check was shown to fail with a header under `include/` that included one
under `src/`, which the build of taildex itself does not notice, and the
page's part of it with a name misspelt in its QML. The code the README shows
is held, line for line, to the example files it names, which that check
builds and runs.

Benchmarks use `taildex-loggen`; no recorded log is ever checked in.
