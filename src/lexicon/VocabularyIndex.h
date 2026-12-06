#pragma once

#include <QHash>
#include <QString>
#include <vector>
#include <memory>

namespace myasr::lexicon {

struct VocabularyEntry {
    quint64 id;
    QString reading, lemma, definition;
    int level;
};

class VocabularyIndex {
public:
    static std::shared_ptr<const VocabularyIndex> load(const QString& path, QString& error);
    const VocabularyEntry* byId(quint64 id) const;
    const VocabularyEntry* find(const QString& lemma, const QString& reading) const;
    qsizetype records() const { return qsizetype(rows_.size()); }
    qsizetype lemmas() const { return byLemma_.size(); }
    qsizetype emptyDefinitions() const { return emptyDefinitions_; }

private:
    std::vector<VocabularyEntry> rows_;
    QHash<quint64, qsizetype> byId_;
    QHash<QString, std::vector<qsizetype>> byLemma_;
    qsizetype emptyDefinitions_{};
};

}