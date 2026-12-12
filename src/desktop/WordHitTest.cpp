#include "desktop/WordHitTest.h"

#include <QAbstractTextDocumentLayout>

using namespace myasr::desktop;

int WordHitTest::at(QTextDocument& document, const QString& original, QPointF position) {
    auto* layout = document.documentLayout();
    return atCursor(document, original, layout->hitTest(position, Qt::ExactHit));
}

int WordHitTest::atCursor(QTextDocument& document, const QString& original, int hit) {
    if (hit < 0) return -1;
    if (document_ != &document || revision_ != document.revision() || original_ != original) {
        document_ = &document;
        revision_ = document.revision();
        original_ = original;
        const auto rendered = document.toRawText();
        sourcePositions_.clear();
        sourcePositions_.reserve(rendered.size());
        qsizetype source = 0;
        for (const auto ch : rendered) {
            if (source >= original.size()) break;
            auto originalChar = original[source];
            if (originalChar != ch && ch == QChar::ParagraphSeparator) {
                if (originalChar == '\r' && source + 1 < original.size() && original[source + 1] == '\n')
                    ++source;
                if (originalChar == '\r' || originalChar == '\n') originalChar = ch;
            }
            if (originalChar != ch) break;
            const bool low = original[source].isLowSurrogate() && source > 0 &&
                             original[source - 1].isHighSurrogate();
            sourcePositions_.push_back(original[source].isSpace() ? -1 : int(source - low));
            ++source;
        }
        if (source != original.size() || sourcePositions_.size() != std::size_t(rendered.size()))
            sourcePositions_.clear();
    }
    if (std::size_t(hit) >= sourcePositions_.size()) return -1;
    return sourcePositions_[hit];
}
