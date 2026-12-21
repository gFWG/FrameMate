#pragma once

#include <QImage>
#include <QStringList>
#include <memory>
#include <span>
#include <vector>

namespace cv { class Mat; }

namespace myasr::ocr {

struct Recognition {
    QString text;
    float score{};
};

struct Line {
    QRect box;
    float detection{};
    Recognition value;
    bool clipped{};
};

QByteArray verifyFile(const QString& path, qint64 bytes, const QByteArray& digest);
QStringList loadAlphabet(const QString& root);
Recognition decodeCtc(std::span<const float> probabilities, int classes, const QStringList& alphabet);
struct LineSkip {
    QRect box;
    QString reason;
    float detection{};
    float recognition{};
};

struct FilterResult {
    std::vector<Line> kept;
    std::vector<LineSkip> skipped;
};

FilterResult filterLines(const std::vector<Line>& lines, QSize region);

namespace detail {
std::vector<Line> postProcessDb(const cv::Mat& map, QSize region, int padPx);
}

class SmallOcr {
public:
    explicit SmallOcr(const QString& root);
    ~SmallOcr();
    std::vector<Line> read(const QImage& region, int padPx = 0);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
