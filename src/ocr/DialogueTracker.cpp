#include "ocr/DialogueTracker.h"

#include <QPainter>
#include <algorithm>
#include <utility>

namespace myasr::ocr {
namespace {
constexpr int horizontal = 2;
constexpr int vertical = 5;

int contrast(const QRgb* pixel, qsizetype stride) {
    return qGray(pixel[stride]) - qGray(pixel[-stride]);
}

QString textOf(const std::vector<Row>& rows) {
    QString text;
    for (const auto& row : rows) {
        if (!text.isEmpty()) text += u'\n';
        text += row.text;
    }
    return text;
}

// Only distances up to three matter. Bound the work on long lines by
// skipping the common prefix and branching only at the first mismatch.
bool closeText(QStringView a, QStringView b, int edits) {
    if (std::abs(a.size() - b.size()) > edits) return false;
    while (!a.isEmpty() && !b.isEmpty() && a.front() == b.front()) {
        a = a.sliced(1);
        b = b.sliced(1);
    }
    if (a.isEmpty() || b.isEmpty()) return true;
    return edits > 0 && (closeText(a.sliced(1), b.sliced(1), edits-1) ||
                         closeText(a.sliced(1), b, edits-1) ||
                         closeText(a, b.sliced(1), edits-1));
}
}

InkPattern::InkPattern(const QImage& frame, const Page& page) : patch_(page.patch) {
    if (page.rows.empty() || frame.size() != patch_.size() || frame.format() != QImage::Format_RGB32 ||
        patch_.format() != QImage::Format_ARGB32_Premultiplied) return;
    // WGC supplies RGB32. Sample signed edges under the original erase mask.
    const auto stride = frame.bytesPerLine() / qsizetype(sizeof(QRgb));
    const auto safe = frame.rect().adjusted(horizontal+1, vertical+1, -horizontal-1, -vertical-1);
    const size_t budget = std::max<size_t>(24, 512 / page.rows.size());
    for (const auto& row : page.rows) {
        const auto area = safe.intersected(row.ink);
        std::vector<Edge> edges;
        for (int y = area.top(); y <= area.bottom(); y += 3) {
            const auto* line = reinterpret_cast<const QRgb*>(frame.constScanLine(y));
            const auto* mask = reinterpret_cast<const QRgb*>(patch_.constScanLine(y));
            for (int x = area.left(); x <= area.right(); x += 3) {
                if (!mask[x]) continue;
                const int dx = contrast(line+x, 1), dy = contrast(line+x, stride);
                const bool useY = std::abs(dy) > std::abs(dx);
                const int diff = useY ? dy : dx;
                if (std::abs(diff) >= 64) edges.push_back({x, y, diff > 0 ? 1 : -1, useY});
            }
        }
        if (edges.size() < 24) continue;
        auto& samples = lines_.emplace_back();
        const auto count = std::min(budget, edges.size());
        samples.reserve(count);
        for (size_t i = 0; i < count; ++i) samples.push_back(edges[i * edges.size() / count]);
    }
    reliable_ = lines_.size() == page.rows.size();
}

std::optional<QPoint> InkPattern::locate(const QImage& frame) const {
    if (frame.size() != patch_.size()) return {};
    if (lines_.empty() || frame.format() != QImage::Format_RGB32) return QPoint{};
    // Some games shake the entire dialogue box a few pixels on each beat.
    // Limit the search to a sparse, evenly distributed sample.
    const auto* pixels = reinterpret_cast<const QRgb*>(frame.constBits());
    const auto stride = frame.bytesPerLine() / qsizetype(sizeof(QRgb));
    int best = 0;
    QPoint offset;
    for (int dy = -vertical; dy <= vertical; ++dy) {
        for (int dx = -horizontal; dx <= horizontal; ++dx) {
            int score = 0;
            for (const auto& line : lines_) {
                int matches = 0;
                for (const auto& edge : line) {
                    const auto* pixel = pixels + (edge.y + dy) * stride + edge.x + dx;
                    if (edge.sign * contrast(pixel, edge.vertical ? stride : 1) >= 32) ++matches;
                }
                // A long first line cannot vouch for a missing second one.
                if (matches * 2 < int(line.size())) {
                    score = 0;
                    break;
                }
                score += matches;
            }
            if (score > best || (score == best && QPoint(dx, dy).manhattanLength() < offset.manhattanLength())) {
                best = score;
                offset = {dx, dy};
            }
        }
    }
    if (!best) return {};
    return offset;
}

QImage InkPattern::maskAt(QPoint offset) const {
    if (offset.isNull()) return patch_;
    QImage moved(patch_.size(), patch_.format());
    moved.fill(Qt::transparent);
    QPainter painter(&moved);
    painter.drawImage(offset, patch_);
    painter.end();
    return moved;
}

DialogueTracker::Action DialogueTracker::compare(const std::vector<Row>& current,
                                                 const std::vector<Row>& incoming,
                                                 bool inkReliable) {
    if (incoming.empty()) {
        pending_.clear();
        if (current.empty() || inkReliable) return Action::Keep;
        if (missed_) return Action::Clear;
        missed_ = true;
        return Action::Confirm;
    }
    missed_ = false;
    const auto before = textOf(current);
    const auto after = textOf(incoming);
    const auto previous = std::exchange(pending_, {});
    if (before == after) return Action::Repaint;
    const int edits = std::clamp(int(before.size() / 8), 1, 3);
    if (!before.isEmpty() && after != previous && closeText(before, after, edits)) {
        pending_ = after;
        return Action::Confirm;
    }
    return Action::Replace;
}

}
