// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "taildex/qt/local_views.h"

#include <algorithm>
#include <optional>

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
    responder_.Drive(options_.budget);

    const auto is_gone = [](const QPointer<ViewListModel>& model) { return model.isNull(); };
    models_.erase(std::remove_if(models_.begin(), models_.end(), is_gone), models_.end());

    for (const QPointer<ViewListModel>& model : models_) {
        const std::optional<session::Question> question = model->TakeQuestion();
        if (question) model->Accept(responder_.Reply(*question));
    }

    emit ticked();
}

void LocalViews::Forget(session::AskerId asker) { responder_.Drop(asker); }

}  // namespace taildex::qt
