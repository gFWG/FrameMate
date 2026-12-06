#pragma once
#include "resources/ModelCatalog.h"
#include "net/WinHttpTransport.h"
#include <QObject>
#include <QVariantMap>

namespace myasr::resources {
// Single reader. The verified native handle stays pinned through loader completion.
class ModelLease {
public:
    ModelLease(core::RunKey, void* handle, std::function<void()> returned);
    ~ModelLease();
    ModelLease(const ModelLease&) = delete;
    const core::RunKey run;
    qint64 read(void* out, qint64 size);
    bool rewind();
private:
    void* handle_;
    std::function<void()> returned_;
};
enum class AcquireStatus { Verified, Missing, Damaged, IoError, Stale };
struct AcquireResult {
    AcquireStatus status;
    std::shared_ptr<ModelLease> lease;
};
// Commands, currentRun, and completion run on the GUI thread. Disk I/O and
// SHA verification use a serial worker. Transport must outlive the store.
class ModelStore : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
public:
    using WriteChunk=std::function<bool(void*,QByteArrayView)>;
    ModelStore(QString userDirectory, net::Transport&, QList<ModelSpec> catalog=modelCatalog(),WriteChunk write={});
    ~ModelStore() override;
    bool ready() const;
    bool pending() const;
    bool installed(const QString&) const;
    bool canRemove(const QString&) const;
    QVariantMap state() const;
    void setActiveModel(QString);
    Q_INVOKABLE void install(QString id);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void remove(QString id);
    void acquire(core::RunKey,QString id,std::function<bool()> currentRun,
                 std::function<void(AcquireResult)> completion);
    void shutdown();
    bool finishShutdown();
signals:
    void changed();
    void published(QString id);
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
}
