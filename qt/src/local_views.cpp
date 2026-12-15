// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "taildex/qt/local_views.h"

#include <algorithm>
#include <chrono>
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

void LocalViews::SetBudget(const DriveBudget& budget) { options_.budget = budget; }

void LocalViews::SetTick(std::chrono::milliseconds tick) {
    options_.tick = tick;

    // While something is behind the timer runs with no wait at all, and the
    // tick that finds nothing left to do puts the new wait in.
    const bool is_waiting_its_turn = timer_.intervalAsDuration() != std::chrono::milliseconds(0);
    if (is_waiting_its_turn) timer_.setInterval(tick);
}

void LocalViews::SetWorkFor(std::chrono::milliseconds work_for) { options_.work_for = work_for; }

void LocalViews::Tick() {
    QElapsedTimer worked;
    worked.start();

    responder_.Drive(options_.budget);
    while (!responder_.HasNothingToDo() && worked.elapsed() < options_.work_for.count()) {
        responder_.Drive(options_.budget);
    }
    TellTheModels();

    // A question may have made a view or brought another filter, so this is
    // asked after the models were told. Something to do: the next tick
    // follows the thread's other events. Nothing: it waits its turn.
    has_nothing_to_do_ = responder_.HasNothingToDo();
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
