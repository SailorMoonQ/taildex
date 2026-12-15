// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// page.h - what the page needs that QML cannot do by itself: make a
// taildex::Filter, and turn what the model knows into a line of status.
//
#include <QObject>
#include <QString>

#include <taildex/qt/view_list_model.h>

class Page final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)

 public:
    // `model` is borrowed and must outlive the page.
    explicit Page(taildex::qt::ViewListModel& model, QObject* parent = nullptr);

    // Shows the records of this level and of the worse ones. The level is a
    // taildex::Level as a number; 0 shows everything.
    Q_INVOKABLE void showFrom(int lowestLevel);

    [[nodiscard]] QString status() const;

 signals:
    void statusChanged();

 private:
    void RefreshStatus();

    taildex::qt::ViewListModel& model_;
    QString status_;
};
