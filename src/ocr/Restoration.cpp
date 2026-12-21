#include "ocr/Restoration.h"
#include <opencv2/imgproc.hpp>
#include <opencv2/photo.hpp>
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace myasr::ocr {
cv::Mat pixels(QImage& image) {
    return {image.height(), image.width(), CV_8UC3, image.bits(), size_t(image.bytesPerLine())};
}

// Preserve the raw model output. In the presentation copy, restore an
// ideographic gap only when a full character of clear pixels follows a
// sentence mark. Don't insert spaces into arbitrary words.
QString layoutText(QString text, const cv::Mat& ink) {
    cv::Mat occupied;
    cv::reduce(ink, occupied, 0, cv::REDUCE_MAX);
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] >= u'0' && text[i] <= u'9') text[i] = QChar(0xff10 + text[i].digitValue());
        if (i + 1 >= text.size() || !QStringLiteral("！？").contains(text[i]) || text[i + 1].isSpace())
            continue;
        const double pitch = double(ink.cols) / (text.size() + 1);
        const int mid = int((i + 1) * pitch);
        int left = mid, right = mid;
        while (left > 0 && !occupied.at<uchar>(0, left - 1))
            --left;
        while (right < ink.cols && !occupied.at<uchar>(0, right))
            ++right;
        if (right - left > pitch && right < ink.cols && left > 0) text.insert(i + 1, u'　');
    }
    return text;
}

bool hasLetterOrNumber(const QString& text) {
    for (auto codePoint : text.toUcs4())
        if (QChar::isLetterOrNumber(codePoint)) return true;
    return false;
}

Visual analyze(const QImage& image, const std::vector<Line>& lines) {
    auto visual = analyzeLines(image, lines);
    if (visual.reason == "no_foreground") throw Unusable("no consistent foreground");
    if (visual.reason == "overbroad_mask") throw Unusable("overbroad mask");
    return visual;
}

