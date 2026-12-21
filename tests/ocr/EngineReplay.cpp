#include "ocr/OcrEngine.h"
#include "ocr/EngineModule.h"
#include "desktop/OcrLayout.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QElapsedTimer>
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QIODevice>
#include <QPainter>

#include <algorithm>
#include <array>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

#include <windows.h>
#include <psapi.h>

using namespace myasr::ocr;

// The replay executable itself stands in for a pre-V2 module whose self-test passes.
extern "C" __declspec(dllexport) bool myasrOcrSelfTest() noexcept { return true; }

namespace {
struct Sample {
    QSize source;
    QRect roi;
    size_t rows;
};

const std::array<Sample, 8> samples{{
    {{1306, 811}, {243, 638, 824, 136}, 3}, {{1558, 954}, {292, 747, 985, 157}, 2},
    {{1911, 1119}, {448, 909, 1020, 171}, 2}, {{1911, 1119}, {448, 909, 1020, 171}, 2},
    {{1660, 964}, {92, 743, 1260, 172}, 2}, {{1660, 964}, {92, 743, 1260, 172}, 3},
    {{1948, 1126}, {479, 922, 1110, 112}, 2}, {{1948, 1126}, {479, 922, 1110, 112}, 2}
}};

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

quint64 cpuTicks() {
    FILETIME create{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &create, &exit, &kernel, &user))
        throw std::runtime_error("GetProcessTimes failed");
    const auto value = [](FILETIME time) {
        return (quint64(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    };
    return value(kernel) + value(user);
}

PROCESS_MEMORY_COUNTERS_EX memory() {
    PROCESS_MEMORY_COUNTERS_EX result{};
    result.cb = sizeof(result);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&result), sizeof(result)))
        throw std::runtime_error("GetProcessMemoryInfo failed");
    return result;
}

QImage synthetic() {
    QImage image(680, 178, QImage::Format_RGB32);
    image.fill(QColor("#222541"));
    QPainter p(&image);
    QFont font("Yu Gothic");
    font.setPixelSize(38);
    font.setBold(true);
    p.setFont(font);
    p.setPen(Qt::white);
    p.drawText(32, 66, QString::fromUtf8("今日はいい天気です"));
    p.drawText(32, 138, QString::fromUtf8("日本語の勉強"));
    return image;
}

void checkPage(const Page& page, const QImage& input, size_t expectedRows) {
    require(page.rows.size() == expectedRows, "unexpected number of recognized rows");
    const auto& diagnostics = page.diagnostics;
    require(diagnostics.keptLines == int(page.rows.size()) &&
                diagnostics.detectedLines == diagnostics.keptLines + diagnostics.skippedLines &&
                diagnostics.reason == (diagnostics.skippedLines > 0 ? "partial_kept" : "ok") &&
                !diagnostics.paddedFallback && diagnostics.elapsedMs >= 0,
            "recognition diagnostics do not match the rendered page");
    require(page.patch.size() == input.size(), "missing full-size repair layer");
    require(page.patch.format() == QImage::Format_ARGB32_Premultiplied, "incorrect patch format");
    require(page.patch.pixel(0, 0) == 0, "pixel outside the text mask is not transparent");
    for (const auto& row : page.rows)
        require(!row.text.isEmpty() && !row.ink.isEmpty() && input.rect().contains(row.ink),
                "invalid row text or geometry");
}

// Compare the exact production results across two DLL builds without putting
// the user's screenshot or dialogue in test logs. Exclude scanline padding.
void logPageDigests(const Page& page, size_t sample) {
    QByteArray text, boxes;
    QDataStream textStream(&text, QIODevice::WriteOnly);
    QDataStream boxStream(&boxes, QIODevice::WriteOnly);
    for (const auto& row : page.rows) {
        textStream << row.text;
        boxStream << row.ink;
    }
    QCryptographicHash patch(QCryptographicHash::Sha256);
    for (int y = 0; y < page.patch.height(); ++y)
        patch.addData(QByteArrayView(reinterpret_cast<const char*>(page.patch.constScanLine(y)),
                                    page.patch.width() * 4));
    std::cout << "result=" << sample
              << " text=" << QCryptographicHash::hash(text, QCryptographicHash::Sha256).toHex().constData()
              << " boxes=" << QCryptographicHash::hash(boxes, QCryptographicHash::Sha256).toHex().constData()
              << " patch=" << patch.result().toHex().constData() << '\n';
}

void checkLayout(const Page& page, QImage image, size_t sample) {
    myasr::desktop::OcrLayout layout;
    myasr::desktop::OcrStyle style;
    require(layout.render(page,style,1.5,{}), "production layout rejected recognized rows");
    require(layout.image().size()==image.size() && layout.hit({0,0}).first<0, "invalid layout or blank hit");
    for (size_t i=0; i<page.rows.size(); ++i) {
        const auto row=page.rows[i].ink;
        require(layout.hit({row.x()+layout.sizePx()/3.,double(row.center().y())}).first==int(i),
                "rendered line start was not hittable");
    }
    const auto directory=qEnvironmentVariable("MYASR_OCR_SCREENSHOTS");
    if (!directory.isEmpty()) {
        QPainter painter(&image);
        painter.drawImage(0,0,layout.image());
        painter.end();
        require(QDir().mkpath(directory) && image.save(QDir(directory).filePath(
                    QStringLiteral("sample-%1.png").arg(sample))),"could not save sample");
    }
}

