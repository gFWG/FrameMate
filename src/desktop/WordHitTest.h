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
private:
    QPointer<QTextDocument> document_;
    int revision_ = -1;
    QString original_;
    std::vector<int> sourcePositions_;
};

}