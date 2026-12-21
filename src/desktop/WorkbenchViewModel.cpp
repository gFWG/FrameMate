#include "desktop/WorkbenchViewModel.h"

#include "desktop/AppComposition.h"
#include "desktop/DesktopViewModel.h"
#include "desktop/OcrController.h"
#include "resources/ModelStore.h"
#include "resources/SettingsCodec.h"
#include "resources/SettingsStore.h"

#include <QClipboard>
#include <QColor>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QGuiApplication>
#include <QStyleHints>
#include <algorithm>
#include <cmath>
#include <deque>
#include <iterator>

namespace myasr::desktop {
namespace {
// Test contrast over both possible luminance extremes of the desktop behind
// the translucent background, as the previous workbench did.
bool insufficientContrast(const QColor& text, const QColor& background, double alpha) {
    const auto linear = [](double channel) {
        return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
    };
    const auto luminance = [linear](const QColor& c, double scale, double offset) {
        return 0.2126 * linear(c.redF() * scale + offset)
             + 0.7152 * linear(c.greenF() * scale + offset)
             + 0.0722 * linear(c.blueF() * scale + offset);
    };
    if (!text.isValid() || !background.isValid()) return false;
    const auto fg = luminance(text, 1, 0);
    const auto min = luminance(background, alpha, 0);
    const auto max = luminance(background, alpha, 1 - alpha);
    if (fg >= max) return (fg + 0.05) / (max + 0.05) < 4.5;
    if (fg <= min) return (min + 0.05) / (fg + 0.05) < 4.5;
    return true;
}

bool isLogIssue(const resources::OcrLogEntry& entry) {
    return entry.level == "warning" || entry.level == "error";
}
}

class OcrLogModel final : public QAbstractListModel {
public:
    explicit OcrLogModel(QObject* parent) : QAbstractListModel(parent) {}

    int rowCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : static_cast<int>(entries_.size());
    }

    QVariant data(const QModelIndex& index, int role) const override {
        if (!index.isValid() || index.row() >= rowCount()) return {};
        const auto& entry = entries_[index.row()];
        switch (role) {
        case Timestamp: {
            const auto time = QDateTime::fromMSecsSinceEpoch(entry.timestampMs);
            return time.toString(time.date() == QDate::currentDate() ? "HH:mm:ss" : "MM-dd HH:mm:ss");
        }
        case Level: return entry.level;
        case Category: return entry.category;
        case Reason: return entry.reason;
        case Summary: return entry.summary;
        case Detail: return entry.detail;
        case RepeatCount: return entry.repeatCount;
        default: return {};
        }
    }

    QHash<int, QByteArray> roleNames() const override {
        return {{Timestamp, "timestamp"}, {Level, "level"}, {Category, "category"},
                {Reason, "reason"}, {Summary, "summary"}, {Detail, "detail"}, {RepeatCount, "repeatCount"}};
    }

    void update(const std::vector<resources::OcrLogEntry>& entries, const QString& filter,
                resources::OcrLogStore::Change change) {
        using Change = resources::OcrLogStore::Change;
        const auto matches = [&](const resources::OcrLogEntry& entry) {
            if (filter == "issues") return isLogIssue(entry);
            return filter != "ocr" || entry.category == "ocr";
        };
        if (change == Change::Reload) {
            beginResetModel();
            entries_.clear();
            std::copy_if(entries.rbegin(), entries.rend(), std::back_inserter(entries_), matches);
            endResetModel();
        } else if (change == Change::Repeat) {
            const auto& newest = entries.back();
            if (matches(newest)) {
                entries_.front() = newest;
                emit dataChanged(index(0), index(0), {Timestamp, Detail, RepeatCount});
            }
        } else {
            if (change == Change::EvictAndAppend && oldestMatches_) {
                const int last = rowCount() - 1;
                beginRemoveRows({}, last, last);
                entries_.pop_back();
                endRemoveRows();
            }
            if (matches(entries.back())) {
                beginInsertRows({}, 0, 0);
                entries_.push_front(entries.back());
                endInsertRows();
            }
        }
        oldestMatches_ = !entries.empty() && matches(entries.front());
    }

private:
    enum Role { Timestamp = Qt::UserRole + 1, Level, Category, Reason, Summary, Detail, RepeatCount };
    std::deque<resources::OcrLogEntry> entries_;
    bool oldestMatches_{};
};

