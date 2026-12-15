// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "taildex/qt/local_views.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <optional>

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include "taildex/exchange.h"
#include "taildex/qt/view_list_model.h"
#include "taildex/responder.h"

namespace taildex::qt {

LocalViews::LocalViews(Responder& responder, QObject* parent)
    : LocalViews(responder, LocalViewsOptions{}, parent) {}

LocalViews::LocalViews(Responder& responder, const LocalViewsOptions& options, QObject* parent)
    : QObject(parent), responder_(responder), options_(options), next_asker_(options.first_asker) {
    timer_.setInterval(options_.tick);
    connect(&timer_, &QTimer::timeout, this, &LocalViews::Tick);
}

LocalViews::~LocalViews() {
    for (const QPointer<ViewListModel>& model : models_) {
        if (model) responder_.Drop(model->Asker());
    }
}

ViewListModel* LocalViews::NewModel(QObject* parent) {
    const AskerId asker = next_asker_++;
    // The responder and not this object: a model may outlive its maker.
    Responder& responder = responder_;
    const AnswerNow answer_now = [&responder](const Question& question) {
        return responder.Reply(question);
    };

    auto* model = new ViewListModel(asker, options_.mirror, answer_now, parent);
    connect(model, &QObject::destroyed, this, [this, asker] { Forget(asker); });
    // Somebody is waiting to see what a filter they just set shows: the
    // tick that takes it across is the next thing this thread does, not
    // whatever is left of a wait.
    connect(model, &ViewListModel::filterSet, this, [this] {
        if (timer_.isActive()) timer_.start(std::chrono::milliseconds(0));
    });
    models_.emplace_back(model);
    return model;
}

void LocalViews::Start() { SetTicking(Ticking::kRunning); }

void LocalViews::SetTicking(Ticking ticking) {
    switch (ticking) {
        case Ticking::kRunning:
            timer_.start();
            return;
        case Ticking::kPaused:
            timer_.stop();
            return;
    }
}

void LocalViews::SetBudget(const DriveBudget& budget) {
    options_.budget = budget;
    budget_halvings_ = 0;
}

void LocalViews::SetTick(std::chrono::milliseconds tick) {
    options_.tick = tick;

    // While something is behind the timer runs with no wait at all, and the
    // tick that finds nothing left to do puts the new wait in.
    const bool is_waiting_its_turn = timer_.intervalAsDuration() != std::chrono::milliseconds(0);
    if (is_waiting_its_turn) timer_.setInterval(tick);
}

void LocalViews::SetWorkFor(std::chrono::milliseconds work_for) { options_.work_for = work_for; }

DriveBudget LocalViews::BudgetOfADrive() const {
    // A budget of nothing stays nothing; any other is at least one.
    const auto cut = [this](std::size_t whole) { return whole == 0 ? whole : std::max<std::size_t>(whole >> budget_halvings_, 1); };
    return DriveBudget{cut(options_.budget.poll_bytes), cut(options_.budget.view_units)};
}

void LocalViews::DriveOnce() {
    QElapsedTimer driving;
    driving.start();
    responder_.Drive(BudgetOfADrive());
    const std::chrono::nanoseconds took(driving.nsecsElapsed());

    // A budget is counted in bytes and rows, and what a byte costs is not
    // known beforehand: a format or a matcher of the caller's may be slow. So
    // a drive that took longer than a tick is to work is given half as much
    // next time, and one that took a quarter of that or less twice as much,
    // up to the budget that was set.
    if (options_.work_for <= std::chrono::milliseconds(0)) return;

    if (took > options_.work_for) {
        budget_halvings_ = std::min(budget_halvings_ + 1, kMostBudgetHalvings);
    } else if (took * 4 <= options_.work_for && budget_halvings_ > 0) {
        --budget_halvings_;
    }
}

void LocalViews::Tick() {
    QElapsedTimer worked;
    worked.start();

    // After a rest nothing is known of what the work to come costs: another
    // filter may have been set, with a matcher a thousand times slower. So
    // it begins with the least, and fast drives double it in no time.
    if (has_rested_ && options_.work_for > std::chrono::milliseconds(0)) budget_halvings_ = kMostBudgetHalvings;

    DriveOnce();
    while (!responder_.HasNothingToDo() && worked.elapsed() < options_.work_for.count()) DriveOnce();
    TellTheModels();

    // A question may have made a view or brought another filter, so this is
    // asked after the models were told. Something to do: the next tick
    // follows the thread's other events. Nothing: it waits its turn.
    has_nothing_to_do_ = responder_.HasNothingToDo();
    has_rested_ = has_nothing_to_do_;
    const std::chrono::milliseconds next = has_nothing_to_do_ ? options_.tick : std::chrono::milliseconds(0);
    if (timer_.intervalAsDuration() != next) timer_.setInterval(next);

    emit ticked();
}

bool LocalViews::HasNothingToDo() const { return has_nothing_to_do_; }

void LocalViews::TellTheModels() {
    const auto is_gone = [](const QPointer<ViewListModel>& model) { return model.isNull(); };
    models_.erase(std::remove_if(models_.begin(), models_.end(), is_gone), models_.end());

    for (const QPointer<ViewListModel>& model : models_) {
        const std::optional<Question> question = model->TakeQuestion();
        if (question) model->Accept(responder_.Reply(*question));
    }
}

void LocalViews::Forget(AskerId asker) { responder_.Drop(asker); }

}  // namespace taildex::qt
