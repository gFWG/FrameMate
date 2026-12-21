#include "ocr/DialogueTracker.h"

#include <QPainter>
#include <QRegion>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace myasr::ocr {
QString textOf(const std::vector<Row>& rows) {
    QString text;
    for (const auto& row : rows) {
        if (!text.isEmpty()) text += u'\n';
        text += row.text;
    }
    return text;
}

namespace {
constexpr int horizontal = 2;
constexpr int vertical = 5;

int contrast(const QRgb* pixel, qsizetype stride) {
    return qGray(pixel[stride]) - qGray(pixel[-stride]);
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
    return edits > 0 && (closeText(a.sliced(1), b.sliced(1), edits - 1) ||
                         closeText(a.sliced(1), b, edits - 1) ||
                         closeText(a, b.sliced(1), edits - 1));
}

struct InkCluster {
    int samples{};
    int minX{std::numeric_limits<int>::max()};
    int maxX{-1};
    int minY{std::numeric_limits<int>::max()};
    int maxY{-1};
};

}

bool InkPattern::hasNewInk(const QImage& frame, QPoint offset) const {
    if (rows_.empty() || !inkColor_.isValid() || frame.size() != source_.size() ||
        frame.format() != QImage::Format_RGB32) return false;

    const int w = source_.width();
    const int h = source_.height();
    const QRect safe = source_.rect().intersected(frame.rect().adjusted(2, 2, -2, -2).translated(-offset));
    QRegion zones;
    int minLeft = rows_.front().left();
    for (const auto& row : rows_) {
        minLeft = std::min(minLeft, row.left());
        const QRect continuation(QPoint(row.right() - lineHeight_ / 2, row.top() - 4),
                                 QPoint(row.right() + 4 * lineHeight_, row.bottom() + 4));
        zones += continuation.intersected(safe);
    }
    const int lastBottom = rows_.back().bottom();
    const QRect nextLine(QPoint(minLeft - lineHeight_, lastBottom),
                         QPoint(w - 1, lastBottom + 2 * lineHeight_));
    zones += nextLine.intersected(safe);
    if (zones.isEmpty()) return false;

    constexpr int tileSize = 16;
    const int tilesX = (w + tileSize - 1) / tileSize;
    const int tilesY = (h + tileSize - 1) / tileSize;
    std::vector<InkCluster> tiles(size_t(tilesX) * size_t(tilesY));

    const float inkR = float(inkColor_.red());
    const float inkG = float(inkColor_.green());
    const float inkB = float(inkColor_.blue());
    const auto* srcPixels = reinterpret_cast<const QRgb*>(source_.constBits());
    const auto srcStride = source_.bytesPerLine() / qsizetype(sizeof(QRgb));
    const auto* framePixels = reinterpret_cast<const QRgb*>(frame.constBits());
    const auto frameStride = frame.bytesPerLine() / qsizetype(sizeof(QRgb));

    for (const auto& zone : zones) {
        for (int y = zone.top() + (zone.top() % 2); y <= zone.bottom(); y += 2) {
            const auto* srcRow = srcPixels + qsizetype(y) * srcStride;
            const auto* frameRow = framePixels + qsizetype(y + offset.y()) * frameStride;
            const auto* mask = reinterpret_cast<const QRgb*>(patch_.constScanLine(y));
            const int ty = y / tileSize;
            for (int x = zone.left() + (zone.left() % 2); x <= zone.right(); x += 2) {
                if (qAlpha(mask[x]) > 0) continue;

                const QRgb s = srcRow[x];
                const float sr = float(qRed(s));
                const float sg = float(qGreen(s));
                const float sb = float(qBlue(s));
                const float ur = inkR - sr;
                const float ug = inkG - sg;
                const float ub = inkB - sb;
                const float u2 = ur * ur + ug * ug + ub * ub;
                if (u2 < 45.f * 45.f) continue;

                const auto* fp = frameRow + (x + offset.x());
                const QRgb p = *fp;
                const float dr = float(qRed(p)) - sr;
                const float dg = float(qGreen(p)) - sg;
                const float db = float(qBlue(p)) - sb;
                const float t = (dr * ur + dg * ug + db * ub) / u2;
                if (t < 0.40f || t > 1.30f) continue;

                const float er = std::abs(dr - t * ur);
                const float eg = std::abs(dg - t * ug);
                const float eb = std::abs(db - t * ub);
                if (std::max({er, eg, eb}) > 26.f) continue;

                const int c0 = qGray(p);
                const int grad = std::max({
                    std::abs(qGray(fp[1]) - qGray(fp[-1])),
                    std::abs(qGray(fp[frameStride]) - qGray(fp[-frameStride])),
                    std::abs(c0 - qGray(fp[-2])),
                    std::abs(c0 - qGray(fp[2])),
                    std::abs(c0 - qGray(fp[-2 * frameStride])),
                    std::abs(c0 - qGray(fp[2 * frameStride]))
                });
                if (grad < 36) continue;

                auto& tile = tiles[size_t(ty) * size_t(tilesX) + size_t(x / tileSize)];
                ++tile.samples;
                tile.minX = std::min(tile.minX, x);
                tile.maxX = std::max(tile.maxX, x);
                tile.minY = std::min(tile.minY, y);
                tile.maxY = std::max(tile.maxY, y);
            }
        }
    }

    const int minSize = std::max(12, lineHeight_ / 2);
    std::vector<uchar> visited(tiles.size(), 0);
    std::vector<std::pair<int, int>> stack;

    for (int ty = 0; ty < tilesY; ++ty) {
        for (int tx = 0; tx < tilesX; ++tx) {
            const size_t startIdx = size_t(ty) * size_t(tilesX) + size_t(tx);
            if (visited[startIdx] || tiles[startIdx].samples < 4) continue;
            visited[startIdx] = 1;
            stack.clear();
            stack.emplace_back(tx, ty);
            InkCluster comp;
            while (!stack.empty()) {
                const auto [cx, cy] = stack.back();
                stack.pop_back();
                const auto& tile = tiles[size_t(cy) * size_t(tilesX) + size_t(cx)];
                comp.samples += tile.samples;
                comp.minX = std::min(comp.minX, tile.minX);
                comp.maxX = std::max(comp.maxX, tile.maxX);
                comp.minY = std::min(comp.minY, tile.minY);
                comp.maxY = std::max(comp.maxY, tile.maxY);
                for (int dy = -1; dy <= 1; ++dy) {
                    const int ny = cy + dy;
                    if (ny < 0 || ny >= tilesY) continue;
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (dx == 0 && dy == 0) continue;
                        const int nx = cx + dx;
                        if (nx < 0 || nx >= tilesX) continue;
                        const size_t nIdx = size_t(ny) * size_t(tilesX) + size_t(nx);
                        if (visited[nIdx] || tiles[nIdx].samples < 4) continue;
                        visited[nIdx] = 1;
                        stack.emplace_back(nx, ny);
                    }
                }
            }
            const int bboxW = comp.maxX - comp.minX + 1;
            const int bboxH = comp.maxY - comp.minY + 1;
            if (comp.samples >= 12 && bboxW >= minSize && bboxH >= minSize) return true;
        }
    }
    return false;
}

