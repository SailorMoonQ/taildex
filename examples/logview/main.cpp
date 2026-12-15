// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// taildex-example-logview - a log page made with the Qt adapter.
//
//   taildex-example-logview [--measure] [--quit-after SECONDS] [--quit-when-read] FILE...
//
// Each file is a stream; they are shown in one list in order of time, and
// followed as they grow. The page is rows that are all one height, a field
// for words and a choice of lowest level.
//
// What to read here, in the order it happens:
//
//   a Session        is given the files, each with a format that reads its
//                    lines into records;
//   a Responder      stands on the session and holds a view for whoever asks;
//   a LocalViews     is the tick: a timer that drives the responder and
//                    brings each model up to date;
//   a ViewListModel  is the view as a Qt model, every row of it;
//   a RowWindowModel is the rows of it that are on the screen, which is what
//                    Main.qml draws. A Qt Quick list cannot be given millions
//                    of rows: it places them wrongly. See row_window_model.h.
//
// --measure prints a line of numbers every second: how many rows the view
// has, how many of them the page has made items for, and what the process
// holds in memory. --quit-when-read prints that line once, when there is
// nothing left to read, and quits.
//
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUrl>

#include "log_page.h"
#include "regex_matcher.h"  // examples/matcher
#include "taildex/file_source.h"
#include "taildex/format.h"
#include "taildex/qt/local_views.h"
#include "taildex/qt/row_window_model.h"
#include "taildex/qt/view_list_model.h"
#include "taildex/responder.h"
#include "taildex/session.h"

namespace {

// Any of the formats taildex knows: the first that takes a line for the
// start of a record reads it. Timestamps that name no zone are read as UTC.
std::shared_ptr<const taildex::Format> AnyKnownFormat() {
    using std::chrono::seconds;

    std::vector<std::unique_ptr<taildex::Format>> formats;
    formats.push_back(taildex::RcutilsFormat());
    formats.push_back(taildex::PythonLoggingFormat(seconds(0)));
    formats.push_back(taildex::SpdlogFormat(seconds(0)));
    formats.push_back(taildex::IsoLevelNameFormat(seconds(0)));
    return taildex::FirstOf(std::move(formats));
}

}  // namespace

int main(int argc, char** argv) {
    QGuiApplication application(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("taildex-example-logview"));

    QCommandLineParser arguments;
    arguments.setApplicationDescription(QStringLiteral("An example log page made with taildex's Qt adapter."));
    arguments.addHelpOption();
    const QCommandLineOption measure(QStringLiteral("measure"), QStringLiteral("Print rows, items and memory every second."));
    const QCommandLineOption quit_after(
        QStringLiteral("quit-after"), QStringLiteral("Quit after this many seconds."), QStringLiteral("seconds"));
    const QCommandLineOption quit_when_read(
        QStringLiteral("quit-when-read"), QStringLiteral("Print the numbers once everything is read, and quit."));
    arguments.addOption(measure);
    arguments.addOption(quit_after);
    arguments.addOption(quit_when_read);
    arguments.addPositionalArgument(QStringLiteral("files"), QStringLiteral("The log files to show."), QStringLiteral("FILE..."));
    arguments.process(application);

    if (arguments.positionalArguments().isEmpty()) {
        std::fprintf(stderr, "taildex-example-logview: give it at least one log file\n");
        return 2;
    }

    taildex::Session session;
    for (const QString& path : arguments.positionalArguments()) {
        taildex::StreamOptions options;
        options.format = AnyKnownFormat();
        session.AddStream(
            QFileInfo(path).fileName().toStdString(),
            std::make_unique<taildex::FileSource>(path.toStdString()),
            std::move(options));
    }

    // The page's pattern field is a matcher: the one in examples/matcher.
    session.AddMatcher("regex", MakeRegexMatcher);

    taildex::Responder responder(session);

    // How often the files are looked at when nothing is new, and how long a
    // tick goes on working while something is. These are the defaults.
    taildex::qt::LocalViewsOptions options;
    options.tick = std::chrono::milliseconds(100);
    options.work_for = std::chrono::milliseconds(8);
    taildex::qt::LocalViews views(responder, options);
    taildex::qt::ViewListModel* model = views.NewModel(&views);
    taildex::qt::RowWindowModel rows(*model);
    logview::LogPage page(session, *model);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("logRows"), &rows);
    engine.rootContext()->setContextProperty(QStringLiteral("logPage"), &page);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    if (engine.rootObjects().isEmpty()) return 1;

    QTimer measuring;
    if (arguments.isSet(measure)) {
        QObject::connect(&measuring, &QTimer::timeout, [&page] {
            std::printf("%s\n", page.Measured().toUtf8().constData());
            std::fflush(stdout);
        });
        measuring.start(std::chrono::seconds(1));
    }
    if (arguments.isSet(quit_when_read)) {
        QObject::connect(&views, &taildex::qt::LocalViews::ticked, [&views, &page] {
            if (!views.HasNothingToDo()) return;

            std::printf("%s\n", page.Measured().toUtf8().constData());
            std::fflush(stdout);
            QGuiApplication::quit();
        });
    }
    if (arguments.isSet(quit_after)) {
        QTimer::singleShot(std::chrono::seconds(arguments.value(quit_after).toInt()), &application, &QGuiApplication::quit);
    }

    views.Start();
    return QGuiApplication::exec();
}
