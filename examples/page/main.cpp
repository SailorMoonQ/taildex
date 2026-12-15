// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// main.cpp - the least program that shows log files in a Qt Quick window.
//
//   log_page FILE...
//
#include <memory>

#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QString>
#include <QUrl>

#include "page.h"

#include <taildex/file_source.h>
#include <taildex/format.h>
#include <taildex/qt/local_views.h>
#include <taildex/qt/row_window_model.h>
#include <taildex/qt/view_list_model.h>
#include <taildex/responder.h>
#include <taildex/session.h>

int main(int argc, char** argv) {
    QGuiApplication application(argc, argv);

    // The streams: one for each file, read as what a ROS 2 node prints. The
    // other formats are in taildex/format.h.
    taildex::Session session;
    for (const QString& path : QGuiApplication::arguments().mid(1)) {
        taildex::StreamOptions options;
        options.format = taildex::RcutilsFormat();
        session.AddStream(path.toStdString(), std::make_unique<taildex::FileSource>(path.toStdString()), options);
    }

    // A view of them as a list model, kept up to date by a timer on this
    // thread: nothing here starts another.
    taildex::Responder responder(session);
    taildex::qt::LocalViews views(responder);
    taildex::qt::ViewListModel* model = views.NewModel(&views);

    // The rows of the view that are on the screen, which is what the page
    // draws: a list of every row of a long log cannot be laid out.
    taildex::qt::RowWindowModel rows(*model);

    // What QML cannot do itself: the filter and the line of status.
    Page page(*model);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("logRows"), &rows);
    engine.rootContext()->setContextProperty(QStringLiteral("page"), &page);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    if (engine.rootObjects().isEmpty()) return 1;

    views.Start();
    return QGuiApplication::exec();
}
