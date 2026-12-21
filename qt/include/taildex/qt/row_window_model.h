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
// WHEN THE VIEW STARTS OVER, which it does whenever its filter is changed and
// when the view at the other end turns out to be another, every row number
// means another row. A window that follows the end goes on following it. One
// that does not was showing some line to somebody, and stays on that line:
// it asks the view where the line is now (ViewListModel::RowOf) and goes
// there, or when the new view leaves the line out, to the row after where it
// would be. Until the view has answered, which for a view that is filling is
// when it has come as far as the line, the window is empty and `seeksItsLine`
// is true: it shows no rows of some other part of the view meanwhile.
//
// THE ROWS ON THE SCREEN STAY UNTIL OTHERS CAN TAKE THEIR PLACE. A view that
// starts over has no rows until the other end is heard, and a window that
// went empty with it would blink at every filter typed. So the window keeps
// the rows it had, as they were, and `holdsRows` is true: until the new view
// has a screen of rows here at the place the window goes to, or has caught
// up, or two answers have come (a view slow to fill does not leave rows of
// the old one up for long), or the window is moved, resized, put on a line or
// told to follow the end. Then it is reset once, with the new rows.
// A view that starts over because the other end has another one is not held:
// the old rows are gone before the window hears of it. While it holds, `firstRow` and `sourceRows`
// are what they were, and the window sends no signal about rows.
// ShowFromLine() puts a window on a line the same way, for whoever kept the
// line while there was no window. Moving the window, or having it follow the
// end, ends the seeking.
//
// WHAT IT TELLS A LIST. Its rows never move: row 3 of the window is the
// fourth row on the screen. When the window moves, every row is said to have
// changed. When the view has fewer rows than fit, the window has that many,
// and rows are inserted at and removed from its end as that changes.
//
#include <optional>
#include <vector>

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QModelIndex>
#include <QObject>
#include <QVariant>

#include "taildex/qt/view_list_model.h"
#include "taildex/rows.h"

namespace taildex::qt {

class RowWindowModel final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int firstRow READ firstRow WRITE setFirstRow NOTIFY firstRowChanged)
    Q_PROPERTY(int windowRows READ windowRows WRITE setWindowRows NOTIFY windowRowsChanged)
    Q_PROPERTY(bool followsEnd READ followsEnd WRITE setFollowsEnd NOTIFY followsEndChanged)
    Q_PROPERTY(int sourceRows READ sourceRows NOTIFY sourceRowsChanged)
    Q_PROPERTY(bool seeksItsLine READ seeksItsLine NOTIFY seeksItsLineChanged)
    Q_PROPERTY(bool holdsRows READ holdsRows NOTIFY sourceRowsChanged)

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

    // The window is waiting to hear where its line is, and has no rows of the
    // new view.
    [[nodiscard]] bool seeksItsLine() const;
    // The window shows the rows it had before the view started over, until
    // the new view has rows to put in their place.
    [[nodiscard]] bool holdsRows() const;
    // Puts the window where `line` is in the view, once the view says where,
    // and has it not follow the end.
    void ShowFromLine(const LineOfStream& line);
    // The line of the window's first row, as far as its text has been here.
    [[nodiscard]] std::optional<LineOfStream> FirstLine() const;

 signals:
    void firstRowChanged();
    void windowRowsChanged();
    void followsEndChanged();
    void sourceRowsChanged();
    void seeksItsLineChanged();

 private:
    // The first row a window can have when it is at the end of the source.
    [[nodiscard]] int FirstRowAtEnd() const;
    // Puts the window at `first_row`, or as near as the source allows, with
    // as many rows as fit there.
    void Place(int first_row);
    void SetFollowsEnd(bool follows);

    void OnSourceRowsInserted();
    void OnSourceRowsRemoved(const QModelIndex& parent, int first, int last);
    void OnSourceAboutToBeReset();
    void OnSourceReset();
    // Asks the view where the line sought is, and goes there when it says.
    void SeekTheLine();
    void StopSeeking();
    // Keeps which line the window's first row is, while it can be read: by
    // the time a view says it started over, its rows are gone.
    void NoteTheFirstLine();
    void OnSourceDataChanged(const QModelIndex& first, const QModelIndex& last);
    // Keeps the rows on the screen, every role of them, as they are now.
    void Hold();
    [[nodiscard]] bool IsReadyToLetGo() const;
    void OnSourceHeard();
    void LetGoWhenReady();
    // Shows the window's own rows again, in one reset.
    void LetGo();

    // What the window showed when its view started over.
    struct Held {
        int first_row = 0;
        int source_rows = 0;
        std::vector<QHash<int, QVariant>> rows;
        // Answers heard since.
        int answers = 0;
    };

    ViewListModel& source_;
    int first_row_ = 0;
    int window_rows_ = 0;
    bool follows_end_ = true;
    // How many rows the window has now.
    int rows_ = 0;
    // The line of the first row, when that was last known for the row the
    // window is at.
    std::optional<LineOfStream> first_line_;
    // The line the window is to be put on when the view says where it is.
    std::optional<LineOfStream> line_sought_;
    std::optional<Held> held_;
};

}  // namespace taildex::qt
