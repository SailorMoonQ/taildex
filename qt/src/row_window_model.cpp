// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "taildex/qt/row_window_model.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <utility>

#include <QAbstractItemModel>
#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QModelIndex>
#include <QObject>
#include <QVariant>

#include "taildex/qt/view_list_model.h"

namespace taildex::qt {
namespace {

// How many answers a window holds its old rows for at most.
constexpr int kAnswersHeld = 2;

}  // namespace

RowWindowModel::RowWindowModel(ViewListModel& source, QObject* parent) : QAbstractListModel(parent), source_(source) {
    connect(&source_, &QAbstractItemModel::rowsInserted, this, &RowWindowModel::OnSourceRowsInserted);
    connect(&source_, &QAbstractItemModel::rowsRemoved, this, &RowWindowModel::OnSourceRowsRemoved);
    connect(&source_, &QAbstractItemModel::modelAboutToBeReset, this, &RowWindowModel::OnSourceAboutToBeReset);
    connect(&source_, &ViewListModel::heard, this, &RowWindowModel::SeekTheLine);
    connect(&source_, &ViewListModel::caughtUpChanged, this, &RowWindowModel::SeekTheLine);
    connect(&source_, &QAbstractItemModel::modelReset, this, &RowWindowModel::OnSourceReset);
    connect(&source_, &QAbstractItemModel::dataChanged, this, &RowWindowModel::OnSourceDataChanged);
    connect(&source_, &ViewListModel::heard, this, &RowWindowModel::OnSourceHeard);
    connect(&source_, &ViewListModel::caughtUpChanged, this, &RowWindowModel::LetGoWhenReady);
}

int RowWindowModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) return 0;

    return held_ ? static_cast<int>(held_->rows.size()) : rows_;
}

QVariant RowWindowModel::data(const QModelIndex& index, int role) const {
    if (held_) {
        if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(held_->rows.size())) return {};

        return held_->rows[static_cast<std::size_t>(index.row())].value(role);
    }

    if (!index.isValid() || index.row() < 0 || index.row() >= rows_) return {};

    return source_.data(source_.index(first_row_ + index.row(), 0), role);
}

QHash<int, QByteArray> RowWindowModel::roleNames() const { return source_.roleNames(); }

int RowWindowModel::firstRow() const { return held_ ? held_->first_row : first_row_; }

void RowWindowModel::setFirstRow(int row) {
    LetGo();
    StopSeeking();
    Place(row);
    SetFollowsEnd(first_row_ == FirstRowAtEnd());
}

int RowWindowModel::windowRows() const { return window_rows_; }

void RowWindowModel::setWindowRows(int rows) {
    const int window_rows = std::max(rows, 0);
    if (window_rows == window_rows_) return;

    LetGo();
    window_rows_ = window_rows;
    if (!line_sought_) Place(follows_end_ ? FirstRowAtEnd() : first_row_);
    emit windowRowsChanged();
}

bool RowWindowModel::followsEnd() const { return follows_end_; }

void RowWindowModel::setFollowsEnd(bool follows) {
    // Whoever has it follow the end no longer wants the line.
    if (follows) {
        LetGo();
        StopSeeking();
    }

    SetFollowsEnd(follows);
    if (follows_end_) Place(FirstRowAtEnd());
}

int RowWindowModel::sourceRows() const { return held_ ? held_->source_rows : source_.rowCount(); }

bool RowWindowModel::holdsRows() const { return held_.has_value(); }

void RowWindowModel::scrollBy(int rows) {
    // As far as an int goes and no further, whatever is asked.
    const long long wanted = static_cast<long long>(first_row_) + rows;
    const long long most = std::numeric_limits<int>::max();

    setFirstRow(static_cast<int>(std::clamp(wanted, 0LL, most)));
}

int RowWindowModel::FirstRowAtEnd() const { return std::max(0, source_.rowCount() - window_rows_); }

