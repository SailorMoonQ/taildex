// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// exchange.h - what is said between whoever looks at a view and whoever
// holds it.
//
// The streams and their index are in one place; whoever looks at them may be
// in another process or on another machine. What passes between the two is
// the plain data in this file: a Question one way, an Answer back. taildex
// does not turn them into bytes or carry them. That is the caller's, by
// whatever it already has: a socket, an HTTP route, or nothing at all when
// both ends are in one process.
//
// The two ends are taildex's:
//
//   Responder (responder.h)   beside the session. It holds one View for each
//                             asker and answers questions about it.
//   ViewMirror (mirror.h)     beside whoever looks. It says where the view
//                             stands and gives rows without ever waiting;
//                             what it does not hold yet it asks for.
//
// WHAT IS ASKED. There are two questions.
//
//   Look    "This is who I am and the filter I want. Here is what I am
//           looking at; tell me where the view stands, and give me these."
//           It says everything the asker wants each time it is asked, so
//           none of it depends on an earlier question having arrived.
//   Leave   "I am going." The responder drops the asker's view.
//
// WHO IS ASKING. An asker names itself with a number of its own choosing,
// AskerId, and the responder keeps one view under that number. Two askers
// must not have the same number at the same time: they would share a view
// and each would undo the other's filter. A number drawn at random when the
// asker is made will do; taildex has no source of randomness and does not
// pick one.
//
// A number may be used again by a later asker, once the earlier one is gone.
// The later one counts its filters from the start, and the view may have
// been left at a filter with a higher number, or with the same number and
// another filter. Both are told apart: a responder applies a filter that
// differs from the view's under the same number, and a mirror told of a
// higher number than it ever asked for counts on from there. What cannot be
// told apart is an answer still on its way to the earlier asker, which the
// later one may take for its own until its next answer comes.
//
// WHICH FILTER. The asker counts its filters: filter_serial goes up by one
// each time it wants another. The responder applies a filter when its serial
// is higher than the one the view has, and every answer says which serial
// the view it describes has.
//
// WHAT CAN GO WRONG ON THE WAY, and what comes of it:
//
//   A Look is lost, or its answer is.
//       The asker asks again. A Look repeats everything that is still wanted,
//       so nothing has to be remembered about the lost one. A view is made
//       under the asker's number, so asking twice makes one view.
//   A Look arrives twice.
//       The second finds the view and its filter as the first left them and
//       is answered the same way. A filter is not applied again, so a view
//       that was filling goes on filling.
//   An older Look arrives after a newer one.
//       Its filter_serial is lower than the view's and its filter is left
//       alone. It is answered with the view as it is.
//   An answer arrives late, twice, or after a newer one.
//       It says which asker, which filter_serial and which generation it is
//       of. The mirror takes from it only what belongs to the view it now
//       has; see mirror.h.
//   The responder no longer has the asker's view: it was dropped because the
//   asker had been quiet, or the responder is a new one.
//       The next Look makes it again with the filter the Look carries. It is
//       never given the generation the Look says the asker holds, whatever
//       numbers the responder's session gives out, so the mirror starts over
//       by itself.
//   A Leave is lost.
//       The view stays until the responder's maker drops it for being quiet.
//   A Look arrives after the asker's Leave.
//       It makes a view nobody looks at, which goes the same way.
//
// BOTH ENDS TAKE WHAT COMES FROM A WIRE, so neither trusts it. The responder
// bounds what one question can make it do (ResponderOptions) and refuses what
// is over. The mirror bounds what it keeps (MirrorOptions) and leaves out
// what it did not ask for.
//
// THE NUMBER OF THE PROTOCOL is in every Question and Answer. The two ends
// may be different versions of taildex. A responder refuses a question of a
// protocol it does not speak, and a mirror takes nothing from an answer of
// one. This is protocol 3. Protocol 2 had no streams chosen by name in a
// filter and no question about where a line is; protocol 1 had no matcher in
// a filter and no detail in a refusal. Neither is spoken any more.
//
// WHAT A PROTOCOL FIXES is what the two ends must agree on to understand
// each other: which fields a Question and an Answer have and what each
// means, and the numbers of the enumerations that cross (Level,
// SourceCondition, Wanted, Refusal), which is why those are written out.
// How the fields are laid out in bytes is not taildex's and not fixed by it:
// both ends of one wire are written by whoever owns the wire. A field added,
// removed or given another meaning is another protocol.
//
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "taildex/rows.h"

