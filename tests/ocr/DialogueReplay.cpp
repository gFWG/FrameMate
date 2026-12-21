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

void drawGlyph(QPainter& p, int x, int y) {
    // 24x28 Japanese-scale stroke cluster resembling "田".
    p.fillRect(x, y, 3, 28, Qt::white);
    p.fillRect(x + 10, y, 3, 28, Qt::white);
    p.fillRect(x + 21, y, 3, 28, Qt::white);
    p.fillRect(x, y, 24, 3, Qt::white);
    p.fillRect(x, y + 12, 24, 3, Qt::white);
    p.fillRect(x, y + 25, 24, 3, Qt::white);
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
    const Row first{{25, 40, 490, 44}, "日本語"};
    const InkPattern ink(original, {patch, {first}, Qt::white});
    check(ink.reliable() && ink.locate(original) == InkPattern::Match{}, "original must match");
    check(!ink.hasNewInk(original, {}), "identical frame must not report new ink");
    for (int i = 0; i < 60; ++i) {
        QImage frame(original.size(), original.format());
        frame.fill(Qt::black);
        const QPoint shift(i % 2, i % 5);
        QPainter p(&frame);
        p.drawImage(shift, original);
        p.fillRect(530 + i, 45, 8, 8, Qt::white);
        p.end();
        check(ink.locate(frame) == InkPattern::Match{shift, false}, "ignore unrelated movement and follow small text shakes");
        check(!ink.hasNewInk(frame, shift), "8x8 white particle must not count as new ink");
        const auto moved = ink.maskAt(shift);
        check(moved.pixel(QPoint(28, 43) + shift) == qRgb(0, 0, 0), "repair must follow original strokes");
    }

    QImage grown = original;
    {
        QPainter p(&grown);
        drawGlyph(p, 540, 48);
    }
    check(ink.hasNewInk(grown, {}), "character-scale strokes must trigger new ink detection");

    const QPoint shake(1, 3);
    QImage grownShifted(original.size(), original.format());
    grownShifted.fill(Qt::darkGray);
    {
        QPainter p(&grownShifted);
        p.drawImage(shake, original);
        drawGlyph(p, 540 + shake.x(), 48 + shake.y());
    }
    check(ink.locate(grownShifted) == InkPattern::Match{shake, false}, "shaken grown frame must still locate original strokes");
    check(ink.hasNewInk(grownShifted, shake), "new ink detection must respect shake offset");

    QImage nextLine = original;
    {
        QPainter p(&nextLine);
        drawGlyph(p, 40, 110);
    }
    check(ink.hasNewInk(nextLine, {}), "character-scale strokes below the last row must count as new ink");

    QImage thinEdge = original;
    {
        QPainter p(&thinEdge);
        p.fillRect(520, 54, 100, 3, Qt::white);
    }
    check(!ink.hasNewInk(thinEdge, {}), "thin background edges must fail the two-dimensional size test");

    QImage corner = original;
    {
        QPainter p(&corner);
        drawGlyph(p, 600, 4);
    }
    check(!ink.hasNewInk(corner, {}), "character-sized movement outside continuation zones must be ignored");

    QImage fading = original;
    for (int y = 0; y < fading.height(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(fading.scanLine(y));
        for (int x = 0; x < fading.width(); ++x) {
            if (row[x] == qRgb(255, 255, 255)) row[x] = qRgb(220, 220, 220);
        }
    }
    const InkPattern faint(fading, {patch, {first}, Qt::white});
    check(faint.reliable() && faint.locate(fading) == InkPattern::Match{},
          "steady faint strokes must match without strengthening");
    check(faint.locate(original) == InkPattern::Match{{}, true},
          "the same strokes gaining 35 gray levels must report strengthening");
    check(ink.locate(fading) == InkPattern::Match{}, "weakening strokes must not report strengthening");

    QImage both = original;
    QPainter(&both).drawImage(0, 100, original.copy(0, 40, 640, 50));
    QImage masks = patch;
    QPainter(&masks).drawImage(0, 60, patch);
    const InkPattern twoLines(both, {masks, {first, {first.ink.translated(0, 60), "二行目"}}});
    check(twoLines.reliable() && twoLines.locate(both) && !twoLines.locate(original),
          "first line must not hide disappearance of second line");
    original.fill(Qt::darkGray);
    check(!ink.locate(original), "clear on disappearance even with OCR in flight");
    check(!ink.locate(QImage()), "never track into a different frame size");
}

void recognition() {
    using Action = DialogueTracker::Action;
    using Relation = DialogueTracker::Relation;
    DialogueTracker tracker;
    const std::vector<Row> a{{{40, 32, 480, 30}, "今日はいい天気ですね。"}};
    const std::vector<Row> b{{{41, 36, 480, 30}, "今日はいい天気ですね。"}};
    const std::vector<Row> c{{{40, 32, 480, 30}, "今日はいい天気ですね！"}};
    const std::vector<Row> d{{{40, 32, 480, 30}, "今日はいい天気ですね？"}};
    const std::vector<Row> next{{{40, 32, 480, 30}, "明日の予定は何ですか。"}};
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

    const std::vector<Row> prefix{{{40, 32, 260, 30}, "今日はいい天気"}};
    const std::vector<Row> grown{{{40, 32, 320, 30}, "今日はいい天気です"}};
    const std::vector<Row> sameWidthExtra{{{40, 32, 262, 30}, "今日はいい天気。"}};
    const std::vector<Row> twoRows{{{40, 32, 260, 30}, "今日はいい天気"}, {{40, 72, 120, 30}, "ですね"}};
    const std::vector<Row> wrapped{{{40, 32, 140, 30}, "今日は"},
                                   {{40, 72, 240, 30}, "いい天気です"}};
    const std::vector<Row> spaced{{{40, 32, 260, 30}, "今日は いい天気"}};
    const std::vector<Row> unrelatedRows{{next.front(), twoRows.back()}};
    check(DialogueTracker::classify(a, b) == Relation::Same, "same text can move");
    check(DialogueTracker::classify(a, c) == Relation::MinorEdit, "one punctuation change is a minor edit");
    check(DialogueTracker::classify(a, unrelatedRows) == Relation::Different,
          "an extra row alone does not imply growth");
    check(DialogueTracker::classify(prefix, wrapped) == Relation::Growth, "growth may wrap within the old prefix");
    check(DialogueTracker::classify(spaced, grown) != Relation::Growth, "real spaces must be preserved");
    check(tracker.compare(prefix, grown, true) == Action::Replace, "prefix growth replaces immediately");
    check(tracker.compare(prefix, twoRows, true) == Action::Replace, "prefix growth can add a row");
    check(tracker.compare(prefix, sameWidthExtra, true) == Action::Replace,
          "prefix growth does not depend on a wider ink rectangle");
}

void punctuationTracking() {
    QImage frame(100, 60, QImage::Format_RGB32);
    frame.fill(Qt::black);
    QImage patch(frame.size(), QImage::Format_ARGB32_Premultiplied);
    patch.fill(Qt::transparent);
    QPainter(&frame).fillRect(23, 20, 3, 14, Qt::white);
    QPainter(&frame).fillRect(16, 31, 10, 3, Qt::white);
    const QRect bounds(16, 20, 10, 14);
    QPainter(&patch).fillRect(bounds, Qt::black);
    const InkPattern ink(frame, {patch, {{bounds, "」"}}, Qt::white});
    check(ink.reliable() && ink.locate(frame) == InkPattern::Match{},
          "short punctuation needs the dense sampling pass to become reliable");
    frame.fill(Qt::black);
    check(!ink.locate(frame), "short punctuation disappearance must be detected");
}
}

int main() {
    tracking();
    recognition();
    punctuationTracking();
}