WorkbenchViewModel::WorkbenchViewModel(AppComposition& app, resources::SettingsStore& store,
                                       resources::ModelStore* models, OcrController* ocr, QObject* parent)
    : QObject(parent), store_(store), models_(models), ocr_(ocr),
      desktop_(app.desktop()), options_(store.options()), logModel_(std::make_unique<OcrLogModel>(this)) {
    ocrMode_ = ocr_ && ocr_->ocrMode();
    page_ = ocrMode_ ? Ocr : Voice;
    ocrStyle_ = page_ == Ocr;
    connect(&store_, &resources::SettingsStore::changed, this, [this] {
        if (active_ && !minimized_) refreshStore();
    });
    connect(&store_, &resources::SettingsStore::saved, this, &WorkbenchViewModel::commit);
    connect(&store_, &resources::SettingsStore::themeSaveFinished, this, [this](bool success) {
        if (success) {
            themeOverride_ = false;
            desktop_.previewTheme({});
        } else {
            publish(themeProblem_, QStringLiteral("主题未记住，请重新选择"), &WorkbenchViewModel::themeProblemChanged);
        }
    });
    connect(&desktop_, &DesktopViewModel::workbenchStatusChanged, this, [this] {
        if (active_ && !minimized_) refreshVoice();
    });
    if (models_) {
        connect(models_, &resources::ModelStore::changed, this, [this] {
            if (active_ && !minimized_ && page_ == Voice) refreshModels();
        });
    }
    if (ocr_) {
        connect(&ocr_->logStore(), &resources::OcrLogStore::changed, this,
                [this](resources::OcrLogStore::Change change) {
            // Catch up from the store if multiple changes accumulated while hidden.
            pendingLogChange_ = pendingLogChange_ ? resources::OcrLogStore::Change::Reload : change;
            refreshLogs();
        });
        connect(ocr_, &OcrController::changed, this, [this] {
            if (active_ && !minimized_) refreshOcr();
        });
        connect(ocr_, &OcrController::pickingFinished, this, [this](bool selected) {
            if (!selected && active_ && store_.ready()) desktop_.command(DesktopViewModel::Settings);
        });
    }
    connect(qGuiApp, &QGuiApplication::fontDatabaseChanged, this, [this] {
        fontCache_.clear();
        if (active_ && !minimized_) emit fontsChanged();
    });
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
        if (active_ && !minimized_) refreshScheme();
    });
    ready_ = store_.ready();
    reset();
    refreshStore(true);
}

WorkbenchViewModel::~WorkbenchViewModel() = default;

void WorkbenchViewModel::setActive(bool active) {
    if (active_ == active) return;
    active_ = active;
    minimized_ = false;
    if (!active) {
        // Unload all controls before discarding their draft and staged password.
        emit activeChanged();
        discardDraft();
        return;
    }
    reset();
    refreshRuntime();
    emit activeChanged();
}

void WorkbenchViewModel::setMinimized(bool minimized) {
    if (!active_ || minimized_ == minimized) return;
    minimized_ = minimized;
    if (!minimized) {
        refreshRuntime();
        if (!fontCache_.contains(fontLanguage_)) emit fontsChanged();
    }
}

void WorkbenchViewModel::refreshRuntime() {
    refreshStore(true);
    refreshOcr();
    refreshVoice();
    refreshModels();
    refreshLogs();
}

void WorkbenchViewModel::setPage(Page page) {
    if (page < Voice || page > Logs || page_ == page) return;
    page_ = page;
    if (page_ == Logs) {
        refreshLogs();
    } else {
        ocrStyle_ = page_ == Ocr;
        refreshDraft();
        refreshModels();
    }
    emit pageChanged();
}

void WorkbenchViewModel::setLogFilter(QString filter) {
    if (filter == logFilter_ || (filter != "all" && filter != "issues" && filter != "ocr")) return;
    publish(logFilter_, std::move(filter), &WorkbenchViewModel::logFilterChanged);
    pendingLogChange_ = resources::OcrLogStore::Change::Reload;
    refreshLogs();
}

QAbstractListModel* WorkbenchViewModel::logModel() const { return logModel_.get(); }
int WorkbenchViewModel::filteredLogCount() const { return logModel_->rowCount(); }

