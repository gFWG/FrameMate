#include "lexicon/Tokenizer.h"
#include "lexicon/VocabularyIndex.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <mecab.h>
#include <array>
#include <memory>

using namespace myasr::lexicon;

namespace {
using Tagger = std::unique_ptr<mecab_t, decltype(&mecab_destroy)>;

Tagger openDictionary(const QString& directory) {
    const QDir dir(directory);
    auto dict = QDir::toNativeSeparators(dir.absolutePath()).toUtf8();
    auto rc = QDir::toNativeSeparators(dir.absoluteFilePath("mecabrc")).toUtf8();
    char program[] = "corpus_replay", dictOption[] = "-d", configOption[] = "-r";
    char* args[]{program, dictOption, dict.data(), configOption, rc.data()};
    return Tagger(mecab_new(int(std::size(args)), args), mecab_destroy);
}

// The original UniDic has additional fields that were already projected out
// in the previous release. Compare every field used by Tokenizer, parsing CSV
// quoting so commas or quotes in a lemma cannot disguise a mismatch.
std::array<QByteArray, 12> features(const char* value) {
    std::array<QByteArray, 12> result;
    if (!value) return result;
    size_t column = 0;
    bool quoted = false;
    for (const char* p = value; *p && column < result.size(); ++p) {
        if (*p == '"') {
            if (quoted && p[1] == '"') { result[column] += '"'; ++p; }
            else quoted = !quoted;
        } else if (*p == ',' && !quoted) {
            ++column;
        } else {
            result[column] += *p;
        }
    }
    return result;
}

bool sameNodes(const mecab_node_t* left, const mecab_node_t* right) {
    for (; left && right; left = left->next, right = right->next) {
        if (left->stat != right->stat || left->char_type != right->char_type ||
            left->isbest != right->isbest || left->length != right->length ||
            left->rlength != right->rlength || left->lcAttr != right->lcAttr ||
            left->rcAttr != right->rcAttr || left->posid != right->posid ||
            left->wcost != right->wcost || left->cost != right->cost ||
            QByteArray(left->surface, left->length) != QByteArray(right->surface, right->length))
            return false;
        const auto a = features(left->feature);
        const auto b = features(right->feature);
        for (const size_t field : {size_t(0), size_t(1), size_t(7), size_t(11)})
            if (a[field] != b[field]) return false;
    }
    return !left && !right;
}
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() != 5) {
        qCritical() << "Expected original and compact dictionary directories, vocabulary CSV, and dialogue JSON.";
        return 1;
    }
    const QFileInfo originalFile(QDir(args[1]).filePath("sys.dic"));
    const QFileInfo compactFile(QDir(args[2]).filePath("sys.dic.lzms"));
    if (!compactFile.isFile() || compactFile.size() >= originalFile.size()) {
        qCritical() << "Expected a smaller derived dictionary.";
        return 1;
    }
    QString error;
    const auto index = VocabularyIndex::load(args[3], error);
    if (!index) {
        qCritical() << error;
        return 1;
    }
    QFile dialogue(args[4]);
    if (!dialogue.open(QIODevice::ReadOnly)) {
        qCritical() << dialogue.errorString();
        return 1;
    }
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(dialogue.readAll(), &parseError);
    if (!document.isArray() || document.array().isEmpty()) {
        qCritical() << "Expected a nonempty dialogue array:" << parseError.errorString();
        return 1;
    }
    Tokenizer original(args[1]), compact(args[2]);
    auto originalTagger = openDictionary(args[1]);
    auto compactTagger = openDictionary(args[2]);
    if (!originalTagger || !compactTagger) {
        qCritical() << "Cannot open dictionaries for direct node comparison.";
        return 1;
    }
    qsizetype matched = 0;
    size_t spans = 0;
    const auto records = document.array();
    for (const auto record : records) {
        const auto row = record.toObject();
        const auto id = row.value("id").toString();
        const auto text = row.value("text").toString().toUtf8();
        if (id.isEmpty() || text.isEmpty() || size_t(text.size()) > myasr::core::maxCaptionTextBytes) {
            qCritical() << "Invalid dialogue input at" << id;
            return 1;
        }
        const std::string_view utf8(text.constData(), size_t(text.size()));
        const auto* originalNodes = mecab_sparse_tonode2(originalTagger.get(), text.constData(), size_t(text.size()));
        const auto* compactNodes = mecab_sparse_tonode2(compactTagger.get(), text.constData(), size_t(text.size()));
        if (!originalNodes || !compactNodes || !sameNodes(originalNodes, compactNodes)) {
            qCritical() << "MeCab node path, costs or lookup fields differed at" << id;
            return 1;
        }
        const auto expected = original.analyze(utf8, *index);
        const auto actual = compact.analyze(utf8, *index);
        if (!expected.resourceError.isEmpty() || !actual.resourceError.isEmpty() || expected.spans != actual.spans) {
            qCritical() << "Lookup differed or failed at" << id << expected.resourceError << actual.resourceError;
            return 1;
        }
        if (!actual.spans.empty()) ++matched;
        spans += actual.spans.size();
    }
    qInfo() << index->records() << "vocabulary rows," << records.size() << "dialogue rows,"
            << matched << "with hits," << spans << "identical ordered spans and entry IDs, and identical MeCab nodes.";
    return spans == 0 ? 1 : 0;
}
