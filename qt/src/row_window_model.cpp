// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "taildex/qt/row_window_model.h"

#include <algorithm>
#include <limits>

#include <QAbstractItemModel>
#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QModelIndex>
#include <QObject>
#include <QVariant>

#include "taildex/qt/view_list_model.h"

namespace taildex::qt {

RowWindowModel::RowWindowModel(ViewListModel& source, QObject* parent) : QAbstractListModel(parent), source_(source) {
    connect(&source_, &QAbstractItemModel::rowsInserted, this, &RowWindowModel::OnSourceRowsInserted);
    connect(&source_, &QAbstractItemModel::rowsRemoved, this, &RowWindowModel::OnSourceRowsRemoved);
    connect(&source_, &QAbstractItemModel::modelAboutToBeReset, this, &RowWindowModel::beginResetModel);
    connect(&source_, &QAbstractItemModel::modelReset, this, &RowWindowModel::OnSourceReset);
    connect(&source_, &QAbstractItemModel::dataChanged, this, &RowWindowModel::OnSourceDataChanged);
}

int RowWindowModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : rows_; }

QVariant RowWindowModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rows_) return {};

    return source_.data(source_.index(first_row_ + index.row(), 0), role);
}

QHash<int, QByteArray> RowWindowModel::roleNames() const { return source_.roleNames(); }

int RowWindowModel::firstRow() const { return first_row_; }

void RowWindowModel::setFirstRow(int row) {
    Place(row);
    SetFollowsEnd(first_row_ == FirstRowAtEnd());
}

int RowWindowModel::windowRows() const { return window_rows_; }

void RowWindowModel::setWindowRows(int rows) {
    const int window_rows = std::max(rows, 0);
    if (window_rows == window_rows_) return;

    window_rows_ = window_rows;
    Place(follows_end_ ? FirstRowAtEnd() : first_row_);
    emit windowRowsChanged();
}

bool RowWindowModel::followsEnd() const { return follows_end_; }

void RowWindowModel::setFollowsEnd(bool follows) {
    SetFollowsEnd(follows);
    if (follows_end_) Place(FirstRowAtEnd());
}

int RowWindowModel::sourceRows() const { return source_.rowCount(); }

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

    if (moves) emit firstRowChanged();
}

void RowWindowModel::SetFollowsEnd(bool follows) {
    if (follows == follows_end_) return;

    follows_end_ = follows;
    emit followsEndChanged();
}

void RowWindowModel::OnSourceRowsInserted() {
    Place(follows_end_ ? FirstRowAtEnd() : first_row_);
    emit sourceRowsChanged();
}

void RowWindowModel::OnSourceRowsRemoved(const QModelIndex& /*parent*/, int first, int last) {
    // Rows go from the start of a view. The window stays on the rows it had,
    // which are that many rows nearer the start now.
    const int gone = last - first + 1;
    const bool has_the_same_rows = first_row_ >= gone;
    first_row_ = std::max(0, first_row_ - gone);

    Place(follows_end_ ? FirstRowAtEnd() : first_row_);
    if (!has_the_same_rows && rows_ > 0) emit dataChanged(index(0), index(rows_ - 1));

    emit firstRowChanged();
    emit sourceRowsChanged();
}

void RowWindowModel::OnSourceReset() {
    first_row_ = follows_end_ ? FirstRowAtEnd() : 0;
    rows_ = std::min(window_rows_, source_.rowCount() - first_row_);
    endResetModel();

    emit firstRowChanged();
    emit sourceRowsChanged();
}

void RowWindowModel::OnSourceDataChanged(const QModelIndex& first, const QModelIndex& last) {
    const int first_in_window = std::max(first.row() - first_row_, 0);
    const int last_in_window = std::min(last.row() - first_row_, rows_ - 1);
    if (first_in_window > last_in_window) return;

    emit dataChanged(index(first_in_window), index(last_in_window));
}

}  // namespace taildex::qt
