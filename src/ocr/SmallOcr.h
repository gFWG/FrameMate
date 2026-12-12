#pragma once

#include <QImage>
#include <QStringList>
#include <memory>
#include <span>
#include <vector>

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
QString rejection(const std::vector<Line>& lines, QSize region);

class SmallOcr {
public:
    explicit SmallOcr(const QString& root);
    ~SmallOcr();
    std::vector<Line> read(const QImage& region);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
