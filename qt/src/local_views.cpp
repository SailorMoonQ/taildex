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

#include "session/exchange.h"
#include "session/responder.h"
#include "taildex/qt/view_list_model.h"

namespace taildex::qt {

LocalViews::LocalViews(session::Responder& responder, QObject* parent)
    : LocalViews(responder, LocalViewsOptions{}, parent) {}

LocalViews::LocalViews(session::Responder& responder, const LocalViewsOptions& options, QObject* parent)
    : QObject(parent), responder_(responder), options_(options), next_asker_(options.first_asker) {
    timer_.setInterval(options_.tick);
    connect(&timer_, &QTimer::timeout, this, &LocalViews::Tick);
}

ViewListModel* LocalViews::NewModel(QObject* parent) {
    const session::AskerId asker = next_asker_++;
    const session::AnswerNow answer_now = [this](const session::Question& question) {
        return responder_.Reply(question);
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

void LocalViews::SetBudget(const session::DriveBudget& budget) { options_.budget = budget; }

void LocalViews::Tick() {
    QElapsedTimer worked;
    worked.start();

    caught_up_ = DriveOnce();
    while (!caught_up_ && worked.elapsed() < options_.work_for.count()) caught_up_ = DriveOnce();

    // Behind: the next tick follows the thread's other events. Caught up:
    // it waits its turn.
    const std::chrono::milliseconds next = caught_up_ ? options_.tick : std::chrono::milliseconds(0);
    if (timer_.intervalAsDuration() != next) timer_.setInterval(next);

    emit ticked();
}

bool LocalViews::IsCaughtUp() const { return caught_up_; }

bool LocalViews::DriveOnce() {
    bool caught_up = responder_.Drive(options_.budget).caught_up;

    const auto is_gone = [](const QPointer<ViewListModel>& model) { return model.isNull(); };
    models_.erase(std::remove_if(models_.begin(), models_.end(), is_gone), models_.end());

    for (const QPointer<ViewListModel>& model : models_) {
        const std::optional<session::Question> question = model->TakeQuestion();
        if (question) model->Accept(responder_.Reply(*question));

        caught_up = caught_up && model->caughtUp();
    }

    return caught_up;
}

void LocalViews::Forget(session::AskerId asker) { responder_.Drop(asker); }

}  // namespace taildex::qt
