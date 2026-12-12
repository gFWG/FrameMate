#pragma once

#include <QImage>
#include <QRect>
#include <functional>
#include <memory>
#include <cstdint>
#include <windows.h>

namespace myasr::ocr {
class WgcCapture {
public:
    using Frame = std::function<void(QImage, std::uint64_t)>;
    using Error = std::function<void(QString, bool targetClosed)>;
    WgcCapture(HWND target, QRect screenCrop, QRect windowBounds, std::uint64_t geometry,
               Frame frame, Error error);
    ~WgcCapture();
    WgcCapture(const WgcCapture&) = delete;
    WgcCapture& operator=(const WgcCapture&) = delete;
    void setCrop(QRect screenCrop, QRect windowBounds, std::uint64_t geometry);
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
}