InkPattern::InkPattern(const QImage& frame, const Page& page)
    : patch_(page.patch), inkColor_(page.inkColor) {
    if (page.rows.empty() || frame.size() != patch_.size() || frame.format() != QImage::Format_RGB32 ||
        patch_.format() != QImage::Format_ARGB32_Premultiplied) return;
    source_ = frame;
    std::vector<int> heights;
    heights.reserve(page.rows.size());
    rows_.reserve(page.rows.size());
    for (const auto& row : page.rows) {
        heights.push_back(row.ink.height());
        rows_.push_back(row.ink);
    }
    std::sort(heights.begin(), heights.end());
    lineHeight_ = heights[heights.size() / 2];

    // WGC supplies RGB32. Sample signed edges under the original erase mask.
    const auto stride = frame.bytesPerLine() / qsizetype(sizeof(QRgb));
    const auto safe = frame.rect().adjusted(horizontal + 1, vertical + 1, -horizontal - 1, -vertical - 1);
    const size_t budget = std::max<size_t>(24, 512 / page.rows.size());
    for (const auto& row : page.rows) {
        const auto area = safe.intersected(row.ink);
        std::vector<Edge> edges;
        const auto sample = [&](int step) {
            for (int y = area.top(); y <= area.bottom(); y += step) {
                const auto* line = reinterpret_cast<const QRgb*>(frame.constScanLine(y));
                const auto* mask = reinterpret_cast<const QRgb*>(patch_.constScanLine(y));
                for (int x = area.left(); x <= area.right(); x += step) {
                    if (qAlpha(mask[x]) == 0) continue;
                    const int dx = contrast(line + x, 1), dy = contrast(line + x, stride);
                    const bool useY = std::abs(dy) > std::abs(dx);
                    const int diff = useY ? dy : dx;
                    if (std::abs(diff) >= 64) edges.push_back({x, y, diff, useY});
                }
            }
        };
        sample(3);
        if (edges.size() < 24) {
            edges.clear();
            sample(1);
        }
        if (edges.size() < 24) continue;
        auto& samples = lines_.emplace_back();
        const auto count = std::min(budget, edges.size());
        samples.reserve(count);
        for (size_t i = 0; i < count; ++i) samples.push_back(edges[i * edges.size() / count]);
    }
    reliable_ = lines_.size() == page.rows.size();
}

