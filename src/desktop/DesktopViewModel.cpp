#include "desktop/DesktopViewModel.h"
#include "lexicon/VocabularyIndex.h"
#include <algorithm>
#include <QColor>
#include <QFont>
#include <QGuiApplication>
#include <QStyleHints>
#include <windows.h>
using namespace myasr::desktop;
using namespace myasr::core;

namespace {
bool showFileSizeIssue(const SessionSnapshot& s) {
    return s.fileSizeIssue && (s.phase == Phase::Running ||
        (s.phase == Phase::Waiting && s.wait == WaitReason::Configuration));
}

QString phaseStatus(const SessionSnapshot& s) {
    if (showFileSizeIssue(s)) {
        const auto& size = *s.fileSizeIssue;
        return (size.serverRejected ? QStringLiteral("云端拒绝上传（HTTP 413），WAV 文件为 %1 字节。请缩短分段并检查上传编码")
                                    : QStringLiteral("语段过长，WAV 文件为 %1 字节。请缩短分段"))
            .arg(size.wavBytes);
    }
    switch (s.phase) {
    case Phase::Paused: return QStringLiteral("已暂停");
    case Phase::Preparing: return QStringLiteral("正在准备");
    case Phase::Starting: return QStringLiteral("正在启动");
    case Phase::Running: return QStringLiteral("正在转录");
    case Phase::Draining: return QStringLiteral("正在应用设置");
    case Phase::Exiting: return QStringLiteral("正在退出");
    case Phase::Waiting:
        switch (s.wait) {
        case WaitReason::Settings: return QStringLiteral("等待设置");
        case WaitReason::Releases: return QStringLiteral("等待释放资源");
        case WaitReason::Endpoint: return QStringLiteral("等待播放设备");
        case WaitReason::Network: return QStringLiteral("等待网络重连");
        case WaitReason::CloudRetryExhausted:
            return QStringLiteral("云端重连已停止。请检查网络或云端服务，然后在设置中点击“保存”重试");
        case WaitReason::Model: return QStringLiteral("请在设置中检查模型");
        case WaitReason::AccountQuota: return QStringLiteral("请检查云账户额度或账单");
        case WaitReason::Proxy: return QStringLiteral("请检查系统代理认证");
        case WaitReason::Certificate: return QStringLiteral("请检查系统时钟和服务器证书链");
        case WaitReason::Credentials: return QStringLiteral("请在设置中检查密钥");
        case WaitReason::Configuration: return QStringLiteral("请检查配置");
        case WaitReason::MediaFoundation:
            return QStringLiteral("请修复 Windows 媒体组件（N 版安装 Media Feature Pack），然后重启 MyASR");
        case WaitReason::Stream:
            if (s.route == Route::Local && s.outstandingOwners) return QStringLiteral("等待本地识别释放资源");
            return QStringLiteral("等待音频恢复");
        default: return QStringLiteral("等待就绪");
        }
    }
    return {};
}
QString route(Route value) {
    switch (value) {
    case Route::Local: return QStringLiteral("本地");
    case Route::CloudFile: return QStringLiteral("云端分段");
    case Route::CloudRealtime: return QStringLiteral("云端实时");
    }
    return {};
}
}
QString myasr::desktop::sessionStatus(const SessionSnapshot& s) {
    return phaseStatus(s);
}
void DesktopViewModel::refresh(const SessionSnapshot& s,bool settingsRepairRequired) {
    const auto& c = s.captions;
    QColor background(QString::fromStdString(s.display.background));
    background.setAlphaF(s.display.backgroundOpacity);
    QStringList families;
    for (const auto& family : s.display.fontFamilies)
        families.append(QString::fromStdString(family));
    QFont font(families);
    font.setPointSizeF(s.display.fontSizePt);
    const bool repair = settingsRepairRequired && !s.loaded;
    const bool sizeIssue = showFileSizeIssue(s);
    const bool error = repair || sizeIssue || (s.phase == Phase::Waiting &&
        (s.wait == WaitReason::Model || s.wait == WaitReason::AccountQuota ||
         s.wait == WaitReason::Proxy || s.wait == WaitReason::Certificate ||
         s.wait == WaitReason::Credentials || s.wait == WaitReason::Configuration ||
         s.wait == WaitReason::MediaFoundation || s.wait == WaitReason::CloudRetryExhausted));
    const bool reconnect = s.phase == Phase::Waiting &&
        (s.wait == WaitReason::Network || s.wait == WaitReason::Stream);
    QString status = phaseStatus(s);
    if (repair) status = QStringLiteral("修复设置");
    else if (sizeIssue) status = QStringLiteral("缩短分段");
    else if (s.phase == Phase::Waiting) {
        switch (s.wait) {
        case WaitReason::Endpoint: status = QStringLiteral("等待设备"); break;
        case WaitReason::Network: case WaitReason::Stream: status = QStringLiteral("重连中"); break;
        case WaitReason::CloudRetryExhausted: status = QStringLiteral("重连已停止"); break;
        case WaitReason::Model: status = QStringLiteral("缺少模型"); break;
        case WaitReason::Credentials: status = QStringLiteral("检查密钥"); break;
        case WaitReason::MediaFoundation: status = QStringLiteral("修复媒体组件"); break;
        case WaitReason::AccountQuota: status = QStringLiteral("检查账户额度"); break;
        case WaitReason::Proxy: status = QStringLiteral("检查代理"); break;
        case WaitReason::Certificate: status = QStringLiteral("检查证书"); break;
        case WaitReason::Configuration: status = QStringLiteral("检查配置"); break;
        default: break;
        }
    }
    const QString indicator = s.phase == Phase::Running && !error && !s.endpointName.empty()
        ? QString::fromStdString(s.endpointName) : status;
    const auto languageCode = !s.language.empty() ? s.language : s.saved ? s.saved->language : "ja";
    const auto language = languageCode == "ja" ? QStringLiteral("日语") :
        languageCode == "en" ? QStringLiteral("英语") : languageCode == "zh" ? QStringLiteral("中文") :
        QString::fromStdString(languageCode);
    BOOL animation = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animation, 0);
    QVariantMap next{
        {"main", c.main ? QString::fromStdString(c.main->text) : QStringLiteral("等待声音")},
        {"preview", c.preview ? QString::fromStdString(c.preview->text) : QString()},
        {"previous", c.canPrevious}, {"next", c.canNext}, {"live", c.canReturnToLive},
        {"visible", s.visible}, {"status", settingsRepairRequired && !s.loaded ?
            QStringLiteral("设置需要修复，请打开设置") : sessionStatus(s)}, {"route", route(s.route)},
        {"model", QString::fromStdString(s.model)}, {"device", QString::fromStdString(s.endpointName)},
        {"fontSize", s.display.fontSizePt},
        {"foreground", QString::fromStdString(s.display.foreground)}, {"background", background},
        {"font", font}, {"target", s.pendingTarget ?
            route(s.pendingTarget->route) + " " + QString::fromStdString(s.pendingTarget->model) : QString()}
        , {"indicator", indicator}, {"language", language},
        {"tone", error ? "red" : reconnect ? "amber" : s.phase == Phase::Running ? "green" : "gray"},
        {"processing", s.phase == Phase::Running && s.captions.processing},
        {"reducedMotion", !animation}, {"theme", QString::fromStdString(s.display.theme)},
        {"darkTheme", QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark},
        {"history", history_}
    };
    if (next != view_) {
        view_ = std::move(next);
        emit changed();
    }
    if (main_ != c.main || preview_ != c.preview) {
        main_ = c.main;
        preview_ = c.preview;
        emit wordContextChanged();
    }
}

