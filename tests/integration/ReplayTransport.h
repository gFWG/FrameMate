#pragma once
#include "net/WinHttpTransport.h"
#include <QObject>
#include <QJsonDocument>
#include <QJsonObject>
#include <deque>
#include <map>
#include <utility>

namespace myasr::test {
// Only the transport boundary is scripted. All callbacks are asynchronous and
// use the same per-operation authorization predicates as native write initiation.
class ReplayTransport final : public QObject, public net::Transport {
    struct Child {
        net::Request request;
        net::Sink sink;
        std::deque<QJsonObject> incoming;
        bool body{}, reading{}, cancelled{};
    };
    std::map<net::Transfer,Child> children;
    std::atomic_uint64_t serial{};
    template<class F> void post(F f) { QMetaObject::invokeMethod(this,std::move(f),Qt::QueuedConnection); }
    void deliver(net::Transfer id) {
        auto& c=children.at(id);
        if (!c.reading || c.incoming.empty()) return;
        auto bytes=QJsonDocument(c.incoming.front()).toJson(QJsonDocument::Compact);
        c.incoming.pop_front(); c.reading=false;
        net::Event event{net::Stage::Data};
        event.frame=net::Frame::Text;
        event.data.assign(bytes.begin(),bytes.end());
        c.sink(id,std::move(event));
    }
public:
    std::atomic_bool returned{};
    std::mutex buffersMutex;
    std::vector<std::weak_ptr<const net::Bytes>> buffers;
    std::function<void()> onRoute,onDownload,onShutdown;
    void shutdown() override { if(onShutdown) onShutdown(); returned=true; }
    int files{},sockets{},downloads{},audioWrites{},commits{};
    bool holdHttp{},holdAck{},holdRelease{},holdHandshake{},badResponse{};
    QByteArray relay,model="abc",lastFile;
    net::Transfer socket{},heldFile{};
    void releaseFileRead() { holdHttp=false;read(std::exchange(heldFile,0)); }
    size_t active() const {return children.size();}
    void releaseAll() {
        holdRelease=false;
        for(auto it=children.begin();it!=children.end();) {
            if (!it->second.cancelled) {++it;continue;}
            it->second.sink(it->first,{net::Stage::Released}); it=children.erase(it);
        }
    }
    bool canDeliver() const { return children.at(socket).reading; }
    void acknowledge(QString item) {
        children.at(socket).incoming.push_back({{"type","input_audio_buffer.committed"},{"item_id",item}});
        deliver(socket);
    }
    void complete(QString item) {
        children.at(socket).incoming.push_back({{"type","conversation.item.input_audio_transcription.completed"},
            {"item_id",item},{"content_index",0},{"transcript","字幕MARKER_T13"}});
        deliver(socket);
    }
    void disconnectSocket() {
        net::Event e{net::Stage::Failed}; e.error=12030;
        children.at(socket).sink(socket,std::move(e));
    }
    net::Transfer start(net::Request req,net::Sink sink) override {
        if(std::holds_alternative<net::Download>(req)) {if(onDownload) onDownload();}
        else if(onRoute) onRoute();
        auto id=++serial;
        post([this,id,req=std::move(req),sink=std::move(sink)]() mutable {
            auto& c=children.emplace(id,Child{std::move(req),std::move(sink)}).first->second;
            if(std::holds_alternative<net::Download>(c.request)) ++downloads;
            else if(std::holds_alternative<net::FileRequest>(c.request)) {++files;lastFile.clear();}
            else {++sockets;socket=id;}
            c.sink(id,{net::Stage::Sent});
        });
        return id;
    }
    void headers(net::Transfer id) override {
        post([this,id]{
            if(!children.contains(id)) return;
            auto& c=children.at(id);
            if(std::holds_alternative<net::RealtimeRequest>(c.request)) {
                if(holdHandshake) return;
                c.incoming.push_back({{"type","session.created"}});
                c.sink(id,{net::Stage::Upgraded,0,101});
            } else c.sink(id,{net::Stage::Headers,0,badResponse && std::holds_alternative<net::FileRequest>(c.request) ? 400u : 200u});
        });
    }
    void read(net::Transfer id) override {
        post([this,id]{
            if(!children.contains(id)) return;
            auto& c=children.at(id);
            if(std::holds_alternative<net::RealtimeRequest>(c.request)) {c.reading=true;deliver(id);return;}
            net::Event e{net::Stage::Data};
            if(!c.body) {
                auto download=std::holds_alternative<net::Download>(c.request);
                if(!download && holdHttp) {heldFile=id;return;}
                QByteArray bytes=download ? model : QByteArray(R"({"text":"字幕MARKER_T13"})");
                if(badResponse && !download) bytes="ERROR_BODY_MARKER_T13";
                e.data.assign(bytes.begin(),bytes.end()); c.body=true;
            }
            c.sink(id,std::move(e));
        });
    }
    void write(net::Transfer id,net::Buffer buffer,net::Lane lane) override {
        { std::lock_guard lock(buffersMutex); buffers.push_back(buffer); }
        post([this,id,buffer=std::move(buffer),lane] {
            if(!children.contains(id)) return;
            auto& c=children.at(id);
            auto* file=std::get_if<net::FileRequest>(&c.request);
            auto& admit=file ? file->admit : std::get<net::RealtimeRequest>(c.request).admit;
            if(!admit(lane,[&]{if(lane==net::Lane::Audio) ++audioWrites;})) return;
            auto bytes=QByteArray(reinterpret_cast<const char*>(buffer->data()),qsizetype(buffer->size()));
            if(file) lastFile+=bytes;
            else {
                auto json=QJsonDocument::fromJson(bytes).object();
                auto type=json["type"].toString();
                if(type=="session.update") c.incoming.push_back({{"type","session.updated"},{"session",json["session"]}});
                if(type=="input_audio_buffer.append") relay+=QByteArray::fromBase64(json["audio"].toString().toLatin1());
                if(type=="input_audio_buffer.commit") {
                    auto item=QString::number(++commits);
                    if(!holdAck) {
                        c.incoming.push_back({{"type","input_audio_buffer.committed"},{"item_id",item}});
                        c.incoming.push_back({{"type","conversation.item.input_audio_transcription.completed"},
                            {"item_id",item},{"content_index",0},{"transcript","字幕MARKER_T13"}});
                    }
                }
            }
            c.sink(id,{net::Stage::Written,0,0,uint32_t(buffer->size())});
            if(!file) deliver(id);
        });
    }
    void cancel(net::Transfer id) override {
        post([this,id]{
            if(!children.contains(id)) return;
            children.at(id).cancelled=true;
            if(!holdRelease) releaseAll();
        });
    }
};
}
