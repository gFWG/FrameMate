#pragma once

#include <QHash>
#include <QString>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

class QFile;

namespace myasr::lexicon {

struct VocabularyEntry {
    quint64 id;
    QString reading, lemma, definition;
    std::optional<int> level;
    QString pos1;
};

class VocabularyIndex {
public:
    static std::shared_ptr<const VocabularyIndex> load(const QString& path, QString& error);
    static std::shared_ptr<const VocabularyIndex> read(QFile& openFile, QString& error);
    const VocabularyEntry* byId(quint64 id) const;
    const VocabularyEntry* find(const QString& lemma, const QString& reading) const;
    const VocabularyEntry* first() const { return rows_.empty() ? nullptr : &rows_.front(); }
    qsizetype records() const { return qsizetype(rows_.size()); }
    qsizetype lemmas() const { return byLemma_.size(); }
    qsizetype emptyDefinitions() const { return emptyDefinitions_; }

private:
    std::vector<VocabularyEntry> rows_;
    QHash<quint64, qsizetype> byId_;
    QHash<QString, qsizetype> byLemma_;
    QHash<std::pair<QString, QString>, qsizetype> byReading_;
    qsizetype emptyDefinitions_{};
};

}
