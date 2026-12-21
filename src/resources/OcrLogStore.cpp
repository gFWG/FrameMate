#include "resources/OcrLogStore.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringList>
#include <limits>
#include <utility>

namespace myasr::resources {
namespace {
constexpr auto currentFile = "ocr-events.jsonl";
constexpr auto previousFile = "ocr-events.1.jsonl";
constexpr qsizetype fileLimit = 1024 * 1024;
constexpr size_t entryLimit = 500;
// Leave space for a collapsed entry's repeat count and timestamp to grow.
constexpr qsizetype tailReserve = 32;

bool sanitize(OcrLogEntry& entry) {
    if (entry.level != "info" && entry.level != "warning" && entry.level != "error") return false;
    if (entry.category != "ocr" && entry.category != "capture" &&
        entry.category != "layout" && entry.category != "refresh") return false;
    // Store only the fixed summary for each known reason. Both callers and
    // reloaded JSONL go through this whitelist and the metadata grammar.
    static const std::pair<const char*, const char*> summaries[] = {
        {"ok", "对白识别完成"},
        {"partial_kept", "已保留通过检查的对白行"},
        {"empty", "未检测到对白行"},
        {"empty_line", "识别行无有效字符"},
        {"low_score", "识别行置信度过低"},
        {"clipped", "识别行超出区域或触及边缘"},
        {"overlap", "识别行与更可信的行重叠"},
        {"line_without_ink", "识别行缺少前景笔画"},
        {"ink_touches_edge", "前景笔画触及识别区域边缘"},
        {"partial_punctuation", "标点附近仍有未覆盖的笔画"},
        {"no_valid_lines", "没有可显示的识别行"},
        {"no_foreground", "未找到稳定的前景颜色"},
        {"overbroad_mask", "擦除范围过大，已放弃覆盖"},
        {"layout_failed", "对白排版失败"},
        {"capture_recover", "已请求恢复窗口捕获"},
        {"refresh_requested", "已请求手动刷新"},
        {"refresh_fallback", "正在使用扩边检测重试"},
        {"recognition_failed", "识别过程失败"},
        {"engine_unavailable", "识别引擎或模型不可用"},
        {"repair_failed", "背景修补失败"},
    };
    entry.summary.clear();
    for (const auto& [reason, summary] : summaries) {
        if (entry.reason == QLatin1StringView(reason)) {
            entry.summary = QString::fromUtf8(summary);
            break;
        }
    }
    if (entry.summary.isEmpty()) return false;

    static const QString skip = "(?:clipped|empty_line|low_score|overlap|line_without_ink|"
                                "ink_touches_edge|partial_punctuation)";
    static const QRegularExpression metadata(
        "\\Aroi=[0-9]{1,5}x[0-9]{1,5}(?: detected=[0-9]{1,6} kept=[0-9]{1,6} skipped=[0-9]{1,6}"
        " reasons=(?:-|" + skip + "(?:," + skip + "){0,6})"
        " detMin=[01]\\.[0-9]{3} recMin=[01]\\.[0-9]{3} elapsedMs=[0-9]{1,10})?\\z");
    if (entry.detail.size() > 300 || !metadata.match(entry.detail).hasMatch()) entry.detail.clear();
    return true;
}

bool sameEvent(const OcrLogEntry& a, const OcrLogEntry& b) {
    const auto withoutElapsed = [](QStringView detail) {
        // The metadata whitelist only allows elapsedMs as a numeric suffix.
        const auto elapsed = detail.lastIndexOf(QLatin1StringView(" elapsedMs="));
        return elapsed < 0 ? detail : detail.first(elapsed);
    };
    return a.level == b.level && a.category == b.category && a.reason == b.reason &&
           a.summary == b.summary && withoutElapsed(a.detail) == withoutElapsed(b.detail);
}

QByteArray serialize(const OcrLogEntry& entry) {
    return QJsonDocument(QJsonObject{
        {"timestampMs", entry.timestampMs}, {"level", entry.level}, {"category", entry.category},
        {"reason", entry.reason}, {"summary", entry.summary}, {"detail", entry.detail},
        {"repeatCount", entry.repeatCount}
    }).toJson(QJsonDocument::Compact) + '\n';
}
}

OcrLogStore::OcrLogStore(QObject* parent) : QObject(parent) {
    flushTimer_.setSingleShot(true);
    flushTimer_.setInterval(5000);
    connect(&flushTimer_, &QTimer::timeout, this, [this] { flush(); });
}

OcrLogStore::~OcrLogStore() {
    flush();
}

void OcrLogStore::setDirectory(const QString& logDirectory) {
    const auto path = logDirectory.isEmpty() ? QString{} : QDir(logDirectory).absolutePath();
    if (path == directory_) return;
    flushTimer_.stop();
    flush();
    directory_ = path;
    fileContents_.clear();
    tailStart_ = -1;
    dirty_ = false;
    if (!directory_.isEmpty()) {
        entries_.clear();
        const QDir dir(directory_);
        loadFile(dir.filePath(previousFile), false);
        loadFile(dir.filePath(currentFile), true);
    }
    emit changed(Change::Reload);
}

void OcrLogStore::appendEntry(OcrLogEntry entry) {
    if (entries_.size() == entryLimit) entries_.erase(entries_.begin());
    entries_.push_back(std::move(entry));
}

void OcrLogStore::loadFile(const QString& path, bool current) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > fileLimit) return;
    while (!file.atEnd()) {
        const auto json = QJsonDocument::fromJson(file.readLine()).object();
        OcrLogEntry entry{json["timestampMs"].toInteger(), json["level"].toString(), json["category"].toString(),
                          json["reason"].toString(), {}, json["detail"].toString(), json["repeatCount"].toInt(1)};
        if (entry.timestampMs <= 0 || entry.repeatCount <= 0 || !sanitize(entry)) continue;
        appendEntry(std::move(entry));
        if (current) {
            tailStart_ = fileContents_.size();
            fileContents_ += serialize(entries_.back());
        }
    }
}

