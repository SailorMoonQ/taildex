// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// view_list_model.h - a view as a Qt list model.
//
// WHAT IT IS. One row of the model is one row of a view, and the model's
// roles are what a row says: its text, its level, which line of which stream
// it is. The model stands on a ViewMirror (session/mirror.h), so the view may
// be in this process or anywhere else, and the model is the same.
//
// HOW IT IS FED. The model starts no thread and no timer. Whoever owns it
// carries questions and answers:
//
//   if (auto question = model.TakeQuestion()) send(*question);   on a tick
//   model.Accept(answer);                                        when one comes
//
// With the view in the same process, LocalViews (local_views.h) does this.
//
// WHAT IT TELLS A LIST. A view only changes at its ends, so the model sends
// three kinds of signal and no other: rows inserted at the end, rows removed
// at the start, and a reset when the view starts another generation. One
// answer is at most one of each, however many rows it brought.
//
// Every signal is sent from Accept(), SetFilter() or Leaving(), which the
// owner calls. None is sent from inside data(): a list is in the middle of
// reading when it calls that.
//
// A ROW WHOSE TEXT HAS NOT ARRIVED is a row all the same: the row count
// follows the view, so a scroll bar is right from the first answer. Its
// HereRole is false and its text is empty. Reading it is what asks for it,
// and dataChanged() says when it has come. A list that would rather not wait
// for its owner's next tick connects to wantsToAsk().
//
// ROWS ARE THE SAME HEIGHT, or the list measures every one: a row's text is
// one line, and whoever draws it should not wrap it.
//
// MORE ROWS THAN AN int. Qt counts rows in an int. A view with more rows than
// that is shown up to its first 2,147,483,647, and viewRowCount() says how
// many it has.
//
#include <cstdint>
#include <optional>
#include <vector>

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QModelIndex>
#include <QObject>
#include <QVariant>

#include "session/exchange.h"
#include "session/mirror.h"
#include "session/session.h"
#include "session/view.h"

namespace taildex::qt {

class ViewListModel final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(bool caughtUp READ caughtUp NOTIFY caughtUpChanged)
    Q_PROPERTY(qulonglong viewRowCount READ viewRowCount NOTIFY viewRowCountChanged)

 public:
    enum Role {
        // QString: the row's line, clean.
        TextRole = Qt::UserRole + 1,
        // bool: the row's text has arrived. The other roles are empty until
        // it has.
        HereRole,
        // int: a format::Level.
        LevelRole,
        // uint and qulonglong: which line of which stream.
        StreamRole,
        LineRole,
        // bool: it is the first row of its record.
        StartsRecordRole,
        // bool: the line was cut and the next row carries straight on.
        CutRole,
        // qlonglong, or nothing when the record gave no time: nanoseconds
        // since the epoch.
        TimeRole,
        // QString: who the record is from.
        NameRole,
        // int: where in the text the message begins, in UTF-16 units as
        // QString counts.
        MessageStartRole,
        // QString: why the text could not be read, when it could not.
        ErrorRole,
    };

    // `asker` is this model's name at the other end; see session/exchange.h.
    explicit ViewListModel(session::AskerId asker, QObject* parent = nullptr);
    ViewListModel(session::AskerId asker, const session::MirrorOptions& options, QObject* parent = nullptr);
    // A model whose view is in this process.
    ViewListModel(
        session::AskerId asker,
        const session::MirrorOptions& options,
        session::AnswerNow answer_now,
        QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] session::AskerId Asker() const;

    // Another filter: the model is reset and empty until the view is heard.
    void SetFilter(session::Filter filter);

    // The exchange, as the mirror has it.
    [[nodiscard]] std::optional<session::Question> TakeQuestion();
    void Accept(const session::Answer& answer);
    void Lost(std::uint64_t question_id);
    [[nodiscard]] session::Question Leaving();

    // The view row a model row is, and the record it is in as last heard.
    [[nodiscard]] std::uint64_t ViewRow(int model_row) const;
    [[nodiscard]] std::optional<session::RecordRows> RecordOf(int model_row);

    // The session's counts and streams as last heard; reading them asks for
    // them again. heard() says when to read again.
    [[nodiscard]] std::optional<session::Counts> CountsSoFar();
    [[nodiscard]] std::optional<std::vector<session::StreamState>> Streams();

    [[nodiscard]] std::optional<session::Refusal> WhyRefused() const;
    [[nodiscard]] std::uint64_t RoundsSinceAnswer() const;

    [[nodiscard]] bool caughtUp() const;
    [[nodiscard]] qulonglong viewRowCount() const;

 signals:
    // Rows were read that are not held and no question is on its way.
    void wantsToAsk();
    // An answer was taken.
    void heard();
    void caughtUpChanged();
    void viewRowCountChanged();

 private:
    // The view stands at `now`: sends whatever signals the difference is.
    void Show(const session::ViewState& now);
    // The row at `view_row`, when its text is here.
    [[nodiscard]] const session::Row* RowAt(std::uint64_t view_row) const;
    void PostWantsToAsk() const;
    void SayWantsToAsk();

    session::AskerId asker_ = 0;
    // Reading a row is what asks for it, so data() changes the mirror.
    mutable session::ViewMirror mirror_;
    // What the list has been told.
    session::ViewState shown_;
    int rows_ = 0;

    // The row read last, kept while a list reads its roles one by one.
    mutable std::optional<session::Row> row_read_;
    mutable std::uint64_t row_read_generation_ = 0;
    mutable bool wants_to_ask_is_posted_ = false;
};

}  // namespace taildex::qt
