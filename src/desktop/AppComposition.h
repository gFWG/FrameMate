#pragma once
#include "core/SessionController.h"
#include "lexicon/LexiconWorker.h"
#include <QQuickView>
#include <memory>

namespace myasr::resources { class ModelStore; }
namespace myasr::desktop {
using namespace myasr::core;
// Executed on the GUI thread. Real owners enqueue short asynchronous requests;
// their completions go through the shared, thread-safe inbox.
using WorkerDispatch = std::function<void(const Effect&, ResultInbox&)>;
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
    SessionSnapshot snapshot() const;
    void dispatch(SessionInput);
    void setModelStore(resources::ModelStore*);
    void setDictionaryIndex(DictVersion, std::shared_ptr<const lexicon::VocabularyIndex>);
    QString tokenizerIssue() const;
    void setSettingsRepairRequired(bool required);
    void setSettingsWindow(std::unique_ptr<QWindow>);
    void setCanFinish(std::function<bool()> predicate);
    void checkFinished();
    ResultInbox& inbox();
    Geometry geometry() const;
signals:
    void geometryEdited();
    void exiting();
    void saveSucceeded(quint64 id);
    void saveFailed(quint64 id,QString message,bool revoked);
    void sessionChanged();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
