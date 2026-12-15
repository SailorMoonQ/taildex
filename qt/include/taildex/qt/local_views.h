// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// local_views.h - list models of views that are in this process.
//
// A LocalViews stands on a Responder and is the tick: at each one it drives
// the responder, which reads what is new in the streams and advances every
// view, and then carries each model's question to the responder and the
// answer back. The tick is a timer on the thread that owns the object;
// nothing here starts a thread.
//
// A model made by NewModel() reads through to the responder: a row that is
// read is there, and no row is ever empty. When the model is destroyed its
// view is dropped.
//
// While nobody is looking the tick can be paused with SetTicking(). Nothing
// is read meanwhile, and the first tick afterwards brings every model up to
// date in one step: one insertion however many rows there are by then.
//
// One LocalViews for a responder: it names its models' views itself, from
// LocalViewsOptions::first_asker on, and two would use the same names.
//
#include <chrono>
#include <cstddef>
#include <vector>

#include <QObject>
#include <QPointer>
#include <QTimer>

#include "session/exchange.h"
#include "session/mirror.h"
#include "session/responder.h"
#include "taildex/qt/view_list_model.h"

namespace taildex::qt {

struct LocalViewsOptions {
    std::chrono::milliseconds tick{100};
    // What one tick may read and what each view may spend in it.
    session::DriveBudget budget{1024 * 1024, 1024 * 1024};
    session::MirrorOptions mirror;
    // The name of the first model's view at the responder; each later model
    // takes the next.
    session::AskerId first_asker = 1;
};

enum class Ticking { kRunning, kPaused };

class LocalViews final : public QObject {
    Q_OBJECT

 public:
    // `responder` is borrowed and must outlive this.
    explicit LocalViews(session::Responder& responder, QObject* parent = nullptr);
    LocalViews(session::Responder& responder, const LocalViewsOptions& options, QObject* parent = nullptr);

    // A model of a view of the responder's session, owned by `parent`. It is
    // up to date from the next tick on. It must be destroyed before this is.
    [[nodiscard]] ViewListModel* NewModel(QObject* parent);

    void Start();
    void SetTicking(Ticking ticking);

    // What a tick may read and each view may spend, from the next tick on.
    void SetBudget(const session::DriveBudget& budget);

    // One tick now. The timer calls this; a test can.
    void Tick();

 signals:
    // A tick is done: the session was read and every model told.
    void ticked();

 private:
    void Forget(session::AskerId asker);

    session::Responder& responder_;
    LocalViewsOptions options_;
    QTimer timer_;
    std::vector<QPointer<ViewListModel>> models_;
    session::AskerId next_asker_ = 0;
};

}  // namespace taildex::qt
