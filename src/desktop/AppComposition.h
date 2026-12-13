#pragma once
#include "core/SessionController.h"
#include "audio/WasapiCapture.h"
#include "local/WhisperWorker.h"
#include "lexicon/LexiconWorker.h"
#include <QQuickView>
#include <memory>

namespace myasr::resources { class ModelStore; }
namespace myasr::desktop {
using namespace myasr::core;
class DesktopViewModel;
class OcrController;
// Executed on the GUI thread. Real owners enqueue short asynchronous requests;
// their completions go through the shared, thread-safe inbox.
using WorkerDispatch = std::function<void(const Effect&, ResultInbox&)>;
using CaptureDispatch = std::function<void(const Effect&)>;
using CaptureFactory = std::function<CaptureDispatch(ResultInbox&, audio::AudioCallbacks)>;
using DesktopQuery = std::function<std::optional<bool>()>;

class AppComposition : public QObject {
    Q_OBJECT
public:
    AppComposition(WorkerDispatch workers = {}, Clock clock = std::chrono::steady_clock::now,
                   DesktopQuery query = {}, lexicon::LexiconAnalyze analyze = {});
    ~AppComposition() override;
    // T04 may defer SettingsLoaded until its file worker returns.
    bool start(bool loadDefaults = true);
    QQuickView& overlay();
    DesktopViewModel& desktop();
    OcrController& ocr();
    SessionSnapshot snapshot() const;
    void dispatch(SessionInput);
    void installRoutes(net::Transport&, CaptureFactory = {}, local::EngineFactory = local::whisperEngine);
    void setModelStore(resources::ModelStore*);
    void setDictionaryIndex(DictVersion, std::shared_ptr<const lexicon::VocabularyIndex>);
    QString tokenizerIssue() const;
    void setSettingsRepairRequired(bool required);
    void setSettingsWindow(std::unique_ptr<QWindow>);
    void setSettingsFactory(std::function<std::unique_ptr<QWindow>()> factory);
    void setFinalCleanup(std::function<void()>);
    void setCanFinish(std::function<bool()> predicate);
    bool finished() const;
    void checkFinished();
    ResultInbox& inbox();
    Geometry geometry() const;
signals:
    void geometryEdited();
    void exiting();
    void shutdownFinished();
    void saveSucceeded(quint64 id);
    void saveFailed(quint64 id,QString message,bool revoked);
    void sessionChanged();
private:
    bool eventFilter(QObject*, QEvent*) override;
    friend class AppRuntime;
    void deferVoice();
    void restoreMode(bool ocr);
    void finishBeforeDestruction();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
