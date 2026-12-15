// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "page.h"

#include <optional>
#include <vector>

#include <taildex/format.h>
#include <taildex/rows.h>
#include <taildex/source.h>

Page::Page(taildex::qt::ViewListModel& model, QObject* parent) : QObject(parent), model_(model) {
    // The model says heard() each time it is brought up to date.
    connect(&model_, &taildex::qt::ViewListModel::heard, this, &Page::RefreshStatus);
}

void Page::showFrom(int lowestLevel) {
    if (lowestLevel < 0 || lowestLevel >= static_cast<int>(taildex::kLevelCount)) return;

    // A filter takes or leaves a record whole, the lines under its first
    // included. The model empties and fills again with what passes.
    taildex::Filter filter;
    filter.levels = taildex::LevelsFrom(static_cast<taildex::Level>(lowestLevel));
    model_.SetFilter(filter);
}

QString Page::status() const { return status_; }

void Page::RefreshStatus() {
    // caughtUp: everything the files held at the last tick is in the view.
    QString status = QStringLiteral("%1 rows").arg(model_.viewRowCount());
    if (!model_.caughtUp()) status += QStringLiteral(", reading");

    // The counts are of every record that was read, whatever the filter
    // shows, as the model last heard them: nothing until it has, and reading
    // them is what asks for them again.
    if (const std::optional<taildex::Counts> counts = model_.CountsSoFar()) {
        status += QStringLiteral("   %1 errors, %2 warnings")
                      .arg(counts->by_level[taildex::LevelIndex(taildex::Level::kError)])
                      .arg(counts->by_level[taildex::LevelIndex(taildex::Level::kWarn)]);
    }

    // A file that cannot be read never catches up, and says why.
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
