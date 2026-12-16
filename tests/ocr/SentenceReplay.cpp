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
    gate.observe(origin, true);
    gate.observe(origin + 100ms, true);
    gate.observe(origin + 200ms, true);
    check(!gate.takeReady(origin + 449ms), "must wait until the stability deadline");
    auto first = gate.takeReady(origin + 450ms);
    check(first.has_value(), "last frame must become ready without another frame");
    check(!gate.takeReady(origin + 451ms), "only one task may be in flight");
    check(gate.complete(*first), "current result must be accepted");
    gate.observe(origin + 451ms, false);
    check(!gate.takeReady(origin + 60s), "unchanged sentence must not be retried");
    gate.observe(origin + 61s, true);
    check(!gate.takeReady(origin + 61s + 249ms), "new sentence must wait for stability");
    auto second = gate.takeReady(origin + 61s + 250ms);
    check(second && second->revision != first->revision, "edited sentence needs a new revision");
    check(gate.complete(*second), "second task must settle");
    gate.confirm();
    auto retry = gate.takeReady(origin + 61s + 750ms);
    check(retry && gate.complete(*retry), "minor edits need confirmation even on a static final frame");
    check(!gate.takeReady(origin + 120s), "no further polling after confirmation");
}

void motion() {
    SentenceGate gate;
    gate.beginRun();
    for (int i = 0; i < 10; ++i) {
        const auto start = origin + i * 500ms;
        for (int j = 0; j < 500; j += 65) {
            gate.observe(start + j * 1ms, true);
            check(!gate.takeReady(start + j * 1ms), "unexpected extra recognition");
        }
        const auto ticket = gate.takeReady(start + 500ms);
        check(ticket && gate.complete(*ticket), "continuous changes must not starve recognition");
    }
    gate.observe(origin + 5100ms, true);
    check(gate.deadline() == origin + 5350ms, "quiet tail must settle without another frame");
    auto last = gate.takeReady(origin + 5350ms);
    check(last && gate.complete(*last) && !gate.deadline(), "quiet tail must stop polling");
}

void stale() {
    SentenceGate gate;
    gate.beginRun();
    gate.observe(origin, true);
    auto first = gate.takeReady(origin + 250ms);
    check(first.has_value(), "initial task missing");
    gate.observe(origin + 300ms, true);
    gate.observe(origin + 400ms, true);
    gate.observe(origin + 500ms, true);
    check(!gate.takeReady(origin + 750ms), "worker must not start a second task while busy");
    check(!gate.deadline(), "busy worker must not trigger a timer loop");
    check(gate.complete(*first), "background motion must not invalidate a running task");
    gate.observe(origin + 760ms, true);
    check(gate.deadline() == origin + 750ms, "overdue request must not be delayed again");
    auto latest = gate.takeReady(origin + 760ms);
    check(latest && latest->revision != first->revision, "only newest frame is pending");
    check(!gate.complete(*first), "duplicate completion must not release a different task");
    gate.stop();
    gate.beginRun();
    gate.observe(origin + 1060ms, true);
    check(!gate.takeReady(origin + 2s), "new run must wait until old native call returned");
    check(!gate.complete(*latest), "old run completion must be rejected");
    auto current = gate.takeReady(origin + 2s);
    check(current && current->run != latest->run, "new run should proceed after old return");
    check(gate.complete(*current), "new run should accept its own result");
    gate.stop();
    gate.observe(origin + 3s, true);
    check(!gate.takeReady(origin + 4s), "stopped gate must not schedule");
}

void refresh() {
    SentenceGate gate;
    check(!gate.refresh(origin), "stopped gate must ignore refresh");
    gate.beginRun();
    check(!gate.refresh(origin), "refresh requires a captured frame");
    gate.observe(origin, true);
    auto first = gate.takeReady(origin + 250ms);
    check(first && gate.complete(*first), "initial recognition failed");
    check(gate.refresh(origin + 300ms), "refresh should accept unchanged frame");
    auto second = gate.takeReady(origin + 300ms);
    check(second && second->revision != first->revision, "refresh must schedule immediately");
    check(gate.refresh(origin + 301ms), "refresh should queue behind running inference");
    gate.observe(origin + 302ms, true);
    check(!gate.complete(*second), "refresh must reject an older in-flight result");
    auto third = gate.takeReady(origin + 303ms);
    check(third && third->revision != second->revision, "queued refresh must run after completion");
    gate.stop();
    check(!gate.complete(*third), "refresh cannot publish after stop");
}
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    if (std::string_view(argv[1]) == "stability") stability();
    else if (std::string_view(argv[1]) == "stale") stale();
    else if (std::string_view(argv[1]) == "refresh") refresh();
    else if (std::string_view(argv[1]) == "motion") motion();
    else return 2;
    return 0;
}