void RowWindowModel::Place(int first_row) {
    const int new_first = std::clamp(first_row, 0, FirstRowAtEnd());
    const int new_rows = std::min(window_rows_, source_.rowCount() - new_first);
    const bool moves = new_first != first_row_;

    // Rows go from the end before the window moves and come at the end after
    // it has, so that a row that stays is the same row before and after.
    // Held rows are what a list has: what goes on under them is said when
    // they are let go.
    if (held_) {
        rows_ = new_rows;
        first_row_ = new_first;
        if (moves) first_line_.reset();
        NoteTheFirstLine();

        return;
    }

    if (new_rows < rows_) {
        beginRemoveRows(QModelIndex(), new_rows, rows_ - 1);
        rows_ = new_rows;
        endRemoveRows();
    }

    first_row_ = new_first;
    if (moves && rows_ > 0) emit dataChanged(index(0), index(rows_ - 1));

    if (new_rows > rows_) {
        beginInsertRows(QModelIndex(), rows_, new_rows - 1);
        rows_ = new_rows;
        endInsertRows();
    }

    if (moves) first_line_.reset();
    NoteTheFirstLine();

    if (moves) emit firstRowChanged();
}

void RowWindowModel::SetFollowsEnd(bool follows) {
    if (follows == follows_end_) return;

    follows_end_ = follows;
    emit followsEndChanged();
}

void RowWindowModel::OnSourceRowsInserted() {
    if (!line_sought_) Place(follows_end_ ? FirstRowAtEnd() : first_row_);
    if (!held_) emit sourceRowsChanged();

    LetGoWhenReady();
}

void RowWindowModel::OnSourceRowsRemoved(const QModelIndex& /*parent*/, int first, int last) {
    // Rows go from the start of a view. The window stays on the rows it had,
    // which are that many rows nearer the start now.
    const int gone = last - first + 1;
    const bool has_the_same_rows = first_row_ >= gone;
    first_row_ = std::max(0, first_row_ - gone);

    if (!line_sought_) Place(follows_end_ ? FirstRowAtEnd() : first_row_);
    if (!has_the_same_rows) first_line_.reset();
    NoteTheFirstLine();
    if (held_) return;
    if (!has_the_same_rows && rows_ > 0) emit dataChanged(index(0), index(rows_ - 1));

    emit firstRowChanged();
    emit sourceRowsChanged();
}

void RowWindowModel::OnSourceAboutToBeReset() {
    // The line somebody was shown, while its row can still be read. One
    // already sought is still the one wanted.
    const bool was_seeking = line_sought_.has_value();
    if (!follows_end_ && !line_sought_) line_sought_ = first_line_;
    if (follows_end_) line_sought_.reset();

    // The rows on the screen stay there until the new view has rows to put in
    // their place. Rows already held are the older still, and stay.
    if (!held_ && rows_ > 0) Hold();
    if (!held_) beginResetModel();
    if (line_sought_.has_value() != was_seeking) emit seeksItsLineChanged();
}

void RowWindowModel::OnSourceReset() {
    // A window that seeks its line is empty until the view says where it is.
    first_row_ = follows_end_ ? FirstRowAtEnd() : 0;
    rows_ = line_sought_ ? 0 : std::min(window_rows_, source_.rowCount() - first_row_);
    first_line_.reset();
    if (!held_) {
        endResetModel();

        emit firstRowChanged();
        emit sourceRowsChanged();
    }

    SeekTheLine();
    LetGoWhenReady();
}

void RowWindowModel::Hold() {
    // Rows that can no longer be read are not kept: a view that started over
    // because the other end has another one dropped them before saying so.
    if (!source_.index(first_row_, 0).data(ViewListModel::HereRole).toBool()) return;

    Held held;
    held.first_row = first_row_;
    held.source_rows = source_.rowCount();
    held.rows.reserve(static_cast<std::size_t>(rows_));

    const QHash<int, QByteArray> roles = source_.roleNames();
    for (int row = 0; row < rows_; ++row) {
        const QModelIndex at = source_.index(first_row_ + row, 0);

        QHash<int, QVariant> values;
        values.insert(Qt::DisplayRole, at.data(Qt::DisplayRole));
        for (auto role = roles.cbegin(); role != roles.cend(); ++role) values.insert(role.key(), at.data(role.key()));
        held.rows.push_back(std::move(values));
    }

    held_ = std::move(held);
}

