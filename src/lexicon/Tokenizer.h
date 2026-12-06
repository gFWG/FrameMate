#pragma once

#include "core/Events.h"
#include <QString>
#include <memory>

namespace myasr::lexicon {

class VocabularyIndex;

struct Analysis {
    std::vector<core::WordSpan> spans;
    QString resourceError;
};

class Tokenizer {
public:
    explicit Tokenizer(const QString& directory);
    ~Tokenizer();
    Analysis analyze(std::string_view original, const VocabularyIndex& index);
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

}