#pragma once

#include "resources/OcrLogStore.h"

#include <QAbstractListModel>
#include <QHash>
#include <QObject>
#include <QUrl>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <memory>
#include <optional>
#include <utility>

namespace myasr::resources {
class ModelStore;
class SettingsStore;
}

namespace myasr::desktop {
class AppComposition;
class DesktopViewModel;
class OcrController;
class OcrLogModel;

// A single draft outlives all page loaders. No transcript or saved secret is
// part of the workbench's QML interface.
class WorkbenchViewModel : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the workbench window")
public:
    enum Page { Voice, Ocr, Dictionary, Logs };
    Q_ENUM(Page)

    WorkbenchViewModel(AppComposition&, resources::SettingsStore&, resources::ModelStore*,
                       OcrController*, QObject* parent = nullptr);
    ~WorkbenchViewModel() override;
    void setActive(bool);
    void setMinimized(bool);

    Q_PROPERTY(QStringList routes READ routes CONSTANT)
    QStringList routes() const { return options_.value("recognition.route").toStringList(); }
    Q_PROPERTY(QStringList fonts READ fonts NOTIFY fontsChanged)
    QStringList fonts() const;
    Q_SIGNAL void fontsChanged();

    Q_PROPERTY(Page page READ page WRITE setPage NOTIFY pageChanged)
    Page page() const { return page_; }
    void setPage(Page);
    Q_SIGNAL void pageChanged();
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    bool active() const { return active_; }
    Q_SIGNAL void activeChanged();
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
    bool ready() const { return ready_; }
    Q_SIGNAL void readyChanged();
    Q_PROPERTY(bool saving READ saving NOTIFY savingChanged)
    bool saving() const { return saving_; }
    Q_SIGNAL void savingChanged();
    Q_PROPERTY(bool needsRepair READ needsRepair NOTIFY needsRepairChanged)
    bool needsRepair() const { return needsRepair_; }
    Q_SIGNAL void needsRepairChanged();
    Q_PROPERTY(bool repairConfirmed READ repairConfirmed WRITE setRepairConfirmed NOTIFY repairConfirmedChanged)
    bool repairConfirmed() const { return repairConfirmed_; }
    void setRepairConfirmed(bool);
    Q_SIGNAL void repairConfirmedChanged();
    Q_PROPERTY(bool hasChanges READ hasChanges NOTIFY hasChangesChanged)
    bool hasChanges() const { return hasChanges_; }
    Q_SIGNAL void hasChangesChanged();
    Q_PROPERTY(bool canStart READ canStart NOTIFY canStartChanged)
    bool canStart() const { return canStart_; }
    Q_SIGNAL void canStartChanged();
    Q_PROPERTY(bool routeEdited READ routeEdited NOTIFY routeEditedChanged)
    bool routeEdited() const { return routeEdited_; }
    Q_SIGNAL void routeEditedChanged();
    Q_PROPERTY(QString problem READ problem NOTIFY problemChanged)
    QString problem() const { return problem_; }
    Q_SIGNAL void problemChanged();
    Q_PROPERTY(QString theme READ theme WRITE setTheme NOTIFY themeChanged)
    QString theme() const { return theme_; }
    void setTheme(QString);
    Q_SIGNAL void themeChanged();
    Q_PROPERTY(QString themeProblem READ themeProblem NOTIFY themeProblemChanged)
    QString themeProblem() const { return themeProblem_; }
    Q_SIGNAL void themeProblemChanged();
    Q_PROPERTY(bool dark READ dark NOTIFY darkChanged)
    bool dark() const { return dark_; }
    Q_SIGNAL void darkChanged();