void OcrLogStore::record(OcrLogEntry entry) {
    if (!sanitize(entry)) return;
    if (entry.timestampMs <= 0) entry.timestampMs = QDateTime::currentMSecsSinceEpoch();
    entry.repeatCount = 1;
    const bool repeated = !entries_.empty() && sameEvent(entries_.back(), entry);
    const auto change = repeated ? Change::Repeat
        : entries_.size() == entryLimit ? Change::EvictAndAppend : Change::Append;
    if (repeated) {
        auto& tail = entries_.back();
        if (tail.repeatCount < std::numeric_limits<int>::max()) ++tail.repeatCount;
        tail.timestampMs = entry.timestampMs;
        tail.detail = std::move(entry.detail);
    } else {
        appendEntry(std::move(entry));
    }

    if (!directory_.isEmpty()) {
        const auto line = serialize(entries_.back());
        const bool replaceTail = repeated && tailStart_ >= 0;
        if (!replaceTail) tailStart_ = -1;
        const qsizetype start = replaceTail ? tailStart_ : fileContents_.size();
        const auto reserve = replaceTail ? 0 : tailReserve;
        if (start + line.size() + reserve <= fileLimit) {
            fileContents_.truncate(start);
            tailStart_ = start;
            fileContents_ += line;
            dirty_ = true;
        } else if (rotate()) {
            tailStart_ = 0;
            fileContents_ = line;
            dirty_ = true;
        }
        // A steady run of repeats still gets written once per interval.
        if (dirty_ && !flushTimer_.isActive()) flushTimer_.start();
    }
    emit changed(change);
}

bool OcrLogStore::flush() {
    if (!dirty_) return true;
    if (!QDir().mkpath(directory_)) return false;
    QSaveFile file(QDir(directory_).filePath(currentFile));
    if (!file.open(QIODevice::WriteOnly) || file.write(fileContents_) != fileContents_.size() ||
        !file.commit()) return false;
    dirty_ = false;
    return true;
}

bool OcrLogStore::rotate() {
    if (!flush()) return false;
    const QDir dir(directory_);
    const auto previous = dir.filePath(previousFile);
    return (!QFile::exists(previous) || QFile::remove(previous)) &&
           QFile::rename(dir.filePath(currentFile), previous);
}

const std::vector<OcrLogEntry>& OcrLogStore::entries() const { return entries_; }
QString OcrLogStore::logDirectory() const { return directory_; }

bool OcrLogStore::clear() {
    flushTimer_.stop();
    entries_.clear();
    fileContents_.clear();
    tailStart_ = -1;
    dirty_ = false;
    bool cleared = true;
    if (!directory_.isEmpty()) {
        const QDir dir(directory_);
        const auto current = dir.filePath(currentFile);
        const auto previous = dir.filePath(previousFile);
        QFile::remove(current);
        QFile::remove(previous);
        cleared = !QFileInfo::exists(current) && !QFileInfo::exists(previous);
    }
    emit changed(Change::Reload);
    return cleared;
}

QString OcrLogStore::formatPlainText(const QString& filter) const {
    QStringList lines;
    for (const auto& entry : entries_) {
        if ((filter == "issues" && entry.level == "info") ||
            (filter == "ocr" && entry.category != "ocr")) continue;
        const auto timestamp = QDateTime::fromMSecsSinceEpoch(entry.timestampMs).toString(Qt::ISODateWithMs);
        QString line = QStringLiteral("%1 [%2] [%3] %4 (%5)")
                           .arg(timestamp, entry.level, entry.category, entry.summary, entry.reason);
        if (!entry.detail.isEmpty()) line += QStringLiteral(" %1").arg(entry.detail);
        if (entry.repeatCount > 1) line += QStringLiteral(" ×%1").arg(entry.repeatCount);
        lines.append(std::move(line));
    }
    return lines.join(u'\n');
}
}
