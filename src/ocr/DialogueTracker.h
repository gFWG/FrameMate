#pragma once

#include "ocr/OcrEngine.h"
#include <optional>
#include <vector>

namespace myasr::ocr {

QString textOf(const std::vector<Row>& rows);

// Track the original strokes separately from the changing background patch.
class InkPattern {
public:
    InkPattern() = default;
    InkPattern(const QImage& frame, const Page& page);

    // No match means the old lettering has disappeared. A weak reference
    // stays at its original position until OCR can decide.
    struct Match {
        QPoint offset;
        bool strengthening{};
        friend bool operator==(const Match&, const Match&) = default;
    };

    std::optional<Match> locate(const QImage& frame) const;
    bool hasNewInk(const QImage& frame, QPoint offset) const;
    const QImage& source() const { return source_; }
    bool reliable() const { return reliable_; }
    QImage maskAt(QPoint offset) const;

private:
    struct Edge { int x, y, contrast; bool vertical; };
    std::vector<std::vector<Edge>> lines_;
    bool reliable_{};
    QImage patch_;
    QImage source_;
    QColor inkColor_;
    int lineHeight_{};
    std::vector<QRect> rows_;
};

class DialogueTracker {
public:
    enum class Action { Keep, Confirm, Repaint, Replace, Clear };
    enum class Relation { Same, Growth, MinorEdit, Different };
    static Relation classify(const std::vector<Row>& current, const std::vector<Row>& incoming);
    Action compare(const std::vector<Row>& current, const std::vector<Row>& incoming,
                   bool inkReliable);

private:
    QString pending_;
    bool missed_{};
};

}
