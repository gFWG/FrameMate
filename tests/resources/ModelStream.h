#pragma once
#include "resources/ModelStore.h"
#include <QFile>
#include <QtTest>
#include <atomic>

// Offline model download used by the transaction and workbench fixtures.
namespace myasr::test {
class ModelStream final : public net::Transport {
public:
    QByteArray payload = "abc";
    std::atomic_bool hold{}, delayRelease{}, awaitingRelease{}, holdEof{}, waitingAtEof{};
    QString sourcePath;
    std::unique_ptr<QFile> source;
    net::Sink sink;
    net::Transfer serial{};
    qsizetype offset{};
    net::Transfer start(net::Request request, net::Sink next) override {
        if (!std::holds_alternative<net::Download>(request)) return 0;
        sink = std::move(next);
        if(!sourcePath.isEmpty()) {
            source=std::make_unique<QFile>(sourcePath);
            if(!source->open(QIODevice::ReadOnly)) return 0;
        }
        offset = 0;
        sink(++serial,{net::Stage::Sent});
        return serial;
    }
    void headers(net::Transfer id) override {
        sink(id,{net::Stage::Headers,0,200});
    }
    void read(net::Transfer id) override {
        if (hold) return;
        auto chunk = source ? source->read(65536) : payload.mid(offset, 65536);
        if(chunk.isEmpty() && holdEof) { waitingAtEof=true; return; }
        offset += chunk.size();
        net::Event event{net::Stage::Data};
        event.data.assign(chunk.begin(),chunk.end());
        sink(id,std::move(event));
    }
    void cancel(net::Transfer id) override {
        source.reset();
        if(delayRelease) awaitingRelease=true;
        else sink(id,{net::Stage::Released});
    }
    void write(net::Transfer,net::Buffer,net::Lane) override { QFAIL("unexpected upload"); }
};
}