Visual analyzeLines(const QImage& image, const std::vector<Line>& lines, std::span<const LineSkip> priorSkipped) {
    Visual out;
    if (lines.empty()) {
        out.reason = "no_valid_lines";
        return out;
    }
    // Use text-bearing rows to identify the recurring foreground color.
    const bool hasText = std::any_of(lines.begin(), lines.end(), [](const Line& line) {
        return hasLetterOrNumber(line.value.text);
    });
    auto copy = image.convertToFormat(QImage::Format_BGR888);
    auto bgr = pixels(copy);
    const cv::Rect bounds(0, 0, bgr.cols, bgr.rows);
    cv::Mat excluded = cv::Mat::zeros(bgr.size(), CV_8U);
    const auto protect = [&](const QRect& box) {
        const auto clipped = cv::Rect(box.x(), box.y(), box.width(), box.height()) & bounds;
        if (!clipped.empty()) excluded(clipped).setTo(255);
    };
    for (const auto& line : priorSkipped) protect(line.box);
    cv::Mat blur;
    cv::GaussianBlur(bgr, blur, {9, 9}, 2.5);
    std::unordered_map<int, int> histogram;
    int peak = 0, votes = 0;
    for (const auto& line : lines) {
        if (hasText && !hasLetterOrNumber(line.value.text)) continue;
        const auto& r = line.box;
        for (int y = r.top(); y <= r.bottom(); ++y) {
            const auto* source = bgr.ptr<cv::Vec3b>(y);
            const auto* mean = blur.ptr<cv::Vec3b>(y);
            const auto* excludedRow = excluded.ptr<uchar>(y);
            for (int x = r.left(); x <= r.right(); ++x) {
                if (excludedRow[x]) continue;
                const auto c = source[x];
                if (std::max({std::abs(c[0] - mean[x][0]), std::abs(c[1] - mean[x][1]),
                              std::abs(c[2] - mean[x][2])}) < 38)
                    continue;
                const int rgb = (c[2] << 16) | (c[1] << 8) | c[0];
                if (++histogram[rgb] > votes) {
                    votes = histogram[rgb];
                    peak = rgb;
                }
            }
        }
    }
    if (votes < 10) {
        out.reason = "no_foreground";
        return out;
    }
    out.color = QColor::fromRgb(peak);
    cv::Scalar ink(out.color.blue(), out.color.green(), out.color.red());
    const cv::Vec3f inkVec(float(out.color.blue()), float(out.color.green()), float(out.color.red()));
    cv::Mat near;
    cv::inRange(bgr, ink - cv::Scalar::all(43), ink + cv::Scalar::all(43), near);
    cv::Mat diff, highContrast;
    cv::absdiff(bgr, blur, diff);
    cv::cvtColor(diff, diff, cv::COLOR_BGR2GRAY);
    cv::bitwise_and(near, diff > 38, highContrast);
    cv::Mat bg;
    cv::GaussianBlur(bgr, bg, {17, 17}, 0);
    cv::Mat textMask = cv::Mat::zeros(bgr.size(), CV_8U);
    struct Candidate {
        const Line* line;
        cv::Rect rect;
        cv::Mat mask;
        bool punctuation;
    };
    std::vector<Candidate> candidates;
    const auto skip = [&](const Line& line, const QString& reason) {
        out.skipped.push_back({line.box, reason, line.detection, line.value.score});
    };
    for (const auto& line : lines) {
        const auto& r = line.box;
        cv::Rect rect(r.left(), r.top(), r.width(), r.height());
        cv::Mat mask = near(rect).clone();
        const auto excludedSlice = excluded(rect);
        mask.setTo(0, excludedSlice);
        const auto nearBox = cv::boundingRect(mask);
        const int yBegin = nearBox.empty() ? 0 : std::max(0, nearBox.y - 1);
        const int yEnd = nearBox.empty() ? rect.height : std::min(rect.height, nearBox.y + nearBox.height + 1);
        for (int y = yBegin; y < yEnd; ++y) {
            const auto* bgrRow = bgr.ptr<cv::Vec3b>(rect.y + y);
            const auto* blurRow = blur.ptr<cv::Vec3b>(rect.y + y);
            const auto* bgRow = bg.ptr<cv::Vec3b>(rect.y + y);
            auto* maskRow = mask.ptr<uchar>(y);
            const auto* excludedRow = excludedSlice.ptr<uchar>(y);
            for (int x = 0; x < rect.width; ++x) {
                if (maskRow[x] || excludedRow[x]) continue;
                const int sx = rect.x + x;
                const cv::Vec3f b{static_cast<float>(bgRow[sx][0]), static_cast<float>(bgRow[sx][1]),
                                  static_cast<float>(bgRow[sx][2])};
                const cv::Vec3f p{static_cast<float>(bgrRow[sx][0]), static_cast<float>(bgrRow[sx][1]),
                                  static_cast<float>(bgrRow[sx][2])};
                const cv::Vec3f m{static_cast<float>(blurRow[sx][0]), static_cast<float>(blurRow[sx][1]),
                                  static_cast<float>(blurRow[sx][2])};
                const cv::Vec3f u = inkVec - b;
                const float u2 = u.dot(u);
                if (u2 < 50.f * 50.f) continue;
                const cv::Vec3f d = p - b;
                const float t = d.dot(u) / u2;
                if (t < 0.22f || t > 1.25f) continue;
                const cv::Vec3f e = d - t * u;
                if (std::max({std::abs(e[0]), std::abs(e[1]), std::abs(e[2])}) > 22.f) continue;
                const cv::Vec3f hp = p - m;
                if (hp.dot(u) < 18.f * std::sqrt(u2)) continue;
                maskRow[x] = 255;
            }
        }
        if (nearBox.empty() && cv::countNonZero(mask) < 24) {
            skip(line, "line_without_ink");
            continue;
        }
        const auto maskBox = cv::boundingRect(mask);
        // Use full-strength ink to detect clipping when it is available.
        const auto tightBox = nearBox.empty() ? maskBox : nearBox;
        const QRect tight(tightBox.x + r.left(), tightBox.y + r.top(), tightBox.width, tightBox.height);
        if (tight.left() == 0 || tight.top() == 0 || tight.right() == image.width() - 1 ||
            tight.bottom() == image.height() - 1) {
            skip(line, "ink_touches_edge");
            continue;
        }
        const bool punctuation = !hasLetterOrNumber(line.value.text);
        if (!punctuation) cv::bitwise_or(textMask(rect), mask, textMask(rect));
        candidates.push_back({&line, rect, std::move(mask), punctuation});
    }

    // Evaluate each punctuation island against ink unclaimed by text rows.
    // Another punctuation island may itself be part of the same incomplete fragment.
    auto unclaimed = highContrast.clone();
    unclaimed.setTo(0, textMask);
    for (auto& candidate : candidates) {
        if (!candidate.punctuation) continue;
        const auto& r = candidate.line->box;
        const int reach = 4 * std::max(r.height(), 24);
        const int top = std::max(0, r.top() - 4);
        const int bottom = std::min(bgr.rows, r.bottom() + 5);
        const int left = std::max(0, r.left() - reach);
        const int right = std::min(bgr.cols, r.right() + 1 + reach);
        const cv::Rect leftBand(left, top, r.left() - left, bottom - top);
        const cv::Rect rightBand(r.right() + 1, top, right - r.right() - 1, bottom - top);
        if (cv::countNonZero(unclaimed(leftBand)) + cv::countNonZero(unclaimed(rightBand)) >= 16) {
            skip(*candidate.line, "partial_punctuation");
            candidate.mask.release();
        }
    }

    for (const auto& line : out.skipped) protect(line.box);
    // Each newly rejected box can also remove ink from an earlier candidate.
    bool rejectedMore;
    do {
        rejectedMore = false;
        for (auto& [line, rect, mask, punctuation] : candidates) {
            if (mask.empty()) continue;
            mask.setTo(0, excluded(rect));
            if (cv::countNonZero(mask) >= 12) continue;
            skip(*line, "line_without_ink");
            protect(line->box);
            mask.release();
            rejectedMore = true;
        }
    } while (rejectedMore);

    out.erase = cv::Mat::zeros(bgr.size(), CV_8U);
    for (const auto& [line, rect, mask, punctuation] : candidates) {
        if (mask.empty()) continue;
        const auto maskBounds = cv::boundingRect(mask);
        // Faded strokes belong in the erase mask, but can skew the layout bounds.
        cv::Mat strongInk;
        cv::bitwise_and(near(rect), mask, strongInk);
        const auto inkBounds = cv::boundingRect(strongInk);
        const auto tight = inkBounds.empty() ? maskBounds : inkBounds;
        out.rows.push_back({QRect(rect.x + tight.x, rect.y + tight.y, tight.width, tight.height),
                            layoutText(line->value.text, mask(maskBounds))});
        cv::bitwise_or(out.erase(rect), mask, out.erase(rect));
    }
    if (out.rows.empty()) {
        out.reason = "no_valid_lines";
        return out;
    }
    // Shadow padding must not cover skipped lines or nearby unclaimed strokes.
    highContrast.setTo(0, out.erase);
    cv::bitwise_or(highContrast, excluded, highContrast);
    const bool outline = out.color.lightness() > 160;
    const int radius = outline ? 4 : 2;
    cv::dilate(out.erase, out.erase,
               cv::getStructuringElement(cv::MORPH_ELLIPSE, {radius * 2 + 1, radius * 2 + 1}));
    // Cover the lower edge of a drop shadow without expanding all sides.
    if (outline) cv::dilate(out.erase, out.erase, cv::Mat::ones(2, 1, CV_8U), {0, 1});
    out.erase.setTo(0, highContrast);
    if (cv::countNonZero(out.erase) > bgr.total() * .6) {
        out.reason = "overbroad_mask";
        out.rows.clear();
        out.erase.release();
    }
    return out;
}

QImage clean(const QImage& original, const cv::Mat& mask) {
    auto input = original.convertToFormat(QImage::Format_BGR888);
    QImage output(input.size(), QImage::Format_BGR888);
    auto dest = pixels(output);
    cv::inpaint(pixels(input), mask, dest, 3., cv::INPAINT_TELEA);
    return output.convertToFormat(QImage::Format_RGB32);
}
}
