// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// matcher.h - a caller's own way of saying which records a filter shows.
//
// A Filter (rows.h) chooses records by level, by stream and by words. A
// caller that wants another rule of the text, a regular expression, a field
// of a structured line, anything, writes a Matcher. It joins the other three
// conditions: a record is shown when all of them hold.
//
// HOW ONE IS NAMED. A filter is plain data, because it crosses a wire, and
// code does not. So a matcher is given to the session under a name
// (Session::AddMatcher), and a filter says which one it wants by that name,
// with one string of argument for it: the pattern, the field. The matcher
// runs beside the session, where the text is, wherever the filter came from.
//
// WHAT IT IS ASKED. One record at a time, a line at a time, in order:
//
//   Begin()            a record begins
//   Take(line)         its next line, as a row's text is: escape sequences
//                      removed, well-formed UTF-8. True means the record
//                      passes, and no more of its lines are shown.
//   PassesAtItsEnd()   the record has no more lines and no line made it
//                      pass. True means it passes as a whole.
//
// A PASS IS FOR GOOD. A view only changes at its ends: a record that is in
// it stays. So a matcher says "passes" from Take() only when no later line
// could change that. A rule about the whole record ("no line says X", "at
// least three lines") answers false to every Take() and decides in
// PassesAtItsEnd(). The last record of a view may still grow, so it is asked
// that only once another record follows it; until then it is not shown.
//
// IT MUST BE A READING OF THE TEXT AND NOTHING ELSE. The same lines give the
// same answers, whenever and however often they are shown. A view is filled
// a budget at a time, filled again after a stream is replaced, and a second
// view of the same filter must be the same view. A matcher that looked at a
// clock or a counter would make views that disagree with themselves. It is
// used from the thread the session is used from.
//
// IT SHOULD NOT THROW. taildex gives errors as values, and so should a
// matcher's maker: an argument it does not take is MatcherMade::error. What
// is thrown all the same, by a maker or by a matcher, is caught. A maker that
// throws has refused its argument. A matcher that throws has failed: the
// view it was filling empties, in another generation, shows nothing more,
// and says so (View::Problem, and across a wire a refusal). It is not asked
// again until the filter is set again.
//
// THE ARGUMENT MAY COME FROM ANYWHERE. When filters arrive over a wire, the
// argument is whatever the other end sent, and it is handed to the caller's
// code. A responder bounds its length and nothing else. A matcher that can
// be made to run for ever or to exhaust the stack by a chosen pattern, as a
// backtracking regular expression engine can, has to be bounded where it is
// made.
//
// WHAT IT COSTS is the caller's: a matcher is shown every line of every
// record that the other conditions let through, until it says the record
// passes. The view counts the bytes it reads towards its budget, not the
// time a matcher takes over them.
//
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace taildex {

class Matcher {
 public:
    virtual ~Matcher() = default;

    Matcher(const Matcher&) = delete;
    Matcher& operator=(const Matcher&) = delete;

    virtual void Begin() = 0;
    [[nodiscard]] virtual bool Take(std::string_view line) = 0;
    // A matcher that decides line by line has nothing to add at the end.
    [[nodiscard]] virtual bool PassesAtItsEnd() { return false; }

 protected:
    Matcher() = default;
};

// What a maker made of an argument: a matcher, or why it could not.
struct MatcherMade {
    std::unique_ptr<Matcher> matcher;
    // Not empty when the argument is not one the matcher takes (a pattern
    // that does not compile); `matcher` is then empty.
    std::string error;
};

// Makes a matcher for one view from the argument its filter carries. Called
// once for each view and each change of its filter, and once more to see
// whether an argument is good before a view is made for it. It may hand out
// neither a matcher nor an error; that too is an argument refused.
using MatcherMaker = std::function<MatcherMade(std::string_view argument)>;

}  // namespace taildex