void DesktopViewModel::setDictionary(DictVersion version, std::shared_ptr<const lexicon::VocabularyIndex> index) {
    dictionaryVersion_ = version;
    dictionary_ = std::move(index);
    emit wordContextChanged();
}

QVariantMap DesktopViewModel::wordAt(bool preview, const QString& original, int position) const {
    const auto& line = preview ? preview_ : main_;
    if (!dictionary_ || position < 0 || !line || line->draft || !line->historyId ||
        !line->annotation || line->annotation->version != dictionaryVersion_ ||
        original != QString::fromStdString(line->text)) return {};
    const auto offset = std::uint32_t(position);
    const auto& spans = line->annotation->spans;
    const auto match = std::lower_bound(spans.begin(), spans.end(), offset,
        [](const WordSpan& span, std::uint32_t value){ return span.end16 <= value; });
    if (match == spans.end() || match->begin16 > offset || match->end16 > original.size()) return {};
    const auto* entry = dictionary_->byId(match->entryId);
    if (!entry) return {};
    const auto reading = entry->reading.trimmed();
    const auto definition = entry->definition.trimmed();
    if (reading.isEmpty() && definition.isEmpty()) return {};
    return {{"reading", reading}, {"definition", definition}, {"preview", preview},
        {"begin16", match->begin16}, {"end16", match->end16},
        {"historyId", QVariant::fromValue(line->historyId->value)},
        {"version", QVariant::fromValue(dictionaryVersion_.value)}};
}
