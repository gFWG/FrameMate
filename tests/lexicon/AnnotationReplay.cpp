#include "desktop/AppComposition.h"
#include "desktop/DesktopViewModel.h"
#include "desktop/WordHitTest.h"
#include "lexicon/Tokenizer.h"
#include "lexicon/LexiconWorker.h"
#include "lexicon/VocabularyIndex.h"
#include "resources/SettingsStore.h"

#include <QAbstractTextDocumentLayout>
#include <QMouseEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QWheelEvent>
#include <QScopeGuard>
#include <QScreen>
#include <QQuickItem>
#include <QQuickTextDocument>
#include <QDir>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextLayout>
#include <QtTest>
#include <future>

using namespace myasr::desktop;
using namespace myasr::lexicon;
using namespace myasr::resources;

namespace {
QString resource(const char* relative) {
    return QCoreApplication::applicationDirPath() + QString::fromLatin1(relative);
}

bool write(const QString& path, QByteArrayView value) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(value.data(), value.size()) == value.size();
}

QRect overlayTestPlacement(QScreen& screen, int width, int height) {
    const auto area = screen.availableGeometry();
    return {area.x() + 40, area.y() + 50, width, height};
}

// A real Windows mouse move or leave can otherwise replace the replay's
// stationary pointer while it waits for annotation or for text to reflow.
class ReplayPointer final : public QObject {
public:
    explicit ReplayPointer(QWindow& window) : window_(window) { window.installEventFilter(this); }
    void move(QPoint local) {
        QMouseEvent event(QEvent::MouseMove, local, window_.mapToGlobal(local),
                          Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&window_, &event);
        QCoreApplication::processEvents();
    }

private:
    bool eventFilter(QObject*, QEvent* event) override {
        return event->spontaneous() && (event->type() == QEvent::MouseMove ||
            event->type() == QEvent::Enter || event->type() == QEvent::Leave);
    }
    QWindow& window_;
};

QPointF charCenter(const QTextDocument& document, int position) {
    const auto block = document.findBlock(position);
    const int offset = position - block.position();
    const auto* layout = block.layout();
    const auto line = layout->lineForTextPosition(offset);
    const auto width = document.characterAt(position).isHighSurrogate() ? 2 : 1;
    const auto x = (line.cursorToX(offset) + line.cursorToX(offset + width)) / 2;
    return layout->position() + QPointF{x, line.y() + line.height() / 2};
}

void replayRecognition(const Effect& effect, ResultInbox& inbox) {
    if (const auto* e = std::get_if<PrepareEndpoint>(&effect))
        inbox.post(EndpointReady{e->run, {1,16000,1,SampleEncoding::SignedPcm,16,16,0,2}});
    else if (const auto* e = std::get_if<PrepareProcessor>(&effect))
        inbox.post(ProcessorReady{e->run});
    else if (const auto* e = std::get_if<PrepareRoute>(&effect))
        inbox.post(RouteReady{e->run});
    else if (const auto* e = std::get_if<StartCapture>(&effect)) {
        inbox.initiateCaptureStart(e->run, []{});
        inbox.post(Started{e->run});
    } else if (const auto* e = std::get_if<CancelRun>(&effect))
        for (const auto owner : {Owner::Endpoint, Owner::Processor, Owner::Route})
            inbox.post(Released{e->run, owner});
}

bool final(AppComposition& app, unsigned sequence, const char* language, const char* text) {
    const auto run = app.snapshot().run;
    if (!run) return false;
    const TurnKey turn{*run, sequence};
    return app.inbox().publish(Open{turn, {1, 16000, sequence}, language}) &&
           app.inbox().publish(Final{turn, {1, 16000, sequence, sequence+1}, text});
}

class AnnotationReplay : public QObject {
    Q_OBJECT
private slots:
    void fixedVocabulary() {
        QString error;
        const auto index = VocabularyIndex::load(resource("/resources/vocabulary.csv"), error);
        QVERIFY2(index, qPrintable(error));
        QCOMPARE(index->records(), 19066);
        QCOMPARE(index->lemmas(), 19066);
        QCOMPARE(index->emptyDefinitions(), 0);
        const auto* cat = index->find("猫", "ネコ");
        QVERIFY(cat);
        QCOMPARE(cat->id, 28806ULL);
        QCOMPARE(cat->reading, QString("ねこ"));
        QCOMPARE(cat->pos1, QString("名詞"));
        QVERIFY(!cat->level);
        QVERIFY(cat->definition.startsWith(QStringLiteral("· 猫")));
        QCOMPARE(index->byId(cat->id), cat);
        const auto* copper = index->find("銅", "ドー");
        QVERIFY(copper);
        QCOMPARE(copper->reading, QString("どう"));
        const auto* sou = index->find("そう", "ソー");
        QVERIFY(sou);
        QCOMPARE(sou->id, 20935ULL);
        QCOMPARE(sou->reading, QStringLiteral("そう"));
        const auto senses = sou->definition.split('\n');
        QVERIFY(senses.size() > 1);
        for (const auto& sense : senses) {
            QVERIFY(sense.startsWith(QStringLiteral("· ")));
            QVERIFY(!sense.contains('|'));
        }
        const auto* coffee = index->byId(13315);
        QVERIFY(coffee);
        QCOMPARE(coffee->reading, QStringLiteral("こーひー"));
    }

