#pragma once

#include <QImage>
#include <QObject>
#include <QRect>
#include <QStringList>
#include <memory>

namespace myasr::ocr {

// All methods and signals belong to the GUI thread. The capture worker never
// shares a borrowed WGC frame or a D3D context with its callers.
class GameCapture : public QObject {
    Q_OBJECT
public:
    explicit GameCapture(QObject* parent = nullptr);
    ~GameCapture() override;
    QStringList refreshWindows();
    void select(int index);
    void startPicking();
    void cancelPicking();
    bool picking() const;
    QString targetTitle() const;
    void returnToTarget();
    void calibrate();
    void setEnabled(bool enabled);
    void recoverCapture();
    void clear();
    int selected() const;
    bool calibrated() const;
    QString status() const;
    bool running() const;
    QRect screenRect() const;
    // Changes when the selected source or its calibration geometry changes.
    quint64 calibrationRevision() const;

signals:
    void changed();
    void frame(QImage image);
    void pickingFinished(bool selected);
    void initialSelectionCancelled();

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
}
