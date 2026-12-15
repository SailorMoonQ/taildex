// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// log_page.h - what the example's page needs besides the list model: the
// filter its controls set, and a line of status to show.
//
// The model takes a taildex::Filter, which QML cannot make. This object
// turns what the page's controls hold, some words and a lowest level, into
// one. It also keeps the numbers the status line shows, and counts the rows
// the list has made items for, which is how the example shows that a view of
// millions of rows draws a screenful.
//
#include <QObject>
#include <QString>

#include "taildex/qt/view_list_model.h"
#include "taildex/session.h"

namespace logview {

class LogPage final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString words READ words WRITE setWords NOTIFY wordsChanged)
    Q_PROPERTY(QString pattern READ pattern WRITE setPattern NOTIFY patternChanged)
    Q_PROPERTY(int lowestLevel READ lowestLevel WRITE setLowestLevel NOTIFY lowestLevelChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(int rowsDrawn READ rowsDrawn NOTIFY rowsDrawnChanged)

 public:
    // Both are borrowed and must outlive the page.
    LogPage(taildex::Session& session, taildex::qt::ViewListModel& model, QObject* parent = nullptr);

    [[nodiscard]] QString words() const;
    void setWords(const QString& words);

    // A regular expression a record must match in one of its lines; the
    // session's "regex" matcher. Empty is no such rule.
    [[nodiscard]] QString pattern() const;
    void setPattern(const QString& pattern);

    // A taildex::Level: records of it and of the levels above it are shown.
    // The lowest shows everything, lines of no level included.
    [[nodiscard]] int lowestLevel() const;
    void setLowestLevel(int level);

    [[nodiscard]] QString status() const;
    [[nodiscard]] int rowsDrawn() const;

    // The list made an item for a row, or destroyed one.
    Q_INVOKABLE void rowItemMade();
    Q_INVOKABLE void rowItemDestroyed();

    // One line of numbers for whoever measures the example: rows, items,
    // and memory.
    [[nodiscard]] QString Measured() const;

 signals:
    void wordsChanged();
    void patternChanged();
    void lowestLevelChanged();
    void statusChanged();
    void rowsDrawnChanged();

 private:
    void ApplyFilter();
    void RefreshStatus();

    taildex::Session& session_;
    taildex::qt::ViewListModel& model_;
    QString words_;
    QString pattern_;
    int lowest_level_ = 0;
    QString status_;
    int rows_drawn_ = 0;
};

}  // namespace logview
