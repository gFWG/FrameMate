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

using namespace myasr::lexicon;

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
            << matched << "with hits," << spans << "identical ordered spans and entry IDs.";
    return spans == 0 ? 1 : 0;
}
