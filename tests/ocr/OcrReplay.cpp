#include "ocr/SmallOcr.h"

#include <QGuiApplication>
#include <QPainter>
#include <iostream>
#include <limits>

using namespace myasr::ocr;
int compare(const QString& input, const QString& output);
void checkLayout();

namespace {
void require(bool test, const char* message) {
    if (!test) throw std::runtime_error(message);
}

template <typename F> void mustReject(F f) {
    try {
        f();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error("invalid model data was accepted");
}

void reference() {
    const auto model = QString::fromUtf8(MYASR_OCR_MODEL_DIR);
    const auto table = loadAlphabet(model);
    require(table.size() == 18710 && table.front().isEmpty() && table.back() == " ", "alphabet");
    const auto kana = table.indexOf(QStringLiteral("あ"));
    require(kana > 0, "missing kana");
    const int classes = int(table.size());
    std::vector<float> pred(7 * classes);
    int step = 0;
    for (int k : {int(kana), int(kana), 0, int(kana), classes - 1, 1, 0})
        pred[step++ * classes + k] = 0.91f;
    auto decoded = decodeCtc(pred, classes, table);
    require(decoded.text == QStringLiteral("ああ !") && std::abs(decoded.score - .91f) < .001f,
            "CTC collapse");
    mustReject([&] { decodeCtc(pred, classes - 1, table); });
    pred[1] = std::numeric_limits<float>::quiet_NaN();
    mustReject([&] { decodeCtc(pred, classes, table); });
    std::fill(pred.begin(), pred.end(), 0.f);
    require(decodeCtc(pred, classes, table).text.isEmpty(), "blank-only prediction");
    mustReject([&] { verifyFile(model + "/det/inference.yml", 885, QByteArray(64, '0')); });
    mustReject([&] { verifyFile(model + "/rec/inference.onnx", 42, {}); });
    SmallOcr engine(model);
    QImage sample(680, 178, QImage::Format_RGB32);
    sample.fill(QColor("#222541"));
    QPainter p(&sample);
    QFont font("Yu Gothic");
    font.setPixelSize(38);
    font.setBold(true);
    p.setFont(font);
    p.setPen(Qt::white);
    p.drawText(32, 66, QStringLiteral("今日はいい天気です"));
    p.drawText(32, 138, QStringLiteral("日本語の勉強"));
    p.end();
    auto lines = engine.read(sample);
    for (const auto& line : lines)
        std::cout << line.value.text.toStdString() << " det=" << line.detection << " rec=" << line.value.score
                  << '\n';
    require(lines.size() == 2 && lines[0].value.text == QStringLiteral("今日はいい天気です") &&
                lines[1].value.text == QStringLiteral("日本語の勉強"),
            "synthetic Japanese reference");
    require(rejection(lines, sample.size()).isEmpty(), "clear sentence rejected");
    require(lines[0].box.contains(120, 45) && lines[1].box.contains(120, 117),
            "wrong reference line locations");
    require(!rejection({}, sample.size()).isEmpty(), "empty sentence accepted");
    const auto known = lines[1];
    lines[1].value.text.clear();
    require(!rejection(lines, sample.size()).isEmpty(), "missing recognition accepted");
    lines[1] = lines[0];
    require(!rejection(lines, sample.size()).isEmpty(), "overlapping rows accepted");
    lines[1] = known;
    lines[1].clipped = true;
    require(!rejection(lines, sample.size()).isEmpty(), "edge-touching DB core accepted");
    lines[1] = known;
    lines[1].detection = std::numeric_limits<float>::infinity();
    require(!rejection(lines, sample.size()).isEmpty(), "nonfinite score accepted");
    lines[1] = known;
    lines[1].value.score = 0.2f;
    require(!rejection(lines, sample.size()).isEmpty(), "one weak line must reject the whole sentence");
    lines[1].value.score = 1;
    lines[1].box.moveLeft(-2);
    require(!rejection(lines, sample.size()).isEmpty(), "clipped line accepted");
}
}

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    const auto args = app.arguments();
    try {
        if (args.size() == 2 && args[1] == "reference")
            reference();
        else if (args.size() == 2 && args[1] == "fit")
            checkLayout();
        else if (args.size() == 4 && args[1] == "compare")
            return compare(args[2], args[3]);
        else
            return 2;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
    return 0;
}
