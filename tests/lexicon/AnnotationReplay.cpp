#include "desktop/AppComposition.h"
#include "desktop/WordHitTest.h"
#include "lexicon/Tokenizer.h"
#include "lexicon/VocabularyIndex.h"
#include "resources/SettingsStore.h"

#include <QAbstractTextDocumentLayout>
#include <QFile>
#include <QScopeGuard>
#include <QScreen>
#include <QQuickItem>
#include <QQuickTextDocument>
#include <QDir>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextLayout>
#include <QtTest>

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
        QCOMPARE(index->records(), 8293);
        QCOMPARE(index->lemmas(), 8049);
        QCOMPARE(index->emptyDefinitions(), 48);
        const auto* cat = index->find("猫", "ネコ");
        QVERIFY(cat);
        QCOMPARE(cat->reading, QString("ネコ"));
        QCOMPARE(cat->definition, QString("cat"));
        QCOMPARE(index->byId(cat->id), cat);
        const auto* copper = index->find("銅", "アカガネ");
        QVERIFY(copper);
        QCOMPARE(copper->reading, QString("アカガネ"));
    }

    void csvFieldsAndLimits() {
        QTemporaryDir area;
        const auto path = area.filePath("詞 表.csv");
        const QByteArray header = QByteArray::fromHex("efbbbf") + "id,pronBase,lemma,definition,level\r\n";
        const QByteArray rows =
            "1,ドウ,銅,\"metal, \"\"copper\"\"\r\n<next line>\",N5\r\n"
            "2,アカガネ,銅,,N2\r\n"
            "3,アカガネ,銅,second,N2\r\n"
            "4,,猫,cat,N3\n\n";
        QVERIFY(write(path, header + rows));
        QString error;
        const auto index = VocabularyIndex::load(path, error);
        QVERIFY2(index, qPrintable(error));
        QCOMPARE(index->records(), 4);
        QCOMPARE(index->find("銅", "アカガネ")->id, 2);
        QCOMPARE(index->find("銅", "unknown")->definition, QString("metal, \"copper\"\r\n<next line>"));
        QCOMPARE(index->find("猫", "ネコ")->definition, QString("cat"));
        const QList<QByteArray> invalid{
            "1,x,猫,\"no end", "1,x,猫,\"bad\"x,N5", "1,x,猫,cat,N0",
            "1,x,猫,cat,N1\n1,y,犬,dog,N1", "18446744073709551616,x,猫,cat,N5",
            "1,x,猫," + QByteArray::fromHex("ff") + ",N5",
            "1,x,猫," + QByteArray(65536, 'a') + ",N5",
            "1,x,猫,cat,N5\n\n2,y,犬,dog,N5",
            QByteArray(16 * 1024 * 1024, 'a')
        };
        for (const auto& data : invalid) {
            QVERIFY(write(path, header + data));
            QVERIFY(!VocabularyIndex::load(path, error));
            QVERIFY(!error.isEmpty());
        }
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
        QVERIFY(write(words, "id,pronBase,lemma,definition,level\n"
            "3,カノウ,可能,possible,N1\n9,フカノウ,不可能,impossible,N2\n"
            "10,チョウオオガタ,超大型,large,N3\n11,チョウオオガタケン,超大型犬,giant dog,N4\n"
            "12,タベル,食べる,to eat,N5\n"));
        const auto compounds = VocabularyIndex::load(words, error);
        QVERIFY2(compounds, qPrintable(error));
        result = tokenizer.analyze("不可能 不 可能 超大型犬 食べてた 食べ ました。", *compounds);
        QCOMPARE(result.spans, (std::vector<WordSpan>{{0,3,9},{6,8,3},{9,13,11},{14,18,12},{19,21,12}}));

        Tokenizer missing(resource("/resources/missing"));
        QVERIFY(!missing.analyze("猫", *index).resourceError.isEmpty());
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
        QVERIFY(write(csv, "id,pronBase,lemma,definition,level\n1,ネコ,猫,old,N5\n"));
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
        QVERIFY(write(csv, "id,pronBase,lemma,definition,level\n2,ネコ,猫,new,N5\n"));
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
            QTest::mouseMove(&window, local.toPoint());
        };
        QTRY_COMPARE(window.height(), qCeil(window.rootObject()->property("desiredHeight").toDouble()));
        move(main, 3);
        QVERIFY(tip().isEmpty());
        release.release();
        QTRY_COMPARE(tip().value("definition").toString(), QString("cat"));
        QCOMPARE(tip().value("begin16").toInt(), 3);
        move(main, 4);
        QTRY_VERIFY(tip().isEmpty());

        const auto longText = (QString("猫\n空\n猫\n") + QString("　猫 長いつづき ").repeated(480)).toUtf8();
        QVERIFY(final(app, 2, "ja", longText.constData()));
        QTRY_VERIFY(app.snapshot().captions.main && app.snapshot().captions.main->annotation &&
                    app.snapshot().captions.main->historyId == HistoryId{2});
        app.dispatch(Navigate{HistoryDirection::Previous});
        QTRY_VERIFY(preview->isVisible());
        const auto pane = window.rootObject()->findChild<QQuickItem*>("previewPane");
        QVERIFY(pane);
        for (auto* screen : QGuiApplication::screens()) {
            const auto area = screen->availableGeometry();
            window.setScreen(screen);
            window.setGeometry(area.x() + 40, area.y() + 50, 410, 300);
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
            QTRY_COMPARE(tip().value("definition").toString(), QString("cat"));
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
                if (scene.y() >= window.height() - 40) break;
                if (layoutLine.lineNumber() != 0 && scene.x() > 270 &&
                    pane->contains(pane->mapFromScene(scene))) {
                    wrapped = paragraph.position() + int(pos);
                    break;
                }
            }
            QVERIFY(wrapped >= 0);
            move(preview, wrapped);
            QTRY_COMPARE(tip().value("begin16").toInt(), wrapped);
            window.resize(260, window.height());
            QTRY_COMPARE(window.width(), 260);
            QTRY_VERIFY(tip().isEmpty());
            window.resize(410, window.height());
            QTRY_COMPARE(tip().value("begin16").toInt(), wrapped);
        }
        app.dispatch(ReturnToLive{});
        QVERIFY(tip().isEmpty());
        app.dispatch(Navigate{HistoryDirection::Previous});
        move(main, 3);
        QTRY_COMPARE(tip().value("begin16").toInt(), 3);
        const auto replacement = area.filePath("会话词表.csv");
        QVERIFY(write(replacement, "id,pronBase,lemma,definition,level\n1,ネコ,猫,\"<b>cat</b>\n字义\",N5\n"));
        settings.submit({{"dictionary.csvPath", replacement}}, KeyEdit::Keep, {});
        QTRY_COMPARE(tip().value("definition").toString(), QString("<b>cat</b>\n字义"));
        app.dispatch(Visibility{false});
        QVERIFY(tip().isEmpty());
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

        QVERIFY(write(csv, "id,pronBase,lemma,definition,level\n1,ネコ,猫,first,N5\n"));
        settings.submit({{"dictionary.csvPath", csv}}, KeyEdit::Keep, {});
        QTRY_COMPARE(settings.pending(), 0);
        QCOMPARE(app.snapshot().revision, 1ULL);
        QCOMPARE(app.snapshot().saved->dictionaryPath, std::optional(csv.toStdString()));
        QTRY_VERIFY(activeAnnotation() && activeAnnotation()->version > original.version);
        const auto first = *activeAnnotation();
        QCOMPARE(first.spans, (std::vector<WordSpan>{{0,1,1}}));

        QVERIFY(write(csv, "id,pronBase,lemma,definition,level\n1,ネコ,猫,\"bad,N5\n"));
        settings.submit({{"dictionary.csvPath", csv}}, KeyEdit::Keep, {});
        QTRY_COMPARE(settings.pending(), 0);
        QCOMPARE(app.snapshot().revision, 1ULL);
        QCOMPARE(activeAnnotation(), std::optional(first));
        settings.submit({{"display.historyLimit", 12}}, KeyEdit::Keep, {});
        QTRY_COMPARE(app.snapshot().revision, 2ULL);
        QCOMPARE(activeAnnotation(), std::optional(first));

        QVERIFY(write(csv, "id,pronBase,lemma,definition,level\n2,ネコ,猫,second,N5\n"));
        settings.submit({{"dictionary.csvPath", csv}}, KeyEdit::Keep, {});
        QTRY_COMPARE(app.snapshot().revision, 3ULL);
        QTRY_VERIFY(activeAnnotation() && activeAnnotation()->version > first.version);
        const auto second = *activeAnnotation();
        QCOMPARE(second.spans, (std::vector<WordSpan>{{0,1,2}}));

        const auto backup = area.filePath("committed.json");
        QVERIFY(QFile::rename(path, backup));
        QVERIFY(QDir().mkpath(path));
        QVERIFY(write(csv, "id,pronBase,lemma,definition,level\n3,ネコ,猫,third,N5\n"));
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