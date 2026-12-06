#pragma once
#include "core/SessionEvents.h"
#include <QJsonObject>
#include <QVariantMap>

namespace myasr::resources::codec {
QVariantMap options();
QVariantMap fields(const core::SettingsView&);
QJsonValue field(const QJsonObject&, const QString&);
void assign(QJsonObject&, const QString&, const QJsonValue&);
bool valid(const QString&, const QJsonValue&);
core::SessionSettings decode(const QJsonObject&);
QJsonObject defaults();
QString cloudIssue(const QJsonObject&);
}
