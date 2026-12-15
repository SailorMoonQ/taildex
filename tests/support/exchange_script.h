// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// exchange_script.h - a mirror held against the view it mirrors, across a
// wire that does everything a wire can do wrong.
//
// A SCRIPT is a string of bytes read as things that happen: lines are written
// to two streams, a stream is cut short or replaced, the responder is driven
// with some budget, the filter is changed, rows are read through the mirror,
// a question sets out, a question or an answer arrives (perhaps to arrive
// again), one is lost, the responder drops the mirror's view as if it had
// been quiet too long, the mirror is replaced by a new one of the same name,
// a stranger asks the responder for anything at all.
//
// RunExchangeScript holds, after every step:
//
//   - the mirror only changed at its ends: within one of its generations its
//     end never moved back, and a row it once gave never read differently;
//   - every row it gives is a row some view of these streams has had at that
//     number, under one of the filters in play;
//   - what a stranger is answered obeys the responder's limits and lies
//     inside the view the answer describes.
//
// And at the end, once the wire is made to behave and everything has gone
// quiet: the mirror stands where a view with its filter stands, and every
// row read through it is that view's row.
//
// RunMirrorScript is the other half. There the mirror is alone and the
// answers are made up from the script, well formed or not, about its view or
// not. Nothing can be said about their truth, so what is held is what a
// mirror owes whatever it is told: it only changes at its ends, it keeps no
// more than it said it would, what it gives is safe to use, and the text it
// gives for a row is one it was told for that row. Not that a row always
// reads the same: a mirror that let a row go and is told another text for it
// cannot know.
//
// Any bytes are a script, so each check is a property test fed by a random
// number generator and a fuzz target fed by libFuzzer.
//
#include <string>
#include <string_view>

namespace taildex::testing {

// Empty when every check held, otherwise which one did not.
[[nodiscard]] std::string RunExchangeScript(std::string_view script);
[[nodiscard]] std::string RunMirrorScript(std::string_view script);

}  // namespace taildex::testing
