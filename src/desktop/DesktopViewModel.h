#pragma once
#include "core/SessionController.h"
#include "desktop/WordHitTest.h"
#include <QObject>
#include <QQuickTextDocument>
#include <QVariantList>
#include <QVariantMap>
#include <memory>

namespace myasr::lexicon { class VocabularyIndex; }

namespace myasr::desktop {
QString sessionStatus(const core::SessionSnapshot&);
class DesktopViewModel : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap view READ view NOTIFY changed)
public:
    using QObject::QObject;
    QVariantMap view() const { return view_; }
    void refresh(const core::SessionSnapshot&,bool settingsRepairRequired=false);
    void refreshHistory(const core::HistoryStore&);
    void setDictionary(core::DictVersion, std::shared_ptr<const lexicon::VocabularyIndex>);
    QVariantMap lookup(const QString& original, const core::Annotation&, int position) const;
    Q_INVOKABLE QVariantMap wordAt(bool preview, const QString& original, int position) const;
    Q_INVOKABLE QVariantMap wordAtPoint(bool preview, const QString& original, QObject* textItem, QPointF point);
    Q_INVOKABLE QVariantMap wordAtCursor(bool preview, const QString& original, QQuickTextDocument* document, int position);
    Q_INVOKABLE void markLookupWords(QQuickTextDocument* document, bool preview);
    Q_INVOKABLE QVariantMap dictionarySample() const;
    Q_INVOKABLE QRectF screenWorkArea(QPointF globalPoint) const;
    Q_INVOKABLE QString screenColorAtCursor() const;
    enum Command { Previous = 1, Next, Live, ToggleVisible, Settings, Quit, Retry };
    Q_ENUM(Command)
    Q_INVOKABLE void command(int action) { emit requested(static_cast<Command>(action)); }
    Q_INVOKABLE void selectHistory(const QString& id);
    Q_INVOKABLE void previewTheme(const QString& theme) { emit themePreviewRequested(theme); }
signals:
    void requested(Command);
    void historyRequested(quint64 id);
    void themePreviewRequested(const QString& theme);
    void changed();
    void wordContextChanged();
private:
    QVariantMap view_;
    QVariantList history_;
    core::DictVersion dictionaryVersion_;
    std::shared_ptr<const lexicon::VocabularyIndex> dictionary_;
    std::optional<core::CaptionLine> main_, preview_;
    WordHitTest workbenchHit_[2];
};
}
