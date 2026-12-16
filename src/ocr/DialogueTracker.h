#pragma once

#include "ocr/OcrEngine.h"
#include <optional>

namespace myasr::ocr {

// Track the original strokes separately from the changing background patch.
class InkPattern {
public:
    InkPattern() = default;
    InkPattern(const QImage& frame, const Page& page);

    // No match means the old lettering has disappeared. A weak reference
    // stays at its original position until OCR can decide.
    std::optional<QPoint> locate(const QImage& frame) const;
    bool reliable() const { return reliable_; }
    QImage maskAt(QPoint offset) const;

private:
    struct Edge { int x, y, sign; bool vertical; };
    std::vector<std::vector<Edge>> lines_;
    bool reliable_{};
    QImage patch_;
};

class DialogueTracker {
public:
    enum class Action { Keep, Confirm, Repaint, Replace, Clear };
    Action compare(const std::vector<Row>& current, const std::vector<Row>& incoming,
                   bool inkReliable);

private:
    QString pending_;
    bool missed_{};
};

}
