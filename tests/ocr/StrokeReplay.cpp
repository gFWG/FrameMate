#include "ocr/SentenceGate.h"
#include "ocr/StrokeChange.h"

#include <QColor>
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>

#include <chrono>
#include <cstdlib>
#include <iostream>

using namespace std::chrono_literals;
using myasr::ocr::SentenceGate;
using myasr::ocr::StrokeChange;

namespace {
void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

QImage frame(const QString& first, const QString& second, int noise) {
    QImage image(640, 160, QImage::Format_RGB32);
    for (int y = 0; y < image.height(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            const int variation = ((x * 17 + y * 31 + noise * 13) % 7) - 3;
            row[x] = qRgb(38 + variation, 51 + variation, 68 + variation);
        }
    }
    QPainter painter(&image);
    QFont font(QStringLiteral("Yu Gothic UI"));
    font.setPixelSize(27);
    painter.setFont(font);
    painter.setPen(Qt::white);
    painter.drawText(20, 55, first);
    painter.drawText(20, 105, second);
    return image;
}
QImage fadedFrame(double alpha, int noise) {
    QImage image(640, 160, QImage::Format_RGB32);
    for (int y = 0; y < image.height(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            const int variation = ((x * 17 + y * 31 + noise * 13) % 7) - 3;
            const int bg = 0xF0 + variation;
            row[x] = qRgb(bg, bg, bg);
        }
    }
    QPainter painter(&image);
    QFont font(QStringLiteral("Yu Gothic UI"));
    font.setPixelSize(30);
    font.setBold(true);
    painter.setFont(font);
    painter.setPen(QColor(0x6E, 0x6E, 0x6E, qRound(alpha * 255.0)));
    painter.drawText(24, 80, QString::fromUtf8("フェードイン文字の検出"));
    return image;
}
}

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    StrokeChange changes;
    SentenceGate gate;
    const SentenceGate::TimePoint origin{};
    gate.beginRun();

    auto first = frame(QString::fromUtf8("こんにちは"), QString::fromUtf8("今日は"), 0);
    gate.observe(origin, changes.update(first), false);
    auto second = frame(QString::fromUtf8("こんにちは、"), QString::fromUtf8("今日は"), 1);
    gate.observe(origin + 50ms, changes.update(second), false);
    check(gate.deadline() == origin + 125ms, "added text must reset timer");
    auto third = frame(QString::fromUtf8("こんにちは、"), QString::fromUtf8("今日はいい天気です。"), 2);
    gate.observe(origin + 100ms, changes.update(third), false);
    check(gate.deadline() == origin + 175ms, "second line must reset timer");

    for (int i = 0; i < 20; ++i) {
        auto noisy = frame(QString::fromUtf8("こんにちは、"), QString::fromUtf8("今日はいい天気です。"), i);
        check(!changes.update(noisy), "light background noise must not count as text change");
        gate.observe(origin + 101ms + std::chrono::milliseconds(i), false, false);
    }
    check(!gate.takeReady(origin + 174ms), "75ms launch delay is required");
    auto ready = gate.takeReady(origin + 175ms);
    check(ready.has_value(), "last frame must fire without another frame");
    check(ready->frameChanged == origin + 100ms && ready->submitted == origin + 175ms,
          "noise must preserve the final stroke change timestamp");
    check(gate.complete(*ready), "stable sentence must be accepted");
    check(!gate.takeReady(origin + 60s), "static sentence must not repeat");

    auto next = frame(QString::fromUtf8("こんにちは、"), QString::fromUtf8("今日は雨です。"), 0);
    gate.observe(origin + 61s, changes.update(next), false);
    auto nextTicket = gate.takeReady(origin + 61s + 75ms);
    check(nextTicket && nextTicket->revision != ready->revision, "next sentence must run as a new revision");
    check(nextTicket->frameChanged == origin + 61s, "next ticket must record the changed strokes");
    changes.reset();
    check(changes.update(next), "reset must make the next frame a new observation");

    StrokeChange fade;
    check(fade.update(fadedFrame(0.70, 0)), "70% fade frame initializes reference");
    check(fade.update(fadedFrame(1.00, 0)), "70% to 100% fade-in must register as stroke change");
    for (int i = 1; i <= 10; ++i) {
        check(!fade.update(fadedFrame(1.00, i)), "light noise after fade-in must not trigger stroke change");
    }
    return 0;
}
