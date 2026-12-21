// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "taildex/qt/view_list_model.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QMetaObject>
#include <QModelIndex>
#include <QObject>
#include <QString>
#include <QVariant>

#include "taildex/exchange.h"
#include "taildex/mirror.h"
#include "taildex/session.h"
#include "taildex/view.h"

namespace taildex::qt {
namespace {

// How many of a view's rows a model can have.
int RowsOf(const ViewState& state) {
    constexpr std::uint64_t kMostRows = std::numeric_limits<int>::max();

    return static_cast<int>(std::min(state.end_row - state.first_row, kMostRows));
}

QString Text(const std::string& utf8) { return QString::fromUtf8(utf8.data(), static_cast<qsizetype>(utf8.size())); }

}  // namespace

ViewListModel::ViewListModel(AskerId asker, QObject* parent)
    : ViewListModel(asker, MirrorOptions{}, parent) {}

ViewListModel::ViewListModel(AskerId asker, const MirrorOptions& options, QObject* parent)
    : ViewListModel(asker, options, AnswerNow{}, parent) {}

ViewListModel::ViewListModel(
    AskerId asker,
    const MirrorOptions& options,
    AnswerNow answer_now,
    QObject* parent)
    : QAbstractListModel(parent), asker_(asker), mirror_(asker, options, std::move(answer_now)), shown_(mirror_.State()) {}

int ViewListModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : rows_; }

QVariant ViewListModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rows_) return {};

    const Row* row = RowAt(ViewRow(index.row()));
    if (role == HereRole) return row != nullptr;
    if (row == nullptr) return {};

    switch (role) {
        case Qt::DisplayRole:
        case TextRole:
            return Text(row->text);
        case LevelRole:
            return static_cast<int>(row->level);
        case StreamRole:
            return static_cast<uint>(row->stream);
        case LineRole:
            return static_cast<qulonglong>(row->line);
        case StartsRecordRole:
            return row->starts_record;
        case CutRole:
            return row->cut;
        case TimeRole:
            return row->time_nanos ? QVariant(static_cast<qlonglong>(*row->time_nanos)) : QVariant();
        case NameRole:
            return Text(row->name);
        case MessageStartRole:
            return static_cast<int>(Text(row->text.substr(0, row->message_offset)).size());
        case ErrorRole:
            return Text(row->error);
    }

    return {};
}

QHash<int, QByteArray> ViewListModel::roleNames() const {
    return {
        {TextRole, "text"},
        {HereRole, "here"},
        {LevelRole, "level"},
        {StreamRole, "stream"},
        {LineRole, "line"},
        {StartsRecordRole, "startsRecord"},
        {CutRole, "cut"},
        {TimeRole, "time"},
        {NameRole, "name"},
        {MessageStartRole, "messageStart"},
        {ErrorRole, "error"},
    };
}

AskerId ViewListModel::Asker() const { return asker_; }

void ViewListModel::SetFilter(Filter filter) {
    // The reset begins before the mirror starts over, so that the rows being
    // left can still be read while a list is told they are about to go.
    const bool was_caught_up = shown_.caught_up;
    const qulonglong rows_in_view_before = viewRowCount();

    beginResetModel();
    mirror_.SetFilter(std::move(filter));
    shown_ = mirror_.State();
    rows_ = RowsOf(shown_);
    endResetModel();

    if (shown_.caught_up != was_caught_up) emit caughtUpChanged();
    if (viewRowCount() != rows_in_view_before) emit viewRowCountChanged();
    emit filterSet();
}

std::optional<Question> ViewListModel::TakeQuestion() { return mirror_.TakeQuestion(); }

void ViewListModel::Accept(const Answer& answer) {
    const ViewState before = shown_;
    const int rows_before = rows_;

    const Accepted accepted = mirror_.Accept(answer);
    Show(mirror_.State());

    // The rows a list may have read as empty are the ones it had before this
    // answer. Rows of another generation were never read at all.
    if (shown_.generation == before.generation) {
        const std::uint64_t first_had = shown_.first_row;
        const std::uint64_t end_had = before.first_row + static_cast<std::uint64_t>(rows_before);

        for (const RowRange& range : accepted.rows_arrived) {
            const std::uint64_t first = std::max(range.first_row, first_had);
            const std::uint64_t end = std::min(range.first_row + range.row_count, end_had);
            if (first >= end) continue;

            emit dataChanged(index(static_cast<int>(first - first_had)), index(static_cast<int>(end - first_had) - 1));
        }
    }

    emit heard();
}

