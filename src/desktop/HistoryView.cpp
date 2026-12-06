#include "desktop/DesktopViewModel.h"

#include <QDateTime>
#include <QHash>

using namespace myasr::desktop;

void DesktopViewModel::refreshHistory(const core::HistoryStore& history)
{
    const auto& entries = history.entries();
    if (history_.size() == qsizetype(entries.size()) &&
        (entries.empty() || history_.front().toMap().value("id").toULongLong() == entries.back().id.value)) {
        return;
    }

    QHash<quint64, QString> previousTimes;
    for (const auto& value : history_) {
        const auto row = value.toMap();
        previousTimes.insert(row.value("id").toULongLong(), row.value("time").toString());
    }
    const auto now = QTime::currentTime().toString("HH:mm:ss");
    QVariantList updated;
    updated.reserve(qsizetype(entries.size()));
    for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
        const auto id = it->id.value;
        updated.append(QVariantMap{
            {"id", QString::number(id)},
            {"text", QString::fromStdString(it->originalUtf8)},
            {"language", QString::fromStdString(it->language)},
            {"time", previousTimes.value(id, now)}
        });
    }
    history_ = std::move(updated);
}

void DesktopViewModel::selectHistory(const QString& id)
{
    bool valid = false;
    const auto value = id.toULongLong(&valid);
    if (valid && value != 0) {
        emit historyRequested(value);
    }
}
