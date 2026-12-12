#pragma once

#include <QImage>

namespace myasr::ocr {

// Experimental image-only change evidence. The previous accepted image stays
// in memory so small differences can accumulate rather than being forgotten.
// The owner serializes calls and resets the detector for a new region.
class StrokeChange {
public:
    bool update(const QImage& image);
    void reset();

private:
    QImage reference_;
};

}