void ViewListModel::Lost(std::uint64_t question_id) { mirror_.Lost(question_id); }

Question ViewListModel::Leaving() { return mirror_.Leaving(); }

std::uint64_t ViewListModel::ViewRow(int model_row) const {
    return shown_.first_row + static_cast<std::uint64_t>(model_row);
}

std::optional<RecordRows> ViewListModel::RecordOf(int model_row) {
    std::optional<RecordRows> record = mirror_.RecordOf(shown_.generation, ViewRow(model_row));
    if (!record || record->first_row < shown_.first_row) return std::nullopt;

    // In the model's rows, and no further than the model goes.
    record->first_row -= shown_.first_row;
    record->row_count = std::min(record->row_count, static_cast<std::uint64_t>(rows_) - record->first_row);
    return record;
}

std::optional<RowOfLine> ViewListModel::RowOf(const LineOfStream& line) {
    std::optional<RowOfLine> where = mirror_.RowOf(shown_.generation, line);
    if (!where || where->row < shown_.first_row) return std::nullopt;

    // In the model's rows, and no further than one past its last.
    where->row = std::min(where->row - shown_.first_row, static_cast<std::uint64_t>(rows_));
    return where;
}

std::optional<Counts> ViewListModel::CountsSoFar() { return mirror_.CountsSoFar(); }

std::optional<std::vector<StreamState>> ViewListModel::Streams() { return mirror_.Streams(); }

std::optional<Refused> ViewListModel::WhyRefused() const { return mirror_.WhyRefused(); }

std::uint64_t ViewListModel::RoundsSinceAnswer() const { return mirror_.RoundsSinceAnswer(); }

bool ViewListModel::caughtUp() const { return shown_.caught_up; }

qulonglong ViewListModel::viewRowCount() const { return shown_.end_row - shown_.first_row; }

void ViewListModel::Show(const ViewState& now) {
    const bool was_caught_up = shown_.caught_up;
    const qulonglong rows_in_view_before = viewRowCount();

    if (now.generation != shown_.generation) {
        beginResetModel();
        shown_ = now;
        rows_ = RowsOf(now);
        endResetModel();
    } else {
        // Gone from the start: as many as the list has, at most.
        const std::uint64_t gone = now.first_row - shown_.first_row;
        const int removed = static_cast<int>(std::min<std::uint64_t>(gone, static_cast<std::uint64_t>(rows_)));
        if (removed > 0) beginRemoveRows(QModelIndex(), 0, removed - 1);
        shown_.first_row = now.first_row;
        rows_ -= removed;
        if (removed > 0) endRemoveRows();

        const int rows_now = RowsOf(now);
        if (rows_now > rows_) beginInsertRows(QModelIndex(), rows_, rows_now - 1);
        shown_.end_row = now.end_row;
        const bool inserted = rows_now > rows_;
        rows_ = std::max(rows_, rows_now);
        if (inserted) endInsertRows();

        shown_.caught_up = now.caught_up;
    }

    if (shown_.caught_up != was_caught_up) emit caughtUpChanged();
    if (viewRowCount() != rows_in_view_before) emit viewRowCountChanged();
}

const Row* ViewListModel::RowAt(std::uint64_t view_row) const {
    const bool is_the_row_read = row_read_ && row_read_generation_ == shown_.generation && row_read_->row == view_row;
    if (is_the_row_read) return &*row_read_;

    RowsHere here = mirror_.Rows(shown_.generation, view_row, 1);
    if (here.rows.empty() || !here.rows.front()) {
        PostWantsToAsk();
        return nullptr;
    }

    row_read_ = std::move(*here.rows.front());
    row_read_generation_ = shown_.generation;
    return &*row_read_;
}

// A list is in the middle of reading when it calls data(), so nothing is
// said to it there. The word is left for the event loop to say afterwards.
void ViewListModel::PostWantsToAsk() const {
    if (wants_to_ask_is_posted_ || !mirror_.WantsToAsk()) return;

    wants_to_ask_is_posted_ = true;
    auto* self = const_cast<ViewListModel*>(this);
    QMetaObject::invokeMethod(self, &ViewListModel::SayWantsToAsk, Qt::QueuedConnection);
}

void ViewListModel::SayWantsToAsk() {
    wants_to_ask_is_posted_ = false;
    if (mirror_.WantsToAsk()) emit wantsToAsk();
}

}  // namespace taildex::qt
