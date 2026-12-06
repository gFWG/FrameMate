#include "resources/Diagnostics.h"
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <array>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace myasr::resources {
using namespace core;
namespace {
using namespace std::chrono;
constexpr qint64 fileLimit = 1024 * 1024;
constexpr size_t queueCount = size_t(QueueKind::Count);
constexpr size_t gapCount = size_t(GapReason::CapacityExceeded) + 1;
constexpr const char* queues[] = {"capture","local","file","realtime","results"};
constexpr const char* events[] = {"state","prepare","ready","cut","request","inference","inference_done","final","frame","response","gap"};
struct Peak {
    size_t items{}, bytes{};
    int64_t oldestMs{};
    std::optional<TimePoint> oldest;
    void sample(TimePoint now) {
        if (oldest) oldestMs = std::max(oldestMs, duration_cast<milliseconds>(now-*oldest).count());
    }
};
struct Stamped { Measurement value; int64_t monoUs; };
struct Batch {
    std::array<Peak,queueCount> peaks{};
    std::array<uint64_t,gapCount> lostUs{}, gapEvents{};
    std::array<Stamped,512> events{};
    size_t count{};
    uint64_t frames{}, omitted{};
};
QByteArray line(QJsonObject row) { return QJsonDocument(row).toJson(QJsonDocument::Compact) + '\n'; }
}
struct Diagnostics::Impl {
    QDir dir;
    std::mutex mutex;
    std::condition_variable changed;
    Batch batch;
    std::array<size_t,queueCount> currentItems{},currentBytes{};
    bool stopping{}, disabled{};
    std::thread writer;
    explicit Impl(QString path) : dir(std::move(path)), writer([this]{loop();}) {}
    ~Impl() { finish(); }
    void finish() {
        if (!writer.joinable()) return;
        { std::lock_guard lock(mutex); stopping=true; }
        changed.notify_one();
        writer.join();
    }
    void write(const Batch& b) {
        if (disabled || !dir.mkpath(".")) { disabled=true; return; }
        auto path=dir.filePath("diagnostics.jsonl");
        QFile file(path);
        if (!file.open(QIODevice::Append)) { disabled=true; return; }
        auto append = [&](const QJsonObject& row) {
            if (disabled) return;
            auto bytes=line(row);
            if (file.size()+bytes.size()>fileLimit) {
                file.close();
                auto previous=dir.filePath("diagnostics.1.jsonl");
                if ((QFile::exists(previous) && !QFile::remove(previous)) || !QFile::rename(path,previous) ||
                    !file.open(QIODevice::WriteOnly)) { disabled=true; return; }
            }
            if (file.write(bytes)!=bytes.size()) disabled=true;
        };
        QJsonObject queueRows,gapRows;
        for(size_t i=0;i<queueCount;++i) {
            const auto& p=b.peaks[i];
            queueRows[queues[i]]=QJsonObject{{"itemsHigh",qint64(p.items)},{"bytesHigh",qint64(p.bytes)},{"oldestMs",p.oldestMs}};
        }
        for(size_t i=0;i<gapCount;++i) if (b.gapEvents[i])
            gapRows[QString::number(i)]=QJsonObject{{"count",qint64(b.gapEvents[i])},{"sourceUs",qint64(b.lostUs[i])}};
        append({{"kind","summary"},{"inputFrames",qint64(b.frames)},{"queues",queueRows},{"gaps",gapRows},{"omitted",qint64(b.omitted)}});
        for(size_t i=0;i<b.count;++i) {
            const auto& [e,stamp]=b.events[i];
            QJsonObject row{{"kind",events[size_t(e.kind)]},{"monoUs",stamp},{"session",qint64(e.turn.run.session)},
                            {"generation",qint64(e.turn.run.generation)},{"seq",qint64(e.turn.seq)}};
            if(e.phase>=0) row["phase"]=e.phase;
            if(e.reason>=0) row["reason"]=e.reason;
            if(e.elapsedUs>=0) row["elapsedUs"]=e.elapsedUs;
            if(e.kind==Milestone::Frame) { row["revision"]=qint64(e.revision); row["presented100ns"]=e.presented100ns; }
            if(e.finalFrame) row["final"]=*e.finalFrame;
            if(e.span) {
                const auto& s=*e.span;
                row["epoch"]=qint64(s.epoch); row["rate"]=int(s.sampleRate);
                row["begin"]=qint64(s.beginFrame); row["end"]=qint64(s.endFrame);
                if(s.endTime) { row["tail100ns"]=s.endTime->qpc100ns; row["estimated"]=s.endTime->estimated; }
            }
            append(row);
        }
        if (!file.flush()) disabled=true;
    }
    void loop() {
        std::unique_lock lock(mutex);
        for (;;) {
            changed.wait_for(lock,seconds(5),[&]{return stopping;});
            const bool done=stopping;
            auto now=steady_clock::now();
            for(auto& p:batch.peaks) p.sample(now);
            Batch snapshot=batch;
            batch={};
            for(size_t i=0;i<queueCount;++i)
                batch.peaks[i]={currentItems[i],currentBytes[i],0,snapshot.peaks[i].oldest};
            lock.unlock();
            write(snapshot);
            if(done) return;
            lock.lock();
            if(disabled) {
                // A failed destination stays silent. Keep bounded in-memory counters
                // accumulating, including the interval that could not be persisted.
                batch.frames+=snapshot.frames;
                for(size_t i=0;i<gapCount;++i) {
                    batch.gapEvents[i]+=snapshot.gapEvents[i];
                    batch.lostUs[i]+=snapshot.lostUs[i];
                }
                for(size_t i=0;i<queueCount;++i) {
                    auto& peak=batch.peaks[i];
                    peak.items=std::max(peak.items,snapshot.peaks[i].items);
                    peak.bytes=std::max(peak.bytes,snapshot.peaks[i].bytes);
                    peak.oldestMs=std::max(peak.oldestMs,snapshot.peaks[i].oldestMs);
                }
                changed.wait(lock,[&]{return stopping;});
                return;
            }
        }
    }
};
Diagnostics::Diagnostics(QString path) : d(std::make_unique<Impl>(std::move(path))) {}
Diagnostics::~Diagnostics()=default;
void Diagnostics::finish() { d->finish(); }
void Diagnostics::queue(QueueKind kind,size_t items,size_t bytes,std::optional<TimePoint> oldest) {
    const auto i=size_t(kind);
    std::lock_guard lock(d->mutex);
    auto& p=d->batch.peaks[i];
    p.sample(steady_clock::now());
    p.items=std::max(p.items,items); p.bytes=std::max(p.bytes,bytes);
    p.oldest=oldest; p.sample(steady_clock::now());
    d->currentItems[i]=items; d->currentBytes[i]=bytes;
}
void Diagnostics::input(uint64_t frames) { std::lock_guard lock(d->mutex); d->batch.frames+=frames; }
void Diagnostics::dropped(GapReason reason,const std::optional<SourceSpan>& span) {
    std::lock_guard lock(d->mutex);
    auto i=size_t(reason);
    ++d->batch.gapEvents[i];
    if(span && span->sampleRate && span->endFrame>=span->beginFrame)
        d->batch.lostUs[i]+=(span->endFrame-span->beginFrame)*1000000/span->sampleRate;
}
void Diagnostics::record(const Measurement& event) {
    auto stamp=duration_cast<microseconds>(event.observed.value_or(steady_clock::now()).time_since_epoch()).count();
    std::lock_guard lock(d->mutex);
    if (d->batch.count<d->batch.events.size()) d->batch.events[d->batch.count++]={event,stamp};
    else ++d->batch.omitted;
}
}
