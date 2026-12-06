#include "core/SessionController.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <future>
#include <iostream>
#include <latch>
#include <thread>
#include <stdexcept>

using namespace myasr::core;
using namespace std::chrono_literals;

namespace {
void check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

struct Fixture {
    TimePoint now{};
    std::atomic_int wakes = 0;
    SessionController app{[this]{ return now; }, [this]{ ++wakes; }};
    SessionSettings settings;
    Effects effects;

    template<class E> void send(E event) { record(app.dispatch(std::move(event))); }
    void pump() { record(app.consumeBatch()); }
    void record(Effects result) {
        for (auto& effect : result) effects.push_back(std::move(effect));
    }
    template<class E> int count() const {
        return static_cast<int>(std::count_if(effects.begin(), effects.end(),
            [](const auto& e){ return std::holds_alternative<E>(e); }));
    }
    RunKey prepare() {
        send(SettingsLoaded{settings});
        send(DesktopAvailable{true});
        auto run = app.snapshot().run;
        check(run.has_value(), "confirmed desktop and settings prepare a generation");
        return *run;
    }
    RunKey start() {
        const auto r = prepare();
        send(EndpointReady{r, {1, 48000, 2, SampleEncoding::Float, 32, 32, 3, 8}});
        send(ProcessorReady{r});
        send(RouteReady{r});
        check(count<StartCapture>() == 1, "three ready owners start once");
        return r;
    }
    void switchLanguage(std::uint64_t id, std::string lang) {
        settings.language = std::move(lang);
        send(SettingsCommitted{id, id, settings});
    }
    void release(RunKey r) {
        for (auto owner : {Owner::Endpoint, Owner::Processor, Owner::Route}) {
            send(Released{r, owner});
            send(Released{r, owner});
        }
    }
};

void linkReceiptClock()
{
    for (bool delayedReady : {false,true}) {
        Fixture f;
        f.settings.route = Route::CloudRealtime;
        f.settings.cloudKey = "fixture";
        auto run = f.prepare();
        f.send(Failed{run,WaitReason::Network});
        auto retry = std::get<ScheduleRetry>(f.effects.back());
        f.release(run);
        f.now = retry.due;
        f.send(RetryDue{retry.session,retry.token});
        run = *f.app.snapshot().run;
        auto ready = f.now;
        f.app.inbox().post(RouteReady{run});
        if (delayedReady) f.now += 500ms;
        f.pump();
        f.now = ready + (delayedReady ? 30100ms : 29900ms);
        f.app.inbox().post(Failed{run,WaitReason::Network});
        if (!delayedReady) f.now += 200ms;
        f.pump();
        auto delay = std::get<ScheduleRetry>(f.effects.back()).due - f.now;
        check(delayedReady ? delay <= 1000ms : delay >= 1600ms,
              "30 s healthy budget measures ready and disconnect receipt, independent of GUI lag");
    }
}

void readiness()
{
    for (bool desktopFirst : {false,true}) {
        for (bool routeFirst : {false,true}) {
            Fixture f;
            if (desktopFirst) f.send(DesktopAvailable{true});
            else f.send(SettingsLoaded{f.settings});
            check(f.count<PrepareEndpoint>() == 0, "first prerequisite alone cannot prepare");
            if (!desktopFirst) f.send(DesktopAvailable{true});
            else f.send(SettingsLoaded{f.settings});
            auto run = f.app.snapshot().run;
            check(run.has_value(), "second prerequisite must prepare");
            auto r = *run;
            if (routeFirst) f.send(RouteReady{r});
            check(f.count<PrepareProcessor>() == 0, "processor waits for negotiated format");
            EndpointReady ready{r,{9,48000,2,SampleEncoding::Float,32,32,3,8}};
            f.send(ready);
            f.send(ready);
            check(f.count<PrepareProcessor>() == 1, "one processor preparation");
            auto& p = std::get<PrepareProcessor>(f.effects.back());
            check(p.format.epoch == 9 && p.format.blockAlign == 8, "pass actual format");
            check(p.language == "ja", "processor owns immutable Open language");
            f.send(ProcessorReady{r});
            if (!routeFirst) {
                check(f.count<StartCapture>() == 0, "wait for route");
                f.send(RouteReady{r});
            }

            int starts = 0;
            auto initiate = [&]{ ++starts; };
            check(f.app.inbox().initiateCaptureStart(r,initiate) && !f.app.inbox().initiateCaptureStart(r,initiate)
                  && starts == 1, "initiate native capture start once");
            int packets = 0;
            check(f.app.inbox().publishCapture(r,{9,48000,25},[&]{++packets;}), "Starting admits first packet");
            f.send(Started{r});
            f.send(Started{r});
            f.send(RouteReady{r});
            check(packets == 1 && f.count<StartCapture>() == 1 && f.app.snapshot().phase == Phase::Running,
                  "duplicate ready and started are idempotent");
        }
    }
}

void deadline()
{
    Fixture f;
    auto r = f.start();
    auto& box = f.app.inbox();
    f.switchLanguage(1,"en");
    f.now += 1900ms;
    check(!box.publishCapture(r,{1,48000,2},[]{}), "freeze blocks capture");
    check(box.initiateAudio(r,[]{}), "old tail can write before deadline");
    check(box.publish(Open{{r,1},{1,48000,0},"ja"}), "ordered open");
    check(box.publish(Final{{r,1},{1,48000,0,5},"early"}), "early final admitted");
    f.switchLanguage(2,"fr");
    auto view = f.app.snapshot();
    check(view.pendingTarget && view.pendingTarget->language == "fr" && view.saved && view.saved->language == "fr",
          "draining view exposes latest saved and pending target");
    f.now += 200ms;
    check(!box.initiateAudio(r,[]{}), "deadline stops writes without UI timer");
    check(!box.publish(Open{{r,2},{1,48000,5},"ja"}), "late result rejected");
    box.checkDeadline(r);
    f.pump();
    check(f.app.history().entries().size() == 1 && f.app.history().entries()[0].originalUtf8 == "early",
          "deadline follows previously admitted final");
    f.release(r);
    check(f.app.snapshot().run && f.app.snapshot().run->session != r.session
          && f.app.snapshot().language == "fr", "latest committed target after single release");
}

void pauseAndDrain()
{
    for (bool pause : {true,false}) {
        Fixture f;
        auto r = f.start();
        auto& b = f.app.inbox();
        f.switchLanguage(1,"en");
        f.now += 500ms;
        check(!b.drained(r), "an empty queue is not end-of-input");
        if (pause) {
            b.publish(Open{{r,1},{1,48000,0},"ja"});
            b.publish(Final{{r,1},{1,48000,0,2},"queued"});
            f.send(DesktopAvailable{false});
            check(!b.initiateAudio(r,[]{}) && !b.publishCapture(r,{1,48000,2},[]{}), "pause revokes synchronously");
            f.pump();
            check(f.app.history().entries().empty() && f.app.snapshot().phase == Phase::Paused,
                  "pause discards prior queued final");
        } else {
            check(!b.endOfInput(r,[](auto){}), "EndOfInput requires CaptureEnd");
            check(b.captureEnd(r,[](auto cut){ check(!cut,"zero packet cutoff"); }), "zero packets send CaptureEnd");
            check(b.endOfInput(r,[](auto cut){ check(!cut,"zero input cutoff"); }), "zero packets send EndOfInput");
            check(b.drained(r), "route finished after consuming EndOfInput");
            f.pump();
        }
        f.release(r);
        check(f.app.snapshot().outstandingOwners == (pause ? 0u : 2u), "old owners counted exactly once");
    }
}

void settingsAndRecovery()
{
    Fixture f;
    f.settings.route = Route::CloudFile;
    f.settings.cloudKey = "fixture";
    auto r = f.start();
    f.settings.realtimeModel = "inactive";
    f.send(SettingsCommitted{1,1,f.settings});
    check(f.count<CutAndDrain>() == 0, "inactive configuration does not switch");
    f.send(Failed{r,WaitReason::Credentials, f.now + 4s});
    f.release(r);
    f.send(SettingsCommitted{2,2,f.settings,KeyEdit::Keep,false});
    check(f.count<PrepareRoute>() == 1, "geometry cannot repair credentials");
    f.send(SettingsCommitted{3,3,f.settings});
    check(f.count<PrepareRoute>() == 1 && f.count<ScheduleRetry>() == 1, "explicit repair obeys cooldown");
    auto retry = std::get<ScheduleRetry>(f.effects.back());
    f.now += 4s;
    f.send(RetryDue{retry.session,retry.token});
    check(f.count<PrepareRoute>() == 2, "one repair after cooldown");
    f.send(ClearCredential{6});
    f.send(SettingsCommitted{4,4,f.settings,KeyEdit::Set});
    f.send(SettingsCommitted{7,5,f.settings});
    check(!f.app.snapshot().hasCredential, "Clear masks older Set and newer Keep");
    f.send(SettingsCommitted{8,6,f.settings,KeyEdit::Set});
    check(f.app.snapshot().hasCredential, "later explicit Set restores permission");
}

void tailAndHistory()
{
    Fixture f;
    auto r = f.start();
    auto& b = f.app.inbox();
    const SourcePosition end{42,48000,75};
    check(b.publishCapture(r,end,[]{}), "last packet published");
    for (std::uint64_t i : {1u,2u}) {
        check(b.publish(Open{{r,i},{42,48000,i},"ja"}), "open history entry");
        check(b.publish(Final{{r,i},{42,48000,i,i+1},"saved"}), "admit history entry");
    }
    f.pump();
    f.send(Navigate{HistoryDirection::Previous});
    auto selected = f.app.snapshot().captions.selected;
    check(selected.has_value(), "history cursor established");
    f.switchLanguage(1,"en");
    check(b.captureEnd(r,[&](auto cutoff){ check(cutoff == end,"capture cutoff"); }), "capture tail");
    check(b.publish(Open{{r,3},{42,48000,3},"ja"}), "processor can emit tail segment");
    check(b.endOfInput(r,[&](auto cutoff){ check(cutoff == end,"processor cutoff"); }), "input end");
    check(!b.drained(r), "open final segment holds Drained");
    b.publish(Final{{r,3},{42,48000,3,75},"tail"});
    check(b.drained(r), "closed final segment permits Drained");
    f.pump();
    f.release(r);
    check(f.app.history().entries().size() == 3 && f.app.snapshot().captions.selected == selected,
          "final before Drained, history and cursor survive rollover");
}

void wakeAndExit()
{
    Fixture f;
    auto r = f.start();
    f.send(Resume{});
    check(!f.app.snapshot().run && !f.app.snapshot().desktopAvailable, "wake alone revokes stale desktop");
    f.send(DesktopAvailable{true});
    check(f.count<PrepareRoute>() == 1, "old resources still in flight");
    f.release(r);
    auto next = *f.app.snapshot().run;
    check(next.session == r.session && next.generation != r.generation, "new run resumes same configuration");
    f.send(Failed{next,WaitReason::Network});
    auto timer = std::get<ScheduleRetry>(f.effects.back());
    f.send(Visibility{false});
    f.now += 10s;
    f.send(RetryDue{timer.session,timer.token});
    f.send(ConditionChanged{WaitReason::Network});
    f.release(next);
    check(f.count<PrepareRoute>() == 2 && !f.app.snapshot().visible, "hidden desktop ignores stale timer");
    f.send(Exit{});
    f.send(SettingsCommitted{5,5,f.settings});
    check(f.count<SaveSettled>() == 1, "exit settles accepted file transaction");
    f.send(Visibility{true});
    f.send(DesktopAvailable{true});
    check(f.app.snapshot().phase == Phase::Exiting && f.app.snapshot().revision == 0,
          "exit cannot publish late file receipt or prepare work");
}

void orderedDrafts()
{
    Fixture f;
    auto r = f.start();
    auto& b = f.app.inbox();
    b.publish(Open{{r,1},{1,48000,0},"ja"});
    b.publish(Draft{{r,1},1,"previous"});
    b.publish(Draft{{r,1},2,std::string(1, static_cast<char>(0xff))});
    f.pump();
    auto view = f.app.snapshot().captions;
    check(view.main && view.main->text == "previous", "invalid revision cannot erase a queued valid draft");
    b.publish(Draft{{r,1},2,"valid"});
    b.publish(Draft{{r,1},3,std::string(maxCaptionTextBytes+1,'x')});
    b.publish(Draft{{r,1},4,"too late"});
    f.pump();
    check(f.app.snapshot().captions.main->text == "valid", "oversize freezes last valid draft");
}

void concurrentStop()
{
    Fixture f;
    auto r = f.start();
    auto& b = f.app.inbox();
    std::barrier ready(3);
    std::atomic_bool stopped{};
    std::atomic_int invalid{}, afterStop{};
    auto producer = [&](bool capture) {
        auto initiate = [&]{ if (stopped.load()) ++invalid; };
        auto attempt = [&]{
            if (capture) return b.publishCapture(r,{1,48000,7},initiate);
            return b.initiateAudio(r,initiate);
        };
        attempt();
        ready.arrive_and_wait();
        while (!stopped.load()) attempt();
        for (int i = 0; i < 100; ++i) if (attempt()) ++afterStop;
    };
    std::jthread capture(producer,true), route(producer,false);
    ready.arrive_and_wait();
    f.send(DesktopAvailable{false});
    stopped = true;
    capture.join();
    route.join();
    check(invalid == 0 && afterStop == 0, "publishing and initiating serialize with revoke");
}

void captureGapFreeze()
{
    Fixture f;
    const auto run = f.start();
    auto& inbox = f.app.inbox();
    check(inbox.acceptingCapture(run), "active generation accepts driver reads");
    f.switchLanguage(1,"en");
    check(!inbox.publishCaptureGap({run,{},GapReason::InputDiscontinuity}), "late driver gap must preserve frozen input");
    check(!inbox.acceptingCapture(run), "freeze blocks driver reads");
    check(inbox.captureEnd(run,[](auto cutoff){ check(!cutoff, "no admitted frames"); }), "drain survives late gap");
    Fixture active;
    const auto other = active.start();
    auto& stream = active.app.inbox();
    check(stream.publishCaptureGap({other,{},GapReason::InputDiscontinuity}), "active gap closes stream");
    check(!stream.acceptingCapture(other), "gap closes data admission");
    check(!stream.publishCaptureGap({other,{},GapReason::InputDiscontinuity}), "one gap per generation");
}

void captureStartRace()
{
    Fixture f;
    auto r = f.start();
    auto& b = f.app.inbox();
    std::latch inBoundary(1), enterDriver(1), hiding(1), completeLater(1);
    std::atomic_int starts = 0;
    auto endpoint = std::async(std::launch::async,[&]{
        bool allowed = b.initiateCaptureStart(r,[&]{
            inBoundary.count_down();
            enterDriver.wait();
            ++starts;
        });
        completeLater.wait();
        return allowed;
    });
    inBoundary.wait();
    auto ui = std::async(std::launch::async,[&]{
        hiding.count_down();
        f.send(Visibility{false});
        return starts.load();
    });
    hiding.wait();
    const bool hideReturnedEarly = ui.wait_for(100ms) == std::future_status::ready;
    enterDriver.count_down();
    const bool uiReturned = ui.wait_for(2s) == std::future_status::ready;
    completeLater.count_down();
    const auto whenHidden = ui.get();
    check(endpoint.get() && !hideReturnedEarly && whenHidden == 1, "hide cannot precede an admitted driver initiation");
    check(uiReturned, "hide does not wait for later completion");
    check(!b.initiateCaptureStart(r,[&]{ ++starts; }) && starts == 1, "hidden endpoint cannot initiate");

    Fixture other;
    auto old = other.start();
    other.send(Visibility{false});
    check(!other.app.inbox().initiateCaptureStart(old,[&]{ ++starts; }) && starts == 1,
          "revoke winning before start prevents actual driver entry");
}

void drainCooldown()
{
    for (bool timerFirst : {false,true}) {
        for (Route target : {Route::CloudRealtime,Route::Local}) {
            Fixture f;
            f.settings.route = Route::CloudFile;
            f.settings.cloudKey = "fixture";
            auto old = f.start();
            auto& b = f.app.inbox();
            f.settings.route = target;
            f.send(SettingsCommitted{1,1,f.settings});
            f.now += 1900ms;
            b.publish(Open{{old,1},{1,48000,0},"ja"});
            b.publish(Final{{old,1},{1,48000,0,5},"before cutoff"});
            f.now += 200ms;
            if (timerFirst) b.checkDeadline(old);
            const auto permitted = f.now + 60s;
            b.post(Failed{old,WaitReason::Network,permitted});
            check(!b.initiateAudio(old,[]{}) && !b.publish(Open{{old,2},{1,48000,5},"ja"}),
                  "failure metadata never reopens expired audio or result admission");
            f.pump();
            check(f.app.history().entries().size() == 1 &&
                  f.app.history().entries().back().originalUtf8 == "before cutoff", "early final survives expiry");
            b.post(Failed{old,WaitReason::Network,permitted+60s});
            f.release(old);
            check(f.app.snapshot().route == target && f.app.snapshot().session != old.session,
                  "expired cloud generation promotes selected target");
            if (target == Route::CloudRealtime) {
                check(f.count<PrepareRoute>() == 1 && f.app.snapshot().wait == WaitReason::Network,
                      "expired cloud fault delays cloud target until Retry-After");
                auto timer = std::get<ScheduleRetry>(f.effects.back());
                check(timer.due == permitted, "stale old failure cannot extend Retry-After");
                f.send(RetryDue{timer.session,timer.token});
                check(f.count<PrepareRoute>() == 1, "early timer cannot prepare cloud target");
                f.now = permitted;
                f.send(RetryDue{timer.session,timer.token});
            }
            check(f.count<PrepareRoute>() == 2 && f.app.snapshot().phase == Phase::Preparing,
                  "local target starts immediately and cloud starts at cooldown");
        }
    }
}

void workerFault()
{
    Fixture f;
    auto r = f.start();
    auto& b = f.app.inbox();
    b.post(Failed{{r.session,r.generation+1},WaitReason::Configuration});
    check(b.initiateAudio(r,[]{}), "stale failure leaves current admission open");
    f.pump();
    b.publish(Open{{r,1},{1,48000,0},"ja"});
    b.publish(Final{{r,1},{1,48000,0,10},"admitted"});
    for (std::size_t i = 2; i < ResultInbox::eventLimit; ++i)
        b.post(RouteReady{r});

    std::latch posting(1);
    auto fault = std::async(std::launch::async,[&]{
        posting.count_down();
        b.post(Failed{r,WaitReason::Model});
        b.post(Failed{r,WaitReason::Network});
    });
    posting.wait();
    const bool published = fault.wait_for(1s) == std::future_status::ready;
    if (!published) f.pump(); // Unblock the producer when running against the broken implementation.
    fault.get();
    const bool admittedWrite = b.initiateAudio(r,[]{});
    const bool admittedCapture = b.publishCapture(r,{1,48000,11},[]{});
    check(published, "worker failure and duplicate bypass saturated ordinary queue");
    check(!admittedWrite && !admittedCapture && !b.publish(Draft{{r,1},1,"late"}),
          "fault publication synchronously closes audio and results");
    auto release = std::async(std::launch::async,[&]{ b.post(Released{r,Owner::Route}); });
    for (std::size_t i = 0; i <= ResultInbox::eventLimit/ResultInbox::batchLimit; ++i) f.pump();
    release.get();
    f.pump();
    check(f.app.history().entries().size() == 1 && f.app.history().entries().front().originalUtf8 == "admitted",
          "admitted final precedes failure settlement");
    check(f.app.snapshot().wait == WaitReason::Model && f.count<CancelRun>() == 1
          && f.app.snapshot().outstandingOwners == 2, "first failure and physical release each settle once");
}

void partialPrepare()
{
    Fixture f;
    auto r = f.prepare();
    auto& b = f.app.inbox();
    check(b.initiatePreparation(r,[]{}), "live generation may initiate prepare operations");
    check(!b.initiateCaptureStart(r,[]{}) && !b.initiateAudio(r,[]{}), "prepare cannot start capture or write audio");
    f.send(RouteReady{r});
    f.send(EndpointReady{r,{9,48000,2,SampleEncoding::Float,32,32,3,8}});
    f.send(Failed{r,WaitReason::Model});
    check(!b.initiatePreparation(r,[]{}) && f.count<StartCapture>() == 0, "partial failure revokes queued preparation");
    f.release(r);
    f.send(ConditionChanged{WaitReason::Model,"other"});
    check(f.count<PrepareRoute>() == 1, "other model installation ignored");
    f.send(ConditionChanged{WaitReason::Model,f.settings.localModel});
    check(f.count<PrepareRoute>() == 2 && f.app.snapshot().run != r, "selected model installation resumes");
}

void eventLimit()
{
    Fixture f;
    auto r = f.start();
    auto& b = f.app.inbox();
    for (std::uint64_t i = 1; i <= ResultInbox::eventLimit/2; ++i) {
        check(b.publish(Open{{r,i},{1,48000,i},"ja"}), "256 ordered events fit");
        check(b.publish(Final{{r,i},{1,48000,i,i+1},"ok"}), "reserved terminal fits");
    }
    check(!b.publish(Open{{r,129},{1,48000,129},"ja"}), "257th event interrupts");
    for (std::size_t n = 0; n <= ResultInbox::eventLimit/ResultInbox::batchLimit; ++n) f.pump();
    check(f.app.snapshot().wait == WaitReason::Stream, "overflow delivered after accepted terminals");
    check(f.app.history().entries().back().origin.seq == 128, "no holes from saturation");
}

void capacity()
{
    Fixture f;
    auto r = f.start();
    auto& b = f.app.inbox();
    for (std::uint64_t i = 1; i <= maxPendingCaptionTurns; ++i) {
        check(b.publish(Open{{r,i},{1,48000,i},"ja"}), "64 turns fit");
        for (std::uint64_t v = 1; v <= 5; ++v)
            check(b.publish(Draft{{r,i},v,"draft"}), "draft revisions coalesce");
    }
    check(f.wakes == 1, "at most one pending UI wake");
    check(!b.publish(Open{{r,65},{1,48000,65},"ja"}), "65th unresolved turn faults generation");
    check(!b.initiateAudio(r,[]{}), "overflow revokes writes immediately");
    f.pump();
    check(f.wakes == 2 && f.app.snapshot().run == r, "bounded batch schedules continuation");
    while (f.app.snapshot().run == r) f.pump();
    check(f.app.snapshot().wait == WaitReason::Stream, "reserved failure delivered");
}
}

int main(int argc,char** argv)
{
    try {
        const std::string name = argc > 1 ? argv[1] : "";
        if (name == "readiness") readiness();
        else if (name == "link_clock") linkReceiptClock();
        else if (name == "deadline") deadline();
        else if (name == "pause_drain") pauseAndDrain();
        else if (name == "settings_recovery") settingsAndRecovery();
        else if (name == "capacity") capacity();
        else if (name == "event_limit") eventLimit();
        else if (name == "tail_history") tailAndHistory();
        else if (name == "wake_exit") wakeAndExit();
        else if (name == "concurrent_stop") concurrentStop();
        else if (name == "partial_prepare") partialPrepare();
        else if (name == "capture_gap_freeze") captureGapFreeze();
        else if (name == "capture_start_race") captureStartRace();
        else if (name == "worker_fault") workerFault();
        else if (name == "drain_cooldown") drainCooldown();
        else if (name == "ordered_drafts") orderedDrafts();
        else throw std::runtime_error("unknown replay");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
