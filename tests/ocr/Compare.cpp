#include "ocr/Restoration.h"
#include "lexicon/Tokenizer.h"
#include "lexicon/VocabularyIndex.h"
#include <QCoreApplication>
#include <QDir>
#include <QFontInfo>
#include <QPainter>
#include <QPainterPath>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <QCryptographicHash>
#include <stdexcept>

using namespace myasr::ocr;

void writeSheets(const QDir& folder, const QJsonArray& report);

namespace {
// One manual selection per screenshot. No line boxes, colors or text labels
// from these fixtures are supplied to the recognition or restoration routines.
struct Sample {
    int id;
    QSize size;
    QRect region;
};
const Sample samples[]{{1, {1306, 811}, {243, 638, 824, 136}},   {2, {1558, 954}, {292, 747, 985, 157}},
                       {3, {1911, 1119}, {448, 909, 1020, 171}}, {4, {1911, 1119}, {448, 909, 1020, 171}},
                       {5, {1660, 964}, {92, 743, 1260, 172}},   {6, {1660, 964}, {92, 743, 1260, 172}},
                       {7, {1948, 1126}, {479, 922, 1110, 112}}, {8, {1948, 1126}, {479, 922, 1110, 112}}};
QJsonArray coords(QRect r) {
    return {r.x(), r.y(), r.width(), r.height()};
}

constexpr int em = 100;
QPainterPath glyphs(const QFont& font, const QString& text) {
    QPainterPath path;
    path.addText(0, 0, font, text);
    return path;
}

double fit(const Visual& visual, const QFont& font, QSize region, double target) {
    if (visual.rows.empty()) return 0;
    double px = target;
    for (size_t i = 0; i < visual.rows.size(); ++i) {
        const auto& row = visual.rows[i];
        const auto bbox = glyphs(font, row.text).boundingRect();
        const double cy = row.ink.center().y();
        const double top = i == 0 ? 0 : (cy + visual.rows[i - 1].ink.center().y()) / 2;
        const double bottom =
            i + 1 == visual.rows.size() ? region.height() : (cy + visual.rows[i + 1].ink.center().y()) / 2;
        if (bbox.isEmpty()) return 0;
        px = std::min({px, (region.width() - row.ink.x() - 2) * em / bbox.width(),
                       (cy - top - 2) * 2 * em / bbox.height(), (bottom - cy - 5) * 2 * em / bbox.height()});
    }
    return px < 12 ? 0 : px;
}

QFont dialogueFont() {
    QFont font("Noto Sans JP");
    font.setPixelSize(em);
    font.setWeight(QFont::Bold);
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

struct Pair {
    QImage a, b;
    QImage restored;
    QJsonObject stats;
};

Pair render(const QImage& original, const Visual& visual, myasr::lexicon::Tokenizer& tokenizer,
            const myasr::lexicon::VocabularyIndex& vocab, double sizeFactor) {
    const auto font = dialogueFont();
    // Estimate the user's target for this screenshot at its native pixel scale.
    std::vector<double> estimates;
    for (const auto& row : visual.rows)
        estimates.push_back(row.ink.width() * em / glyphs(font, row.text).boundingRect().width());
    std::sort(estimates.begin(), estimates.end());
    const auto target = estimates[estimates.size() / 2] * sizeFactor;
    const double px = fit(visual, font, original.size(), target);
    if (!px) throw Unusable("text does not fit");
    const qreal scale = px / em;
    QElapsedTimer timer;
    timer.start();
    Pair result;
    result.restored = clean(original, visual.erase);
    const double repairMs = timer.nsecsElapsed() / 1.e6;
    const bool light = visual.color.lightness() > 160;
    auto layer = QImage(original.size(), QImage::Format_ARGB32_Premultiplied);
    layer.fill(Qt::transparent);
    QPainter p(&layer);
    p.setRenderHint(QPainter::Antialiasing);
    QJsonArray bounds, display;
    int marked = 0;
    for (const auto& row : visual.rows) {
        QFont adjusted = font;
        const double width = glyphs(font, row.text).boundingRect().width();
        const double tracking =
            (row.ink.width() / scale - width) / std::max<qsizetype>(1, row.text.size() - 1);
        if (std::abs(tracking) < 1.5) adjusted.setLetterSpacing(QFont::AbsoluteSpacing, tracking);
        auto path = glyphs(adjusted, row.text);
        auto boundsF = path.boundingRect();
        const qreal start = row.ink.x() - scale * boundsF.x();
        const qreal base = QRectF(row.ink).center().y() - scale * boundsF.center().y();
        QTransform transform;
        transform.translate(start, base);
        transform.scale(scale, scale);
        const auto shape = transform.map(path);
        if (!QRectF(original.rect()).contains(shape.boundingRect().adjusted(-2, -2, 2, 5)))
            throw Unusable("layout overflow");
        if (light)
            p.strokePath(shape,
                         QPen(QColor(21, 18, 38), px * .115, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.fillPath(shape, visual.color);
        auto words = tokenizer.analyze(row.text.toStdString(), vocab);
        if (!words.resourceError.isEmpty()) throw std::runtime_error(words.resourceError.toStdString());
        const QFontMetricsF fm(adjusted);
        const double y = shape.boundingRect().bottom() + 3;
        for (const auto& span : words.spans) {
            ++marked;
            const double x1 = start + fm.horizontalAdvance(row.text, span.begin16) * scale;
            const double x2 = start + fm.horizontalAdvance(row.text, span.end16) * scale;
            for (double x = x1 + 2; x < x2 - 1; x += 4) {
                p.setPen(Qt::NoPen);
                p.setBrush(light ? QColor(11, 28, 51, 205) : QColor(13, 107, 157, 220));
                p.drawEllipse(QPointF(x, y), light ? 1.55 : 1.05, light ? 1.55 : 1.05);
                if (light) {
                    p.setBrush(QColor("#99fbef"));
                    p.drawEllipse(QPointF(x, y), .95, .95);
                }
            }
        }
        bounds.append(coords(row.ink));
        display.append(row.text);
    }
    p.end();
    result.a = original.convertToFormat(QImage::Format_RGB32);
    result.b = result.restored;
    for (auto dst : {&result.a, &result.b}) {
        QPainter compose(dst);
        compose.drawImage(0, 0, layer);
    }
    result.stats = {{"family", QFontInfo(font).family()},
                    {"weight", int(font.weight())},
                    {"color", visual.color.name()},
                    {"targetPx", target},
                    {"actualPx", px},
                    {"inkBounds", bounds},
                    {"display", display},
                    {"markedWords", marked},
                    {"repairMs", repairMs},
                    {"maskPixels", cv::countNonZero(visual.erase)}};
    return result;
}

QImage synthetic(QColor background) {
    QImage image(660, 142, QImage::Format_RGB32);
    image.fill(background);
    QPainter p(&image);
    p.fillRect(150, 0, 90, 142, background.lighter(140));
    QFont font("Yu Gothic");
    font.setPixelSize(37);
    font.setBold(true);
    p.setFont(font);
    p.setPen(Qt::white);
    p.drawText(24, 56, "今日はいい天気です");
    p.drawText(24, 116, "日本語の勉強");
    return image;
}

void saveJson(const QString& name, const QJsonArray& report) {
    QFile file(name);
    const auto bytes = QJsonDocument(report).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
        throw std::runtime_error("write report");
}

}

void checkLayout() {
    Visual v;
    v.rows = {{{20, 10, 400, 40}, "今日はいい天気です"}, {{20, 65, 220, 40}, "日本語の勉強"}};
    const auto font = dialogueFont();
    const auto normal = fit(v, font, {640, 120}, 34);
    const auto small = fit(v, font, {250, 120}, 34);
    if (normal != 34 || small >= normal || small < 12 || fit(v, font, {68, 120}, 34) != 0)
        throw std::runtime_error("whole sentence size policy");

    std::vector<Line> lines{{{10, 10, 400, 52}, .95f, {"今日はいい天気です", .99f}},
                            {{10, 70, 280, 52}, .95f, {"日本語の勉強", .99f}}};
    for (const auto color : {QColor("#343050"), QColor("#194f69")}) {
        const auto frame = synthetic(color);
        const auto visual = analyze(frame, lines);
        if (visual.rows.size() != 2 || visual.rows[0].ink.left() < 23 || visual.rows[0].ink.left() > 40)
            throw std::runtime_error("unexpected line placement");
        const auto patch = clean(frame, visual.erase);
        int repaired = 0;
        for (int y = 0; y < frame.height(); ++y) {
            for (int x = 0; x < frame.width(); ++x) {
                if (!visual.erase.at<uchar>(y, x)) {
                    if (frame.pixel(x, y) != patch.pixel(x, y))
                        throw std::runtime_error("outside mask changed");
                } else if (frame.pixelColor(x, y).lightness() > 220) {
                    if (patch.pixelColor(x, y).lightness() > 170 ||
                        (x < 100 && std::abs(patch.pixelColor(x, y).green() - color.green()) > 18))
                        throw std::runtime_error("incorrect scene under current text");
                    ++repaired;
                }
            }
        }
        if (repaired < 200) throw std::runtime_error("empty repair");
    }
    const auto frame = synthetic(QColor("#343050"));
    const auto secondBox = lines.back().box;
    lines.pop_back();
    const auto visual = analyze(frame, lines);
    if (visual.rows.size() != 1 || cv::countNonZero(visual.erase.rowRange(secondBox.top(), secondBox.bottom() + 1)))
        throw std::runtime_error("keep the detected line and preserve the unclaimed second line");
}

int compare(const QString& input, const QString& output) {
    if (!QDir().mkpath(output)) throw std::runtime_error("cannot create output");
    const QDir folder(output);
    SmallOcr ocr(QString::fromUtf8(MYASR_OCR_MODEL_DIR));
    const auto resources = QCoreApplication::applicationDirPath() + "/resources/";
    QString error;
    auto vocab = myasr::lexicon::VocabularyIndex::load(resources + "vocabulary.csv", error);
    if (!vocab) throw std::runtime_error(error.toStdString());
    myasr::lexicon::Tokenizer tokenizer(resources + "unidic");
    QJsonArray report, extra;

    const auto run = [&](const QImage& roi, const QString& name, const QString& title,
                         const std::vector<Line>& lines, double ms, double sizeFactor = 1.) {
        QJsonArray rows;
        for (const auto& l : lines)
            rows.append(QJsonObject{{"box", coords(l.box)},
                                    {"text", l.value.text},
                                    {"rec", l.value.score},
                                    {"det", l.detection},
                                    {"clipped", l.clipped}});
        const auto filtered = filterLines(lines, roi.size());
        const auto visual = analyzeLines(roi, filtered.kept, filtered.skipped);
        auto reject = lines.empty() ? QStringLiteral("empty") : visual.reason;
        QJsonArray skipped;
        for (const auto* skips : {&filtered.skipped, &visual.skipped})
            for (const auto& skip : *skips)
                skipped.append(QJsonObject{{"box", coords(skip.box)}, {"reason", skip.reason},
                                           {"det", skip.detection}, {"rec", skip.recognition}});
        Pair pair{roi, roi, roi, {}};
        if (reject.isEmpty()) {
            try {
                pair = render(roi, visual, tokenizer, *vocab, sizeFactor);
            } catch (const Unusable& ex) {
                reject = QString::fromUtf8(ex.what());
            }
        }
        auto prefix = folder.filePath(name + "-");
        if (!roi.save(prefix + "source.png") || !pair.a.save(prefix + "A.png") ||
            !pair.b.save(prefix + "B.png") || !pair.restored.save(prefix + "clean.png"))
            throw std::runtime_error("save comparison failed");
        return QJsonObject{{"name", name}, {"title", title},   {"lines", rows},
                           {"kept", qint64(visual.rows.size())}, {"skipped", skipped},
                           {"ocrMs", ms},  {"reject", reject}, {"render", pair.stats}};
    };
    QElapsedTimer timer;
    const auto example = synthetic(QColor("#343050"));
    timer.start();
    auto reference = ocr.read(example);
    const double elapsed = timer.nsecsElapsed() / 1.e6;
    extra.append(run(example, "example", "自制样图    /    两行日文", reference, elapsed));
    if (reference.size() != 2 || !extra.first().toObject()["reject"].toString().isEmpty())
        throw std::runtime_error("synthetic visual reference rejected");
    reference.back().value.score = .2f;
    const auto partial = run(example, "reject", "自制样图    /    模拟第二行低分", reference, elapsed);
    if (partial["kept"].toInt() != 1 || !partial["reject"].toString().isEmpty())
        throw std::runtime_error("weak second row must leave the first row visible");
    extra.append(partial);

    for (const auto& sample : samples) {
        const QString name = QString::number(sample.id);
        QFile file(QDir(input).filePath(name + ".png"));
        if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("missing input");
        const auto bytes = file.readAll();
        const auto frame = QImage::fromData(bytes, "PNG");
        if (frame.size() != sample.size) throw std::runtime_error("unexpected screenshot dimensions");
        auto roi = frame.copy(sample.region);
        timer.start();
        const auto lines = ocr.read(roi);
        const double ms = timer.nsecsElapsed() / 1.e6;
        auto record = run(roi, name, "原尺寸对白    /    resources/test_pic/" + name + ".png", lines, ms);
        record["id"] = sample.id;
        record["roi"] = coords(sample.region);
        record["sha256"] =
            QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        report.append(record);
        if (sample.id == 6)
            extra.append(run(roi, "6-small", "字号缩小 10%    /    resources/test_pic/6.png", lines, ms, .9));
    }
    saveJson(folder.filePath("results.json"), report);
    saveJson(folder.filePath("extras.json"), extra);
    for (const auto& row : extra)
        report.append(row);
    writeSheets(folder, report);
    return 0;
}
