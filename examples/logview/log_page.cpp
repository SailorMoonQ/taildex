// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "log_page.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <QObject>
#include <QString>
#include <QStringList>

#include "taildex/exchange.h"
#include "taildex/format.h"
#include "taildex/qt/view_list_model.h"
#include "taildex/session.h"
#include "taildex/source.h"
#include "taildex/view.h"

namespace logview {
namespace {

QString Said(const taildex::Refused& refused) {
    switch (refused.why) {
        case taildex::Refusal::kUnknownProtocol:
            return QStringLiteral("the two ends do not speak the same protocol");
        case taildex::Refusal::kTooManyViews:
            return QStringLiteral("too many views are open");
        case taildex::Refusal::kFilterTooLarge:
            return QStringLiteral("that is more words, or a longer word, than a filter takes");
        case taildex::Refusal::kUnknownMatcher:
            return QStringLiteral("the filter names a matcher that is not there");
        case taildex::Refusal::kBadMatcherArgument:
            return QStringLiteral("the filter's matcher does not take that: %1").arg(QString::fromStdString(refused.detail));
        case taildex::Refusal::kMatcherFailed:
            return QStringLiteral("the filter's matcher failed: %1").arg(QString::fromStdString(refused.detail));
    }

    return QString();
}

// What this process holds in memory, in kibibytes, as the kernel counts it.
long ResidentKibibytes() {
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        long kibibytes = 0;
        if (std::sscanf(line.c_str(), "VmRSS: %ld kB", &kibibytes) == 1) return kibibytes;
    }

    return 0;
}

}  // namespace

LogPage::LogPage(taildex::Session& session, taildex::qt::ViewListModel& model, QObject* parent)
    : QObject(parent), session_(session), model_(model) {
    connect(&model_, &taildex::qt::ViewListModel::heard, this, &LogPage::RefreshStatus);
}

QString LogPage::pattern() const { return pattern_; }

void LogPage::setPattern(const QString& pattern) {
    if (pattern == pattern_) return;

    pattern_ = pattern;
    ApplyFilter();
    emit patternChanged();
}

QString LogPage::words() const { return words_; }

void LogPage::setWords(const QString& words) {
    if (words == words_) return;

    words_ = words;
    ApplyFilter();
    emit wordsChanged();
}

int LogPage::lowestLevel() const { return lowest_level_; }

void LogPage::setLowestLevel(int level) {
    if (level == lowest_level_ || level < 0 || level >= static_cast<int>(taildex::kLevelCount)) return;

    lowest_level_ = level;
    ApplyFilter();
    emit lowestLevelChanged();
}

QString LogPage::status() const { return status_; }

int LogPage::rowsDrawn() const { return rows_drawn_; }

void LogPage::rowItemMade() {
    ++rows_drawn_;
    emit rowsDrawnChanged();
}

void LogPage::rowItemDestroyed() {
    --rows_drawn_;
    emit rowsDrawnChanged();
}

QString LogPage::Measured() const {
    return QStringLiteral("rows %1  items %2  resident %3 KiB  session %4 KiB")
        .arg(model_.viewRowCount())
        .arg(rows_drawn_)
        .arg(ResidentKibibytes())
        .arg(session_.MemoryBytes() / 1024);
}

void LogPage::ApplyFilter() {
    taildex::Filter filter;
    filter.levels = taildex::LevelsFrom(static_cast<taildex::Level>(lowest_level_));
    for (const QString& word : words_.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        filter.words.push_back(word.toStdString());
    }
    if (!pattern_.isEmpty()) {
        filter.matcher = "regex";
        filter.matcher_argument = pattern_.toStdString();
    }

    model_.SetFilter(std::move(filter));
}

void LogPage::RefreshStatus() {
    QString status = QStringLiteral("%1 rows").arg(model_.viewRowCount());
    if (!model_.caughtUp()) status += QStringLiteral(", reading");

    // The counts are of every record, whatever the filter shows.
    const std::optional<taildex::Counts> counts = model_.CountsSoFar();
    if (counts) {
        const auto of = [&counts](taildex::Level level) { return counts->by_level[taildex::LevelIndex(level)]; };
        status += QStringLiteral("   records: %1 error, %2 warning, %3 info")
                      .arg(of(taildex::Level::kError) + of(taildex::Level::kFatal))
                      .arg(of(taildex::Level::kWarn))
                      .arg(of(taildex::Level::kInfo));
    }

    // What keeps the page from showing what was asked of it comes first.
    if (const std::optional<taildex::Refused> refused = model_.WhyRefused()) status = Said(*refused);

    const std::optional<std::vector<taildex::StreamState>> streams = model_.Streams();
    for (const taildex::StreamState& stream : streams.value_or(std::vector<taildex::StreamState>{})) {
        if (stream.condition != taildex::SourceCondition::kUnreadable) continue;

        status += QStringLiteral("   cannot read %1: %2")
                      .arg(QString::fromStdString(stream.name), QString::fromStdString(stream.error));
    }

    if (status == status_) return;

    status_ = status;
    emit statusChanged();
}

}  // namespace logview
