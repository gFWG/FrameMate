#pragma once

#include <QPointF>
#include <QPointer>
#include <QString>
#include <QTextDocument>
#include <vector>

namespace myasr::desktop {

class WordHitTest {
public:
    int at(QTextDocument& document, const QString& original, QPointF position);
    int atCursor(QTextDocument& document, const QString& original, int hit);
private:
    QPointer<QTextDocument> document_;
    int revision_ = -1;
    QString original_;
    std::vector<int> sourcePositions_;
};

}