namespace taildex {

inline constexpr std::uint32_t kProtocol = 3;

using AskerId = std::uint64_t;

struct RowRange {
    std::uint64_t first_row = 0;
    std::uint64_t row_count = 0;
};

inline bool operator==(const RowRange& a, const RowRange& b) {
    return a.first_row == b.first_row && a.row_count == b.row_count;
}

enum class Wanted { kNo = 0, kYes = 1 };

struct Look {
    AskerId asker = 0;

    // The filter the asker wants, and which of its filters that is.
    std::uint64_t filter_serial = 0;
    Filter filter;

    // The generation the asker believes the view is at; `rows` and
    // `record_of` are row numbers of it. Zero when it knows of none.
    std::uint64_t generation = 0;
    // Rows it wants the text of.
    std::vector<RowRange> rows;
    // As many rows at the end of the view as this, wherever the end is when
    // the question is answered. Whoever follows a growing view gets the new
    // rows together with the news that they exist.
    std::uint64_t rows_at_end = 0;
    // But none before this row, when the question is of the view's
    // generation: the asker holds the rows from here to the end it knows, and
    // wants only what has come since.
    std::uint64_t rows_at_end_from = 0;
    // A row whose record it wants the extent of.
    std::optional<std::uint64_t> record_of;
    // A line it wants the row of, in the view as it is when the question is
    // answered. Not a number of any generation: a line is the same line
    // whatever the filter, which is what lets an asker find again, in a view
    // that started over, the line it was looking at.
    std::optional<LineOfStream> row_of;

    Wanted counts = Wanted::kNo;
    Wanted streams = Wanted::kNo;
};

struct Leave {
    AskerId asker = 0;
};

struct Question {
    std::uint32_t protocol = kProtocol;
    // The asker's own number for the question. Its answer carries the same.
    std::uint64_t id = 0;
    std::variant<Look, Leave> what;
};

// The record a row is in.
struct RecordFound {
    std::uint64_t row = 0;
    RecordRows record;
};

// Where a line is among the view's rows.
struct LineFound {
    LineOfStream line;
    RowOfLine where;
};

// The answer to a Look.
struct Seen {
    AskerId asker = 0;
    // Which of the asker's filters the view has.
    std::uint64_t filter_serial = 0;
    // Where the view stood when the question was answered.
    ViewState state;
    // Rows of state.generation, each inside the view as `state` has it, in no
    // promised order. Fewer than were asked for when the answer would have
    // been too large; the asker asks for the rest.
    std::vector<Row> rows;
    // Absent when the row asked about is not in the view.
    std::optional<RecordFound> record;
    // A row of state.generation. Absent when the view has not come to the
    // line asked about, which a view that is still filling may yet.
    std::optional<LineFound> line;
    std::optional<Counts> counts;
    std::optional<std::vector<StreamState>> streams;
};

// The answer to a Leave.
struct Left {
    AskerId asker = 0;
};

enum class Refusal {
    // The question is of a protocol the responder does not speak.
    kUnknownProtocol = 0,
    // The responder holds as many views as it may, and this asker has none.
    kTooManyViews = 1,
    // The filter has more words, streams or stream names, or a longer word,
    // stream name, matcher name or matcher argument, than the responder
    // takes.
    kFilterTooLarge = 2,
    // The filter names a matcher the session was not given.
    kUnknownMatcher = 3,
    // The filter's matcher does not take the argument; `detail` is what its
    // maker said.
    kBadMatcherArgument = 4,
    // The filter's matcher threw while it was filling the view, which is
    // empty now; `detail` is what it threw. Asked with another filter, or
    // with the same one counted as a later one, the view is filled again.
    kMatcherFailed = 5,
};

struct Refused {
    Refusal why = Refusal::kUnknownProtocol;
    // More about why, for a person to read, when there is more. Text from
    // the other end: shown, never acted on.
    std::string detail;
};

struct Answer {
    std::uint32_t protocol = kProtocol;
    // The id of the question it answers.
    std::uint64_t id = 0;
    std::variant<Seen, Left, Refused> what;
};

}  // namespace taildex
