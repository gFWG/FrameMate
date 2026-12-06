#pragma once
#include <QStringList>

namespace myasr::resources {
struct ModelSpec {
    QString id, filename, revision;
    qint64 bytes;
    QByteArray sha256;
    bool multilingual;
    QString url() const;
};
const QList<ModelSpec>& modelCatalog();
QStringList localModelIds();
}
