#include "ocr/StrokeChange.h"

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace myasr::ocr {

bool StrokeChange::update(const QImage& image) {
    if (image.isNull()) return false;
    QImage current = image.convertToFormat(QImage::Format_Grayscale8);
    if (reference_.isNull() || reference_.size() != current.size()) {
        reference_ = std::move(current);
        return true;
    }

    // Compare local gradients instead of raw intensities to ignore small
    // brightness shifts. Require several significant changes in one tile.
    constexpr int tile = 16;
    constexpr int gradientThreshold = 28;
    constexpr int pixelsPerTile = 5;
    const int width = current.width();
    const int height = current.height();
    for (int top = 1; top < height - 1; top += tile) {
        for (int left = 1; left < width - 1; left += tile) {
            int changed = 0;
            for (int y = top; y < std::min(top + tile, height - 1); ++y) {
                const auto* currentRow = current.constScanLine(y);
                const auto* referenceRow = reference_.constScanLine(y);
                const auto* currentAbove = current.constScanLine(y - 1);
                const auto* referenceAbove = reference_.constScanLine(y - 1);
                const auto* currentBelow = current.constScanLine(y + 1);
                const auto* referenceBelow = reference_.constScanLine(y + 1);
                for (int x = left; x < std::min(left + tile, width - 1); ++x) {
                    const int dx = (int(currentRow[x + 1]) - int(currentRow[x - 1])) -
                                   (int(referenceRow[x + 1]) - int(referenceRow[x - 1]));
                    const int dy = (int(currentBelow[x]) - int(currentAbove[x])) -
                                   (int(referenceBelow[x]) - int(referenceAbove[x]));
                    if (std::max(std::abs(dx), std::abs(dy)) >= gradientThreshold &&
                        ++changed >= pixelsPerTile) {
                        reference_ = std::move(current);
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

void StrokeChange::reset() { reference_ = {}; }

}
