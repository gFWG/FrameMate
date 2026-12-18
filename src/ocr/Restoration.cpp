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

Visual analyze(const QImage& image, const std::vector<Line>& lines) {
    // Estimate the foreground from recurring flat colors on high-contrast
    // strokes. Sampling all rows avoids choosing the fill behind a short line.
    auto copy = image.convertToFormat(QImage::Format_BGR888);
    auto bgr = pixels(copy);
    cv::Mat blur;
    cv::GaussianBlur(bgr, blur, {9, 9}, 2.5);
    std::unordered_map<int, int> histogram;
    int peak = 0, votes = 0;
    for (const auto& line : lines) {
        const auto& r = line.box;
        for (int y = r.top(); y <= r.bottom(); ++y) {
            const auto* source = bgr.ptr<cv::Vec3b>(y);
            const auto* mean = blur.ptr<cv::Vec3b>(y);
            for (int x = r.left(); x <= r.right(); ++x) {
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
    if (votes < 10) throw Unusable("no consistent foreground");
    Visual out;
    out.color = QColor::fromRgb(peak);
    cv::Scalar ink(out.color.blue(), out.color.green(), out.color.red());
    const cv::Vec3f inkVec(float(out.color.blue()), float(out.color.green()), float(out.color.red()));
    cv::Mat near;
    cv::inRange(bgr, ink - cv::Scalar::all(43), ink + cv::Scalar::all(43), near);
    cv::Mat bg;
    cv::GaussianBlur(bgr, bg, {17, 17}, 0);
    out.erase = cv::Mat::zeros(bgr.size(), CV_8U);
    for (const auto& line : lines) {
        auto r = line.box;
        cv::Rect rect(r.left(), r.top(), r.width(), r.height());
        cv::Mat nearSlice = near(rect);
        const auto nearBox = cv::boundingRect(nearSlice);
        cv::Mat mask = nearSlice.clone();
        const int yBegin = nearBox.empty() ? 0 : std::max(0, nearBox.y - 1);
        const int yEnd = nearBox.empty() ? rect.height : std::min(rect.height, nearBox.y + nearBox.height + 1);
        for (int y = yBegin; y < yEnd; ++y) {
            const auto* bgrRow = bgr.ptr<cv::Vec3b>(rect.y + y);
            const auto* blurRow = blur.ptr<cv::Vec3b>(rect.y + y);
            const auto* bgRow = bg.ptr<cv::Vec3b>(rect.y + y);
            auto* maskRow = mask.ptr<uchar>(y);
            for (int x = 0; x < rect.width; ++x) {
                if (maskRow[x] != 0) continue;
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
        if (nearBox.empty() && cv::countNonZero(mask) < 24) throw Unusable("line without ink");
        const auto maskBox = cv::boundingRect(mask);
        // Prefer full-strength ink bounds for layout and keep faded strokes for spacing and erasure.
        const auto tightBox = nearBox.empty() ? maskBox : nearBox;
        const QRect tight(tightBox.x + r.left(), tightBox.y + r.top(), tightBox.width, tightBox.height);
        if (tight.left() == 0 || tight.top() == 0 || tight.right() == image.width() - 1 ||
            tight.bottom() == image.height() - 1)
            throw Unusable("ink touches edge");
        out.rows.push_back({tight, layoutText(line.value.text, mask(maskBox))});
        cv::bitwise_or(out.erase(rect), mask, out.erase(rect));
    }
    // Reject a substantial unclaimed band of similar high-contrast strokes.
    // Flat background pixels of the same hue are not evidence of a lost row.
    cv::Mat diff;
    cv::absdiff(bgr, blur, diff);
    cv::cvtColor(diff, diff, cv::COLOR_BGR2GRAY);
    cv::bitwise_and(near, diff > 38, near);
    near.setTo(0, out.erase);
    int band = 0;
    for (int y = 0; y < near.rows; ++y) {
        band = cv::countNonZero(near.row(y)) >= 12 ? band + 1 : 0;
        if (band >= 6) throw Unusable("possible missing line");
    }
    const bool outline = out.color.lightness() > 160;
    const int radius = outline ? 4 : 2;
    cv::dilate(out.erase, out.erase,
               cv::getStructuringElement(cv::MORPH_ELLIPSE, {radius * 2 + 1, radius * 2 + 1}));
    // Cover the lower edge of a drop shadow without expanding all sides.
    if (outline) cv::dilate(out.erase, out.erase, cv::Mat::ones(2, 1, CV_8U), {0, 1});
    if (cv::countNonZero(out.erase) > bgr.total() * .6) throw Unusable("overbroad mask");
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
