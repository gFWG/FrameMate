#include "desktop/DesktopViewModel.h"
#include "lexicon/VocabularyIndex.h"
#include <algorithm>
#include <QColor>
#include <QFont>
#include <QGuiApplication>
#include <QQuickTextDocument>
#include <QScreen>
#include <QStyleHints>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <windows.h>
using namespace myasr::desktop;
using namespace myasr::core;

QRectF DesktopViewModel::screenWorkArea(QPointF globalPoint) const {
    auto* screen = QGuiApplication::screenAt(globalPoint.toPoint());
    if (!screen) screen = QGuiApplication::primaryScreen();
    return screen ? QRectF(screen->availableGeometry()) : QRectF(0, 0, 1920, 1080);
}
QString DesktopViewModel::screenColorAtCursor() const {
    // Use the same native coordinate space for both calls across mixed-DPI screens.
    POINT point{};
    if (!GetCursorPos(&point)) return {};
    const auto screen = GetDC(nullptr);
    if (!screen) return {};
    const auto pixel = GetPixel(screen, point.x, point.y);
    ReleaseDC(nullptr, screen);
    if (pixel == CLR_INVALID) return {};
    return QColor(GetRValue(pixel), GetGValue(pixel), GetBValue(pixel)).name();
}
namespace {
QString levelLabel(const myasr::lexicon::VocabularyEntry& entry) {
    return entry.level ? QStringLiteral("N%1").arg(*entry.level) : QString{};
}

class LookupUnderlines final : public QSyntaxHighlighter {
public:
    using QSyntaxHighlighter::QSyntaxHighlighter;

