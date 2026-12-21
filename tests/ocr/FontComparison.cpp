#include "desktop/OcrLayout.h"
#include "ocr/Restoration.h"
#include "LegacyOcrLayout.h"

#include <QDir>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QTextStream>
#include <algorithm>
#include <array>
#include <iostream>

using namespace myasr;

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    if (argc != 4) {
        std::cerr << "usage: FontComparison <repository> <model-root> <output-directory>\n";
        return 1;
    }
    const QDir repo(QString::fromLocal8Bit(argv[1]));
    const QDir output(QString::fromLocal8Bit(argv[3]));
    if (!QDir().mkpath(output.path())) return 1;
    ocr::SmallOcr reader(QString::fromLocal8Bit(argv[2]));
    const std::array<QRect, 8> rois{{
        {243,638,824,136}, {292,747,985,157}, {448,909,1020,171}, {448,909,1020,171},
        {92,743,1260,172}, {92,743,1260,172}, {479,922,1110,112}, {479,922,1110,112}}};
    desktop::OcrStyle style;
    style.families = {"Yu Gothic UI", "Meiryo", "Segoe UI"};
    desktop::LegacyOcrStyle oldStyle;
    oldStyle.families = style.families;
    QFont font(style.families);
    font.setPixelSize(100);
    font.setWeight(static_cast<QFont::Weight>(style.fontWeight));
    font.setHintingPreference(QFont::PreferNoHinting);
    QFile csv(output.filePath("measurements.csv"));
    if (!csv.open(QIODevice::WriteOnly | QIODevice::Text)) return 1;
    QTextStream stream(&csv);
    stream << "sample,rows,heights_px,center_y_px,raw_row_estimates_px,candidate_px,locked_px,legacy_px,new_px,legacy_ok,new_ok\n";
    QFile sequence(output.filePath("sequences.csv"));
    if (!sequence.open(QIODevice::WriteOnly | QIODevice::Text)) return 1;
    QTextStream replay(&sequence);
    replay << "sample,first_n_rows,legacy_px,candidate_px,locked_px\n";
    desktop::OcrLayout shared;
    std::vector<QImage> comparisons;
    std::vector<QString> previousLabels, currentLabels;
    for (size_t i = 0; i < rois.size(); ++i) {
        const auto path = repo.filePath(QStringLiteral("resources/test_pic/%1.png").arg(i + 1));
        const QImage full(path);
        if (full.isNull() || !full.rect().contains(rois[i])) return 2;
        const auto image = full.copy(rois[i]);
        const auto lines = reader.read(image);
        const auto filtered = ocr::filterLines(lines, image.size());
        const auto visual = ocr::analyzeLines(image, filtered.kept, filtered.skipped);
        if (visual.rows.empty()) return 3;
        // Use the same foreground for both versions. Samples 5 and 6 use a
        // dark foreground for readability on their light backgrounds.
        style.ink = i == 4 || i == 5 ? QColor("#353535") : visual.color;
        oldStyle.ink = style.ink;
        auto patch = ocr::clean(image, visual.erase).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < patch.height(); ++y) {
            auto* dst = reinterpret_cast<QRgb*>(patch.scanLine(y));
            const auto* mask = visual.erase.ptr<uchar>(y);
            for (int x = 0; x < patch.width(); ++x) if (!mask[x]) dst[x] = 0;
        }
        ocr::Page page{patch, visual.rows};
        desktop::LegacyOcrLayout oldLayout;
        desktop::OcrLayout newLayout;
        const bool oldOk = oldLayout.render(page, oldStyle, 1.5, {});
        const bool newOk = newLayout.render(page, style, 1.5, {});
        QStringList heights, centers, estimates;
        for (const auto& row : page.rows) {
            QPainterPath path;
            path.addText(0, 0, font, row.text);
            heights << QString::number(row.ink.height());
            centers << QString::number(QRectF(row.ink).center().y(), 'f', 1);
            estimates << QString::number(100. * row.ink.height() / path.boundingRect().height(), 'f', 2);
        }
        stream << i + 1 << ',' << page.rows.size() << ",\"" << heights.join('|') << "\",\""
               << centers.join('|') << "\",\"" << estimates.join('|') << "\"," << newLayout.estimatePx() << ','
               << newLayout.lockedPx() << ',' << oldLayout.sizePx() << ','
               << newLayout.sizePx() << ',' << oldOk << ',' << newOk << '\n';
        stream.flush();

        // Replay growing prefixes in the original ROI. Keep the same lock
        // across adjacent screenshots of the same scene and crop.
        if (i == 0 || rois[i] != rois[i - 1]) shared.resetCalibration();
        ocr::Page prefix{patch, {}};
        desktop::LegacyOcrLayout previous;
        for (const auto& row : page.rows) {
            prefix.rows.push_back(row);
            const double locked = shared.lockedPx();
            if (!previous.render(prefix, oldStyle, 1.5, {}) || !shared.render(prefix, style, 1.5, {}) ||
                (locked && shared.sizePx() != locked)) return 5;
            replay << i + 1 << ',' << prefix.rows.size() << ',' << previous.sizePx() << ','
                   << shared.estimatePx() << ',' << shared.sizePx() << '\n';
        }

        const int panelWidth = image.width();
        const int titleHeight = 38;
        QImage composite(panelWidth * 3, image.height() + titleHeight, QImage::Format_RGB32);
        composite.fill(Qt::white);
        QPainter painter(&composite);
        QFont label("Segoe UI");
        label.setPixelSize(16);
        painter.setFont(label);
        painter.setPen(Qt::black);
        painter.drawText(QRect(0, 0, panelWidth, titleHeight), Qt::AlignCenter, "Original");
        painter.drawText(QRect(panelWidth, 0, panelWidth, titleHeight), Qt::AlignCenter,
                         QString("Previous %1 px %2").arg(oldLayout.sizePx(), 0, 'f', 2).arg(oldOk ? "" : "(original fallback)"));
        painter.drawText(QRect(panelWidth * 2, 0, panelWidth, titleHeight), Qt::AlignCenter,
                         QString("Current %1 px %2").arg(newLayout.sizePx(), 0, 'f', 2).arg(newOk ? "" : "(original fallback)"));
        for (int panel = 0; panel < 3; ++panel) painter.drawImage(panel * panelWidth, titleHeight, image);
        if (oldOk) painter.drawImage(panelWidth, titleHeight, oldLayout.image());
        if (newOk) painter.drawImage(panelWidth * 2, titleHeight, newLayout.image());
        painter.end();
        if (!composite.save(output.filePath(QStringLiteral("sample-%1.png").arg(i + 1)))) return 4;
        comparisons.push_back(std::move(composite));
        previousLabels.push_back(QString("Previous %1 px").arg(oldLayout.sizePx(), 0, 'f', 2));
        currentLabels.push_back(QString("Current %1 px").arg(newLayout.sizePx(), 0, 'f', 2));
        std::cout << "sample " << i + 1 << " old=" << oldLayout.sizePx() << " new=" << newLayout.sizePx()
                  << " candidate=" << newLayout.estimatePx() << " locked=" << newLayout.lockedPx()
                  << " estimates=" << estimates.join('|').toStdString() << std::endl;
    }
    constexpr int overviewWidth = 1500;
    int overviewHeight = 0;
    for (const auto& image : comparisons)
        overviewHeight += qRound(double(image.height() - 38) * overviewWidth / image.width()) + 30;
    QImage overview(overviewWidth, overviewHeight, QImage::Format_RGB32);
    overview.fill(Qt::white);
    QPainter painter(&overview);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    QFont label("Segoe UI");
    label.setPixelSize(16);
    painter.setFont(label);
    int y = 0;
    for (size_t i = 0; i < comparisons.size(); ++i) {
        painter.setPen(Qt::black);
        painter.drawText(4, y + 21, QString("Sample %1  Original").arg(i + 1));
        painter.drawText(overviewWidth / 3 + 4, y + 21, previousLabels[i]);
        painter.drawText(overviewWidth * 2 / 3 + 4, y + 21, currentLabels[i]);
        y += 30;
        const QRect source(0, 38, comparisons[i].width(), comparisons[i].height() - 38);
        const auto height = qRound(double(source.height()) * overviewWidth / source.width());
        painter.drawImage(QRect(0, y, overviewWidth, height), comparisons[i], source);
        y += height;
    }
    painter.end();
    if (!overview.save(output.filePath("overview.png"))) return 4;
    return 0;
}
