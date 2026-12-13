#include "lexicon/Tokenizer.h"
#include "lexicon/LexiconWorker.h"
#include "lexicon/VocabularyIndex.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <algorithm>
#include <array>
#include <cstdio>
#include <vector>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>

using namespace myasr::lexicon;

namespace {
QJsonObject memory() {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                              sizeof(counters))) {
        qFatal("GetProcessMemoryInfo failed");
    }
    return {{"privateBytes", qint64(counters.PrivateUsage)},
            {"workingSetBytes", qint64(counters.WorkingSetSize)},
            {"peakWorkingSetBytes", qint64(counters.PeakWorkingSetSize)},
            {"pagefileBytes", qint64(counters.PagefileUsage)},
            {"peakPagefileBytes", qint64(counters.PeakPagefileUsage)}};
}

double milliseconds(qint64 nanoseconds) { return double(nanoseconds) / 1000000.0; }

double percentile(const std::vector<double>& sorted, double fraction) {
    return sorted[std::min(sorted.size() - 1, size_t(fraction * double(sorted.size() - 1)))];
}

void appendNumber(QCryptographicHash& hash, quint64 n) {
    std::array<char, 8> encoded{};
    for (int i = 0; i < 8; ++i) encoded[size_t(i)] = char((n >> (i * 8)) & 0xff);
    hash.addData(QByteArrayView(encoded.data(), encoded.size()));
}

void measureWarmUp(QJsonObject& report, const QString& directory,
                   const std::shared_ptr<const VocabularyIndex>& index, int leadMs) {
    // Exercise the production worker with a short retention interval so its
    // private memory after expiry can be measured without a two-minute pause.
    LexiconWorker worker(directory, {}, {}, std::chrono::milliseconds(500));
    QEventLoop loop;
    QElapsedTimer wall, lookup;
    wall.start();
    worker.warmUp();
    QTimer::singleShot(leadMs, Qt::PreciseTimer, &loop, [&] {
        report.insert("leadMs", milliseconds(wall.nsecsElapsed()));
        lookup.start();
        worker.analyzeText("猫が窓の外を見ています。", index, [&](Analysis result) {
            report.insert("waitForLookupMs", milliseconds(lookup.nsecsElapsed()));
            if (!result.resourceError.isEmpty() || result.spans.empty())
                qFatal("Queued lookup failed");
            report.insert("active", memory());
            QTimer::singleShot(800, &loop, &QEventLoop::quit);
        });
    });
    QTimer::singleShot(15000, &loop, [] { qFatal("Worker did not finish"); });
    loop.exec();
    report.insert("idle", memory());
}

int printReport(const QJsonObject& report) {
    const auto output = QJsonDocument(report).toJson(QJsonDocument::Compact);
    std::fwrite(output.constData(), 1, size_t(output.size()), stdout);
    std::fputc('\n', stdout);
    return 0;
}
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() != 4 && !(args.size() == 5 && args[3] == "--warm-up")) {
        std::fprintf(stderr, "usage: lexicon_measure <dictionary> <vocabulary.csv> <dialogue.json | --warm-up ms>\n");
        return 2;
    }
    QJsonObject report;
    report.insert("start", memory());
    QElapsedTimer timer;
    timer.start();
    QString error;
    const auto index = VocabularyIndex::load(args[2], error);
    if (!index) qFatal("Vocabulary loading failed: %s", qPrintable(error));
    report.insert("vocabularyLoadMs", milliseconds(timer.nsecsElapsed()));
    report.insert("afterVocabulary", memory());
    if (args.size() == 5) {
        bool ok = false;
        const int lead = args[4].toInt(&ok);
        if (!ok || lead < 0 || lead > 10000) return 2;
        measureWarmUp(report, args[1], index, lead);
        return printReport(report);
    }

    timer.restart();
    auto tokenizer = std::make_unique<Tokenizer>(args[1]);
    report.insert("tokenizerCreateAndSelfTestMs", milliseconds(timer.nsecsElapsed()));
    report.insert("afterTokenizer", memory());

    const QByteArray firstText = QStringLiteral("猫が窓の外を見ています。").toUtf8();
    timer.restart();
    const auto first = tokenizer->analyze({firstText.constData(), size_t(firstText.size())}, *index);
    report.insert("firstLookupMs", milliseconds(timer.nsecsElapsed()));
    if (!first.resourceError.isEmpty()) qFatal("First lookup failed: %s", qPrintable(first.resourceError));
    report.insert("firstLookupSpans", qint64(first.spans.size()));
    report.insert("afterFirstLookup", memory());

    QFile corpus(args[3]);
    if (!corpus.open(QIODevice::ReadOnly)) qFatal("Cannot read dialogue JSON");
    QJsonParseError parseError{};
    const auto json = QJsonDocument::fromJson(corpus.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !json.isArray() || json.array().isEmpty())
        qFatal("Invalid dialogue JSON: %s", qPrintable(parseError.errorString()));
    const auto rows = json.array();
    std::vector<QByteArray> texts;
    texts.reserve(size_t(rows.size()));
    for (const auto& row : rows) {
        const auto text = row.toObject().value("text").toString().toUtf8();
        if (text.isEmpty()) qFatal("Empty dialogue text");
        texts.push_back(text);
    }
    report.insert("afterCorpusRead", memory());

    std::vector<double> latencies;
    latencies.reserve(2000);
    for (size_t i = 0; i < 2000; ++i) {
        const auto& text = texts[i % texts.size()];
        timer.restart();
        const auto result = tokenizer->analyze({text.constData(), size_t(text.size())}, *index);
        latencies.push_back(milliseconds(timer.nsecsElapsed()));
        if (!result.resourceError.isEmpty()) qFatal("Warm lookup failed: %s", qPrintable(result.resourceError));
    }
    std::sort(latencies.begin(), latencies.end());
    report.insert("warmLookupP50Ms", percentile(latencies, .5));
    report.insert("warmLookupP95Ms", percentile(latencies, .95));
    report.insert("afterWarmLookups", memory());

    QCryptographicHash hash(QCryptographicHash::Sha256);
    size_t matched = 0, spans = 0;
    timer.restart();
    for (const auto& text : texts) {
        const auto result = tokenizer->analyze({text.constData(), size_t(text.size())}, *index);
        if (!result.resourceError.isEmpty()) qFatal("Corpus lookup failed: %s", qPrintable(result.resourceError));
        appendNumber(hash, quint64(result.spans.size()));
        matched += !result.spans.empty();
        spans += result.spans.size();
        for (const auto& span : result.spans) {
            appendNumber(hash, span.begin16);
            appendNumber(hash, span.end16);
            appendNumber(hash, span.entryId);
        }
    }
    report.insert("corpusMs", milliseconds(timer.nsecsElapsed()));
    report.insert("corpusRows", qint64(texts.size()));
    report.insert("corpusRowsMatched", qint64(matched));
    report.insert("corpusSpans", qint64(spans));
    report.insert("corpusSha256", QString::fromLatin1(hash.result().toHex()));
    report.insert("afterCorpus", memory());
    tokenizer.reset();
    report.insert("afterRelease", memory());
    return printReport(report);
}
