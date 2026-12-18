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
static_assert(SentenceGate::launchDelay == 75ms);
static_assert(SentenceGate::probeInterval == 250ms);
static_assert(SentenceGate::steadyInterval == 500ms);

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
    gate.observe(origin + 50ms, true);
    gate.observe(origin + 100ms, true);
    check(!gate.takeReady(origin + 174ms), "must wait until launch delay");
    const auto first = gate.takeReady(origin + 175ms);
    check(first == SentenceGate::Ticket{1, 1, origin + 175ms, origin + 100ms},
          "ticket must record run, revision, submission and frame change");
    check(!gate.takeReady(origin + 176ms), "only one task may be in flight");
    check(gate.complete(*first), "current result must be accepted");
    gate.observe(origin + 176ms, false);
    check(!gate.takeReady(origin + 423ms), "unchanged sentence must not be retried");

    gate.confirm();
    check(!gate.takeReady(origin + 424ms), "compatibility confirmation must wait for the probe limit");
    const auto retry = gate.takeReady(origin + 425ms);
    check(retry && gate.complete(*retry), "compatibility confirmation must run on a quiet frame");
    check(!gate.deadline(), "confirmation must run once");
}

void motion() {
    SentenceGate gate;
    gate.beginRun();
    TimePoint cursor = origin;
    for (int i = 0; i < 6; ++i) {
        for (int ms = 0; ms < 250; ms += 65) {
            gate.observe(cursor + ms * 1ms, true, false);
            check(!gate.takeReady(cursor + ms * 1ms), "unexpected extra probe recognition");
        }
        cursor += 250ms;
        const auto ticket = gate.takeReady(cursor);
        check(ticket && gate.complete(*ticket), "continuous changes must probe at 250ms");
    }
    const auto tail = cursor + 40ms;
    gate.observe(tail, true, false);
    check(gate.deadline() == tail + 75ms, "quiet typing tail must launch 75ms after the final change");
    const auto last = gate.takeReady(tail + 75ms);
    check(last && gate.complete(*last) && !gate.deadline(), "quiet tail must stop polling");
}

void steadyMotion() {
    SentenceGate gate;
    gate.beginRun();
    gate.observe(origin, true);
    const auto first = gate.takeReady(origin + 75ms);
    check(first && gate.complete(*first), "initial recognition missing");
    gate.setSteady(true, origin + 160ms);

    gate.observe(origin + 175ms, true, true);
    gate.setSteady(false, origin + 180ms);
    check(gate.deadline() == origin + 250ms, "probe mode must reclamp queued work immediately");
    gate.setSteady(true, origin + 181ms);
    check(gate.deadline() == origin + 575ms, "steady mode must throttle queued work immediately");
    for (int ms = 275; ms <= 475; ms += 100) {
        gate.observe(origin + ms * 1ms, true, true);
        check(!gate.takeReady(origin + ms * 1ms + 75ms), "intermittent motion must respect the steady throttle");
    }
    const auto steady = gate.takeReady(origin + 575ms);
    check(steady && gate.complete(*steady), "steady recognition must run at 500ms");

    gate.observe(origin + 675ms, true, true);
    gate.onDialogueCleared(origin + 700ms);
    gate.observe(origin + 700ms, true, false);
    check(gate.deadline() == origin + 775ms, "clearing dialogue must restore a 75ms launch");
    const auto afterClear = gate.takeReady(origin + 775ms);
    check(afterClear && gate.complete(*afterClear), "new dialogue must get a fast launch");

    gate.setSteady(true, origin + 900ms);
    gate.observe(origin + 10s, true, true);
    check(gate.deadline() == origin + 10s + 75ms, "steady mode must launch quickly after a long quiet period");
}

