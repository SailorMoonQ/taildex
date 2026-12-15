// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "support/bad_wire.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "session/exchange.h"
#include "session/responder.h"

namespace taildex::testing {
namespace {

// The most that is on its way in one direction. What is sent past that
// pushes the oldest off, which is lost.
constexpr std::size_t kMostOnTheWay = 8;

}  // namespace

BadWire::BadWire(session::Responder& responder) : responder_(responder) {}

void BadWire::Send(session::Question question) {
    questions_.push_back(std::move(question));
    if (questions_.size() > kMostOnTheWay) questions_.pop_front();
}

void BadWire::DeliverQuestion(std::size_t place, Again again) {
    if (questions_.empty()) return;

    const std::size_t at = place % questions_.size();
    answers_.push_back(responder_.Reply(questions_[at]));
    if (answers_.size() > kMostOnTheWay) answers_.pop_front();

    if (again == Again::kNo) questions_.erase(questions_.begin() + static_cast<std::ptrdiff_t>(at));
}

std::optional<session::Answer> BadWire::DeliverAnswer(std::size_t place, Again again) {
    if (answers_.empty()) return std::nullopt;

    const std::size_t at = place % answers_.size();
    session::Answer answer = answers_[at];
    if (again == Again::kNo) answers_.erase(answers_.begin() + static_cast<std::ptrdiff_t>(at));

    return answer;
}

std::optional<std::uint64_t> BadWire::LoseQuestion(std::size_t place) {
    if (questions_.empty()) return std::nullopt;

    const std::size_t at = place % questions_.size();
    const std::uint64_t id = questions_[at].id;
    questions_.erase(questions_.begin() + static_cast<std::ptrdiff_t>(at));
    return id;
}

void BadWire::LoseAnswer(std::size_t place) {
    if (answers_.empty()) return;

    answers_.erase(answers_.begin() + static_cast<std::ptrdiff_t>(place % answers_.size()));
}

std::vector<session::Answer> BadWire::DeliverEverything() {
    while (!questions_.empty()) DeliverQuestion(0, Again::kNo);

    std::vector<session::Answer> answers(answers_.begin(), answers_.end());
    answers_.clear();
    return answers;
}

std::size_t BadWire::QuestionsOnTheWay() const { return questions_.size(); }

std::size_t BadWire::AnswersOnTheWay() const { return answers_.size(); }

}  // namespace taildex::testing