    Q_PROPERTY(bool voiceVisible READ voiceVisible NOTIFY voiceVisibleChanged)
    bool voiceVisible() const { return voiceVisible_; }
    Q_SIGNAL void voiceVisibleChanged();
    Q_PROPERTY(bool canRetryRecognition READ canRetryRecognition NOTIFY canRetryRecognitionChanged)
    bool canRetryRecognition() const { return canRetryRecognition_; }
    Q_SIGNAL void canRetryRecognitionChanged();
    Q_PROPERTY(QString device READ device NOTIFY deviceChanged)
    QString device() const { return device_; }
    Q_SIGNAL void deviceChanged();
    Q_PROPERTY(QString voiceStatus READ voiceStatus NOTIFY voiceStatusChanged)
    QString voiceStatus() const { return voiceStatus_; }
    Q_SIGNAL void voiceStatusChanged();
    Q_PROPERTY(QString tone READ tone NOTIFY toneChanged)
    QString tone() const { return tone_; }
    Q_SIGNAL void toneChanged();
    Q_PROPERTY(QString notice READ notice NOTIFY noticeChanged)
    QString notice() const { return notice_; }
    Q_SIGNAL void noticeChanged();

    Q_PROPERTY(QString route READ route WRITE setRoute NOTIFY routeChanged)
    QString route() const { return route_; }
    void setRoute(QString);
    Q_SIGNAL void routeChanged();
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged)
    QString language() const { return language_; }
    void setLanguage(QString);
    Q_SIGNAL void languageChanged();
    Q_PROPERTY(QString modelId READ modelId WRITE setModelId NOTIFY modelIdChanged)
    QString modelId() const { return modelId_; }
    void setModelId(QString);
    Q_SIGNAL void modelIdChanged();
    Q_PROPERTY(QStringList modelIds READ modelIds NOTIFY modelIdsChanged)
    QStringList modelIds() const { return modelIds_; }
    Q_SIGNAL void modelIdsChanged();
    Q_PROPERTY(QStringList languages READ languages NOTIFY languagesChanged)
    QStringList languages() const { return languages_; }
    Q_SIGNAL void languagesChanged();
    Q_PROPERTY(bool vadEnabled READ vadEnabled WRITE setVadEnabled NOTIFY vadEnabledChanged)
    bool vadEnabled() const { return vadEnabled_; }
    void setVadEnabled(bool);
    Q_SIGNAL void vadEnabledChanged();
    Q_PROPERTY(int endSilenceMs READ endSilenceMs WRITE setEndSilenceMs NOTIFY endSilenceMsChanged)
    int endSilenceMs() const { return endSilenceMs_; }
    void setEndSilenceMs(int);
    Q_SIGNAL void endSilenceMsChanged();
    Q_PROPERTY(int fixedWindowMs READ fixedWindowMs WRITE setFixedWindowMs NOTIFY fixedWindowMsChanged)
    int fixedWindowMs() const { return fixedWindowMs_; }
    void setFixedWindowMs(int);
    Q_SIGNAL void fixedWindowMsChanged();
    Q_PROPERTY(int historyLimit READ historyLimit WRITE setHistoryLimit NOTIFY historyLimitChanged)
    int historyLimit() const { return historyLimit_; }
    void setHistoryLimit(int);
    Q_SIGNAL void historyLimitChanged();

    Q_PROPERTY(bool canInstall READ canInstall NOTIFY canInstallChanged)
    bool canInstall() const { return canInstall_; }
    Q_SIGNAL void canInstallChanged();
    Q_PROPERTY(bool installed READ installed NOTIFY installedChanged)
    bool installed() const { return installed_; }
    Q_SIGNAL void installedChanged();
    Q_PROPERTY(bool recorded READ recorded NOTIFY recordedChanged)
    bool recorded() const { return recorded_; }
    Q_SIGNAL void recordedChanged();
    Q_PROPERTY(bool removable READ removable NOTIFY removableChanged)
    bool removable() const { return removable_; }
    Q_SIGNAL void removableChanged();
    Q_PROPERTY(QString download READ download NOTIFY downloadChanged)
    QString download() const { return download_; }
    Q_SIGNAL void downloadChanged();
    Q_PROPERTY(double downloadProgress READ downloadProgress NOTIFY downloadProgressChanged)
    double downloadProgress() const { return downloadProgress_; }
    Q_SIGNAL void downloadProgressChanged();
    Q_PROPERTY(QString modelMessage READ modelMessage NOTIFY modelMessageChanged)
    QString modelMessage() const { return modelMessage_; }
    Q_SIGNAL void modelMessageChanged();

    Q_PROPERTY(bool hasKey READ hasKey NOTIFY hasKeyChanged)
    bool hasKey() const { return hasKey_; }
    Q_SIGNAL void hasKeyChanged();
    Q_PROPERTY(QString keyIntent READ keyIntent NOTIFY keyIntentChanged)
    QString keyIntent() const { return keyIntent_; }
    Q_SIGNAL void keyIntentChanged();
    Q_PROPERTY(int formGeneration READ formGeneration NOTIFY formGenerationChanged)
    int formGeneration() const { return formGeneration_; }
    Q_SIGNAL void formGenerationChanged();

    Q_PROPERTY(bool ocrMode READ ocrMode NOTIFY ocrModeChanged)
    bool ocrMode() const { return ocrMode_; }
    Q_SIGNAL void ocrModeChanged();
    Q_PROPERTY(bool bound READ bound NOTIFY boundChanged)
    bool bound() const { return bound_; }
    Q_SIGNAL void boundChanged();
    Q_PROPERTY(bool calibrated READ calibrated NOTIFY calibratedChanged)
    bool calibrated() const { return calibrated_; }
    Q_SIGNAL void calibratedChanged();
    Q_PROPERTY(bool paused READ paused NOTIFY pausedChanged)
    bool paused() const { return paused_; }
    Q_SIGNAL void pausedChanged();
    Q_PROPERTY(bool picking READ picking NOTIFY pickingChanged)
    bool picking() const { return picking_; }
    Q_SIGNAL void pickingChanged();
    Q_PROPERTY(QString targetTitle READ targetTitle NOTIFY targetTitleChanged)
    QString targetTitle() const { return targetTitle_; }
    Q_SIGNAL void targetTitleChanged();
    Q_PROPERTY(QString ocrStatus READ ocrStatus NOTIFY ocrStatusChanged)
    QString ocrStatus() const { return ocrStatus_; }
    Q_SIGNAL void ocrStatusChanged();
    Q_PROPERTY(QString ocrMessage READ ocrMessage NOTIFY ocrMessageChanged)
    QString ocrMessage() const { return ocrMessage_; }
    Q_SIGNAL void ocrMessageChanged();

    Q_PROPERTY(QString logFilter READ logFilter WRITE setLogFilter NOTIFY logFilterChanged)
    QString logFilter() const { return logFilter_; }
    void setLogFilter(QString);
    Q_SIGNAL void logFilterChanged();
    Q_PROPERTY(QObject* logModel READ logModelObject CONSTANT)
    QAbstractListModel* logModel() const;
    QObject* logModelObject() const { return logModel(); }
    Q_PROPERTY(int filteredLogCount READ filteredLogCount NOTIFY logCountsChanged)
    int filteredLogCount() const;
    Q_PROPERTY(int logTotalCount READ logTotalCount NOTIFY logCountsChanged)
    int logTotalCount() const { return logTotalCount_; }
    Q_PROPERTY(int logIssueCount READ logIssueCount NOTIFY logCountsChanged)
    int logIssueCount() const { return logIssueCount_; }
    Q_PROPERTY(bool hasLogDirectory READ hasLogDirectory NOTIFY logCountsChanged)
    bool hasLogDirectory() const { return hasLogDirectory_; }
    Q_SIGNAL void logCountsChanged();
    Q_PROPERTY(QString logProblem READ logProblem NOTIFY logProblemChanged)
    QString logProblem() const { return logProblem_; }
    Q_SIGNAL void logProblemChanged();

    Q_INVOKABLE void copyLogs() const;
    Q_INVOKABLE void clearLogs();
    Q_INVOKABLE void openLogDirectory() const;

    Q_PROPERTY(QString fontFamily READ fontFamily WRITE setFontFamily NOTIFY fontFamilyChanged)
    QString fontFamily() const { return fontFamily_; }
    void setFontFamily(QString);
    Q_SIGNAL void fontFamilyChanged();
    Q_PROPERTY(int fontWeight READ fontWeight WRITE setFontWeight NOTIFY fontWeightChanged)
    int fontWeight() const { return fontWeight_; }
    void setFontWeight(int);
    Q_SIGNAL void fontWeightChanged();
    Q_PROPERTY(double fontSizePt READ fontSizePt WRITE setFontSizePt NOTIFY fontSizePtChanged)
    double fontSizePt() const { return fontSizePt_; }
    void setFontSizePt(double);
    Q_SIGNAL void fontSizePtChanged();
    Q_PROPERTY(double secondaryFontSizePt READ secondaryFontSizePt WRITE setSecondaryFontSizePt NOTIFY secondaryFontSizePtChanged)
    double secondaryFontSizePt() const { return secondaryFontSizePt_; }
    void setSecondaryFontSizePt(double);
    Q_SIGNAL void secondaryFontSizePtChanged();
    Q_PROPERTY(double letterSpacing READ letterSpacing WRITE setLetterSpacing NOTIFY letterSpacingChanged)
    double letterSpacing() const { return letterSpacing_; }
    void setLetterSpacing(double);
    Q_SIGNAL void letterSpacingChanged();
    Q_PROPERTY(QString foreground READ foreground WRITE setForeground NOTIFY foregroundChanged)
    QString foreground() const { return foreground_; }
    void setForeground(QString);
    Q_SIGNAL void foregroundChanged();
    Q_PROPERTY(QString background READ background WRITE setBackground NOTIFY backgroundChanged)
    QString background() const { return background_; }
    void setBackground(QString);
    Q_SIGNAL void backgroundChanged();
    Q_PROPERTY(double backgroundOpacity READ backgroundOpacity WRITE setBackgroundOpacity NOTIFY backgroundOpacityChanged)
    double backgroundOpacity() const { return backgroundOpacity_; }
    void setBackgroundOpacity(double);
    Q_SIGNAL void backgroundOpacityChanged();
    Q_PROPERTY(double outlineWidth READ outlineWidth WRITE setOutlineWidth NOTIFY outlineWidthChanged)
    double outlineWidth() const { return outlineWidth_; }
    void setOutlineWidth(double);
    Q_SIGNAL void outlineWidthChanged();
    Q_PROPERTY(QString outlineColor READ outlineColor WRITE setOutlineColor NOTIFY outlineColorChanged)
    QString outlineColor() const { return outlineColor_; }
    void setOutlineColor(QString);
    Q_SIGNAL void outlineColorChanged();
    Q_PROPERTY(bool shadow READ shadow WRITE setShadow NOTIFY shadowChanged)
    bool shadow() const { return shadow_; }
    void setShadow(bool);
    Q_SIGNAL void shadowChanged();
    Q_PROPERTY(bool lowContrast READ lowContrast NOTIFY lowContrastChanged)
    bool lowContrast() const { return lowContrast_; }
    Q_SIGNAL void lowContrastChanged();

    Q_PROPERTY(QString csvPath READ csvPath WRITE setCsvPath NOTIFY csvPathChanged)
    QString csvPath() const { return csvPath_; }
    void setCsvPath(QString);
    Q_SIGNAL void csvPathChanged();
    Q_PROPERTY(bool lookupUnderline READ lookupUnderline WRITE setLookupUnderline NOTIFY lookupUnderlineChanged)
    bool lookupUnderline() const { return lookupUnderline_; }
    void setLookupUnderline(bool);
    Q_SIGNAL void lookupUnderlineChanged();
    Q_PROPERTY(double lookupFontSizePt READ lookupFontSizePt WRITE setLookupFontSizePt NOTIFY lookupFontSizePtChanged)
    double lookupFontSizePt() const { return lookupFontSizePt_; }
    void setLookupFontSizePt(double);
    Q_SIGNAL void lookupFontSizePtChanged();
    Q_PROPERTY(QString dictionaryMessage READ dictionaryMessage NOTIFY dictionaryMessageChanged)
    QString dictionaryMessage() const { return dictionaryMessage_; }
    Q_SIGNAL void dictionaryMessageChanged();

    Q_INVOKABLE void saveAll();
    Q_INVOKABLE void reset();
    Q_INVOKABLE void setKey(const QString& text);
    Q_INVOKABLE void clearKey();
    Q_INVOKABLE void keepKey();
    Q_INVOKABLE void chooseCsv(const QUrl&);
    Q_INVOKABLE void restoreStyle();
    Q_INVOKABLE void restoreContrast();
    Q_INVOKABLE QString screenColorAtCursor() const;

    Q_INVOKABLE void toggleVoice();
    Q_INVOKABLE void retry();
    Q_INVOKABLE void installModel();
    Q_INVOKABLE void cancelDownload();
    Q_INVOKABLE void removeModel();
    Q_INVOKABLE void startPicking();
    Q_INVOKABLE void calibrate();
    Q_INVOKABLE void togglePause();
    Q_INVOKABLE void returnToTarget();
    Q_INVOKABLE void stopCapture();

