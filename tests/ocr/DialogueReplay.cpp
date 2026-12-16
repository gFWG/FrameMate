#include "ocr/DialogueTracker.h"

#include <QPainter>
#include <cstdlib>
#include <iostream>

using namespace myasr::ocr;

namespace {
void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

void tracking() {
    QImage original(640, 160, QImage::Format_RGB32);
    original.fill(Qt::darkGray);
    QImage patch(original.size(), QImage::Format_ARGB32_Premultiplied);
    patch.fill(Qt::transparent);
    QPainter pixels(&original), mask(&patch);
    for (int x = 30; x < 500; x += 17) {
        QRect stroke(x, 45 + x % 6, 4, 22 + x % 7);
        pixels.fillRect(stroke, Qt::white);
        mask.fillRect(stroke.adjusted(-2, -2, 2, 2), Qt::black);
    }
    pixels.end();
    mask.end();
    const Row first{{25,40,490,50}, "日本語"};
    const InkPattern ink(original, {patch, {first}});
    check(ink.reliable() && ink.locate(original) == QPoint{}, "original must match");
    for (int i = 0; i < 60; ++i) {
        QImage frame(original.size(), original.format());
        frame.fill(Qt::black);
        const QPoint shift(i % 2, i % 5);
        QPainter p(&frame);
        p.drawImage(shift, original);
        p.fillRect(530+i, 45, 8, 8, Qt::white);
        p.end();
        check(ink.locate(frame) == shift, "ignore unrelated movement and follow small text shakes");
        const auto moved = ink.maskAt(shift);
        check(moved.pixel(QPoint(28, 43) + shift) == qRgb(0,0,0), "repair must follow original strokes");
    }
    QImage both = original;
    QPainter(&both).drawImage(0, 100, original.copy(0, 40, 640, 50));
    QImage masks = patch;
    QPainter(&masks).drawImage(0, 60, patch);
    const InkPattern twoLines(both, {masks, {first, {first.ink.translated(0,60), "二行目"}}});
    check(twoLines.reliable() && twoLines.locate(both) && !twoLines.locate(original),
          "first line must not hide disappearance of second line");
    original.fill(Qt::darkGray);
    check(!ink.locate(original), "clear on disappearance even with OCR in flight");
    check(!ink.locate(QImage()), "never track into a different frame size");
}

void recognition() {
    using Action = DialogueTracker::Action;
    DialogueTracker tracker;
    const std::vector<Row> a{{{40,32,480,30}, "今日はいい天気ですね。"}};
    const std::vector<Row> b{{{41,36,480,30}, "今日はいい天気ですね。"}};
    const std::vector<Row> c{{{40,32,480,30}, "今日はいい天気ですね！"}};
    const std::vector<Row> d{{{40,32,480,30}, "今日はいい天気ですね？"}};
    const std::vector<Row> next{{{40,32,480,30}, "明日の予定は何ですか。"}};
    check(tracker.compare({}, a, false) == Action::Replace, "first recognition");
    check(tracker.compare(a, b, true) == Action::Repaint, "same text preserves layout and lookup");
    check(tracker.compare(a, c, true) == Action::Confirm, "one differing character needs confirmation");
    check(tracker.compare(a, b, true) == Action::Repaint, "one misread must not replace text");
    check(tracker.compare(a, c, true) == Action::Confirm, "stale candidate must not count");
    check(tracker.compare(a, d, true) == Action::Confirm, "different candidate resets confirmation");
    check(tracker.compare(a, d, true) == Action::Replace, "confirmed correction");
    check(tracker.compare(a, next, true) == Action::Replace, "clear change updates immediately");
    check(tracker.compare(a, {}, true) == Action::Keep, "OCR rejection must not discard visible ink");
    check(tracker.compare(a, {}, false) == Action::Confirm, "one uncertain miss");
    check(tracker.compare(a, {}, false) == Action::Clear, "repeated misses with no reliable ink");
}
}

int main() {
    tracking();
    recognition();
}
