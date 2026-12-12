#pragma once
#include "desktop/AppRuntime.h"
#include <windows.h>

namespace myasr::test {
using namespace core;
class ReplayDevice {
public:
    desktop::CaptureDispatch connect(ResultInbox& in,audio::AudioCallbacks callbacks) {
        inbox=&in;
        sink=std::move(callbacks);
        auto owner=std::shared_ptr<void>(nullptr,[this](void*){
            if(onReturn) onReturn();
            retiring=true;
            holdReturn.wait(true);
            returned=true;
        });
        return [this,owner=std::move(owner)](const Effect& e){ dispatch(e); };
    }
    void dispatch(const Effect& e) {
        if(auto p=std::get_if<PrepareEndpoint>(&e)) {
            ++preparations;
            run=p->run;
            format.epoch=run.generation;
            base=0;
            inbox->post(EndpointReady{run,format});
        } else if(auto p=std::get_if<PrepareProcessor>(&e)) {
            realtime=p->route==Route::CloudRealtime;
            vad=p->segmentation.vadEnabled;
            sink.prepare(*p);
            processor=true;
            inbox->post(ProcessorReady{run});
        } else if(std::holds_alternative<StartCapture>(e)) {
            if(inbox->initiateCaptureStart(run,[&]{++starts;})) inbox->post(Started{run});
        } else if(std::holds_alternative<CutAndDrain>(e)) {
            if(!holdDrain) drain();
        } else if(auto p=std::get_if<CancelRun>(&e)) {
            if(run!=p->run) return;
            if(processor) {
                sink.release(run);
                processor=false;
                inbox->post(Released{run,Owner::Processor});
            }
            inbox->post(Released{run,Owner::Endpoint});
        }
    }
    bool submit(size_t frames,int16_t sample) {
        auto begin=base;
        auto end=base+frames;
        LARGE_INTEGER freq,now;
        QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&now);
        auto tail=now.QuadPart/freq.QuadPart*10000000+now.QuadPart%freq.QuadPart*10000000/freq.QuadPart;
        SourceSpan span{format.epoch,16000,begin,end,SourceTime{tail-int64_t(frames)*625,false},SourceTime{tail,false}};
        if (!inbox->publishCapture(run,{format.epoch,16000,end,span.endTime},[&]{++packets;inbox->metrics().input(frames);})) return false;
        auto floats=std::make_shared<std::vector<float>>(frames,float(sample)/32768.f);
        auto pcm=std::make_shared<std::vector<std::byte>>(frames*3);
        for(size_t i=0;i<pcm->size();i+=2) {
            (*pcm)[i]=std::byte(sample&255); (*pcm)[i+1]=std::byte((uint16_t(sample)>>8)&255);
        }
        if(!realtime || vad) loans.push_back(floats);
        if(realtime) loans.push_back(pcm);
        if(!realtime || vad) sink.output(audio::Block16{run,span,base,floats,{}});
        if(realtime) sink.output(audio::Audio24{run,span,base*3/2,pcm,{}});
        base=end;
        return true;
    }
    std::function<void()> onReturn;
    std::vector<std::weak_ptr<const void>> loans;
    int borrowed() const { return int(std::ranges::count_if(loans,[](const auto& p){return !p.expired();})); }
    void idle() { sink.seal(run,audio::CutReason::Idle); }
    void drain() {
        if (!inbox->captureEnd(run,[](auto){})) return;
        sink.seal(run,audio::CutReason::Drain);
        inbox->endOfInput(run,[&](auto cutoff){sink.end({run,cutoff});});
    }
    std::atomic_bool holdReturn{},retiring{},returned{};
    ResultInbox* inbox{};
    audio::AudioCallbacks sink;
    EndpointFormat format{0,16000,1,SampleEncoding::SignedPcm,16,16,0,2};
    RunKey run{};
    uint64_t base{};
    int preparations{},starts{},packets{};
    bool processor{},holdDrain{},realtime{},vad{};
};
}
