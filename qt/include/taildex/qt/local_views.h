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
// HOW LONG A TICK WORKS. A log that is opened has to be read, and a tick that
// read one budget's worth and then waited for the next would take minutes
// over a large one. So while driving again would still read or look at
// something, a tick goes on driving for LocalViewsOptions::work_for and the
// next tick follows at once, with the thread's other events in between. Once
// there is nothing to do the ticks are LocalViewsOptions::tick apart again.
// That is asked of the responder and not of the models: a view that can
// never catch up, because a stream cannot be read or its filter was refused,
// leaves nothing to do. This is the one place taildex reads a clock.
//
// One drive is not cut short, so a tick is only as short as its drives are.
// A budget is counted in bytes and rows, and how long a byte takes depends on
// the caller's formats and matchers. So the budget of a drive follows the
// time drives take: one that took longer than work_for is followed by one
// with half the budget, and one that took a quarter of it or less by one
// with twice, never more than LocalViewsOptions::budget. Work that begins
// after a rest begins with a thousandth of the budget, since nothing is
// known yet of what it costs. A slow matcher makes the page read slowly; it
// does not make it stutter. With work_for zero the budget is used as it is.
//
// However many drives a tick makes, each model is told once, at its end: a
// flood is one insertion a tick.
//
// A model made by NewModel() reads through to the responder: a row that is
// read is there, and no row is ever empty. When the model is destroyed its
// view is dropped.
//
// A filter set on a model does not wait for the next tick: one follows at
// once, so what the filter shows begins to arrive as soon as it is found.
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

#include "taildex/exchange.h"
#include "taildex/mirror.h"
#include "taildex/qt/view_list_model.h"
#include "taildex/responder.h"

namespace taildex::qt {

struct LocalViewsOptions {
    // How far apart ticks are when nothing is behind.
    std::chrono::milliseconds tick{100};
    // How long a tick goes on driving while there is something to do. Zero
    // is one drive a tick, whatever there is to do.
    std::chrono::milliseconds work_for{8};
    // The most one drive may read and each view may spend in it; a drive is
    // given less while drives take longer than work_for.
    DriveBudget budget{1024 * 1024, 1024 * 1024};
    MirrorOptions mirror;
    // The name of the first model's view at the responder; each later model
    // takes the next.
    AskerId first_asker = 1;
};

enum class Ticking { kRunning, kPaused };

class LocalViews final : public QObject {
    Q_OBJECT

 public:
    // `responder` is borrowed and must outlive this.
    explicit LocalViews(Responder& responder, QObject* parent = nullptr);
    LocalViews(Responder& responder, const LocalViewsOptions& options, QObject* parent = nullptr);
    // The views of the models that are left are dropped.
    ~LocalViews() override;

    // A model of a view of the responder's session, owned by `parent`. It is
    // up to date from the next tick on. It reads from the responder, so it
    // must be destroyed before the responder is; it may outlive this object,
    // and then nothing brings it up to date any more.
    [[nodiscard]] ViewListModel* NewModel(QObject* parent);

    void Start();
    void SetTicking(Ticking ticking);

    // What was given in LocalViewsOptions can be changed while it runs.

    // The most a drive may read and each view may spend, from the next tick
    // on.
    void SetBudget(const DriveBudget& budget);

    // How far apart ticks are when nothing is behind. A tick that is waiting
    // its turn waits this long from now instead.
    void SetTick(std::chrono::milliseconds tick);

    // How long a tick goes on driving while there is something to do, from
    // the next tick on.
    void SetWorkFor(std::chrono::milliseconds work_for);

    // One tick now. The timer calls this; a test can.
    void Tick();

    // As of the last tick, driving again would read nothing and look at
    // nothing; see Responder::HasNothingToDo.
    [[nodiscard]] bool HasNothingToDo() const;

 signals:
    // A tick is done: the session was read and every model told.
    void ticked();

 private:
    // What the next drive may do: the budget that was set, halved as often
    // as drives have been found too long.
    [[nodiscard]] DriveBudget BudgetOfADrive() const;
    // One drive, timed.
    void DriveOnce();
    void Forget(AskerId asker);
    // Carries each model's question to the responder and the answer back.
    void TellTheModels();

    Responder& responder_;
    LocalViewsOptions options_;
    QTimer timer_;
    std::vector<QPointer<ViewListModel>> models_;
    AskerId next_asker_ = 0;
    bool has_nothing_to_do_ = false;
    // The last tick left nothing to do, or there has been none yet.
    bool has_rested_ = true;
    // A drive is never given less than a thousandth of the budget.
    static constexpr int kMostBudgetHalvings = 10;
    int budget_halvings_ = 0;
};

}  // namespace taildex::qt
