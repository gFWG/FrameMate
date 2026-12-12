#include "ocr/SentenceGate.h"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string_view>

using namespace std::chrono_literals;
using myasr::ocr::SentenceGate;

namespace {
using TimePoint = SentenceGate::TimePoint;
const TimePoint origin{};

void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

void stability() {
    SentenceGate gate;
    gate.beginRun();
    check(gate.observe(origin, true), "first frame must invalidate previous display");
    check(gate.observe(origin + 100ms, true), "second edit must invalidate display");
    check(gate.observe(origin + 200ms, true), "third edit must invalidate display");
    check(!gate.takeReady(origin + 449ms), "must wait until the stability deadline");
    auto first = gate.takeReady(origin + 450ms);
    check(first.has_value(), "last frame must become ready without another frame");
    check(!gate.takeReady(origin + 451ms), "only one task may be in flight");
    check(gate.complete(*first, true), "current successful result must be accepted");
    check(gate.hasResult(), "successful current sentence must be available");
    check(!gate.observe(origin + 451ms, false), "background-only changes must not invalidate");
    check(!gate.takeReady(origin + 60s), "unchanged sentence must not be retried");
    check(gate.observe(origin + 61s, true), "changing one line invalidates whole sentence");
    check(!gate.hasResult(), "old sentence must disappear immediately");
    check(!gate.takeReady(origin + 61s + 249ms), "new sentence must wait for stability");
    auto second = gate.takeReady(origin + 61s + 250ms);
    check(second && second->revision != first->revision, "edited sentence needs a new revision");
    check(gate.complete(*second, false), "failure of current task is a valid completion");
    check(!gate.hasResult(), "rejected sentence must retain original image");
    check(!gate.takeReady(origin + 120s), "failed sentence must not repeat without change");
}

void stale() {
    SentenceGate gate;
    gate.beginRun();
    gate.observe(origin, true);
    auto old = gate.takeReady(origin + 250ms);
    check(old.has_value(), "initial task missing");
    gate.observe(origin + 300ms, true);
    gate.observe(origin + 400ms, true);
    gate.observe(origin + 500ms, true);
    check(!gate.takeReady(origin + 750ms), "worker must not start a second task while busy");
    check(!gate.deadline(), "busy worker must not trigger a timer loop");
    check(!gate.complete(*old, true), "late task must be discarded");
    check(gate.deadline() == origin + 750ms, "completion must expose latest pending deadline");
    check(!gate.hasResult(), "late task must not flash on screen");
    auto latest = gate.takeReady(origin + 750ms);
    check(latest && latest->revision == old->revision + 3, "only newest stable sentence is pending");
    check(!gate.complete(*old, true), "duplicate completion must not finish a different task");
    check(!gate.takeReady(origin + 751ms), "duplicate completion must not release worker slot");
    gate.setShowContent(false);
    check(gate.complete(*latest, true), "hidden mode must continue to accept current result");
    check(gate.hasResult() && !gate.shouldDisplay(), "hidden mode retains but does not display result");
    gate.setShowContent(true);
    check(gate.shouldDisplay(), "restoring must display current stable result");
    gate.setShowContent(false);
    gate.observe(origin + 800ms, true);
    gate.setShowContent(true);
    check(!gate.shouldDisplay(), "restoring while typing must not show previous sentence");
    auto next = gate.takeReady(origin + 1050ms);
    check(next.has_value(), "latest hidden-mode sentence must be processed");
    gate.stop();
    check(!gate.shouldDisplay(), "stop must clear visible sentence");
    gate.beginRun();
    gate.observe(origin + 1060ms, true);
    check(!gate.takeReady(origin + 2s), "new run must wait until old native call returned");
    check(!gate.complete(*next, true), "old run completion must be rejected");
    auto current = gate.takeReady(origin + 2s);
    check(current && current->run != next->run, "new run should proceed after old return");
    check(gate.complete(*current, true) && gate.shouldDisplay(), "new run should display its own result");
    gate.stop();
    check(!gate.observe(origin + 3s, true), "stopped gate must ignore frames");
    check(!gate.takeReady(origin + 4s), "stopped gate must not schedule");
}

void refresh() {
    SentenceGate gate;
    check(!gate.refresh(origin), "stopped gate must ignore refresh");
    gate.beginRun();
    check(!gate.refresh(origin), "refresh requires a captured frame");
    gate.observe(origin, true);
    auto first = gate.takeReady(origin + 250ms);
    check(first && gate.complete(*first, true), "initial recognition failed");
    check(gate.refresh(origin + 300ms), "refresh should accept unchanged frame");
    check(!gate.hasResult(), "refresh invalidates previous recognition");
    auto second = gate.takeReady(origin + 300ms);
    check(second && second->revision != first->revision, "refresh must schedule immediately");
    check(gate.refresh(origin + 301ms), "refresh should queue behind running inference");
    check(!gate.complete(*second, true), "refresh must reject an older in-flight result");
    auto third = gate.takeReady(origin + 301ms);
    check(third && third->revision != second->revision, "queued refresh must run after completion");
    gate.stop();
    check(!gate.complete(*third, true), "refresh cannot publish after stop");
    check(!gate.refresh(origin + 302ms), "stopped gate must reject refresh");
}
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    if (std::string_view(argv[1]) == "stability") stability();
    else if (std::string_view(argv[1]) == "stale") stale();
    else if (std::string_view(argv[1]) == "refresh") refresh();
    else return 2;
    return 0;
}