private:
    resources::SettingsStore& store_;
    resources::ModelStore* const models_;
    OcrController* const ocr_;
    DesktopViewModel& desktop_;
    const QVariantMap options_;
    QVariantMap base_, edits_, submitted_;
    QString pendingKey_, fontLanguage_;
    mutable QHash<QString, QStringList> fontCache_;
    quint64 keyVersion_{}, submittedKeyVersion_{};
    bool minimized_{}, submitting_{}, themeOverride_{};

    template<class T>
    void publish(T& current, T next, void (WorkbenchViewModel::*notify)()) {
        if (current != next) {
            current = std::move(next);
            emit (this->*notify)();
        }
    }

    QVariant value(const QString& key) const;
    void stage(const QString& key, const QVariant& value);
    void edit(const QString& key, const QVariant& value);
    QString stylePrefix() const;
    QString segmentationPrefix() const;
    QString modelField() const;
    void refreshDraft();
    void refreshScheme();
    void refreshStore(bool force = false);
    void refreshVoice();
    void refreshModels();
    void refreshOcr();
    void refreshLogs();
    void refreshDirty();
    void refreshRuntime();
    void discardDraft();
    void commit();
    void changeKey(const QString& intent, const QString& text, bool clearEditor);

    Page page_{};
    bool ocrStyle_{};
    bool active_{};
    bool ready_{};
    bool saving_{};
    bool needsRepair_{};
    bool repairConfirmed_{};
    bool hasChanges_{};
    bool canStart_{};
    bool routeEdited_{};
    QString problem_{};
    QString theme_{};
    QString themeProblem_{};
    bool dark_{};

    bool voiceVisible_{};
    bool canRetryRecognition_{};
    QString device_{};
    QString voiceStatus_{};
    QString tone_{};
    QString notice_{};

    QString route_{};
    QString language_{};
    QString modelId_{};
    QStringList modelIds_{};
    QStringList languages_{};
    bool vadEnabled_{};
    int endSilenceMs_{};
    int fixedWindowMs_{};
    int historyLimit_{};

    bool canInstall_{};
    bool installed_{};
    bool recorded_{};
    bool removable_{};
    QString download_{};
    double downloadProgress_{};
    QString modelMessage_{};

    bool hasKey_{};
    QString keyIntent_{};
    int formGeneration_{};

    bool ocrMode_{};
    bool bound_{};
    bool calibrated_{};
    bool paused_{};
    bool picking_{};
    QString targetTitle_{};
    QString ocrStatus_{};
    QString ocrMessage_{};

    QString logFilter_{QStringLiteral("all")};
    QString logProblem_;
    std::unique_ptr<OcrLogModel> logModel_;
    std::optional<resources::OcrLogStore::Change> pendingLogChange_{resources::OcrLogStore::Change::Reload};
    int logTotalCount_{};
    int logIssueCount_{};
    bool hasLogDirectory_{};

    QString fontFamily_{};
    int fontWeight_{};
    double fontSizePt_{};
    double secondaryFontSizePt_{};
    double letterSpacing_{};
    QString foreground_{};
    QString background_{};
    double backgroundOpacity_{};
    double outlineWidth_{};
    QString outlineColor_{};
    bool shadow_{};
    bool lowContrast_{};

    QString csvPath_{};
    bool lookupUnderline_{};
    double lookupFontSizePt_{};
    QString dictionaryMessage_{};
};
}
