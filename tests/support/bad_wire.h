// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// bad_wire.h - what carries questions to a responder and answers back, as
// badly as a wire can.
//
// A question that is sent is on its way until the test says what becomes of
// it: it arrives, it arrives and is still on its way (so it will arrive
// twice), or it is lost. An answer likewise. The test picks which one by its
// place in the queue, so anything can overtake anything.
//
// The wire does nothing by itself and draws no random numbers. Whoever drives
// it decides, from a seed or from a fuzzer's bytes, and the same decisions
// give the same run.
//
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

#include "session/exchange.h"
#include "session/responder.h"

namespace taildex::testing {

// Whether what arrived stays on the wire, to arrive once more.
enum class Again { kNo, kYes };

class BadWire {
 public:
    // `responder` is borrowed.
    explicit BadWire(session::Responder& responder);

    void Send(session::Question question);

    // The question at `place` reaches the responder and its answer sets out.
    // `place` is taken modulo how many are on their way; nothing happens when
    // none is.
    void DeliverQuestion(std::size_t place, Again again);

    // The answer at `place` arrives: it is handed back for the caller to
    // give to whoever asked. Nothing when none is on its way.
    [[nodiscard]] std::optional<session::Answer> DeliverAnswer(std::size_t place, Again again);

    // The question at `place` is lost. Its id, so that a test can tell the
    // asker, as a caller that saw a request fail would.
    std::optional<std::uint64_t> LoseQuestion(std::size_t place);

    void LoseAnswer(std::size_t place);

    // Every question on its way arrives, in the order sent, and then every
    // answer: the answers, in the order they set out.
    [[nodiscard]] std::vector<session::Answer> DeliverEverything();

    [[nodiscard]] std::size_t QuestionsOnTheWay() const;
    [[nodiscard]] std::size_t AnswersOnTheWay() const;

 private:
    session::Responder& responder_;
    std::deque<session::Question> questions_;
    std::deque<session::Answer> answers_;
};

}  // namespace taildex::testing