    void csvFieldsAndLimits() {
        QTemporaryDir area;
        const auto path = area.filePath("詞 表.csv");
        const QByteArray header = QByteArray::fromHex("efbbbf") + "lemma_id,lemma,pronBase,definition,pos1,level\r\n";
        const QByteArray rows =
            "1,銅,ドウ,\"metal, \"\"copper\"\"\r\n<next line>\",,N5\r\n"
            "2,銅,アカガネ,,,N2\r\n"
            "3,銅,アカガネ,second,,N2\r\n"
            "4,猫,,cat,,N3\n\n";
        QVERIFY(write(path, header + rows));
        QString error;
        const auto index = VocabularyIndex::load(path, error);
        QVERIFY2(index, qPrintable(error));
        QCOMPARE(index->records(), 4);
        const auto* copper = index->find("銅", "ｱｶｶﾞﾈ");
        QVERIFY(copper);
        QCOMPARE(copper->id, 2ULL);
        QCOMPARE(copper->reading, QString("あかがね"));
        QCOMPARE(index->find("銅", "unknown")->definition, QString("metal, \"copper\"\r\n<next line>"));
        QCOMPARE(index->find("猫", "ネコ")->definition, QString("cat"));
        const QList<QByteArray> invalid{
            "1,猫,x,\"no end", "1,猫,x,\"bad\"x,,N5", "1,猫,x,cat,,N0",
            "1,猫,x,cat,,N1\n1,犬,y,dog,,N1", "18446744073709551616,猫,x,cat,,N5",
            "1,猫,x," + QByteArray::fromHex("ff") + ",,N5",
            "1,猫,x," + QByteArray(65536, 'a') + ",,N5",
            "1,猫,x,cat,,N5\n\n2,犬,y,dog,,N5",
            QByteArray(16 * 1024 * 1024, 'a')
        };
        for (const auto& data : invalid) {
            QVERIFY(write(path, header + data));
            QVERIFY(!VocabularyIndex::load(path, error));
            QVERIFY(!error.isEmpty());
        }
        QVERIFY(write(path, "id,pronBase,lemma,definition\n17,ｶﾀｶﾅ,片仮名,katakana\n"));
        QVERIFY(!VocabularyIndex::load(path, error));
        QVERIFY(!error.isEmpty());
        QVERIFY(write(path, "id,pronBase,lemma,definition,level\n17,ｶﾀｶﾅ,片仮名,katakana,N5\n"));
        QVERIFY(!VocabularyIndex::load(path, error));
        QVERIFY(!error.isEmpty());
        QVERIFY(write(path, "lemma_id,lemma,pronBase,definition,pos1\n17,片仮名,ｶﾀｶﾅ,katakana,\n"));
        const auto unranked = VocabularyIndex::load(path, error);
        QVERIFY2(unranked, qPrintable(error));
        const auto* kana = unranked->find("片仮名", "カタカナ");
        QVERIFY(kana);
        QCOMPARE(kana->reading, QString("かたかな"));
        QVERIFY(kana->pos1.isEmpty());
        QVERIFY(!kana->level);
    }

