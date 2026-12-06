#pragma once
#include "core/SessionController.h"
#include <QObject>
#include <QVariantMap>

namespace myasr::desktop {
QString sessionStatus(const core::SessionSnapshot&);
class DesktopViewModel : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap view READ view NOTIFY changed)
public:
    using QObject::QObject;
    QVariantMap view() const { return view_; }
    void refresh(const core::SessionSnapshot&,bool settingsRepairRequired=false);
    enum Command { Previous = 1, Next, Live, ToggleVisible, Settings, Quit };
    Q_ENUM(Command)
    Q_INVOKABLE void command(int action) { emit requested(static_cast<Command>(action)); }
signals:
    void requested(Command);
    void changed();
private:
    QVariantMap view_;
};
}