std::optional<InkPattern::Match> InkPattern::locate(const QImage& frame) const {
    if (frame.size() != patch_.size()) return {};
    if (lines_.empty() || frame.format() != QImage::Format_RGB32) return Match{};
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
                    const int sign = edge.contrast > 0 ? 1 : -1;
                    if (sign * contrast(pixel, edge.vertical ? stride : 1) >= 32) ++matches;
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

    for (const auto& line : lines_) {
        int matched = 0;
        int strengthened = 0;
        for (const auto& edge : line) {
            const auto* pixel = pixels + (edge.y + offset.y()) * stride + edge.x + offset.x();
            const int sign = edge.contrast > 0 ? 1 : -1;
            const int strength = sign * contrast(pixel, edge.vertical ? stride : 1);
            if (strength >= 32) ++matched;
            if (strength >= std::abs(edge.contrast) + 20) ++strengthened;
        }
        if (strengthened >= 8 && strengthened * 4 >= matched) return Match{offset, true};
    }
    return Match{offset, false};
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

DialogueTracker::Relation DialogueTracker::classify(const std::vector<Row>& current,
                                                     const std::vector<Row>& incoming) {
    const auto before = textOf(current);
    const auto after = textOf(incoming);
    if (before == after) return Relation::Same;
    auto beforeFlat = before;
    auto afterFlat = after;
    beforeFlat.remove(u'\n');
    afterFlat.remove(u'\n');
    if (!beforeFlat.isEmpty() && afterFlat.size() > beforeFlat.size() && afterFlat.startsWith(beforeFlat))
        return Relation::Growth;
    if (!before.isEmpty() && closeText(before, after, std::clamp(int(before.size() / 8), 1, 3)))
        return Relation::MinorEdit;
    return Relation::Different;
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
    const auto relation = classify(current, incoming);
    const auto previous = std::exchange(pending_, {});
    if (relation == Relation::Same) return Action::Repaint;
    if (relation == Relation::MinorEdit) {
        auto after = textOf(incoming);
        if (after != previous) {
            pending_ = std::move(after);
            return Action::Confirm;
        }
    }
    return Action::Replace;
}

}