bool RowWindowModel::IsReadyToLetGo() const {
    // Rows of the old view are not shown for long over a view that is slow
    // to fill: two answers, and the window is the new view's however far it
    // has come.
    if (held_->answers >= kAnswersHeld) return true;
    if (line_sought_) return false;
    if (source_.caughtUp()) return true;
    if (rows_ < window_rows_) return false;

    // A screen of the new view's rows, every one of them here. Reading them
    // is what asks for those that are not.
    bool every_one_here = true;
    for (int row = 0; row < rows_; ++row) {
        const QModelIndex at = source_.index(first_row_ + row, 0);
        every_one_here = at.data(ViewListModel::HereRole).toBool() && every_one_here;
    }

    return every_one_here;
}

void RowWindowModel::OnSourceHeard() {
    if (held_) ++held_->answers;

    LetGoWhenReady();
}

void RowWindowModel::LetGoWhenReady() {
    if (held_ && IsReadyToLetGo()) LetGo();
}

void RowWindowModel::LetGo() {
    if (!held_) return;

    beginResetModel();
    held_.reset();
    endResetModel();

    emit firstRowChanged();
    emit sourceRowsChanged();
}

bool RowWindowModel::seeksItsLine() const { return line_sought_.has_value(); }

void RowWindowModel::ShowFromLine(const LineOfStream& line) {
    LetGo();
    const bool was_seeking = line_sought_.has_value();
    SetFollowsEnd(false);
    line_sought_ = line;

    // Empty until the line is found, as after a view starts over.
    if (rows_ > 0) {
        beginRemoveRows(QModelIndex(), 0, rows_ - 1);
        rows_ = 0;
        endRemoveRows();
    }
    if (!was_seeking) emit seeksItsLineChanged();

    SeekTheLine();
}

std::optional<LineOfStream> RowWindowModel::FirstLine() const { return first_line_; }

void RowWindowModel::NoteTheFirstLine() {
    if (rows_ == 0) return;

    const QModelIndex first = source_.index(first_row_, 0);
    if (!first.data(ViewListModel::HereRole).toBool()) return;

    first_line_ = LineOfStream{first.data(ViewListModel::StreamRole).toUInt(), first.data(ViewListModel::LineRole).toULongLong()};
}

void RowWindowModel::SeekTheLine() {
    if (!line_sought_) return;

    const std::optional<RowOfLine> where = source_.RowOf(*line_sought_);

    // A view that has everything and still does not say where the line is
    // has no such line any more: the window is at the view's start.
    const bool is_nowhere = !where && source_.caughtUp();
    if (!where && !is_nowhere) return;

    const int row = where ? static_cast<int>(where->row) : 0;
    line_sought_.reset();
    Place(row);

    if (!held_) emit firstRowChanged();
    emit seeksItsLineChanged();

    LetGoWhenReady();
}

void RowWindowModel::StopSeeking() {
    if (!line_sought_) return;

    line_sought_.reset();
    emit seeksItsLineChanged();
}

void RowWindowModel::OnSourceDataChanged(const QModelIndex& first, const QModelIndex& last) {
    const int first_in_window = std::max(first.row() - first_row_, 0);
    const int last_in_window = std::min(last.row() - first_row_, rows_ - 1);
    if (first_in_window > last_in_window) return;

    if (first_in_window == 0) NoteTheFirstLine();
    if (held_) {
        LetGoWhenReady();
        return;
    }

    emit dataChanged(index(first_in_window), index(last_in_window));
}

}  // namespace taildex::qt