void WorkbenchViewModel::refreshLogs() {
    if (!ocr_ || !active_ || minimized_ || !pendingLogChange_) return;
    const auto change = *std::exchange(pendingLogChange_, std::nullopt);
    const auto& store = ocr_->logStore();
    const auto& entries = store.entries();
    const int previousFilteredCount = filteredLogCount();
    logModel_->update(entries, logFilter_, change);
    if (change == resources::OcrLogStore::Change::Repeat) return;
    const int total = static_cast<int>(entries.size());
    const int issues = static_cast<int>(std::count_if(entries.begin(), entries.end(), isLogIssue));
    const bool hasDirectory = !store.logDirectory().isEmpty();
    if (logTotalCount_ == total && logIssueCount_ == issues && hasLogDirectory_ == hasDirectory &&
        previousFilteredCount == filteredLogCount()) return;
    logTotalCount_ = total;
    logIssueCount_ = issues;
    hasLogDirectory_ = hasDirectory;
    emit logCountsChanged();
}

void WorkbenchViewModel::copyLogs() const {
    if (!ocr_) return;
    const auto text = ocr_->logStore().formatPlainText(logFilter_);
    if (!text.isEmpty()) QGuiApplication::clipboard()->setText(text);
}

void WorkbenchViewModel::clearLogs() {
    if (!ocr_) return;
    const bool cleared = ocr_->logStore().clear();
    publish(logProblem_, cleared ? QString{} : QStringLiteral("部分本地日志文件未能删除，请稍后重试"),
            &WorkbenchViewModel::logProblemChanged);
}

