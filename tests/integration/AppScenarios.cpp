#include "ReplayDevice.h"
#include "desktop/OcrController.h"
#include "desktop/DesktopViewModel.h"
#include "ReplayTransport.h"
#include "resources/SettingsCodec.h"
#include "resources/ThreadReturn.h"
#include <QCryptographicHash>
#include <QDirIterator>
#include <QJsonArray>
#include <QPointer>
#include <QQuickItem>
#include <QSignalSpy>
#include <QNetworkInformation>
#include <QTimer>
#include "lexicon/VocabularyIndex.h"
#include <QTemporaryDir>
#include <QTest>
#include <QScopeGuard>
#include <thread>
#include <future>
#include <QtEndian>
#include <wtsapi32.h>

using namespace myasr;
using namespace core;
using namespace std::chrono_literals;
namespace {
const QString key="KEY_MARKER_T13";
const QString caption=QString::fromUtf8("字幕MARKER_T13");
const QByteArray badBody="ERROR_BODY_MARKER_T13";
QString name(Route r) {
    return QStringList{"local","cloudFile","cloudRealtime"}.at(int(r));
}
void require(bool value,const char* message) {
    if(!value) throw std::runtime_error(message);
}
template<class F> void until(F f,const char* message,int timeout=5000) {
    QElapsedTimer timer; timer.start();
    while(!f() && timer.elapsed()<timeout) QTest::qWait(2);
    require(f(),message);
}
// Completion can precede a QSignalSpy::wait call. Arm a numbered render fence
// and wait for its synchronized frame, including under the threaded render loop.
class FrameFence {
    struct State { std::atomic_uint requested{},synchronized{},swapped{}; };
    std::shared_ptr<State> state=std::make_shared<State>();
    QQuickView& window;
    QObject connections;
public:
    explicit FrameFence(QQuickView& view) : window(view) {
        QObject::connect(&window,&QQuickWindow::beforeSynchronizing,&connections,[s=state]{
            s->synchronized=s->requested.load();
        },Qt::DirectConnection);
        QObject::connect(&window,&QQuickWindow::frameSwapped,&connections,[s=state]{
            s->swapped=s->synchronized.load();
        },Qt::DirectConnection);
    }
    void next() {
        auto revision=++state->requested;
        // Change actual scene output for repeated repaints of identical text.
        window.rootObject()->setOpacity(revision%2 ? 0.99 : 1.0);
        window.update();
        until([&]{return state->swapped>=revision;},"frame swap after requested scene synchronization");
    }
};
// Stall a real QFile refill after the CSV reader has consumed the header and
// the first part of a long field. The parser and its partial index stay on the file worker.
class GatedCsv final : public QFile {
public:
    GatedCsv(QString path,std::atomic_bool& reading,std::atomic_bool& allow)
        : QFile(std::move(path)),reading_(reading),allow_(allow) {}
private:
    qint64 readData(char* data,qint64 bytes) override {
        if(started_) {reading_=true;allow_.wait(false);}
        started_=true;
        return QFile::readData(data,std::min(bytes,qint64(8192)));
    }
    std::atomic_bool& reading_;
    std::atomic_bool& allow_;
    bool started_{};
};
struct Fixture {
    QTemporaryDir user;
    QString directory;
    test::ReplayDevice device;
    test::ReplayTransport* wire{};
    std::atomic_int decodes{},analyses{};
    std::mutex decodeLoansMutex;
    std::vector<std::weak_ptr<const void>> decodeLoans;
    std::atomic_bool holdDecode{},holdWords{},wordBlocked{};
    std::unique_ptr<desktop::AppRuntime> runtime;
    using Configure = std::function<void(desktop::RuntimeOptions&)>;
    explicit Fixture(QString existing={}, Configure configure={}) : directory(existing.isEmpty()?user.path():existing) {
        auto transport=std::make_unique<test::ReplayTransport>(); wire=transport.get();
        desktop::RuntimeOptions options;
        options.desktop=[] {return std::optional(true);};
        options.capture=[this](auto& inbox,auto callbacks){return device.connect(inbox,std::move(callbacks));};
        auto spec=resources::modelCatalog().front();
        spec.id="base-q5_1"; spec.bytes=wire->model.size();
        spec.sha256=QCryptographicHash::hash(wire->model,QCryptographicHash::Sha256).toHex();
        options.catalog={spec};
        options.decoder=[this](auto&,const auto&){
            return [this](const auto& segment,const auto&)->local::Decoded {
                { std::lock_guard lock(decodeLoansMutex); decodeLoans.push_back(segment.samples); }
                ++decodes; holdDecode.wait(true); return caption.toStdString();
            };
        };
        options.analyze=[this](auto,const auto&){
            ++analyses;
            if(holdWords) {wordBlocked=true;holdWords.wait(true);wordBlocked=false;}
            return lexicon::Analysis{};
        };
        if(configure) configure(options);
        runtime=std::make_unique<desktop::AppRuntime>(directory,true,std::move(transport),std::move(options));
        if(existing.isEmpty()) app().dispatch(Visibility{false});
        require(runtime->start(),"runtime.start");
        until([&]{return runtime->settings().ready() && runtime->models()->ready();},"file workers ready");
        app().dispatch(DesktopAvailable{true});
    }
    ~Fixture() {
        unblock();
        if(runtime) {
            app().dispatch(Exit{});
            wire->releaseAll();
            QElapsedTimer t;t.start();
            while(!app().finished() && t.elapsed()<10000) QTest::qWait(2);
        }
    }
    void unblock() {
        device.holdReturn=false;device.holdReturn.notify_all();
        holdDecode=false;holdDecode.notify_all();
        holdWords=false;holdWords.notify_all();
    }
    desktop::AppComposition& app() {return runtime->app();}
    void sessionMessage(WPARAM kind,bool own=true) {
        auto hwnd=FindWindowW(L"MyASR.TrayWindow",L"MyASR");
        DWORD pid{},session{};
        GetWindowThreadProcessId(hwnd,&pid);
        require(hwnd && pid==GetCurrentProcessId() && ProcessIdToSessionId(pid,&session),"owned tray window");
        SendMessageW(hwnd,WM_WTSSESSION_CHANGE,kind,own ? session : session+1);
    }
    void save(QVariantMap values) {
        auto rev=app().snapshot().revision;
        runtime->settings().submit(values,KeyEdit::Set,key);
        until([&]{return app().snapshot().revision>rev && !runtime->settings().saving();},"actual settings receipt");
    }
    void select(Route route,bool vad=false) {
        const auto prefix=QStringLiteral("segmentation.")+name(route)+".";
        save({{"recognition.route",name(route)},{prefix+"vadEnabled",vad},{prefix+"fixedWindowMs",1000}});
    }
    void install() {
        runtime->models()->install("base-q5_1");
        until([&]{return runtime->models()->installed("base-q5_1");},"verified model transaction");
    }
    void run(Route route,bool vad=false) {
        if(route==Route::Local) install();
        select(route,vad);app().dispatch(Visibility{true});running();
    }
    void running() {until([&]{return app().snapshot().phase==Phase::Running;},"route Running");}
    void utterance(int n=1600,int16_t sample=0x4d13) {
        require(device.submit(n,sample),"capture admitted");
        device.idle();
    }
    uint64_t last() {
        auto c=app().snapshot().captions;
        const auto& line=c.selected?c.preview:c.main;
        return line && line->historyId ? line->historyId->value : 0;
    }
    void final(uint64_t id,uint64_t begin,uint64_t end) {
        until([&]{return last()==id;},"one final in shared history");
        auto c=app().snapshot().captions;
        const auto& line=c.selected?*c.preview:*c.main;
        require(line.text==caption.toStdString() && line.source && line.source->epoch==device.format.epoch &&
                line.source->sampleRate==16000 && line.source->beginFrame==begin && line.source->endFrame==end,
                "final origin and exact sample interval");
    }
    void finish() {
        app().dispatch(Exit{});
        until([&]{return app().finished() && wire->returned && !wire->active();},"physical owners and file receipts settled");
    }
};
void outcome(const char* scenario,QJsonObject actual,QJsonObject measurements={}) {
    QFile source(QFINDTESTDATA("scenarios.json"));
    require(source.open(QIODevice::ReadOnly),"scenario manifest");
    auto replay=QJsonDocument::fromJson(source.readAll()).object()[scenario].toObject();
    auto expected=replay["expected"].toObject();
    replay["actual"]=actual;
    if(!measurements.isEmpty()) replay["measurements"]=measurements;
    replay["scenario"]=scenario;
    replay["row"]=QString::fromUtf8(QTest::currentDataTag()?QTest::currentDataTag():"");
    auto path=qEnvironmentVariable("MYASR_REPLAY_EVIDENCE");
    if(!path.isEmpty()) {
        QFile output(path);
        require(output.open(QIODevice::Append) && output.write(QJsonDocument(replay).toJson(QJsonDocument::Compact)+"\n")>0,
                "persist replay evidence");
    }
    QCOMPARE(actual,expected);
}
QQuickView* workbenchWindow() {
    for (auto* window : QGuiApplication::topLevelWindows()) {
        auto* view = qobject_cast<QQuickView*>(window);
        if (view && view->rootObject() && view->rootObject()->objectName() == "workbench")
            return view;
    }
    return nullptr;
}

class AppScenarios : public QObject {
    Q_OBJECT
private slots:
    void workbenchLifecycle() {
        {
            Fixture f;
            QVERIFY(!workbenchWindow());
            const auto open = [&] { f.app().desktop().command(desktop::DesktopViewModel::Settings); };
            open();
            QPointer<QQuickView> window = workbenchWindow();
            QTRY_VERIFY(window && window->isExposed());
            auto* root = window->rootObject();
            auto* loader = root->findChild<QQuickItem*>("pageLoader");
            auto* vm = root->property("vm").value<QObject*>();
            QVERIFY(loader && vm);
            const auto page = [&] { return loader->property("item").value<QQuickItem*>(); };
            QTRY_VERIFY(page());
            QPointer<QQuickItem> voice = page();
            QVERIFY(voice->findChild<QQuickItem*>("display.historyLimit"));
            auto* dict = root->findChild<QQuickItem*>("dictionaryPage");
            QVERIFY(dict && QMetaObject::invokeMethod(dict, "click"));
            QTRY_VERIFY(voice.isNull());
            QTRY_VERIFY(page() && page()->findChild<QQuickItem*>("lookupUnderline"));
            const auto previous = vm->property("lookupUnderline").toBool();
            QVERIFY(vm->setProperty("lookupUnderline", !previous));
            QVERIFY(vm->property("hasChanges").toBool());
            QPointer<QQuickItem> dictionary = page();
            window->showMinimized();
            QTRY_COMPARE(window->visibility(), QWindow::Minimized);
            open();
            QTRY_VERIFY(window->isExposed() && window->visibility() == QWindow::Windowed);
            QVERIFY(dictionary && dictionary == page());
            QCOMPARE(vm->property("lookupUnderline").toBool(), !previous);

            window->resize(720, 560);
            QTRY_COMPARE(window->size(), QSize(720, 560));
            const QPoint position = window->position();
            const auto revision = f.app().snapshot().revision;
            for (int i = 0; i < 20; ++i) {
                QPointer<QQuickItem> oldPage = page();
                QVERIFY(oldPage);
                window->close();
                QTRY_VERIFY(window && !window->isVisible() && !page() && oldPage.isNull());
                QVERIFY(!vm->property("hasChanges").toBool());
                open();
                QCOMPARE(workbenchWindow(), window.data());
                QTRY_VERIFY(window->isExposed() && page() && page()->findChild<QQuickItem*>("lookupUnderline"));
                QCOMPARE(window->size(), QSize(720, 560));
                QCOMPARE(window->position(), position);
                QCOMPARE(vm->property("lookupUnderline").toBool(), previous);
            }
            QCOMPARE(f.app().snapshot().revision, revision);
            QCOMPARE(f.device.preparations, 0);
            f.finish();
        }
        QVERIFY(!workbenchWindow());
        QTemporaryDir damaged;
        QFile file(damaged.filePath("settings.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"schemaVersion":999})");
        file.close();
        Fixture f(damaged.path());
        QTRY_VERIFY(f.runtime->settings().needsRepair());
        QTRY_VERIFY(workbenchWindow() && workbenchWindow()->isExposed());
        auto* root = workbenchWindow()->rootObject();
        auto* confirm = root->findChild<QQuickItem*>("repairConfirmed");
        auto* save = root->findChild<QQuickItem*>("saveSettings");
        QVERIFY(confirm && confirm->isVisible() && save && !save->isEnabled());
        QCOMPARE(f.device.preparations, 0);
        QVERIFY(QMetaObject::invokeMethod(confirm, "click"));
        QTRY_VERIFY(save->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(save, "click"));
        QTRY_VERIFY(!f.runtime->settings().needsRepair() && f.app().snapshot().loaded);
        f.finish();
    }

    void ocrStartup() {
        QTemporaryDir profile;
        {
            Fixture f;
            f.select(Route::CloudRealtime);
            f.app().ocr().setOcrMode(true);
            QTRY_COMPARE(f.runtime->settings().pending(),0);
            QCOMPARE(f.runtime->settings().values()["display.mode"].toString(), "ocr");
            f.finish();
            QVERIFY(QFile::copy(f.directory+"/settings.json",profile.filePath("settings.json")));
        }
        Fixture f(profile.path());
        QTRY_VERIFY(f.app().ocr().ocrMode());
        QVERIFY(!f.app().snapshot().visible && !f.app().overlay().isVisible());
        QCOMPARE(f.app().ocr().selected(),-1);
        QTRY_VERIFY(workbenchWindow());
        auto* form = workbenchWindow();
        QTRY_VERIFY(form->isExposed());
        auto* root=form->rootObject();
        QTRY_VERIFY(root->findChild<QQuickItem*>("startOcr"));
        QVERIFY(!root->findChild<QQuickItem*>("historyPage"));
        auto* voice = root->findChild<QQuickItem*>("livePage");
        auto* ocr = root->findChild<QQuickItem*>("ocrPage");
        QVERIFY(voice && ocr);
        QVERIFY(QMetaObject::invokeMethod(voice, "click"));
        QTRY_VERIFY(root->findChild<QQuickItem*>("voiceAction"));
        QVERIFY(f.app().ocr().ocrMode());
        QVERIFY(!f.app().snapshot().visible);
        QVERIFY(QMetaObject::invokeMethod(ocr, "click"));
        QCOMPARE(f.app().ocr().selected(), -1);
        const auto output=qEnvironmentVariable("MYASR_OCR_SCREENSHOTS");
        if (!output.isEmpty()) {
            QVERIFY(QDir().mkpath(output));
            QTest::qWait(180);
            QVERIFY(form->grabWindow().save(QDir(output).filePath("workbench-ocr.png")));
            form->resize(520,560);
            QTest::qWait(180);
            QVERIFY(form->grabWindow().save(QDir(output).filePath("workbench-compact.png")));
        }
        f.app().dispatch(Visibility{true});
        f.sessionMessage(WTS_SESSION_LOCK);
        f.sessionMessage(WTS_SESSION_UNLOCK);
        f.app().dispatch(DesktopAvailable{true});
        QTest::qWait(100);
        QCOMPARE(f.device.preparations,0);
        QCOMPARE(f.wire->sockets+f.wire->files+f.wire->audioWrites,0);
        QVERIFY(QMetaObject::invokeMethod(voice, "click"));
        auto* startVoice = root->findChild<QQuickItem*>("voiceAction");
        QVERIFY(startVoice && startVoice->isEnabled() && QMetaObject::invokeMethod(startVoice, "click"));
        f.running();
        QCOMPARE(f.app().snapshot().route,Route::CloudRealtime);
        f.finish();
    }
    void ocrExclusive() {
        for (auto route : {Route::Local,Route::CloudFile,Route::CloudRealtime}) {
            Fixture f;
            f.run(route);
            auto& ocr=f.app().ocr();
            ocr.setOcrMode(true);
            QVERIFY(!f.app().overlay().isVisible());
            QVERIFY(!f.device.submit(1600,0x6543));
            f.app().desktop().command(desktop::DesktopViewModel::ToggleVisible);
            QTRY_COMPARE(f.app().snapshot().outstandingOwners,size_t(0));
            QVERIFY(!f.app().snapshot().visible);
            ocr.setOcrMode(false);
            ocr.setOcrMode(true);
            QTRY_COMPARE(f.app().snapshot().outstandingOwners,size_t(0));
            QTRY_COMPARE(f.runtime->settings().pending(),0);
            QCOMPARE(f.runtime->settings().values()["display.mode"].toString(),"ocr");
            ocr.setOcrMode(false);
            f.running();
            QCOMPARE(f.app().snapshot().route,route);
            f.finish();
        }
    }
    void pause_data() {
        QTest::addColumn<int>("route");QTest::addColumn<int>("trigger");QTest::addColumn<bool>("draining");
        for(int r=0;r!=3;++r) for(int t=0;t!=3;++t) for(bool d:{false,true})
            QTest::newRow(qPrintable(QString("%1-%2-%3").arg(name(Route(r))).arg(t).arg(d)))<<r<<t<<d;
    }
    void pause() {
        QFETCH(int,route);QFETCH(int,trigger);QFETCH(bool,draining);
        Fixture f;f.run(Route(route));
        f.utterance();f.final(1,0,1600);
        f.utterance();f.final(2,1600,3200);
        f.app().dispatch(Navigate{HistoryDirection::Previous});
        auto selected=f.app().snapshot().captions.selected;
        QVERIFY(selected && selected->value==1);
        int starts=f.device.starts;
        if(route==0) f.holdDecode=true;
        f.wire->holdHttp=f.wire->holdAck=true;
        f.utterance();
        if(route==0) QTRY_COMPARE(f.decodes.load(),3);
        else if(route==1) QTRY_COMPARE(f.wire->files,3);
        else QTRY_COMPARE(f.wire->commits,3);
        if(draining) {
            f.device.holdDrain=true;
            f.save({{"recognition.language","en"}});
            QCOMPARE(f.app().snapshot().phase,Phase::Draining);
        }
        auto run=f.device.run;
        if(trigger==0) f.app().overlay().close(); // Native close event invokes the same hide command as the UI.
        else f.sessionMessage(trigger==1?WTS_SESSION_LOCK:WTS_CONSOLE_DISCONNECT);
        int packets=f.device.packets,writes=f.wire->audioWrites;
        QVERIFY(!f.device.submit(1600,0x65a3));
        QVERIFY(!f.app().inbox().publish(Final{{run,3},{run.generation,16000,3200,4800},"late"}));
        f.app().dispatch(RouteReady{run});
        f.wire->holdHttp=f.wire->holdAck=false;
        f.unblock();
        f.sessionMessage(WTS_SESSION_UNLOCK,false);
        QTRY_COMPARE(f.app().snapshot().outstandingOwners,size_t(0));
        QCOMPARE(f.device.packets,packets);QCOMPARE(f.wire->audioWrites,writes);QCOMPARE(f.last(),2u);
        f.sessionMessage(trigger==2?WTS_CONSOLE_CONNECT:WTS_SESSION_UNLOCK);
        if(trigger==0) {
            QCOMPARE(f.device.starts,starts);QCOMPARE(f.app().snapshot().phase,Phase::Paused);
            f.app().dispatch(Visibility{true});
        }
        f.app().dispatch(DesktopAvailable{true});f.running();
        f.app().dispatch(RouteReady{f.device.run});QCOMPARE(f.device.starts,starts+1);
        QCOMPARE(f.app().snapshot().captions.selected,selected);
        QCOMPARE(f.decodes.load(),route==0?3:0);QCOMPARE(f.wire->files,route==1?3:0);
        QCOMPARE(f.wire->commits,route==2?3:0);
        outcome("pause",{{"pausedPackets",f.device.packets-packets},{"pausedWrites",f.wire->audioWrites-writes},
                         {"staleFinals",int(f.last()-2)},{"restarts",f.device.starts-starts}});
        f.finish();
    }
    void recovery() {
        Fixture f;f.run(Route::Local);
        f.utterance();f.final(1,0,1600);f.utterance();f.final(2,1600,3200);
        f.app().dispatch(Navigate{HistoryDirection::Previous});
        f.select(Route::CloudFile);f.running();f.utterance();f.final(3,0,1600);
        f.save({{"recognition.language","en"},{"display.historyLimit",2}});
        f.running();QCOMPARE(f.app().snapshot().captions.selected->value,1u); // eviction is deferred to append
        auto old=f.device.run;
        f.app().inbox().post(Failed{old,WaitReason::Endpoint});
        QTRY_COMPARE(f.app().snapshot().wait,WaitReason::Endpoint);
        f.app().dispatch(ConditionChanged{WaitReason::Endpoint});
        f.app().dispatch(RouteReady{old});f.running();
        f.select(Route::CloudRealtime);f.running();
        auto first=f.device.run;
        f.wire->disconnectSocket();
        QTRY_COMPARE(f.app().snapshot().wait,WaitReason::Network);
        f.app().dispatch(RouteReady{first});f.app().dispatch(RetryDue{first.session,99999});
        f.runtime->models()->install("base-q5_1");
        QTRY_VERIFY(!f.runtime->models()->pending());
        QCOMPARE(f.wire->downloads,2);
        f.running();QCOMPARE(f.wire->sockets,2);
        f.utterance();f.final(4,0,1600);
        QCOMPARE(f.app().snapshot().captions.selected->value,3u);
        QCOMPARE(f.decodes.load(),2);QCOMPARE(f.wire->files,1);QCOMPARE(f.wire->commits,1);
        outcome("recovery",{{"local",f.decodes.load()},{"http",f.wire->files},{"commits",f.wire->commits},
            {"sockets",f.wire->sockets},{"history",int(f.last())},{"cursor",int(f.app().snapshot().captions.selected->value)}});
        f.finish();f.runtime.reset();
        Fixture restarted(f.directory);
        restarted.running();QCOMPARE(restarted.app().snapshot().route,Route::CloudRealtime);
        QCOMPARE(restarted.wire->sockets,1);QCOMPARE(restarted.device.starts,1);restarted.finish();
    }
    void upload() {
        QByteArray reference;
        for(bool vad:{false,true}) {
            Fixture f;f.run(Route::CloudRealtime,vad);
            QByteArray expected;
            for(int16_t sample:{int16_t(0x4d13),int16_t(7),int16_t(0)}) {
                int prev=f.wire->commits;
                f.utterance(4096,sample);
                for(int j=0;j<6144;++j) {expected+=char(sample&255);expected+=char((uint16_t(sample)>>8)&255);}
                QTRY_COMPARE(f.wire->commits,prev+1);
                QTRY_COMPARE(f.wire->relay.size(),expected.size());
                if(sample) f.final(prev+1,prev*4096,(prev+1)*4096);
            }
            f.device.idle();QTest::qWait(40);
            QCOMPARE(f.wire->relay,expected);QCOMPARE(f.wire->commits,3);QCOMPARE(f.last(),2u);
            if(vad) QCOMPARE(f.wire->relay,reference);
            else reference=f.wire->relay;
            QCOMPARE(f.wire->files,0);QCOMPARE(f.decodes.load(),0);
            outcome("upload",{{"sourceFrames",int(f.device.base)},{"pcmBytes",int(f.wire->relay.size())},
                               {"commits",f.wire->commits},{"history",int(f.last())}});
            f.finish();
        }
    }
    void qualityRelay() {
        auto path=qEnvironmentVariable("MYASR_QUALITY_WAV");
        if(path.isEmpty()) QSKIP("Set MYASR_QUALITY_WAV to the annotated Japanese replay");
        QFile wav(path);
        QVERIFY(wav.open(QIODevice::ReadOnly));
        auto bytes=wav.readAll();
        QCOMPARE(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex(),
                 "a51da102ba90daee0359ab4b3b300ed4962f96d7789e70f4163ef88df4ab0b0c");
        qsizetype offset=12,length=0;
        while(offset+8<=bytes.size()) {
            length=qFromLittleEndian<quint32>(bytes.constData()+offset+4);
            if(bytes.mid(offset,4)=="data") {offset+=8;break;}
            offset+=8+length+(length%2);
        }
        QCOMPARE(length,435520*2);
        QVERIFY(offset+length<=bytes.size());
        QByteArray previous;
        for(bool vad:{false,true}) {
            Fixture f;f.select(Route::CloudRealtime,vad);
            f.save({{"segmentation.cloudRealtime.fixedWindowMs",2000}});f.app().dispatch(Visibility{true});f.running();
            PrepareProcessor config{f.device.run,f.device.format,{vad,vad?300:2000},Route::CloudRealtime,"ja"};
            struct Packet {SourceSpan source;std::vector<audio::Processed> output;};
            // The actual MFT belongs to an MTA. Build the same immutable processor outputs
            // and then pace their delivery independently of the machine's recognition speed.
            auto packets=std::async(std::launch::async,[&]{
                std::vector<Packet> rows;
                audio::AudioProcessor processor(config,[&](auto block){rows.back().output.push_back(std::move(block));});
                for(uint64_t first=0;first<435520;first+=320) {
                    auto end=std::min<uint64_t>(first+320,435520);
                    SourceSpan span{config.format.epoch,16000,first,end};
                    rows.push_back({span});
                    auto pcm=std::as_bytes(std::span(bytes.constData()+offset+first*2,(end-first)*2));
                    processor.push({config.run,span,false,pcm});
                }
                processor.finishInterval();
                return rows;
            }).get();
            QByteArray expected;
            for(auto& row:packets) {
                QVERIFY(f.app().inbox().publishCapture(config.run,{row.source.epoch,16000,row.source.endFrame},
                    [&]{f.app().inbox().metrics().input(row.source.endFrame-row.source.beginFrame);}));
                for(auto& block:row.output) {
                    if(auto* a=std::get_if<audio::Audio24>(&block))
                        expected.append(reinterpret_cast<const char*>(a->pcm16le->data()),a->pcm16le->size());
                    f.device.sink.output(std::move(block));
                }
                if(expected.size()-f.wire->relay.size()>32000)
                    until([&]{return expected.size()-f.wire->relay.size()<24000;},"bounded realtime replay pacing");
            }
            f.device.idle();
            until([&]{return f.wire->relay.size()==expected.size();},"all original append bytes",8000);
            QCOMPARE(f.wire->relay,expected);
            QCOMPARE(expected.size(),653279*2);
            QTRY_COMPARE(f.wire->commits,vad?13:14);
            if(vad) QCOMPARE(expected,previous);else previous=expected;
            qInfo()<<"quality relay"<<(vad?"vad":"fixed")
                   <<"source [0,435520) frames, append PCM16 samples"<<expected.size()/2
                   <<"commits"<<f.wire->commits<<"SHA256"<<QCryptographicHash::hash(expected,QCryptographicHash::Sha256).toHex();
            f.finish();
        }
    }
    void blocked_data() {
        QTest::addColumn<int>("route");
        for(int i=0;i<3;++i) QTest::newRow(qPrintable(name(Route(i))))<<i;
    }
    void blocked() {
        QFETCH(int,route);
        std::atomic_bool parsing{},allowParse{};
        std::atomic_int candidates{};
        Fixture f({},[&](auto& options){
            options.validateDictionary=[&](quint64 id,QString source,QString& error)
                    -> std::optional<resources::DictionaryCandidate> {
                if(source.isEmpty()) source=QDir(QCoreApplication::applicationDirPath()).filePath("resources/vocabulary.csv");
                std::shared_ptr<const lexicon::VocabularyIndex> index;
                if(id) {
                    GatedCsv file(source,parsing,allowParse);
                    if(!file.open(QIODevice::ReadOnly|QIODevice::Unbuffered)) {error=file.errorString();return {};}
                    index=lexicon::VocabularyIndex::read(file,error);
                } else index=lexicon::VocabularyIndex::load(source,error);
                if(!index) return {};
                if(id && index->records()==1 && index->byId(123)) ++candidates;
                return resources::DictionaryCandidate{{},{},std::move(index)};
            };
        });
        auto unblockParser=qScopeGuard([&]{allowParse=true;allowParse.notify_all();});
        f.run(Route(route));
        f.utterance();f.final(1,0,1600);f.utterance();f.final(2,1600,3200);
        // The annotation worker, decoder and transport can independently lag the GUI.
        f.holdWords=true;f.utterance();f.final(3,3200,4800);QTRY_VERIFY(f.wordBlocked.load());
        auto csv=QDir(f.directory).filePath("candidate.csv");
        QFile candidate(csv); QVERIFY(candidate.open(QIODevice::WriteOnly));
        const auto bytes=QByteArray("lemma_id,lemma,pronBase,definition,pos1,level\n123,猫,ネコ,")+QByteArray(20000,'x')+",,N1\n";
        QCOMPARE(candidate.write(bytes),bytes.size()); candidate.close();
        QSignalSpy saved(&f.runtime->settings(),&resources::SettingsStore::saved);
        f.runtime->settings().submit({{"dictionary.csvPath",csv}},KeyEdit::Keep,{});
        QTRY_VERIFY(parsing.load()); QVERIFY(f.runtime->settings().saving());
        if(route==0) f.holdDecode=true;
        f.wire->holdHttp=f.wire->holdAck=f.wire->holdRelease=true;
        f.utterance();
        if(route==0) QTRY_COMPARE(f.decodes.load(),4);
        else if(route==1) QTRY_COMPARE(f.wire->files,4);
        else QTRY_COMPARE(f.wire->commits,4);
        for(int i=0;i<40 && f.app().snapshot().run;++i) {
            if(!f.device.submit(1600,7)) break;
            f.device.idle();
        }
        if(route==2) QTRY_COMPARE(f.app().snapshot().wait,WaitReason::Network);
        else QTRY_COMPARE(f.app().snapshot().droppedSegments,size_t(route==0?24:8));
        f.app().dispatch(Navigate{HistoryDirection::Previous});
        QVERIFY(f.app().snapshot().captions.selected.has_value());
        QCOMPARE(saved.size(),0);
        f.app().dispatch(Exit{});
        QVERIFY(!f.app().finished());
        f.wire->releaseAll();f.unblock();
        QTRY_VERIFY(f.device.returned.load()); QVERIFY(!f.app().finished());
        QCOMPARE(f.runtime->settings().pending(),1); QCOMPARE(saved.size(),0);
        f.runtime->settings().submit({{"dictionary.csvPath","late"}},KeyEdit::Keep,{});
        allowParse=true;allowParse.notify_all();
        f.finish();
        QCOMPARE(candidates.load(),1); QCOMPARE(saved.size(),1); QCOMPARE(f.device.borrowed(),0);
        QVERIFY(!f.device.loans.empty());
        { std::lock_guard lock(f.decodeLoansMutex);
          QCOMPARE(f.decodeLoans.empty(),route!=0);
          QVERIFY(std::ranges::all_of(f.decodeLoans,[](const auto& p){return p.expired();})); }
        { std::lock_guard lock(f.wire->buffersMutex);
          QCOMPARE(f.wire->buffers.empty(),route==0);
          QVERIFY(std::ranges::all_of(f.wire->buffers,[](const auto& p){return p.expired();})); }
        QFile disk(QDir(f.directory).filePath("settings.json")); QVERIFY(disk.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(disk.readAll()).object()["dictionary"].toObject()["csvPath"].toString(),csv);
        QCOMPARE(f.app().snapshot().outstandingOwners,size_t(0));
        outcome("blocked",{{"owners",int(f.app().snapshot().outstandingOwners)},{"children",int(f.wire->active())},
                          {"pendingSaves",f.runtime->settings().pending()},{"pendingModels",int(f.runtime->models()->pending())},
                          {"savedCandidates",int(saved.size())},{"borrowedInputs",f.device.borrowed()}});
        QCOMPARE(f.runtime->settings().pending(),0);QVERIFY(!f.runtime->models()->pending());
        f.runtime.reset(); // Flush the final metadata batch before inspecting it.
        if(route!=2) {
            QFile log(QDir(f.directory).filePath("logs/diagnostics.jsonl"));
            QVERIFY(log.open(QIODevice::ReadOnly));
            std::vector<int> starts;
            while(!log.atEnd()) {
                auto row=QJsonDocument::fromJson(log.readLine()).object();
                if(row["kind"]!="gap" || row["reason"].toInt()!=int(GapReason::QueueDropped)) continue;
                int start=row["begin"].toInt();
                QCOMPARE(row["end"].toInt(),start+1600);
                starts.push_back(start);
            }
            QCOMPARE(starts.size(),size_t(route==0?24:8));
            for(size_t i=0;i<starts.size();++i) QCOMPARE(starts[i],6400+1600*int(i));
        }
    }
    void drainDeadline() {
        Fixture f;f.run(Route::Local);
        f.utterance();f.final(1,0,1600);
        f.holdDecode=true;f.utterance();
        QTRY_COMPARE(f.decodes.load(),2);
        auto old=f.device.run;
        f.select(Route::CloudFile);
        QCOMPARE(f.app().snapshot().phase,Phase::Draining);
        QElapsedTimer timer;timer.start();
        QTRY_VERIFY_WITH_TIMEOUT(!f.app().snapshot().run,3500);
        QVERIFY(!f.app().inbox().publish(Final{{old,2},{old.generation,16000,1600,3200},"late"}));
        QCOMPARE(f.last(),1u);QVERIFY(f.runtime->models()->pending());
        QCOMPARE(f.device.starts,1);
        auto expired=timer.elapsed();
        f.unblock();f.running();
        QCOMPARE(f.device.starts,2);QCOMPARE(f.last(),1u);
        qInfo()<<"old-generation drain expiration observed ms"<<expired<<"decoder physically returned by ms"<<timer.elapsed();
        f.finish();
    }
    void privacyAndRender() {
        // Qt and C runtime temp writes for this scenario are contained in this disposable tree.
        QTemporaryDir root, scratch(root.filePath("tmp-XXXXXX"));
        QVERIFY(root.isValid() && scratch.isValid());
        const auto previousTemp=qgetenv("TEMP"),previousTmp=qgetenv("TMP");
        auto restore=qScopeGuard([&]{qputenv("TEMP",previousTemp);qputenv("TMP",previousTmp);});
        qputenv("TEMP",scratch.path().toLocal8Bit());qputenv("TMP",scratch.path().toLocal8Bit());
        auto profile=root.filePath("profile");QVERIFY(QDir().mkpath(profile));
        auto audit=[&](const char* stage){
            int frames=0,files=0,settingsKey=0; qint64 elapsed=-1;
            QByteArray pcm;for(int i=0;i<16;++i){pcm+=char(0x13);pcm+=char(0x4d);}
            QDirIterator it(root.path(),QDir::Files,QDirIterator::Subdirectories);
            while(it.hasNext()) {
                QFile file(it.next());QVERIFY(file.open(QIODevice::ReadOnly));
                auto bytes=file.readAll();++files;
                QVERIFY(!bytes.contains("RIFF"));QVERIFY(!bytes.contains(pcm));QVERIFY(!bytes.contains(pcm.toBase64()));
                QVERIFY(!bytes.contains(caption.toUtf8()));QVERIFY(!bytes.contains(badBody));
                QVERIFY(!bytes.contains("Authorization: Bearer "+key.toUtf8()));
                if(file.fileName()==QDir(profile).filePath("settings.json")) settingsKey+=bytes.count(key.toUtf8());
                else QVERIFY(!bytes.contains(key.toUtf8()));
                if(!file.fileName().endsWith(".jsonl")) continue;
                for(const auto& line:bytes.split('\n')) {
                    auto event=QJsonDocument::fromJson(line).object();
                    if(event["kind"]!="frame" || event["seq"].toInt()!=1 || !event.contains("tail100ns")) continue;
                    QCOMPARE(event["begin"].toInt(),0);QCOMPARE(event["end"].toInt(),1600);
                    elapsed=event["elapsedUs"].toInteger();QVERIFY(elapsed>=0);
                    QCOMPARE(elapsed,(event["presented100ns"].toInteger()-event["tail100ns"].toInteger())/10);
                    ++frames;
                }
            }
            QCOMPARE(settingsKey,1);QCOMPARE(frames,1);
            qInfo()<<stage<<"audited files"<<files<<"sensitive marker hits outside settings"<<0
                   <<"QML replay first-frame sample tail us"<<elapsed;
        };
        {
            Fixture f(profile);f.app().dispatch(Visibility{false});
            f.run(Route::CloudFile);QTRY_VERIFY(f.app().overlay().isExposed());
            f.utterance();f.final(1,0,1600);
            QTRY_COMPARE(f.app().overlay().rootObject()->findChild<QQuickItem*>("mainText")->property("text").toString(),caption);
            auto current=QDir(profile).filePath("logs/diagnostics.jsonl");
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(current).size()>0,7500);
            // A malformed HTTP body must never cross the diagnostic metadata boundary.
            f.wire->badResponse=f.wire->holdHttp=true;f.utterance();QTRY_COMPARE(f.wire->files,2);
            QTRY_VERIFY(f.wire->heldFile);
            audit("HTTP response outstanding");
            f.wire->releaseFileRead();
            QTRY_VERIFY(!f.wire->active());
            f.finish();
        }
        audit("after shutdown");
    }
    void networkRestoration() {
        std::atomic_int offsetSeconds{};
        auto now=[&]{return std::chrono::steady_clock::now()+std::chrono::seconds(offsetSeconds.load());};
        Fixture f({},[&](auto& options){options.clock=now;});
        auto* network=QNetworkInformation::instance(); QVERIFY(network);
        qInfo()<<"reachability signal source"<<network->backendName();
        // Emit only the in-process Qt notification. The Windows network state stays untouched.
        auto notify=[network](bool online){
            using State=QNetworkInformation::Reachability;
            emit network->reachabilityChanged(online?State::Online:State::Disconnected);
        };
        notify(true); f.run(Route::CloudRealtime);
        for(int i=1;i<=2;++i) {
            f.wire->disconnectSocket();
            QTRY_COMPARE(f.app().snapshot().wait,WaitReason::Network);
            QTRY_COMPARE(f.app().snapshot().outstandingOwners,size_t(0));
            notify(true); QTest::qWait(20); QCOMPARE(f.wire->sockets,i);
            QCOMPARE(f.app().snapshot().wait,WaitReason::Network);
            offsetSeconds+=31;
            f.app().dispatch(RetryDue{f.app().snapshot().session,uint64_t(i)}); f.running();
            QCOMPARE(f.wire->sockets,i+1);
        }
        f.wire->disconnectSocket(); QTRY_COMPARE(f.app().snapshot().wait,WaitReason::Network);
        notify(true); QTest::qWait(40); QCOMPARE(f.wire->sockets,3);
        notify(false); notify(true); notify(true); f.running(); QCOMPARE(f.wire->sockets,4);
        offsetSeconds+=31; // A stable connection replenishes the exhausted budget.
        auto cooldown=now()+450ms;
        f.app().inbox().observeRetryAfter(f.device.run,cooldown); f.wire->disconnectSocket();
        QTRY_COMPARE(f.app().snapshot().wait,WaitReason::Network);
        notify(false); notify(true); notify(true);
        QTest::qWait(50); QCOMPARE(f.wire->sockets,4);
        f.running(); QVERIFY(now()>=cooldown); QCOMPARE(f.wire->sockets,5);
        f.app().dispatch(Visibility{false});
        notify(false);notify(true);QTest::qWait(30);QCOMPARE(f.wire->sockets,5);
        f.finish();notify(false);notify(true);QCOMPARE(f.wire->sockets,5);
        outcome("networkRestoration",{{"sockets",f.wire->sockets},{"pausedOrExitingRequests",f.wire->sockets-5}});
    }
    void handleBinding_data() {
        QTest::addColumn<bool>("denyBoth");
        QTest::newRow("duplicate-denied")<<false;
        QTest::newRow("both-denied")<<true;
    }
    void handleBinding() {
        QFETCH(bool,denyBoth);
        std::atomic_bool inTls{},allow{};
        struct Guard {
            std::atomic_bool &entered,&allow;
            ~Guard(){entered=true;allow.wait(false);}
        };
        auto thread=std::unique_ptr<QThread>(QThread::create([&]{thread_local Guard guard{inTls,allow};}));
        std::atomic_int originalOpens{},lateOpens{};
        resources::ThreadReturn proof(*thread,[]{return HANDLE{};},[&](DWORD id)->HANDLE {
            if(GetCurrentThreadId()!=id){
                ++lateOpens;
                // A recycled ID can name a still-running unrelated object.
                return CreateEventW(nullptr,TRUE,FALSE,nullptr);
            }
            ++originalOpens;
            return denyBoth?nullptr:OpenThread(SYNCHRONIZE,FALSE,id);
        });
        QObject context;
        bool stopped{},returned{};
        connect(thread.get(),&QThread::finished,&context,[&]{
            stopped=true;proof.after(&context,[&]{returned=true;});
        },Qt::QueuedConnection);
        thread->start();
        auto release=qScopeGuard([&]{allow=true;allow.notify_all();thread->wait();});
        QTRY_VERIFY(stopped && inTls.load()); QTest::qWait(20);
        QVERIFY(!returned);
        allow=true;allow.notify_all();
        QCOMPARE(lateOpens.load(),0);
        QCOMPARE(originalOpens.load(),1);
        QTRY_VERIFY_WITH_TIMEOUT(returned,2000);
        outcome("handleBinding",{{"opensDuringStartup",originalOpens.load()},
            {"opensAfterStartup",lateOpens.load()},{"nativeReturned",returned}});
    }
    void earlyDestruction_data() {
        QTest::addColumn<bool>("runtime");
        QTest::newRow("composition")<<false;
        QTest::newRow("runtime")<<true;
    }
    void earlyDestruction() {
        QFETCH(bool,runtime);
        auto previous=SetErrorMode(GetErrorMode()|SEM_NOGPFAULTERRORBOX);
        auto restore=qScopeGuard([&]{SetErrorMode(previous);});
        std::atomic_bool entered{},allow{},complete{};
        auto cleanup=[&]{entered=true;allow.wait(false);complete=true;};
        QTemporaryDir profile;
        std::unique_ptr<desktop::AppRuntime> host;
        std::unique_ptr<desktop::AppComposition> app;
        if(runtime) {
            auto transport=std::make_unique<test::ReplayTransport>();
            transport->onShutdown=cleanup;
            host=std::make_unique<desktop::AppRuntime>(profile.path(),true,std::move(transport));
        } else {
            app=std::make_unique<desktop::AppComposition>();
            app->setFinalCleanup(cleanup);
        }
        auto& composition=host?host->app():*app;
        composition.dispatch(Exit{});
        QTRY_VERIFY(entered.load());
        bool guiTick{},destroyedDuringCleanup{};
        QObject observer;
        connect(&composition,&QObject::destroyed,&observer,[&]{destroyedDuringCleanup=!complete;});
        QTimer::singleShot(10,&composition,[&]{guiTick=true;});
        std::jthread releaser([&]{std::this_thread::sleep_for(80ms);allow=true;allow.notify_all();});
        // Destruction begins with the worker still inside finalCleanup.
        host.reset(); app.reset();
        QVERIFY(complete.load()); QVERIFY(!destroyedDuringCleanup); QVERIFY(guiTick);
        outcome("earlyDestruction",{{"cleanupReturned",complete.load()},{"guiTick",guiTick},
                                    {"destroyedDuringCleanup",destroyedDuringCleanup}});
    }
    void earlyActiveRuntime() {
        Fixture f; f.run(Route::Local);
        f.holdDecode=true; f.utterance(); QTRY_COMPARE(f.decodes.load(),1);
        QSignalSpy saved(&f.runtime->settings(),&resources::SettingsStore::saved);
        f.runtime->settings().submit({{"display.fontSizePt",19}},KeyEdit::Keep,{});
        bool guiTick{};
        QTimer::singleShot(10,&f.app(),[&]{guiTick=true;});
        std::jthread releaser([&]{
            std::this_thread::sleep_for(80ms);
            f.holdDecode=false;f.holdDecode.notify_all();
        });
        f.runtime.reset(); // No prior Exit. The stores must outlive this drain.
        QVERIFY(guiTick); QVERIFY(f.device.returned); QCOMPARE(saved.size(),1);
        QFile disk(QDir(f.directory).filePath("settings.json")); QVERIFY(disk.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(disk.readAll()).object()["display"].toObject()["fontSizePt"].toInt(),19);
        QCOMPARE(f.device.borrowed(),0);
        outcome("earlyActiveRuntime",{{"guiTick",guiTick},{"acceptedSaves",saved.size()},
            {"captureReturned",f.device.returned.load()},{"borrowedInputs",f.device.borrowed()}});
    }
    void nativeEpilogue_data() {
        QTest::addColumn<QString>("owner");
        for(auto name:{"decoder","http","websocket","captureJoin","serviceJoin","settings","lexicon","model"})
            QTest::newRow(name)<<QString(name);
    }
    void nativeEpilogue() {
        QFETCH(QString,owner);
        struct State { std::atomic_bool entered{},allow{},returned{},fallback{}; };
        struct Guard {
            std::shared_ptr<State> state;
            ~Guard() {
                state->entered=true;
                auto limit=std::chrono::steady_clock::now()+1s;
                while(!state->allow && std::chrono::steady_clock::now()<limit) std::this_thread::sleep_for(2ms);
                state->fallback=!state->allow; state->returned=true;
            }
        };
        auto state=std::make_shared<State>();
        std::atomic_bool installed{};
        auto install=[state,&installed]{thread_local Guard guard{state};installed=true;};
        Fixture f({},[&](auto& options){
            if(owner=="settings") options.validateDictionary=[install](quint64,QString source,QString& error)
                    -> std::optional<resources::DictionaryCandidate> {
                install();
                if(source.isEmpty()) source=QDir(QCoreApplication::applicationDirPath()).filePath("resources/vocabulary.csv");
                auto index=lexicon::VocabularyIndex::load(source,error);
                if(!index) return {};
                return resources::DictionaryCandidate{{},{},std::move(index)};
            };
            if(owner=="lexicon") options.analyze=[install](auto,const auto&){
                install(); return lexicon::Analysis{};
            };
            if(owner=="decoder") options.decoder=[install](auto&,const auto&){
                install();
                return [](const auto&,const auto&)->local::Decoded {return caption.toStdString();};
            };
        });
        if(owner=="http" || owner=="websocket") f.wire->onRoute=install;
        if(owner=="model") f.wire->onDownload=install;
        if(owner=="captureJoin") f.device.onReturn=install;
        if(owner=="serviceJoin") f.wire->onShutdown=install;
        f.run((owner=="decoder" || owner=="model")?Route::Local:owner=="websocket"?Route::CloudRealtime:Route::CloudFile); f.utterance(); f.final(1,0,1600);
        if(owner=="settings" || owner=="lexicon" || owner=="model") QTRY_VERIFY(installed.load());
        QTimer release;
        connect(&release,&QTimer::timeout,&release,[&]{
            if(!state->entered) return;
            QVERIFY(!f.app().finished());
            if(owner=="decoder" || owner=="http" || owner=="websocket") QVERIFY(f.app().snapshot().outstandingOwners>0);
            state->allow=true; release.stop();
        });
        release.start(5);
        f.finish();
        QVERIFY(state->returned); QVERIFY(!state->fallback); QVERIFY(state->allow);
        outcome("nativeEpilogue",{{"timerOpenedLatch",state->allow.load()},{"workerReturned",state->returned.load()},
                                  {"watchdogNeeded",state->fallback.load()}});
    }
    void revealedFrame() {
        Fixture f; f.run(Route::CloudRealtime);
        QTRY_VERIFY(f.app().overlay().isExposed());
        auto run=f.device.run;
        auto &in=f.app().inbox();
        FrameFence frames(f.app().overlay());
        QVERIFY(in.publishCapture(run,{1,16000,3200},[]{}));
        QVERIFY(in.publish(Open{{run,1},{1,16000,0},"ja"}));
        QVERIFY(in.publish(Open{{run,2},{1,16000,1600},"ja"}));
        QVERIFY(in.publish(Draft{{run,2},1,"draft two"}));
        QTRY_VERIFY(f.app().snapshot().captions.main && f.app().snapshot().captions.main->draft);
        frames.next();
        QVERIFY(in.publish(Final{{run,1},{1,16000,0,1600},"earlier"}));
        frames.next();
        QCOMPARE(f.app().snapshot().captions.main->text,std::string("draft two"));
        QVERIFY(in.publish(Gap{{run,2},{SourceSpan{1,16000,1600,3200}},GapReason::Timeout}));
        QTRY_COMPARE(f.last(),1u);
        frames.next();
        frames.next();
        f.finish();
        QFile log(QDir(f.directory).filePath("logs/diagnostics.jsonl")); QVERIFY(log.open(QIODevice::ReadOnly));
        QList<int> turns; QList<bool> finals;
        while(!log.atEnd()) {
            auto row=QJsonDocument::fromJson(log.readLine()).object();
            if(row["kind"]=="frame") {
                turns.push_back(row["seq"].toInt()); finals.push_back(row["final"].toBool());
            }
        }
        QCOMPARE(turns,(QList<int>{2,1})); QCOMPARE(finals,(QList<bool>{false,true}));
        outcome("revealedFrame",{{"turns",QJsonArray{turns[0],turns[1]}},{"finals",QJsonArray{finals[0],finals[1]}}});
    }
    void realtimeMilestones() {
        Fixture f; f.run(Route::CloudRealtime); f.wire->holdAck=true;
        f.utterance(); QTRY_COMPARE(f.wire->commits,1);
        f.utterance(); QTest::qWait(120); QCOMPARE(f.wire->commits,1);
        f.wire->acknowledge("1");
        QTRY_COMPARE(f.wire->commits,2);
        QTRY_VERIFY(f.wire->canDeliver());
        f.wire->complete("2");
        // The wire final predates both its binding ACK and GUI acceptance.
        std::this_thread::sleep_for(120ms);
        f.wire->acknowledge("2");
        f.wire->complete("1");
        f.final(2,1600,3200);
        FrameFence frames(f.app().overlay());
        frames.next(); f.finish();
        QFile log(QDir(f.directory).filePath("logs/diagnostics.jsonl")); QVERIFY(log.open(QIODevice::ReadOnly));
        QMap<QString,qint64> stamps;
        while(!log.atEnd()) {
            auto row=QJsonDocument::fromJson(log.readLine()).object();
            if(row["seq"].toInt()==2) stamps.insert(row["kind"].toString(),row["monoUs"].toInteger());
        }
        for(auto name:{"cut","request","response","final","frame"}) QVERIFY2(stamps.contains(name),name);
        QVERIFY(stamps["request"]-stamps["cut"]>=100000);
        QVERIFY(stamps["response"]>=stamps["request"]);
        QVERIFY(stamps["final"]-stamps["response"]>=100000);
        QVERIFY(stamps["frame"]>=stamps["final"]);
        QJsonObject times;
        for(auto it=stamps.begin();it!=stamps.end();++it) times[it.key()]=it.value();
        outcome("realtimeMilestones",{{"separateCutAndSend",stamps["request"]-stamps["cut"]>=100000},
            {"separateReceiptAndGui",stamps["final"]-stamps["response"]>=100000}},times);
        qInfo()<<"turn 2 native-boundary monotonic us"<<stamps;
    }
    void diagnosticsBudget() {
        QTemporaryDir root;const auto path=root.filePath("diagnostics.jsonl");
        QFile seed(path);QVERIFY(seed.open(QIODevice::WriteOnly));QVERIFY(seed.resize(1024*1024-8));seed.close();
        {
            resources::Diagnostics logger(root.path());
            logger.queue(QueueKind::File,7,28000,std::chrono::steady_clock::now()-250ms);
            logger.queue(QueueKind::File,1,4000,std::chrono::steady_clock::now());
            logger.dropped(GapReason::QueueDropped,SourceSpan{2,16000,350,1950});
            logger.input(1600);
        }
        QFile log(path);QVERIFY(log.open(QIODevice::ReadOnly));auto summary=QJsonDocument::fromJson(log.readLine()).object();
        auto queue=summary["queues"].toObject()["file"].toObject();
        QCOMPARE(queue["itemsHigh"].toInt(),7);QCOMPARE(queue["bytesHigh"].toInt(),28000);
        QVERIFY(queue["oldestMs"].toInt()>=250);QCOMPARE(summary["inputFrames"].toInt(),1600);
        QCOMPARE(summary["gaps"].toObject()[QString::number(int(GapReason::QueueDropped))].toObject()["sourceUs"].toInt(),100000);
        QCOMPARE(QDir(root.path()).entryList({"*.jsonl"},QDir::Files).size(),2);
        QVERIFY(QFileInfo(root.filePath("diagnostics.1.jsonl")).size()<=1024*1024);
        QVERIFY(log.size()<=1024*1024);
        { resources::Diagnostics unwritable(path);unwritable.input(20); }
    }
    void exitPhases_data() {
        QTest::addColumn<QString>("phase");
        for(auto p:{"prepare","run","drain"}) QTest::newRow(p)<<QString(p);
    }
    void exitPhases() {
        QFETCH(QString,phase);
        const bool prepare=phase=="prepare";
        Fixture f;f.wire->holdHandshake=prepare;f.select(Route::CloudRealtime);
        f.app().dispatch(Visibility{true});
        QTRY_COMPARE(f.wire->sockets,1);
        if(prepare) QCOMPARE(f.app().snapshot().phase,Phase::Preparing);
        else {
            f.running();
            if(phase=="drain") {
                f.device.holdDrain=true; f.save({{"recognition.language","en"}});
                QCOMPARE(f.app().snapshot().phase,Phase::Draining);
            }
        }
        f.device.holdReturn=f.wire->holdRelease=true;f.app().dispatch(Exit{});
        QVERIFY(!f.app().overlay().isVisible());
        QTest::qWait(20);QVERIFY(!f.app().finished());QVERIFY(f.wire->active());
        f.wire->releaseAll();
        QTRY_VERIFY(f.device.retiring.load());QVERIFY(!f.app().finished());
        f.device.holdReturn=false;f.device.holdReturn.notify_all();f.finish();
        QVERIFY(f.device.returned);
        outcome("exitPhases",{{"owners",int(f.app().snapshot().outstandingOwners)},{"children",int(f.wire->active())}});
    }
};
}
QTEST_MAIN(AppScenarios)
#include "AppScenarios.moc"