void checkLimits(const Page& page) {
    myasr::desktop::OcrLayout layout;
    myasr::desktop::OcrStyle style;
    style.points=72;
    require(layout.render(page,style,1.5,{}) && layout.sizePx()==layout.estimatePx() &&
            layout.lockedPx()==layout.sizePx(), "initial ink estimate was not locked");
    auto overflow=page;
    overflow.rows.back().text=QString(1000,QChar(0x65e5));
    require(!layout.render(overflow,style,1.5,{}) && layout.image().isNull() &&
            layout.hit(page.rows.front().ink.center()).first<0, "oversized line left a partial overlay");
}

void checkStyleAndLookup(const Page& page) {
    myasr::desktop::OcrLayout layout;
    myasr::desktop::OcrStyle style;
    std::vector<myasr::core::Annotation> annotations(page.rows.size());
    for (size_t i=0; i<page.rows.size(); ++i)
        annotations[i].spans.push_back({0,static_cast<std::uint32_t>(page.rows[i].text.size()),1});
    require(layout.render(page,style,1.5,annotations), "could not render annotated OCR style");
    const auto underlined=layout.image();
    const auto first=page.rows.front().ink;
    const QPointF hit(first.x()+layout.sizePx()/3.,double(first.center().y()));
    const auto markedHit=layout.hit(hit);
    require(markedHit.first==0, "annotated word was not hittable");
    style.lookupUnderline=false;
    require(layout.render(page,style,1.5,annotations), "could not render without underlines");
    require(layout.image()!=underlined, "disabling underlines did not change the rendered image");
    require(layout.hit(hit)==markedHit, "disabling underlines changed lookup hit testing");
    const auto plain=layout.image();
    style.letterSpacing=2;
    style.fontWeight=400;
    style.outlineWidth=1;
    style.shadow=false;
    require(layout.render(page,style,1.5,annotations), "could not render styled OCR text");
    require(layout.image()!=plain, "OCR font and effects did not change the rendered image");
    require(layout.hit(hit).first==0, "styled OCR text was no longer hittable");
}
}

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    try {
        const auto baseline = memory();
        require(!verifyEngineModule(GetModuleHandleW(nullptr)), "package probe accepted a pre-V2 OCR module");
        const auto module = loadEngineModule();
        require(module != nullptr, "OCR module could not be loaded");
        const auto create = reinterpret_cast<CreateEngine>(GetProcAddress(module, createEngineSymbol));
        require(create != nullptr, "OCR factory export is missing");
        QElapsedTimer loadTimer;
        loadTimer.start();
        std::unique_ptr<Engine> engine(create());
        require(engine != nullptr, "OCR models could not be loaded");
        const auto loadMs = loadTimer.nsecsElapsed() / 1000000.0;

        const QDir images(QString::fromUtf8(MYASR_OCR_TEST_IMAGE_DIR));
        bool real = true;
        for (size_t i = 0; i < samples.size(); ++i)
            real = real && images.exists(QString::number(i + 1) + ".png");
        std::vector<double> times;
        Page last;
        const auto startCpu = cpuTicks();
        QElapsedTimer wall;
        wall.start();
        const size_t count = real ? samples.size() : 1;
        for (size_t i = 0; i < count; ++i) {
            QImage image;
            size_t expectedRows = 2;
            if (real) {
                const auto full = QImage(images.filePath(QString::number(i + 1) + ".png"));
                require(full.size() == samples[i].source, "unexpected screenshot dimensions");
                image = full.copy(samples[i].roi);
                expectedRows = samples[i].rows;
            } else {
                image = synthetic();
            }
            QElapsedTimer timer;
            timer.start();
            auto page = engine->recognize(image);
            const double ms = timer.nsecsElapsed() / 1000000.0;
            checkPage(page, image, expectedRows);
            logPageDigests(page, i + 1);
            timer.restart();
            checkLayout(page, image, i+1);
            const double renderMs = timer.nsecsElapsed() / 1000000.0;
            times.push_back(ms);
            std::cout << "sample=" << (i + 1) << " rows=" << page.rows.size() << " elapsed_ms=" << ms
                      << " render_ms=" << renderMs << '\n';
            last=std::move(page);
        }
        const double wallMs = wall.nsecsElapsed() / 1000000.0;
        const double cpuMs = (cpuTicks() - startCpu) / 10000.0;
        const auto current = memory();
        std::sort(times.begin(), times.end());
        const auto p50 = (times[(times.size() - 1) / 2] + times[times.size() / 2]) / 2;
        const auto p95 = times[(times.size() * 95 + 99) / 100 - 1];
        std::cout << "dataset=" << (real ? "eight_screenshots" : "synthetic") << " count=" << count
                  << " load_ms=" << loadMs << " p50_ms=" << p50 << " p95_ms=" << p95
                  << " wall_ms=" << wallMs << " cpu_ms=" << cpuMs
                  << " cpu_percent_one_core=" << (wallMs > 0 ? 100 * cpuMs / wallMs : 0)
                  << " private_bytes=" << current.PrivateUsage
                  << " private_delta_bytes=" << (qint64(current.PrivateUsage) - qint64(baseline.PrivateUsage))
                  << " peak_working_set_bytes=" << current.PeakWorkingSetSize << '\n';
        checkLimits(last);
        checkStyleAndLookup(last);
        {
            QImage blank(320, 96, QImage::Format_RGB32);
            blank.fill(Qt::black);
            const auto empty = engine->recognize(blank, true);
            require(empty.rows.empty() && empty.patch.isNull() && empty.diagnostics.paddedFallback &&
                        empty.diagnostics.reason == "empty" && empty.diagnostics.keptLines == 0,
                    "padded recognition must report diagnostics on an empty ROI");
        }
        last={};
        engine.reset();
        require(verifyEngineModule(module), "package probe rejected the current OCR engine");
        FreeLibrary(module);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
