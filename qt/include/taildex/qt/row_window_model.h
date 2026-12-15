// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// row_window_model.h - the few rows of a view that are on the screen, as a
// model of their own.
//
// WHY. Qt Quick places the items of a list by their distance in pixels from
// the top of all its rows, and that distance loses precision as a 32-bit
// float does. Measured with Qt 6.2.4 and rows 18 pixels high: a ListView of
// up to 1.8 million rows draws them where they belong, one of 2.5 million
// draws them 16 and 20 pixels apart, and one of 16 million draws two rows in
// each place. A list that is to show a log of any length cannot be given all
// its rows.
//
// WHAT IT IS. A RowWindowModel stands on a ViewListModel and has only as many
// rows as fit on the screen: the rows of the view from `firstRow` on,
// `windowRows` of them at most. Whoever draws it draws every row of it, with
// no scrolling of its own, and scrolls by changing `firstRow`. Rows are all
// one height, so which row is at the top is arithmetic: a scroll bar's
// position times the number of rows.
//
// FOLLOWING THE END. While `followsEnd` is true the window stays at the end
// of the view as rows arrive. Moving the window away from the end turns it
// off, and moving it to the end turns it on, as a terminal does.
//
// WHAT IT TELLS A LIST. Its rows never move: row 3 of the window is the
// fourth row on the screen. When the window moves, every row is said to have
// changed. When the view has fewer rows than fit, the window has that many,
// and rows are inserted at and removed from its end as that changes.
//
#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QModelIndex>
#include <QObject>
#include <QVariant>

#include "taildex/qt/view_list_model.h"

namespace taildex::qt {

class RowWindowModel final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int firstRow READ firstRow WRITE setFirstRow NOTIFY firstRowChanged)
    Q_PROPERTY(int windowRows READ windowRows WRITE setWindowRows NOTIFY windowRowsChanged)
    Q_PROPERTY(bool followsEnd READ followsEnd WRITE setFollowsEnd NOTIFY followsEndChanged)
    Q_PROPERTY(int sourceRows READ sourceRows NOTIFY sourceRowsChanged)

 public:
    // `source` is borrowed and must outlive the window. The roles are its.
    explicit RowWindowModel(ViewListModel& source, QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    // The row of the source that is the window's first. Setting it puts the
    // window as near to that row as the source's rows allow.
    [[nodiscard]] int firstRow() const;
    void setFirstRow(int row);

    // How many rows the window has when the source has enough.
    [[nodiscard]] int windowRows() const;
    void setWindowRows(int rows);

    [[nodiscard]] bool followsEnd() const;
    void setFollowsEnd(bool follows);

    // How many rows the source has: what a scroll bar goes over.
    [[nodiscard]] int sourceRows() const;

    // Moves the window by so many rows, down when positive.
    Q_INVOKABLE void scrollBy(int rows);

 signals:
    void firstRowChanged();
    void windowRowsChanged();
    void followsEndChanged();
    void sourceRowsChanged();

 private:
    // The first row a window can have when it is at the end of the source.
    [[nodiscard]] int FirstRowAtEnd() const;
    // Puts the window at `first_row`, or as near as the source allows, with
    // as many rows as fit there.
    void Place(int first_row);
    void SetFollowsEnd(bool follows);

    void OnSourceRowsInserted();
    void OnSourceRowsRemoved(const QModelIndex& parent, int first, int last);
    void OnSourceReset();
    void OnSourceDataChanged(const QModelIndex& first, const QModelIndex& last);

    ViewListModel& source_;
    int first_row_ = 0;
    int window_rows_ = 0;
    bool follows_end_ = true;
    // How many rows the window has now.
    int rows_ = 0;
};

}  // namespace taildex::qt