    void manyHomographs() {
        QTemporaryDir area;
        QByteArray data = "lemma_id,lemma,pronBase,definition,pos1,level\n"
                          "1,同,,without reading,,N2\n"
                          "2,同,ドウ,lower match,,N3\n"
                          "3,同,ドウ,first strongest match,,N4\n"
                          "4,同,ドウ,later tie,,N4\n"
                          "5,同,オナジ,default winner,,N5\n";
        for (int id = 6; id <= 200'000; ++id)
            data += QByteArray::number(id) + ",同,別,bulk,,N1\n";
        const auto path = area.filePath("homographs.csv");
        QVERIFY(write(path, data));
        QString error;
        const auto index = VocabularyIndex::load(path, error);
        QVERIFY2(index, qPrintable(error));
        QCOMPARE(index->records(), 200'000);
        QCOMPARE(index->lemmas(), 1);
        QCOMPARE(index->byId(1)->definition, QString("without reading"));
        const QString lemma = "同", reading = "ドウ", absent = "不明";
        QCOMPARE(index->find(lemma, {})->id, 5);
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 4096; ++i) {
            QCOMPARE(index->find(lemma, reading)->id, 3);
            QCOMPARE(index->find(lemma, absent)->id, 5);
            if (i % 16 == 15)
                QVERIFY2(timer.elapsed() < 1800, "repeated lookup traversed the homograph bucket");
        }
        qInfo() << "8,192 queries in a 200,000-row homograph bucket, milliseconds:" << timer.elapsed();
    }

    void mergedVocabularyFields() {
        QTemporaryDir area;
        const auto path = area.filePath("merged.csv");
        const QByteArray header = "lemma_id,lemma,pronBase,definition,pos1";
        QVERIFY(write(path, header + ",level\n"
            "11,同,おなじ,same,形状詞,N5\n"
            "12,同,どう,\"same, identical\",接頭辞,\n"));
        QString error;
        const auto index = VocabularyIndex::load(path, error);
        QVERIFY2(index, qPrintable(error));
        const auto* exact = index->find("同", "ドウ");
        QVERIFY(exact);
        QCOMPARE(exact->id, 12ULL);
        QCOMPARE(exact->reading, QString("どう"));
        QCOMPARE(exact->definition, QString("same, identical"));
        QCOMPARE(exact->pos1, QString("接頭辞"));
        QVERIFY(!exact->level);
        QCOMPARE(index->find("同", QString{})->id, 11ULL);
        QCOMPARE(index->byId(11)->level, std::optional<int>(5));

        QVERIFY(write(path, header + ",level\n11,同,おなじ,same,形状詞,N0\n"));
        QVERIFY(!VocabularyIndex::load(path, error));
        QVERIFY(!error.isEmpty());

        QVERIFY(write(path, header + ",reading,level\n"
            "11,同,ドー,\"· 相同\n· 同一个\",接頭辞,ドウ,N3\n"
            "12,同,オナジ,相同,形状詞,,N5\n"));
        const auto withDisplayReading = VocabularyIndex::load(path, error);
        QVERIFY2(withDisplayReading, qPrintable(error));
        const auto* displayVariant = withDisplayReading->find("同", "ドー");
        QVERIFY(displayVariant);
        QCOMPARE(displayVariant->id, 11ULL);
        QCOMPARE(displayVariant->reading, QStringLiteral("どう"));
        QCOMPARE(displayVariant->definition, QStringLiteral("· 相同\n· 同一个"));
        QCOMPARE(displayVariant->level, std::optional<int>(3));
        const auto* unmodifiedReading = withDisplayReading->find("同", "オナジ");
        QVERIFY(unmodifiedReading);
        QCOMPARE(unmodifiedReading->reading, QStringLiteral("おなじ"));
        QCOMPARE(withDisplayReading->find("同", "ドウ"), unmodifiedReading);
    }

    void nativeSpans() {
        QString error;
        const auto index = VocabularyIndex::load(resource("/resources/vocabulary.csv"), error);
        QVERIFY2(index, qPrintable(error));
        QTemporaryDir unicodeArea(resource("/分词 资源-XXXXXX"));
        QVERIFY(unicodeArea.isValid());
        const QDir installed(resource("/resources/unidic"));
        for (const auto& name : installed.entryList(QDir::Files)) {
            QVERIFY(QFile::copy(installed.filePath(name), unicodeArea.filePath(name)));
        }
        Tokenizer tokenizer(unicodeArea.path());
        auto result = tokenizer.analyze("𠮷、猫 猫\r\n食べました。", *index);
        QVERIFY2(result.resourceError.isEmpty(), qPrintable(result.resourceError));
        const auto* cat = index->find("猫", "ネコ");
        const auto* eat = index->find("食べる", "タベル");
        QVERIFY(cat && eat);
        QCOMPARE(result.spans, (std::vector<WordSpan>{{3,4,cat->id},{5,6,cat->id},{8,13,eat->id}}));

        const auto longText = std::string(4095, 'x') + "𠮷 猫";
        QCOMPARE(tokenizer.analyze(longText, *index).spans, (std::vector<WordSpan>{{4098,4099,cat->id}}));

        const auto words = unicodeArea.filePath("前 缀.csv");
        QVERIFY(write(words, "lemma_id,lemma,pronBase,definition,pos1,level\n"
            "3,可能,カノウ,possible,,N1\n9,不可能,フカノウ,impossible,,N2\n"
            "10,超大型,チョウオオガタ,large,,N3\n11,超大型犬,チョウオオガタケン,giant dog,,N4\n"
            "12,食べる,タベル,to eat,,N5\n"));
        const auto compounds = VocabularyIndex::load(words, error);
        QVERIFY2(compounds, qPrintable(error));
        result = tokenizer.analyze("不可能 不 可能 超大型犬 食べてた 食べ ました。", *compounds);
        QCOMPARE(result.spans, (std::vector<WordSpan>{{0,3,9},{6,8,3},{9,13,11},{14,18,12},{19,21,12}}));

        Tokenizer missing(resource("/resources/missing"));
        QVERIFY(!missing.analyze("猫", *index).resourceError.isEmpty());
    }

    void compressedResourceIntegrity_data() {
        QTest::addColumn<QString>("file");
        QTest::addColumn<int>("offset");
        QTest::newRow("matrix-truncated") << "matrix.bin.lzms" << -1;
        QTest::newRow("sys-header") << "sys.dic.lzms" << 16;
        QTest::newRow("matrix-length") << "matrix.bin.lzms" << 51;
        QTest::newRow("sys-data") << "sys.dic.lzms" << 8192;
        QTest::newRow("matrix-missing") << "matrix.bin.lzms" << -2;
        QTest::newRow("sys-missing") << "sys.dic.lzms" << -2;
        QTest::newRow("matrix-wrong-stream") << "matrix.bin.lzms" << -3;
        QTest::newRow("sys-wrong-stream") << "sys.dic.lzms" << -3;
    }

    void compressedResourceIntegrity() {
        QFETCH(QString, file);
        QFETCH(int, offset);
        QTemporaryDir area;
        QVERIFY(area.isValid());
        const QDir installed(resource("/resources/unidic"));
        for (const auto& name : installed.entryList(QDir::Files))
            QVERIFY(QFile::copy(installed.filePath(name), area.filePath(name)));
        QFile damaged(area.filePath(file));
        if (offset == -2) {
            QVERIFY(damaged.remove());
        } else if (offset == -3) {
            QVERIFY(damaged.remove());
            const auto other = file == "matrix.bin.lzms" ? "sys.dic.lzms" : "matrix.bin.lzms";
            QVERIFY(QFile::copy(area.filePath(other), area.filePath(file)));
        } else {
            QVERIFY(damaged.open(QIODevice::ReadWrite));
            if (offset < 0) {
                QVERIFY(damaged.resize(damaged.size() - 1));
            } else {
                QVERIFY(damaged.seek(offset));
                char byte{};
                QVERIFY(damaged.getChar(&byte));
                QVERIFY(damaged.seek(offset));
                QVERIFY(damaged.putChar(char(byte ^ 0x40)));
            }
            damaged.close();
        }
        QString error;
        const auto index = VocabularyIndex::load(resource("/resources/vocabulary.csv"), error);
        QVERIFY(index);
        const auto result = Tokenizer(area.path()).analyze("猫", *index);
        QVERIFY(!result.resourceError.isEmpty());
        QVERIFY(result.spans.empty());
    }

    void concurrentTokenizerInstances() {
        QString error;
        const auto index = VocabularyIndex::load(resource("/resources/vocabulary.csv"), error);
        QVERIFY2(index, qPrintable(error));
        const auto directory = resource("/resources/unidic");
        const auto run = [directory, index] {
            Tokenizer tokenizer(directory);
            for (int i = 0; i < 12; ++i) {
                const auto result = tokenizer.analyze("猫が窓の外を見ています。", *index);
                if (!result.resourceError.isEmpty() || result.spans.empty()) return false;
            }
            return true;
        };
        auto a = std::async(std::launch::async, run);
        auto b = std::async(std::launch::async, run);
        QVERIFY(a.get());
        QVERIFY(b.get());
    }

    void workerWarmUpAndIdleRelease() {
        QTemporaryDir area;
        QVERIFY(area.isValid());
        const QDir installed(resource("/resources/unidic"));
        for (const auto& name : installed.entryList(QDir::Files))
            QVERIFY(QFile::copy(installed.filePath(name), area.filePath(name)));
        QString error;
        const auto index = VocabularyIndex::load(resource("/resources/vocabulary.csv"), error);
        QVERIFY(index);
        std::optional<Analysis> result;
        LexiconWorker worker(area.path(), {}, {}, std::chrono::milliseconds(500));
        auto lookup = [&] {
            result.reset();
            worker.analyzeText("猫", index, [&](Analysis value) { result = std::move(value); });
        };
        worker.warmUp();
        lookup();
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->spans.size(), size_t(1));
        // An active tokenizer owns the decoded bytes. Once idle, the next
        // lookup must reopen the resource and notice it is no longer valid.
        QVERIFY(write(area.filePath("sys.dic.lzms"), "broken"));
        lookup();
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->spans.size(), size_t(1));
        QTest::qWait(800);
        lookup();
        QTRY_VERIFY(result.has_value());
        QVERIFY(!result->resourceError.isEmpty());
    }

    void rejectsWrongNativeSchema_data() {
        QTest::addColumn<bool>("masquerade");
        QTest::newRow("utf8-ipadic") << false;
        QTest::newRow("unidic-config-with-ipadic-rows") << true;
    }

    void rejectsWrongNativeSchema() {
        QFETCH(bool, masquerade);
        const QDir ipadic(QStringLiteral(MYASR_TEST_IPADIC_DIR));
        QTemporaryDir area(resource("/错误 词典-XXXXXX"));
        QVERIFY(area.isValid());
        for (const auto* name : {"sys.dic", "unk.dic", "matrix.bin", "char.bin"})
            QVERIFY(QFile::copy(ipadic.filePath(name), area.filePath(name)));
        QVERIFY(QFile::copy(resource("/resources/unidic/mecabrc"), area.filePath("mecabrc")));
        const auto dicrc = masquerade ? resource("/resources/unidic/dicrc") : ipadic.filePath("dicrc");
        QVERIFY(QFile::copy(dicrc, area.filePath("dicrc")));

        QString error;
        const auto index = VocabularyIndex::load(resource("/resources/vocabulary.csv"), error);
        QVERIFY2(index, qPrintable(error));
        Tokenizer tokenizer(area.path());
        const auto result = tokenizer.analyze("猫 食べました。", *index);
        QVERIFY2(!result.resourceError.isEmpty(), "accepted UTF-8 format 102 with IPADIC feature columns");
        QVERIFY(result.resourceError.contains(QStringLiteral("修复")));
        QVERIFY(result.spans.empty());
    }

    void nativePronBaseWins() {
        QTemporaryDir area;
        const auto words = area.filePath("phonetics.csv");
        QVERIFY(write(words, "lemma_id,lemma,pronBase,definition,pos1,level\n"
            "1,食べる,タベ,inflected reading,,N5\n"
            "2,食べる,タベル,base reading,,N1\n"));
        QString error;
        const auto index = VocabularyIndex::load(words, error);
        QVERIFY2(index, qPrintable(error));
        QCOMPARE(index->find("食べる", {})->id, 1);
        Tokenizer tokenizer(resource("/resources/unidic"));
        const auto result = tokenizer.analyze("食べました。", *index);
        QVERIFY2(result.resourceError.isEmpty(), qPrintable(result.resourceError));
        QCOMPARE(result.spans, (std::vector<WordSpan>{{0,5,2}}));
    }

    void documentCoordinates() {
        const QString original = "𠮷、猫 猫\r\n猫";
        QTextDocument document;
        document.setDocumentMargin(0);
        document.setDefaultFont(QFont("Yu Gothic UI", 20));
        document.setTextWidth(150);
        document.setPlainText(original);
        document.documentLayout();
        WordHitTest hit;
        QCOMPARE(hit.at(document, original, charCenter(document, 0)), 0);
        QCOMPARE(hit.at(document, original, charCenter(document, 3)), 3);
        QCOMPARE(hit.at(document, original, charCenter(document, 4)), -1);
        QCOMPARE(hit.at(document, original, charCenter(document, 5)), 5);
        QCOMPARE(hit.at(document, original, charCenter(document, 7)), 8);
        QCOMPARE(hit.at(document, original, QPointF(149, charCenter(document, 7).y())), -1);
        document.setTextWidth(58);
        document.documentLayout()->documentSize();
        QCOMPARE(hit.at(document, original, charCenter(document, 5)), 5);
    }

    void staleSourceAndPriority() {
        QTemporaryDir area;
        const auto csv = area.filePath("词表.csv");
        QVERIFY(write(csv, "lemma_id,lemma,pronBase,definition,pos1,level\n1,猫,ネコ,old,,N5\n"));
        QSemaphore entered, release;
        QMutex orderMutex;
        QStringList order;
        AppComposition app(replayRecognition, std::chrono::steady_clock::now, []{return true;},
            [&](std::string_view text, const VocabularyIndex& dictionary) {
                int sequence;
                {
                    QMutexLocker lock(&orderMutex);
                    order.append(QString::fromUtf8(text.data(), qsizetype(text.size())));
                    sequence = int(order.size());
                }
                if (sequence == 1) {
                    entered.release();
                    if (!release.tryAcquire(1, 5000)) return Analysis{};
                }
                const auto* cat = dictionary.find("猫", "ネコ");
                if (text == "無") return Analysis{};
                return Analysis{{{0, 1, cat->id}}, {}};
            });
        const auto allowExit = qScopeGuard([&]{ release.release(); });
        SettingsStore settings(app, area.filePath("settings.json"));
        settings.load();
        QTRY_VERIFY(settings.ready());
        settings.submit({{"dictionary.csvPath", csv}, {"display.historyLimit", 3}}, KeyEdit::Keep, {});
        QTRY_COMPARE(app.snapshot().revision, 1ULL);
        app.dispatch(DesktopAvailable{true});
        QTRY_COMPARE(app.snapshot().phase, Phase::Running);
        QVERIFY(final(app, 1, "ja", "猫"));
        QTRY_COMPARE(entered.available(), 1);
        QVERIFY(final(app, 2, "ja", "猫 猫"));
        QVERIFY(final(app, 3, "ja", "無"));
        QTRY_VERIFY(app.snapshot().captions.main && app.snapshot().captions.main->text == "無");

        app.dispatch(Visibility{false});
        settings.submit({{"recognition.language", "en"}}, KeyEdit::Keep, {});
        QTRY_COMPARE(app.snapshot().language, std::string("en"));
        app.dispatch(Visibility{true});
        QTRY_COMPARE(app.snapshot().phase, Phase::Running);
        QVERIFY(final(app, 1, "en", "English"));
        QTRY_VERIFY(app.snapshot().captions.main && app.snapshot().captions.main->text == "English");
        app.dispatch(Navigate{HistoryDirection::Previous});
        app.dispatch(Navigate{HistoryDirection::Previous});
        QCOMPARE(app.snapshot().captions.main->text, std::string("猫 猫"));
        QVERIFY(write(csv, "lemma_id,lemma,pronBase,definition,pos1,level\n2,猫,ネコ,new,,N5\n"));
        settings.submit({{"dictionary.csvPath", csv}}, KeyEdit::Keep, {});
        QTRY_COMPARE(app.snapshot().revision, 3ULL);
        const auto calls = [&] {
            QMutexLocker lock(&orderMutex);
            return order;
        };
        QCOMPARE(calls(), QStringList{"猫"});
        release.release();
        QTRY_VERIFY(app.snapshot().captions.main->annotation);
        QCOMPARE(app.snapshot().captions.main->annotation->spans, (std::vector<WordSpan>{{0, 1, 2}}));
        QVERIFY(!app.snapshot().captions.preview->annotation);
        app.dispatch(Navigate{HistoryDirection::Next});
        QTRY_VERIFY(app.snapshot().captions.main->annotation);
        QVERIFY(app.snapshot().captions.main->annotation->spans.empty());
        app.dispatch(ReturnToLive{});
        QVERIFY(!app.snapshot().captions.main->annotation);
        QCOMPARE(calls(), (QStringList{"猫", "猫 猫", "無"}));
    }

    void nativeOverlayHover() {
        QTemporaryDir area;
        QSemaphore entered, release;
        bool first = true;
        AppComposition app(replayRecognition, std::chrono::steady_clock::now, []{return true;},
            [&](std::string_view original, const VocabularyIndex& index) {
                if (first) {
                    first = false;
                    entered.release();
                    if (!release.tryAcquire(1, 5000)) return Analysis{};
                }
                const auto text = QString::fromUtf8(original.data(), qsizetype(original.size()));
                const auto* cat = index.find("猫", "ネコ");
                Analysis result;
                for (qsizetype i = text.indexOf(QChar(u'猫')); i >= 0; i = text.indexOf(QChar(u'猫'), i + 1))
                    result.spans.push_back({std::uint32_t(i), std::uint32_t(i + 1), cat->id});
                return result;
            });
        const auto allowExit = qScopeGuard([&]{ release.release(); });
        QVERIFY(app.start(false));
        SettingsStore settings(app, area.filePath("settings.json"));
        settings.load();
        QTRY_COMPARE(settings.pending(), 0);
        app.dispatch(DesktopAvailable{true});
        QTRY_COMPARE(app.snapshot().phase, Phase::Running);

        auto& window = app.overlay();
        ReplayPointer pointer(window);
        window.setGeometry(overlayTestPlacement(*window.screen(), 410, 120));
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const auto main = window.rootObject()->findChild<QQuickItem*>("mainText");
        const auto preview = window.rootObject()->findChild<QQuickItem*>("previewText");
        QVERIFY(main && preview);
        QVERIFY(final(app, 1, "ja", "𠮷、猫 猫\r\n猫"));
        QTRY_COMPARE(entered.available(), 1);
        QTRY_COMPARE(main->property("text").toString(), QString("𠮷、猫 猫\n猫"));
        const auto tip = [&]{return window.property("wordTip").toMap();};
        const auto move = [&](QQuickItem* item, int renderedPosition) {
            const auto quick = item->property("textDocument").value<QQuickTextDocument*>();
            QVERIFY(quick && quick->textDocument());
            auto* document = quick->textDocument();
            document->documentLayout()->documentSize();
            const auto local = item->mapToScene(charCenter(*document, renderedPosition));
            QVERIFY(QRectF(0,0,window.width(),window.height()).contains(local));
            pointer.move(local.toPoint());
        };
        QTRY_COMPARE(window.height(), std::max(100, qCeil(window.rootObject()->property("desiredHeight").toDouble())));
        move(main, 3);
        QVERIFY(tip().isEmpty());
        release.release();
        QTRY_COMPARE(tip().value("reading").toString(), QString("ねこ"));
        QCOMPARE(tip().value("pos1").toString(), QString("名詞"));
        QVERIFY(tip().value("level").toString().isEmpty());
        const auto catDefinition = tip().value("definition").toString();
        QVERIFY(catDefinition.startsWith(QStringLiteral("· 猫")));
        QVERIFY(catDefinition.contains(QStringLiteral("\n· ")));
        const auto* wordTip = window.rootObject()->findChild<QQuickItem*>("wordTip");
        QVERIFY(wordTip);
        const auto labels = wordTip->findChildren<QQuickItem*>();
        const auto definitionLabel = std::find_if(labels.begin(), labels.end(), [&](const auto* label) {
            return label->property("text").toString() == catDefinition;
        });
        QVERIFY(definitionLabel != labels.end());
        QVERIFY((*definitionLabel)->property("lineCount").toInt() > 1);
        QCOMPARE(tip().value("begin16").toInt(), 3);
        const auto* marked = main->property("textDocument").value<QQuickTextDocument*>()->textDocument();
        const auto markColor = [&](int position) {
            const auto block = marked->findBlock(position);
            const auto offset = position - block.position();
            for (const auto& range : block.layout()->formats())
                if (offset >= range.start && offset < range.start + range.length &&
                    range.format.underlineStyle() == QTextCharFormat::DotLine) return range.format.underlineColor();
            return QColor{};
        };
        const auto hasMark = [&](int position) { return markColor(position).isValid(); };
        QTRY_VERIFY(hasMark(3) && hasMark(5) && hasMark(7));
        QVERIFY(!hasMark(2) && !hasMark(4));
        QCOMPARE(markColor(3), QColor("#ffd166"));
        settings.submit({{"display.foreground", "#201C20"}, {"display.background", "#FFFFFF"}}, KeyEdit::Keep, {});
        QTRY_COMPARE(markColor(3), QColor("#925210"));
        settings.submit({{"display.lookupUnderline", false}}, KeyEdit::Keep, {});
        QTRY_VERIFY(!app.snapshot().display.lookupUnderline);
        QTRY_VERIFY(!hasMark(3) && !hasMark(5) && !hasMark(7));
        move(main, 3);
        QTRY_COMPARE(tip().value("reading").toString(), QString("ねこ"));
        settings.submit({{"display.lookupUnderline", true}}, KeyEdit::Keep, {});
        QTRY_VERIFY(app.snapshot().display.lookupUnderline);
        QTRY_VERIFY(hasMark(3) && hasMark(5) && hasMark(7));
        move(main, 4);
        QTRY_VERIFY(tip().isEmpty());

        // Adjacent lookup targets leave a hittable glyph at the right edge at any font size.
        const auto longText = (QString("猫\n空\n猫\n") + QString("猫").repeated(960)).toUtf8();
        QVERIFY(final(app, 2, "ja", longText.constData()));
        QTRY_VERIFY(app.snapshot().captions.main && app.snapshot().captions.main->annotation &&
                    app.snapshot().captions.main->historyId == HistoryId{2});
        app.dispatch(Navigate{HistoryDirection::Previous});
        QTRY_VERIFY(preview->isVisible());
        const auto pane = window.rootObject()->findChild<QQuickItem*>("previewPane");
        QVERIFY(pane);
        for (auto* screen : QGuiApplication::screens()) {
            window.setScreen(screen);
            window.setGeometry(overlayTestPlacement(*screen, 410, 300));
            QTRY_COMPARE(window.screen(), screen);
            QTRY_COMPARE(window.devicePixelRatio(), screen->devicePixelRatio());
            QTest::qWait(80);
            qInfo() << "native screen" << screen->geometry() << "DPR" << window.devicePixelRatio();

            move(main, 5);
            QTRY_COMPARE(tip().value("begin16").toInt(), 5);
            QVERIFY(!tip().value("preview").toBool());
            move(main, 7);
            QTRY_COMPARE(tip().value("begin16").toInt(), 8);
            move(preview, 0);
            QTRY_COMPARE(tip().value("definition").toString(), catDefinition);
            QVERIFY(tip().value("preview").toBool());
            QCOMPARE(tip().value("begin16").toInt(), 0);

            const auto* quick = preview->property("textDocument").value<QQuickTextDocument*>();
            const auto* document = quick->textDocument();
            const auto line = charCenter(*document, 2).y() - charCenter(*document, 0).y();
            QVERIFY(line > 0);
            QVERIFY(pane->setProperty("contentY", line));
            QTest::qWait(35);
            QVERIFY(tip().isEmpty());
            QVERIFY(pane->setProperty("contentY", 2 * line));
            QTRY_COMPARE(tip().value("begin16").toInt(), 4);
            QVERIFY(pane->setProperty("contentY", 0));
            QTRY_VERIFY(tip().contains("begin16") && tip().value("begin16").toInt() == 0);

            const auto paragraph = document->findBlock(6);
            const auto body = paragraph.text();
            int wrapped = -1;
            for (auto pos = body.indexOf(QChar(u'猫')); pos >= 0; pos = body.indexOf(QChar(u'猫'), pos + 1)) {
                const auto layoutLine = paragraph.layout()->lineForTextPosition(int(pos));
                const auto scene = preview->mapToScene(charCenter(*document, paragraph.position() + int(pos)));
                if (layoutLine.lineNumber() != 0 && scene.x() > 270) {
                    wrapped = paragraph.position() + int(pos);
                    break;
                }
            }
            QVERIFY(wrapped >= 0);
            // Bring the wrapped glyph into the preview at the current font size and DPI.
            const auto center = charCenter(*document, wrapped);
            QVERIFY(pane->setProperty("contentY", std::max(0., center.y() - pane->height() / 2)));
            QVERIFY(pane->contains(pane->mapFromScene(preview->mapToScene(center))));
            move(preview, wrapped);
            QTRY_COMPARE(tip().value("begin16").toInt(), wrapped);
            window.resize(260, window.height());
            QTRY_COMPARE(window.width(), 260);
            QTRY_VERIFY(tip().isEmpty());
            window.resize(410, window.height());
            QTRY_COMPARE(tip().value("begin16").toInt(), wrapped);
            QVERIFY(pane->setProperty("contentY", 0));
        }
        app.dispatch(ReturnToLive{});
        QVERIFY(tip().isEmpty());
        app.dispatch(Navigate{HistoryDirection::Previous});
        move(main, 3);
        QTRY_COMPARE(tip().value("begin16").toInt(), 3);
        const auto replacement = area.filePath("会话词表.csv");
        QVERIFY(write(replacement, "lemma_id,lemma,pronBase,definition,pos1,level\n1,猫,ﾈｺ,\"<b>cat</b>\n字义\",,N5\n"));
        settings.submit({{"dictionary.csvPath", replacement}}, KeyEdit::Keep, {});
        QTRY_COMPARE(tip().value("definition").toString(), QString("<b>cat</b>\n字义"));
        QCOMPARE(tip().value("reading").toString(), QString("ねこ"));
        QCOMPARE(tip().value("level").toString(), QString("N5"));
        QVERIFY(tip().value("pos1").toString().isEmpty());
        app.dispatch(Visibility{false});
        QVERIFY(tip().isEmpty());
    }

    void longDefinitionWheel() {
        QTemporaryDir area;
        QStringList lines;
        for (int line = 1; line < 80; ++line) lines.append(QStringLiteral("Definition line %1").arg(line));
        lines.append("Last definition line");
        const auto definition = lines.join('\n');
        const auto csv = area.filePath("long.csv");
        QVERIFY(write(csv, "lemma_id,lemma,pronBase,definition,pos1,level\n1,猫,ネコ,\"" +
            definition.toUtf8() + "\",,N5\n"));
        AppComposition app(replayRecognition, std::chrono::steady_clock::now, []{return true;});
        QVERIFY(app.start(false));
        SettingsStore settings(app, area.filePath("settings.json"));
        settings.load();
        QTRY_VERIFY(settings.ready());
        settings.submit({{"dictionary.csvPath", csv}}, KeyEdit::Keep, {});
        QTRY_COMPARE(app.snapshot().revision, 1ULL);
        app.dispatch(DesktopAvailable{true});
        QTRY_COMPARE(app.snapshot().phase, Phase::Running);
        QVERIFY(final(app, 1, "ja", "猫 空"));
        QTRY_VERIFY(app.snapshot().captions.main && app.snapshot().captions.main->annotation);

        auto& window = app.overlay();
        ReplayPointer pointer(window);
        window.setGeometry(overlayTestPlacement(*window.screen(), 410, 120));
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const auto main = window.rootObject()->findChild<QQuickItem*>("mainText");
        const auto pane = window.rootObject()->findChild<QQuickItem*>("mainPane");
        const auto tip = window.rootObject()->findChild<QQuickItem*>("wordTip");
        const auto tipWindow = window.rootObject()->findChild<QQuickWindow*>("wordTipWindow");
        QVERIFY(main && pane && tip && tipWindow);
        QTRY_COMPARE(window.rootObject()->width(), 410.);
        QTRY_COMPARE(main->property("text").toString(), QString("猫 空"));
        QTRY_COMPARE(window.height(), std::max(100, qCeil(window.rootObject()->property("desiredHeight").toDouble())));
        const auto* quick = main->property("textDocument").value<QQuickTextDocument*>();
        QVERIFY(quick && quick->textDocument());
        auto* document = quick->textDocument();
        document->documentLayout()->documentSize();
        const auto center = main->mapToScene(charCenter(*document, 0)).toPoint();
        pointer.move(center);
        QTRY_VERIFY(tip->isVisible());
        QTRY_VERIFY(tipWindow->isVisible());
        QVERIFY(tipWindow->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
        QVERIFY(tipWindow->width() <= 560);
        QVERIFY(tipWindow->height() <= tipWindow->screen()->availableGeometry().height() / 2);
        QVERIFY(tipWindow->screen()->availableGeometry().contains(tipWindow->geometry()));
        QVERIFY(tipWindow->height() > window.height());
        const auto screenshots = qEnvironmentVariable("MYASR_UI_SCREENSHOTS");
        const auto labels = tip->findChildren<QQuickItem*>();
        const auto item = std::find_if(labels.begin(), labels.end(), [](const auto* child) {
            return child->property("text").toString().endsWith("Last definition line");
        });
        QVERIFY(item != labels.end());
        auto* text = *item;
        auto* accent = tip->findChild<QQuickItem*>("wordTipAccent");
        auto* reading = tip->findChild<QQuickItem*>("wordTipReading");
        auto* level = tip->findChild<QQuickItem*>("wordTipLevel");
        QVERIFY(accent && reading && level);
        for (const bool dark : {false, true}) {
            const QString scheme = dark ? "dark" : "light";
            app.desktop().previewTheme(scheme);
            QTRY_COMPARE(tip->property("color").value<QColor>(), QColor(dark ? "#201c20" : "#fff8f0"));
            QCOMPARE(accent->property("color").value<QColor>(), QColor(dark ? "#ff979b" : "#ff7f83"));
            QCOMPARE(reading->property("color").value<QColor>(), QColor(dark ? "#ffda85" : "#ffd166"));
            QCOMPARE(level->property("color").value<QColor>(), QColor(dark ? "#ffbf70" : "#ffb347"));
            QCOMPARE(text->property("color").value<QColor>(), QColor(dark ? "#fff4ec" : "#39292e"));
            QVERIFY(tipWindow->isVisible());
            if (!screenshots.isEmpty()) {
                QTest::qWait(120);
                QVERIFY(tipWindow->grabWindow().save(QDir(screenshots).filePath("lookup-scroll-" + scheme + ".png")));
            }
        }
        app.desktop().previewTheme("system");
        const auto textPosition = [&] { return text->mapToItem(tip, QPointF{}).y(); };
        const auto bottom = [&] { return textPosition() + text->property("contentHeight").toReal(); };
        const auto wheel = [&](const QPoint& at, int delta) {
            QWheelEvent event(at, window.mapToGlobal(at), {}, {0, delta}, Qt::NoButton,
                              Qt::NoModifier, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(&window, &event);
        };

        const auto viewport = tip->findChild<QQuickItem*>("wordTipViewport");
        QVERIFY(viewport && viewport->clip());
        QTRY_VERIFY(viewport->property("contentHeight").toReal() > viewport->height());
        const auto start = textPosition();
        QVERIFY(bottom() > tip->height());
        wheel(center, -120);
        QTRY_VERIFY2(textPosition() < start, "wheel did not move the overflowing definition text");
        QEvent leave(QEvent::Leave);
        QCoreApplication::sendEvent(&window, &leave);
        QEnterEvent enterCard(QPointF(20, 20), QPointF(20, 20), tipWindow->mapToGlobal(QPoint(20, 20)));
        QCoreApplication::sendEvent(tipWindow, &enterCard);
        QTest::qWait(250);
        QVERIFY(tip->isVisible());
        const auto beforeCardWheel = textPosition();
        const QPoint cardPoint(20, 20);
        QWheelEvent cardWheel(cardPoint, tipWindow->mapToGlobal(cardPoint), {}, {0, -120}, Qt::NoButton,
                              Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(tipWindow, &cardWheel);
        QTRY_VERIFY(textPosition() < beforeCardWheel);
        for (int i = 0; i < 80; ++i) wheel(center, -120);
        QTRY_VERIFY(text->mapToItem(viewport, QPointF{}).y() +
                    text->property("contentHeight").toReal() <= viewport->height() + 0.01);
        QCOMPARE(viewport->property("contentY").toReal(),
                 viewport->property("contentHeight").toReal() - viewport->height());
        const auto atEnd = textPosition();
        QCOMPARE(pane->property("contentY").toReal(), 0.);
        pointer.move(center + QPoint(1, 0));
        QCOMPARE(textPosition(), atEnd);
        pointer.move(main->mapToScene(charCenter(*document, 1)).toPoint());
        QTRY_VERIFY(!tip->isVisible());
        pointer.move(center);
        QTRY_VERIFY(tip->isVisible());
        QCOMPARE(textPosition(), start);

        QVERIFY(write(csv, "lemma_id,lemma,pronBase,definition,pos1,level\n2,猫,ネコ,猫。常见的家养动物。,名词,N5\n"));
        settings.submit({{"dictionary.csvPath", csv}}, KeyEdit::Keep, {});
        QTRY_COMPARE(app.snapshot().revision, 2ULL);
        const auto longCaption = (QString("猫\n") + QString("空\n").repeated(240)).toUtf8();
        QVERIFY(final(app, 2, "ja", longCaption.constData()));
        QTRY_VERIFY(app.snapshot().captions.main && app.snapshot().captions.main->annotation &&
                    app.snapshot().captions.main->historyId == HistoryId{2});
        const auto top = window.geometry().top();
        QTRY_COMPARE(window.geometry().bottom(), window.screen()->availableGeometry().bottom());
        QCOMPARE(window.geometry().top(), top);
        document->documentLayout()->documentSize();
        const auto catPoint = main->mapToScene(charCenter(*document, 0)).toPoint();
        pointer.move(catPoint);
        QTRY_COMPARE(window.property("wordTip").toMap().value("definition").toString(),
                     QStringLiteral("猫。常见的家养动物。"));
        QVERIFY(viewport->property("contentHeight").toReal() <= viewport->height());
        if (!screenshots.isEmpty()) {
            for (const QString scheme : {QStringLiteral("light"), QStringLiteral("dark")}) {
                app.desktop().previewTheme(scheme);
                QTest::qWait(120);
                QVERIFY(tipWindow->grabWindow().save(QDir(screenshots).filePath("lookup-card-" + scheme + ".png")));
            }
            app.desktop().previewTheme("system");
        }
        wheel(catPoint, -120);
        QTRY_VERIFY(pane->property("contentY").toReal() > 0);
        QTRY_VERIFY(!tip->isVisible());
    }

    void settingsPublication() {
        QTemporaryDir area;
        const auto path = area.filePath("settings.json");
        const auto csv = area.filePath("詞 表.csv");
        AppComposition app(replayRecognition, std::chrono::steady_clock::now, []{return false;});
        SettingsStore settings(app, path);
        settings.load();
        QTRY_COMPARE(settings.pending(), 0);
        QVERIFY(settings.ready());
        QVERIFY(app.snapshot().loaded);
        app.dispatch(DesktopAvailable{true});
        QTRY_COMPARE(app.snapshot().phase, Phase::Running);
        QVERIFY(final(app, 1, "ja", "猫"));
        const auto activeAnnotation = [&] {
            const auto view = app.snapshot().captions.main;
            return view ? view->annotation : std::nullopt;
        };
        QTRY_VERIFY(activeAnnotation() && activeAnnotation()->spans.size() == 1);
        const auto original = *activeAnnotation();

        QVERIFY(write(csv, "lemma_id,lemma,pronBase,definition,pos1,level\n1,猫,ネコ,first,,N5\n"));
        settings.submit({{"dictionary.csvPath", csv}}, KeyEdit::Keep, {});
        QTRY_COMPARE(settings.pending(), 0);
        QCOMPARE(app.snapshot().revision, 1ULL);
        QCOMPARE(app.snapshot().saved->dictionaryPath, std::optional(csv.toStdString()));
        QTRY_VERIFY(activeAnnotation() && activeAnnotation()->version > original.version);
        const auto first = *activeAnnotation();
        QCOMPARE(first.spans, (std::vector<WordSpan>{{0,1,1}}));

        QVERIFY(write(csv, "lemma_id,lemma,pronBase,definition,pos1,level\n1,猫,ネコ,\"bad,,N5\n"));
        settings.submit({{"dictionary.csvPath", csv}}, KeyEdit::Keep, {});
        QTRY_COMPARE(settings.pending(), 0);
        QCOMPARE(app.snapshot().revision, 1ULL);
        QCOMPARE(activeAnnotation(), std::optional(first));
        settings.submit({{"display.historyLimit", 12}}, KeyEdit::Keep, {});
        QTRY_COMPARE(app.snapshot().revision, 2ULL);
        QCOMPARE(activeAnnotation(), std::optional(first));

        QVERIFY(write(csv, "lemma_id,lemma,pronBase,definition,pos1,level\n2,猫,ネコ,second,,N5\n"));
        settings.submit({{"dictionary.csvPath", csv}}, KeyEdit::Keep, {});
        QTRY_COMPARE(app.snapshot().revision, 3ULL);
        QTRY_VERIFY(activeAnnotation() && activeAnnotation()->version > first.version);
        const auto second = *activeAnnotation();
        QCOMPARE(second.spans, (std::vector<WordSpan>{{0,1,2}}));

        const auto backup = area.filePath("committed.json");
        QVERIFY(QFile::rename(path, backup));
        QVERIFY(QDir().mkpath(path));
        QVERIFY(write(csv, "lemma_id,lemma,pronBase,definition,pos1,level\n3,猫,ネコ,third,,N5\n"));
        settings.submit({{"dictionary.csvPath", csv}}, KeyEdit::Keep, {});
        QTRY_COMPARE(settings.pending(), 0);
        QCOMPARE(app.snapshot().revision, 3ULL);
        QCOMPARE(activeAnnotation(), std::optional(second));
        QVERIFY(QDir().rmdir(path));
        QVERIFY(QFile::rename(backup, path));

        settings.submit({{"dictionary.csvPath", QVariant{}}}, KeyEdit::Keep, {});
        QTRY_COMPARE(app.snapshot().revision, 4ULL);
        QVERIFY(!app.snapshot().saved->dictionaryPath);
        QTRY_VERIFY(activeAnnotation() && activeAnnotation()->version > second.version);
        QCOMPARE(activeAnnotation()->spans, original.spans);
    }
};
}

QTEST_MAIN(AnnotationReplay)
#include "AnnotationReplay.moc"