void WorkbenchViewModel::openLogDirectory() const {
    if (!hasLogDirectory()) return;
    const auto dir = ocr_->logStore().logDirectory();
    if (QDir().mkpath(dir)) QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void WorkbenchViewModel::refreshStore(bool force) {
    // The store also notifies on session changes. Only read a settings or
    // credential snapshot at form boundaries, never for every caption.
    const bool firstReady = !ready_ && store_.ready();
    const bool receipt = saving_ != store_.saving();
    if (firstReady) reset();
    publish(ready_, store_.ready(), &WorkbenchViewModel::readyChanged);
    publish(needsRepair_, store_.needsRepair(), &WorkbenchViewModel::needsRepairChanged);
    publish(saving_, store_.saving(), &WorkbenchViewModel::savingChanged);
    publish(canStart_, ready_ && !needsRepair_ && !saving_, &WorkbenchViewModel::canStartChanged);
    if (force || firstReady || receipt) {
        publish(hasKey_, store_.hasKey(), &WorkbenchViewModel::hasKeyChanged);
    }
    if (force || firstReady) {
        if (!themeOverride_)
            publish(theme_, store_.values().value("display.theme").toString(), &WorkbenchViewModel::themeChanged);
        refreshScheme();
    }
    publish(problem_, saving_ ? QString{} : store_.problem(), &WorkbenchViewModel::problemChanged);
    publish(dictionaryMessage_, store_.dictionaryMessage(), &WorkbenchViewModel::dictionaryMessageChanged);
    if (submitting_ && !saving_) {
        // Explicit failure. No changes were committed. Keep all unsaved input.
        submitting_ = false;
        submitted_.clear();
    }
}

void WorkbenchViewModel::refreshVoice() {
    const auto state = desktop_.view();
    const bool visible = !(ocr_ && ocr_->ocrMode()) && state.value("visible").toBool();
    auto status = state.value("indicator").toString();
    if (!visible) status = "待启动";
    else if (state.value("tone").toString() == "green") status = "识别中";
    else if (status.isEmpty()) status = "准备识别";
    publish(voiceVisible_, visible, &WorkbenchViewModel::voiceVisibleChanged);
    publish(tone_, state.value("tone").toString(), &WorkbenchViewModel::toneChanged);
    publish(voiceStatus_, status, &WorkbenchViewModel::voiceStatusChanged);
    publish(device_, state.value("device").toString(), &WorkbenchViewModel::deviceChanged);
    publish(canRetryRecognition_, state.value("canRetryRecognition").toBool(), &WorkbenchViewModel::canRetryRecognitionChanged);
    publish(notice_, state.value("notice").toString(), &WorkbenchViewModel::noticeChanged);
}

void WorkbenchViewModel::refreshOcr() {
    const bool enabled = ocr_ && ocr_->ocrMode();
    const bool changedMode = enabled != ocrMode_;
    publish(ocrMode_, enabled, &WorkbenchViewModel::ocrModeChanged);
    publish(bound_, enabled && ocr_->selected() >= 0, &WorkbenchViewModel::boundChanged);
    publish(calibrated_, enabled && ocr_->calibrated(), &WorkbenchViewModel::calibratedChanged);
    publish(paused_, enabled && ocr_->paused(), &WorkbenchViewModel::pausedChanged);
    publish(picking_, enabled && ocr_->picking(), &WorkbenchViewModel::pickingChanged);
    publish(targetTitle_, bound_ ? ocr_->targetTitle() : QString{}, &WorkbenchViewModel::targetTitleChanged);
    QString status;
    if (picking_) status = "选择窗口";
    else if (!bound_) status = "待选窗口";
    else if (paused_) status = "已暂停";
    else status = calibrated_ ? "已选窗口" : "待框选";
    publish(ocrStatus_, status, &WorkbenchViewModel::ocrStatusChanged);
    static const QStringList ordinary{"请选择游戏窗口", "等待目标窗口处于前台",
        "识别已暂停，继续后切回游戏", "已暂停", "正在识别游戏窗口"};
    const auto message = enabled ? ocr_->status() : QString{};
    publish(ocrMessage_, ordinary.contains(message) ? QString{} : message, &WorkbenchViewModel::ocrMessageChanged);
    // Startup restoration only emits changed(). Follow actual mode transitions
    // without overriding navigation on subsequent capture status updates.
    if (changedMode) {
        setPage(enabled ? Ocr : Voice);
        refreshVoice();
    }
}

void WorkbenchViewModel::refreshModels() {
    if (!models_ || !active_ || minimized_ || page_ != Voice) return;
    const auto state = models_->state();
    const bool local = route_ == "local";
    publish(installed_, local && state.value("installed").toStringList().contains(modelId_), &WorkbenchViewModel::installedChanged);
    publish(recorded_, local && state.value("recorded").toStringList().contains(modelId_), &WorkbenchViewModel::recordedChanged);
    publish(removable_, local && state.value("removable").toStringList().contains(modelId_), &WorkbenchViewModel::removableChanged);
    publish(canInstall_, local && state.value("canInstall").toBool(), &WorkbenchViewModel::canInstallChanged);
    publish(download_, state.value("download").toString(), &WorkbenchViewModel::downloadChanged);
    publish(modelMessage_, state.value("message").toString(), &WorkbenchViewModel::modelMessageChanged);
    const auto total = state.value("total").toDouble();
    const auto received = state.value("received").toDouble();
    publish(downloadProgress_, total > 0 ? std::clamp(received / total, 0., 1.) : 0., &WorkbenchViewModel::downloadProgressChanged);
}

QVariant WorkbenchViewModel::value(const QString& key) const {
    auto it = edits_.constFind(key);
    return it == edits_.cend() ? base_.value(key) : it.value();
}

QString WorkbenchViewModel::stylePrefix() const {
    return ocrStyle_ ? QStringLiteral("ocr.") : QStringLiteral("display.");
}

QString WorkbenchViewModel::segmentationPrefix() const {
    return "segmentation." + route_ + ".";
}

QString WorkbenchViewModel::modelField() const {
    if (route_ == "cloudRealtime") return QStringLiteral("recognition.realtimeModelId");
    if (route_ == "cloudFile") return QStringLiteral("recognition.fileModelId");
    return QStringLiteral("recognition.localModelId");
}

void WorkbenchViewModel::refreshDirty() {
    const bool keyChanged = keyIntent_ != "keep";
    const auto recognition = [](const QString& field) { return field.startsWith("recognition."); };
    publish(hasChanges_, keyChanged || !edits_.isEmpty(), &WorkbenchViewModel::hasChangesChanged);
    publish(routeEdited_, keyChanged || std::any_of(edits_.keyBegin(), edits_.keyEnd(), recognition), &WorkbenchViewModel::routeEditedChanged);
}

void WorkbenchViewModel::refreshDraft() {
    const auto oldModel = modelId_;
    const auto oldRoute = route_;
    const auto oldFont = fontFamily_;
    publish(route_, value("recognition.route").toString(), &WorkbenchViewModel::routeChanged);
    publish(language_, value("recognition.language").toString(), &WorkbenchViewModel::languageChanged);
    publish(modelIds_, options_.value(modelField()).toStringList(), &WorkbenchViewModel::modelIdsChanged);
    publish(modelId_, value(modelField()).toString(), &WorkbenchViewModel::modelIdChanged);
    const auto codes = route_ == "local" ? options_.value("recognition.language")
        : options_.value("cloudLanguages").toMap().value(modelId_);
    publish(languages_, codes.toStringList(), &WorkbenchViewModel::languagesChanged);
    const auto seg = segmentationPrefix();
    publish(vadEnabled_, value(seg + "vadEnabled").toBool(), &WorkbenchViewModel::vadEnabledChanged);
    publish(endSilenceMs_, value(seg + "endSilenceMs").toInt(), &WorkbenchViewModel::endSilenceMsChanged);
    publish(fixedWindowMs_, value(seg + "fixedWindowMs").toInt(), &WorkbenchViewModel::fixedWindowMsChanged);
    publish(historyLimit_, value("display.historyLimit").toInt(), &WorkbenchViewModel::historyLimitChanged);
    publish(lookupUnderline_, value("display.lookupUnderline").toBool(), &WorkbenchViewModel::lookupUnderlineChanged);
    publish(lookupFontSizePt_, value("display.lookupFontSizePt").toDouble(), &WorkbenchViewModel::lookupFontSizePtChanged);
    publish(csvPath_, value("dictionary.csvPath").toString(), &WorkbenchViewModel::csvPathChanged);
    const auto style = stylePrefix();
    publish(fontFamily_, value(style + "fontFamilies").toStringList().value(0), &WorkbenchViewModel::fontFamilyChanged);
    publish(fontWeight_, value(style + "fontWeight").toInt(), &WorkbenchViewModel::fontWeightChanged);
    publish(fontSizePt_, value(style + "fontSizePt").toDouble(), &WorkbenchViewModel::fontSizePtChanged);
    publish(secondaryFontSizePt_, value("display.secondaryFontSizePt").toDouble(), &WorkbenchViewModel::secondaryFontSizePtChanged);
    publish(letterSpacing_, value(style + "letterSpacing").toDouble(), &WorkbenchViewModel::letterSpacingChanged);
    publish(foreground_, value(style + "foreground").toString(), &WorkbenchViewModel::foregroundChanged);
    publish(background_, value("display.background").toString(), &WorkbenchViewModel::backgroundChanged);
    publish(backgroundOpacity_, value("display.backgroundOpacity").toDouble(), &WorkbenchViewModel::backgroundOpacityChanged);
    publish(outlineWidth_, value(style + "outlineWidth").toDouble(), &WorkbenchViewModel::outlineWidthChanged);
    publish(outlineColor_, value(style + "outlineColor").toString(), &WorkbenchViewModel::outlineColorChanged);
    publish(shadow_, value(style + "shadow").toBool(), &WorkbenchViewModel::shadowChanged);
    publish(lowContrast_, page_ == Voice && insufficientContrast(QColor(foreground_), QColor(background_), backgroundOpacity_), &WorkbenchViewModel::lowContrastChanged);
    const QString fontLanguage = page_ == Ocr ? QStringLiteral("ja") : language_;
    if (fontLanguage != fontLanguage_ || oldFont != fontFamily_) {
        fontLanguage_ = fontLanguage;
        emit fontsChanged();
    }
    if (active_ && (oldRoute != route_ || oldModel != modelId_)) refreshModels();
    refreshDirty();
}

void WorkbenchViewModel::refreshScheme() {
    const bool dark = theme_ == "dark" ||
        (theme_ == "system" && QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark);
    publish(dark_, dark, &WorkbenchViewModel::darkChanged);
}

QStringList WorkbenchViewModel::fonts() const {
    if (!fontCache_.contains(fontLanguage_))
        fontCache_.insert(fontLanguage_, store_.availableFonts(fontLanguage_));
    auto result = fontCache_.value(fontLanguage_);
    if (!fontFamily_.isEmpty() && !result.contains(fontFamily_)) result.prepend(fontFamily_);
    return result;
}

// Keep the string keys confined to the settings boundary. The store validates
// the complete transaction, including changes to hidden pages and routes.
void WorkbenchViewModel::stage(const QString& key, const QVariant& next) {
    // Re-selecting the same CSV intentionally reloads a file changed on disk.
    // A new edit may also revert a pending field back to its original value.
    // OCR settings come from JSON as QVariantList, style defaults as QStringList.
    const auto original = base_.value(key);
    const bool unchanged = key.endsWith(".fontFamilies")
        ? next.toStringList() == original.toStringList() : next == original;
    if (key != "dictionary.csvPath" && !submitted_.contains(key) && unchanged)
        edits_.remove(key);
    else
        edits_.insert(key, next);
}

void WorkbenchViewModel::edit(const QString& key, const QVariant& next) {
    stage(key, next);
    refreshDraft();
}

void WorkbenchViewModel::setTheme(QString v) {
    if (!store_.ready() || store_.needsRepair() || !resources::codec::valid("display.theme", v)) return;
    if (v == theme_ && themeProblem_.isEmpty()) return;
    themeOverride_ = true;
    publish(themeProblem_, QString{}, &WorkbenchViewModel::themeProblemChanged);
    publish(theme_, v, &WorkbenchViewModel::themeChanged);
    desktop_.previewTheme(v);
    refreshScheme();
    store_.saveTheme(std::move(v));
}
void WorkbenchViewModel::setRoute(QString v) { edit("recognition.route", v); }
void WorkbenchViewModel::setLanguage(QString v) { edit("recognition.language", v); }
void WorkbenchViewModel::setModelId(QString v) { edit(modelField(), v); }
void WorkbenchViewModel::setVadEnabled(bool v) { edit(segmentationPrefix() + "vadEnabled", v); }
void WorkbenchViewModel::setEndSilenceMs(int v) { edit(segmentationPrefix() + "endSilenceMs", v); }
void WorkbenchViewModel::setFixedWindowMs(int v) { edit(segmentationPrefix() + "fixedWindowMs", v); }
void WorkbenchViewModel::setHistoryLimit(int v) { edit("display.historyLimit", v); }
void WorkbenchViewModel::setFontFamily(QString v) {
    // Selecting the original family should also restore its existing fallbacks.
    const auto key = stylePrefix() + "fontFamilies";
    const auto families = base_.value(key).toStringList();
    edit(key, families.value(0) == v ? families : QStringList{v});
}
void WorkbenchViewModel::setFontWeight(int v) { edit(stylePrefix() + "fontWeight", v); }
void WorkbenchViewModel::setFontSizePt(double v) { edit(stylePrefix() + "fontSizePt", v); }
void WorkbenchViewModel::setSecondaryFontSizePt(double v) { edit("display.secondaryFontSizePt", v); }
void WorkbenchViewModel::setLetterSpacing(double v) { edit(stylePrefix() + "letterSpacing", v); }
void WorkbenchViewModel::setForeground(QString v) { edit(stylePrefix() + "foreground", v); }
void WorkbenchViewModel::setBackground(QString v) { edit("display.background", v); }
void WorkbenchViewModel::setBackgroundOpacity(double v) { edit("display.backgroundOpacity", v); }
void WorkbenchViewModel::setOutlineWidth(double v) { edit(stylePrefix() + "outlineWidth", v); }
void WorkbenchViewModel::setOutlineColor(QString v) { edit(stylePrefix() + "outlineColor", v); }
void WorkbenchViewModel::setShadow(bool v) { edit(stylePrefix() + "shadow", v); }
void WorkbenchViewModel::setLookupUnderline(bool v) { edit("display.lookupUnderline", v); }
void WorkbenchViewModel::setLookupFontSizePt(double v) { edit("display.lookupFontSizePt", v); }
void WorkbenchViewModel::setCsvPath(QString v) {
    edit("dictionary.csvPath", v.isEmpty() ? QVariant{} : QVariant(v));
}

void WorkbenchViewModel::chooseCsv(const QUrl& url) {
    if (url.isLocalFile()) setCsvPath(store_.localPath(url));
}

void WorkbenchViewModel::setRepairConfirmed(bool confirmed) {
    publish(repairConfirmed_, confirmed, &WorkbenchViewModel::repairConfirmedChanged);
}

void WorkbenchViewModel::restoreStyle() {
    const auto defaults = resources::codec::fields({});
    const auto prefix = stylePrefix();
    for (const auto* name : {"fontFamilies", "fontSizePt", "fontWeight", "letterSpacing",
                            "foreground", "outlineWidth", "outlineColor", "shadow"}) {
        const auto key = prefix + name;
        stage(key, defaults.value(key));
    }
    if (page_ == Voice) {
        for (const auto* key : {"display.secondaryFontSizePt", "display.background", "display.backgroundOpacity"})
            stage(key, defaults.value(key));
    }
    refreshDraft();
}

void WorkbenchViewModel::restoreContrast() {
    stage("display.foreground", "#FFFFFF");
    stage("display.background", "#201C20");
    stage("display.backgroundOpacity", 0.96);
    refreshDraft();
}

void WorkbenchViewModel::changeKey(const QString& intent, const QString& text, bool clearEditor) {
    ++keyVersion_;
    pendingKey_ = text;
    publish(keyIntent_, intent, &WorkbenchViewModel::keyIntentChanged);
    if (clearEditor) {
        ++formGeneration_;
        emit formGenerationChanged();
    }
    refreshDirty();
}

void WorkbenchViewModel::setKey(const QString& text) {
    changeKey(text.isEmpty() ? "keep" : "set", text, false);
}

void WorkbenchViewModel::keepKey() { changeKey("keep", {}, true); }
void WorkbenchViewModel::clearKey() { changeKey("clear", {}, true); }

void WorkbenchViewModel::reset() {
    base_ = store_.values();
    discardDraft();
}

void WorkbenchViewModel::discardDraft() {
    edits_.clear();
    submitted_.clear();
    setRepairConfirmed(false);
    keepKey();
    refreshDraft();
}

void WorkbenchViewModel::saveAll() {
    if (!store_.ready() || store_.saving()) return;
    if (store_.needsRepair() ? !repairConfirmed_ : !hasChanges_) return;
    submitted_ = edits_;
    submittedKeyVersion_ = keyVersion_;
    submitting_ = true;
    store_.save(submitted_, keyIntent_, pendingKey_, repairConfirmed_);
}

void WorkbenchViewModel::commit() {
    // Automatic writes have separate receipts and cannot clear the draft.
    // Do not consume edits that were changed while this save was in flight.
    if (submitting_) {
        for (auto it = submitted_.cbegin(); it != submitted_.cend(); ++it)
            if (edits_.value(it.key()) == it.value()) edits_.remove(it.key());
        if (keyVersion_ == submittedKeyVersion_) keepKey();
        submitted_.clear();
        submitting_ = false;
    }
    setRepairConfirmed(false);
    if (!active_) return;
    base_ = store_.values();
    refreshDraft();
    if (!minimized_) refreshStore(true);
}

QString WorkbenchViewModel::screenColorAtCursor() const {
    return desktop_.screenColorAtCursor();
}

void WorkbenchViewModel::toggleVoice() {
    if (!canStart_ || (!voiceVisible_ && routeEdited_)) return;
    if (ocr_ && ocr_->ocrMode()) ocr_->setOcrMode(false);
    else desktop_.command(DesktopViewModel::ToggleVisible);
}

void WorkbenchViewModel::retry() {
    if (canRetryRecognition_ && ready_ && !saving_) desktop_.command(DesktopViewModel::Retry);
}

void WorkbenchViewModel::installModel() {
    if (models_ && canInstall_ && !installed_) models_->install(modelId_);
}

void WorkbenchViewModel::cancelDownload() {
    if (models_ && !download_.isEmpty()) models_->cancel();
}

void WorkbenchViewModel::removeModel() {
    if (models_ && removable_) models_->remove(modelId_);
}

void WorkbenchViewModel::startPicking() {
    if (canStart_ && ocr_ && !ocr_->picking()) ocr_->startPicking();
}

void WorkbenchViewModel::calibrate() {
    if (!ocr_) return;
    ocr_->calibrate();
    ocr_->returnToTarget();
}

void WorkbenchViewModel::togglePause() { if (ocr_) ocr_->togglePause(); }
void WorkbenchViewModel::returnToTarget() { if (ocr_) ocr_->returnToTarget(); }
void WorkbenchViewModel::stopCapture() { if (ocr_) ocr_->stopCapture(); }

}
