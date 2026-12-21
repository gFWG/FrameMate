#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QTimer>
#include <vector>

namespace myasr::resources {

struct OcrLogEntry {
    qint64 timestampMs{};
    QString level;
    QString category;
    QString reason;
    QString summary;
    QString detail;
    int repeatCount{1};
};

class OcrLogStore : public QObject {
    Q_OBJECT
public:
    enum class Change { Reload, Append, EvictAndAppend, Repeat };

    explicit OcrLogStore(QObject* parent = nullptr);
    ~OcrLogStore() override;
    void setDirectory(const QString& logDirectory);
    void record(OcrLogEntry entry);
    const std::vector<OcrLogEntry>& entries() const;
    bool clear();
    QString logDirectory() const;
    QString formatPlainText(const QString& filter) const;

signals:
    void changed(Change change);

private:
    void appendEntry(OcrLogEntry entry);
    void loadFile(const QString& path, bool current);
    bool flush();
    bool rotate();

    QString directory_;
    std::vector<OcrLogEntry> entries_;
    QTimer flushTimer_;
    QByteArray fileContents_;
    qsizetype tailStart_{-1};
    bool dirty_{};
};
}
