#pragma once
#include "desktop/OcrLayout.h"
#include <QQuickView>
#include <QTimer>

namespace myasr::desktop {
class DesktopViewModel;
class OcrCanvas;
class OcrOverlayWindow final : public QQuickView {
    Q_OBJECT
    Q_PROPERTY(QVariantMap wordTip READ wordTip NOTIFY wordTipChanged)
    Q_PROPERTY(bool showButton READ showButton NOTIFY buttonChanged)
    Q_PROPERTY(QRect buttonRect READ buttonRect NOTIFY buttonChanged)
    Q_PROPERTY(QRect refreshRect READ refreshRect NOTIFY buttonChanged)
    Q_PROPERTY(QRect hoveredButton READ hoveredButton NOTIFY buttonChanged)
public:
    explicit OcrOverlayWindow(DesktopViewModel&);
    ~OcrOverlayWindow() override;
    bool present(QRect screenPx);
    void suspend();
    void setPage(ocr::Page page, std::vector<core::Annotation> annotations, OcrUpdate update);
    void replacePatch(const QImage& patch);
    void resetCalibration() { layout_.resetCalibration(); }
    void setStyle(OcrStyle);
    void setContentVisible(bool);
    bool contentVisible() const { return content_; }
    bool showButton() const { return hovering_ && content_; }
    QRect buttonRect() const { return button_; }
    QRect refreshRect() const { return refresh_; }
    QRect hoveredButton() const { return hoveredButton_; }
    QVariantMap wordTip() const { return tip_; }
    bool hasLayout() const { return !layout_.image().isNull(); }
    double fontSizePx() const { return layout_.sizePx(); }
    Q_INVOKABLE void menuAction(int action);
signals:
    void wordTipChanged();
    void buttonChanged();
    void toggleRequested();
    void pauseRequested();
    void refreshRequested();
    void calibrateRequested();
protected:
    bool nativeEvent(const QByteArray&,void*,qintptr*) override;
    bool event(QEvent*) override;
    bool eventFilter(QObject*,QEvent*) override;
private:
    struct Input;
    void draw();
    void reflow(OcrUpdate update = OcrUpdate::Repaint);
    void point(QPointF local);
    void leave();
    void click(QPointF local,bool right);
    void wheel(int angle);
    void dismissTip();
    void openMenu(QPointF local);
    void focusless(QWindow*);
    DesktopViewModel& desktop_;
    OcrCanvas* canvas_{};
    QQuickWindow* menu_{};
    QQuickWindow* card_{};
    QQuickItem* viewport_{};
    std::unique_ptr<Input> input_;
    QTimer leaveTimer_;
    QVariantMap tip_;
    ocr::Page page_;
    std::vector<core::Annotation> words_;
    OcrLayout layout_;
    OcrStyle style_;
    QRect screenPx_,button_,refresh_,hoveredButton_;
    bool content_{true}, hovering_{};
};
}
