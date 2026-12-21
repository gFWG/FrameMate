#pragma once
#include "lexicon/LexiconWorker.h"
#include "resources/OcrLogStore.h"
#include <QObject>
#include <QVariantMap>

namespace myasr::desktop {
class DesktopViewModel;
class OcrController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool ocrMode READ ocrMode NOTIFY changed)
    Q_PROPERTY(QStringList windows READ windows NOTIFY changed)
    Q_PROPERTY(int selected READ selected NOTIFY changed)
    Q_PROPERTY(bool calibrated READ calibrated NOTIFY changed)
    Q_PROPERTY(bool paused READ paused NOTIFY changed)
    Q_PROPERTY(bool picking READ picking NOTIFY changed)
    Q_PROPERTY(QString targetTitle READ targetTitle NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
public:
    explicit OcrController(DesktopViewModel&);
    ~OcrController() override;
    bool ocrMode() const;
    QStringList windows() const;
    int selected() const;
    bool calibrated() const;
    bool paused() const;
    bool picking() const;
    QString targetTitle() const;
    QString status() const;
    Q_INVOKABLE void setOcrMode(bool enabled);
    Q_INVOKABLE void refreshWindows();
    Q_INVOKABLE void selectWindow(int index);
    Q_INVOKABLE void calibrate();
    Q_INVOKABLE void togglePause();
    Q_INVOKABLE void startPicking();
    Q_INVOKABLE void stopCapture();
    Q_INVOKABLE void returnToTarget();

    void restore(bool enabled);
    void setStyle(const QVariantMap& values);
    void setAvailable(bool allow);
    resources::OcrLogStore& logStore();
    void setLogDirectory(const QString& dir);
    bool idle() const;
    void shutdown();
    void dictionaryChanged();
    bool needsAnalysis() const;
    void analyzeNext(lexicon::LexiconWorker&,core::DictVersion,std::shared_ptr<const lexicon::VocabularyIndex>);
signals:
    void changed();
    void modeChanged(bool enabled);
    void dialoguePending();
    void analysisRequested();
    void returned();
    void pickingFinished(bool selected);
private:
    friend class OcrControllerReplay;
    resources::OcrLogStore logStore_;
    struct Impl;
    std::unique_ptr<Impl> d;
};
}
