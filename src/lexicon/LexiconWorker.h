#pragma once

#include "lexicon/Tokenizer.h"
#include <QObject>
#include <chrono>
#include <functional>

namespace myasr::lexicon {

using LexiconAnalyze = std::function<Analysis(std::string_view, const VocabularyIndex&)>;

class LexiconWorker : public QObject {
public:
    using Completed = std::function<void(core::Annotated, QString resourceError)>;
    LexiconWorker(QString directory, LexiconAnalyze analyze, Completed done,
                  std::chrono::milliseconds retention = std::chrono::minutes(2));
    ~LexiconWorker() override;

    void warmUp();
    void analyze(core::HistoryId id, core::DictVersion version, std::string original,
                 std::shared_ptr<const VocabularyIndex> index);
    void analyzeText(std::string original, std::shared_ptr<const VocabularyIndex> index,
                     std::function<void(Analysis)> completed);
    bool busy() const { return busy_; }
    bool finishShutdown(std::function<void()> returned);

private:
    struct Impl;
    bool busy_{};
    std::unique_ptr<Impl> d;
};

}