void followUp() {
    SentenceGate gate;
    gate.beginRun();
    gate.observe(origin, true);
    const auto first = gate.takeReady(origin + 75ms);
    check(first && gate.complete(*first), "initial recognition missing");
    gate.setSteady(true, origin + 160ms);
    gate.observe(origin + 175ms, true, true);
    gate.requestFollowUp(origin + 180ms, 120ms);
    gate.requestFollowUp(origin + 200ms, 120ms);
    gate.observe(origin + 275ms, true, true);
    check(gate.deadline() == origin + 300ms, "explicit follow-up must override the steady throttle");
    gate.requestFollowUp(origin + 280ms, 50ms);
    const auto retry = gate.takeReady(origin + 300ms);
    check(retry && gate.complete(*retry) && !gate.deadline(), "follow-up must run once at the earliest deadline");

    gate.observe(origin + 400ms, true, true);
    gate.requestFollowUp(origin + 790ms, 120ms);
    check(gate.deadline() == origin + 800ms, "follow-up must preserve earlier observation work");
}

void stale() {
    SentenceGate gate;
    gate.beginRun();
    gate.observe(origin, true);
    const auto first = gate.takeReady(origin + 75ms);
    check(first.has_value(), "initial task missing");
    gate.observe(origin + 125ms, true);
    gate.observe(origin + 185ms, true);
    gate.observe(origin + 245ms, true);
    gate.observe(origin + 305ms, true);
    check(!gate.takeReady(origin + 375ms), "worker must not start a second task while busy");
    check(!gate.deadline(), "busy worker must not trigger a timer loop");
    check(gate.complete(*first), "background motion must not invalidate a running task");
    gate.observe(origin + 385ms, true);
    check(gate.deadline() == origin + 325ms, "overdue request must not be delayed again");
    const auto latest = gate.takeReady(origin + 385ms);
    check(latest && latest->revision != first->revision, "only newest frame is pending");
    check(!gate.complete(*first), "duplicate completion must not release a different task");

    gate.stop();
    gate.beginRun();
    gate.observe(origin + 1060ms, true);
    check(!gate.takeReady(origin + 2s), "new run must wait until old native call returned");
    check(!gate.complete(*latest), "old run completion must be rejected");
    const auto current = gate.takeReady(origin + 2s);
    check(current && current->run != latest->run, "new run should proceed after old return");
    check(gate.complete(*current), "new run should accept its own result");
    gate.stop();
    gate.observe(origin + 3s, true);
    gate.requestFollowUp(origin + 3s, 120ms);
    check(!gate.takeReady(origin + 4s), "stopped gate must not schedule");
}

void refresh() {
    SentenceGate gate;
    check(!gate.refresh(origin), "stopped gate must ignore refresh");
    gate.beginRun();
    check(!gate.refresh(origin), "refresh requires a captured frame");
    gate.observe(origin, true);
    const auto first = gate.takeReady(origin + 75ms);
    check(first && gate.complete(*first), "initial recognition failed");
    check(gate.refresh(origin + 100ms), "refresh should accept unchanged frame");
    const auto second = gate.takeReady(origin + 100ms);
    check(second && second->run != first->run && second->revision != first->revision &&
          second->submitted == origin + 100ms && second->frameChanged == origin,
          "refresh must schedule a new run immediately for the same frame");
    check(gate.refresh(origin + 101ms), "refresh should queue behind running inference");
    gate.observe(origin + 102ms, true);
    check(!gate.complete(*second), "refresh must reject an older in-flight result");
    const auto third = gate.takeReady(origin + 103ms);
    check(third && third->run != second->run && third->revision != second->revision &&
          third->frameChanged == origin + 102ms,
          "queued refresh must use the latest change after the old worker returns");
    gate.stop();
    check(!gate.complete(*third), "refresh cannot publish after stop");
}
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string_view test(argv[1]);
    if (test == "stability") stability();
    else if (test == "stale") stale();
    else if (test == "refresh") refresh();
    else if (test == "motion") {
        motion();
        steadyMotion();
        followUp();
    } else {
        return 2;
    }
    return 0;
}