    void update(const CaptionLine* line, bool showUnderline) {
        const auto oldSpans = spans_;
        spans_.clear();
        if (showUnderline && line && line->annotation && !line->annotation->spans.empty()) {
            const auto source = QString::fromStdString(line->text);
            qsizetype cursor = 0, removed = 0;
            // QTextDocument represents each CRLF as one paragraph separator.
            const auto documentOffset = [&](qsizetype offset) {
                while (cursor < offset) {
                    if (source.at(cursor) == '\r' && cursor + 1 < source.size() && source.at(cursor + 1) == '\n')
                        ++removed;
                    ++cursor;
                }
                return int(offset - removed);
            };
            for (const auto& word : line->annotation->spans) {
                if (word.begin16 < cursor || word.end16 <= word.begin16 || word.end16 > source.size())
                    continue;
                const int begin = documentOffset(word.begin16);
                spans_.emplace_back(begin, documentOffset(word.end16));
            }
        }
        if (oldSpans != spans_) rehighlight();
    }

protected:
    void highlightBlock(const QString& text) override {
        const int start = currentBlock().position();
        const int end = start + int(text.size());
        auto word = std::lower_bound(spans_.begin(), spans_.end(), start,
            [](const auto& range, int position) { return range.second <= position; });
        QTextCharFormat underline;
        underline.setUnderlineStyle(QTextCharFormat::DotLine);
        for (; word != spans_.end() && word->first < end; ++word) {
            const int first = std::max(start, word->first);
            setFormat(first - start, std::min(end, word->second) - first, underline);
        }
    }

private:
    std::vector<std::pair<int, int>> spans_;
};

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
            return QStringLiteral("云端重连已停止。请检查网络或云端服务后重试。");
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
QVariantMap workbenchNotice(const SessionSnapshot& s, bool repair) {
    const auto withSettings = [](const QString& text, const QString& action, bool error) -> QVariantMap {
        return {{"text", text}, {"action", action}, {"page", 2}, {"error", error}};
    };
    if (repair)
        return withSettings(QStringLiteral("设置文件无法读取，请检查设置并保存。"), QStringLiteral("修复设置"), true);
    if (s.phase == Phase::Paused) {
        if (!s.visible) return {{"text", QStringLiteral("浮窗已隐藏，音频采集已暂停。")}};
        if (!s.desktopAvailable) return {{"text", QStringLiteral("桌面不可用，音频采集已暂停。")}};
    }
    if (showFileSizeIssue(s))
        return withSettings(phaseStatus(s), QStringLiteral("调整断句"), true);
    if (s.phase != Phase::Waiting) return {};
    switch (s.wait) {
    case WaitReason::Endpoint:
        return {{"text", QStringLiteral("默认播放设备不可用，设备恢复后将继续识别。")}};
    case WaitReason::Model:
        return withSettings(QStringLiteral("所选模型不可用，请检查或下载模型。"), QStringLiteral("管理模型"), false);
    case WaitReason::Credentials:
        return withSettings(QStringLiteral("云端识别需要可用的密钥。"), QStringLiteral("检查密钥"), true);
    case WaitReason::Configuration:
        return withSettings(QStringLiteral("识别配置不可用，请检查设置。"), QStringLiteral("检查设置"), true);
    case WaitReason::Network:
        return {{"text", QStringLiteral("网络连接中断，正在自动重试。")}};
    case WaitReason::CloudRetryExhausted:
        return {{"text", phaseStatus(s)}, {"error", true}};
    case WaitReason::Stream:
        return {{"text", phaseStatus(s)}};
    case WaitReason::AccountQuota:
    case WaitReason::Proxy:
    case WaitReason::Certificate:
    case WaitReason::MediaFoundation:
        return {{"text", phaseStatus(s)}, {"error", true}};
    default:
        return {};
    }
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
    font.setWeight(static_cast<QFont::Weight>(s.display.fontWeight));
    font.setLetterSpacing(QFont::AbsoluteSpacing, s.display.letterSpacing);
    QFont secondaryFont(families);
    secondaryFont.setPointSizeF(s.display.secondaryFontSizePt);
    secondaryFont.setWeight(static_cast<QFont::Weight>(s.display.fontWeight));
    secondaryFont.setLetterSpacing(QFont::AbsoluteSpacing, s.display.letterSpacing);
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
    const QString indicator = s.phase == Phase::Running && !error
        ? (s.endpointName.empty() ? QStringLiteral("默认播放设备") : QString::fromStdString(s.endpointName))
        : status;
    const auto languageCode = !s.language.empty() ? s.language : s.saved ? s.saved->language : "ja";
    const auto language = languageCode == "ja" ? QStringLiteral("日语") :
        languageCode == "en" ? QStringLiteral("英语") : languageCode == "zh" ? QStringLiteral("中文") :
        QString::fromStdString(languageCode);
    BOOL animation = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animation, 0);
    QVariantMap next{
        {"hasCaption", bool(c.main)},
        {"main", c.main ? QString::fromStdString(c.main->text) : QStringLiteral("等待声音")},
        {"preview", c.preview ? QString::fromStdString(c.preview->text) : QString()},
        {"previous", c.canPrevious}, {"next", c.canNext}, {"live", c.canReturnToLive},
        {"visible", s.visible}, {"status", settingsRepairRequired && !s.loaded ?
            QStringLiteral("设置需要修复，请打开设置") : sessionStatus(s)}, {"route", route(s.route)},
        {"model", QString::fromStdString(s.model)}, {"device", QString::fromStdString(s.endpointName)},
        {"fontSize", s.display.fontSizePt}, {"secondaryFont", secondaryFont},
        {"lookupFontSize", s.display.lookupFontSizePt},
        {"lookupUnderline", s.display.lookupUnderline},
        {"outlineWidth", s.display.outlineWidth}, {"shadow", s.display.shadow},
        {"foreground", QString::fromStdString(s.display.foreground)}, {"background", background},
        {"font", font}, {"target", s.pendingTarget ?
            route(s.pendingTarget->route) + " " + QString::fromStdString(s.pendingTarget->model) : QString()}
        , {"indicator", indicator}, {"language", language},
        {"tone", error ? "red" : reconnect ? "amber" : s.phase == Phase::Running ? "green" : "gray"},
        {"processing", s.phase == Phase::Running && s.captions.processing},
        {"reducedMotion", !animation}, {"theme", QString::fromStdString(s.display.theme)},
        {"darkTheme", QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark},
        {"history", history_}, {"notice", workbenchNotice(s, repair)}, {"canRetryRecognition", canRetryRecognition(s)}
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

QVariantMap DesktopViewModel::dictionarySample() const {
    if (!dictionary_) return {};
    const auto* entry = dictionary_->find(QStringLiteral("夕焼け"), QStringLiteral("ユーヤケ"));
    if (!entry) entry = dictionary_->first();
    if (!entry) return {};
    return {{"lemma", entry->lemma}, {"reading", entry->reading},
            {"definition", entry->definition}, {"pos1", entry->pos1}, {"level", levelLabel(*entry)}};
}

QVariantMap DesktopViewModel::wordAt(bool preview, const QString& original, int position) const {
    const auto& line = preview ? preview_ : main_;
    if (!dictionary_ || position < 0 || !line || line->draft || !line->historyId ||
        !line->annotation || line->annotation->version != dictionaryVersion_ ||
        original != QString::fromStdString(line->text)) return {};
    auto result = lookup(original, *line->annotation, position);
    if (!result.isEmpty()) {
        result.insert("historyId", QVariant::fromValue(line->historyId->value));
        result.insert("preview", preview);
    }
    return result;
}

QVariantMap DesktopViewModel::lookup(const QString& original, const Annotation& annotation, int position) const {
    if (!dictionary_ || annotation.version != dictionaryVersion_ || position < 0) return {};
    const auto offset = std::uint32_t(position);
    const auto& spans = annotation.spans;
    const auto match = std::lower_bound(spans.begin(), spans.end(), offset,
        [](const WordSpan& span, std::uint32_t value){ return span.end16 <= value; });
    if (match == spans.end() || match->begin16 > offset || match->end16 > original.size()) return {};
    const auto* entry = dictionary_->byId(match->entryId);
    if (!entry) return {};
    const auto reading = entry->reading.trimmed();
    const auto definition = entry->definition.trimmed();
    if (reading.isEmpty() && definition.isEmpty()) return {};
    return {{"surface", original.mid(match->begin16, match->end16 - match->begin16)},
        {"level", levelLabel(*entry)}, {"pos1", entry->pos1},
        {"reading", reading}, {"definition", definition},
        {"begin16", match->begin16}, {"end16", match->end16},
        {"version", QVariant::fromValue(dictionaryVersion_.value)}};
}

QVariantMap DesktopViewModel::wordAtPoint(bool preview, const QString& original, QObject* textItem, QPointF point) {
    if (!textItem) return {};
    auto* quickDocument = textItem->property("textDocument").value<QQuickTextDocument*>();
    if (!quickDocument || !quickDocument->textDocument()) return {};
    const auto position = workbenchHit_[preview ? 1 : 0].at(*quickDocument->textDocument(), original, point);
    return wordAt(preview, original, position);
}

QVariantMap DesktopViewModel::wordAtCursor(bool preview, const QString& original,
                                          QQuickTextDocument* document, int position) {
    if (!document || !document->textDocument()) return {};
    return wordAt(preview, original,
                  workbenchHit_[preview ? 1 : 0].atCursor(*document->textDocument(), original, position));
}

void DesktopViewModel::markLookupWords(QQuickTextDocument* document, bool preview) {
    if (!document || !document->textDocument()) return;
    auto* marks = new LookupUnderlines(document->textDocument());
    const auto update = [this, marks, preview] {
        const auto& line = preview ? preview_ : main_;
        const bool annotated = dictionary_ && line && !line->draft && line->annotation
                               && line->annotation->version == dictionaryVersion_;
        marks->update(annotated ? &*line : nullptr, view_.value("lookupUnderline", true).toBool());
    };
    connect(this, &DesktopViewModel::wordContextChanged, marks, update);
    connect(this, &DesktopViewModel::changed, marks, update);
    update();
}
