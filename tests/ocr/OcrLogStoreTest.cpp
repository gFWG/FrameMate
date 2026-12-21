#include "resources/OcrLogStore.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <cstdlib>
#include <iostream>
#include <windows.h>

using namespace myasr::resources;

namespace {
void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

OcrLogEntry sample(qint64 timestamp, int elapsed, int detected = 3) {
    return {timestamp, "warning", "ocr", "partial_kept", {},
            QStringLiteral("roi=640x160 detected=%1 kept=1 skipped=%2 reasons=clipped,partial_punctuation "
                           "detMin=0.470 recMin=0.820 elapsedMs=%3").arg(detected).arg(detected - 1).arg(elapsed)};
}

void memoryOnly() {
    OcrLogStore store;
    int changes = 0;
    QObject::connect(&store, &OcrLogStore::changed, [&] { ++changes; });
    store.record(sample(10, 40));
    store.record(sample(20, 47));
    check(store.logDirectory().isEmpty() && store.entries().size() == 1 &&
              store.entries().back().repeatCount == 2 && store.entries().back().timestampMs == 20 &&
              store.entries().back().detail.endsWith("elapsedMs=47"),
          "elapsed time must not split repeats, and the latest timestamp and duration must win");
    for (int i = 0; i < 502; ++i) store.record(sample(100 + i, i, i + 4));
    check(changes == 504 && store.entries().size() == 500 &&
              store.entries().front().timestampMs == 102 && store.entries().back().repeatCount == 1,
          "memory ring must evict only the oldest entries");
    check(store.clear() && store.entries().empty() && changes == 505,
          "clear must empty memory and notify readers");
}

void persistence() {
    QTemporaryDir directory;
    check(directory.isValid(), "temporary log directory unavailable");
    const auto current = directory.filePath("ocr-events.jsonl");
    const auto previous = directory.filePath("ocr-events.1.jsonl");
    {
        OcrLogStore store;
        store.setDirectory(directory.path());
        for (int i = 0; i < 4000; ++i) store.record(sample(1000 + i, i, i + 3));
        store.record(sample(5010, 4000, 4002));
        store.record(sample(5030, 4001, 4002));
    }
    check(QFileInfo(current).size() > 0 && QFileInfo(current).size() <= 1024 * 1024 &&
              QFileInfo(previous).size() > 0 && QFileInfo(previous).size() <= 1024 * 1024,
          "both log generations must fit the disk limit");
    {
        OcrLogStore store;
        store.setDirectory(directory.path());
        check(store.entries().size() == 500 && store.entries().front().timestampMs == 4500 &&
                  store.entries().back().timestampMs == 5030 && store.entries().back().repeatCount == 3 &&
                  store.entries().back().detail.endsWith("elapsedMs=4001"),
              "load newest 500 entries and accurately restore collapsed repeats");
        store.record(sample(5050, 4002, 4002));
        store.record({5060, "info", "refresh", "refresh_requested", "PRIVATE_TITLE", "x=132 y=428 PRIVATE_DIALOGUE"});
        store.record({5070, "warning", "ocr", "PRIVATE_REASON", {}, {}});
        const auto all = store.formatPlainText("all");
        check(all.contains("手动刷新") && all.contains("×4") && !all.contains("PRIVATE") && !all.contains("x=132"),
              "clipboard format must contain metadata and exclude arbitrary payloads");
        check(!store.formatPlainText("issues").contains("refresh_requested") &&
                  !store.formatPlainText("ocr").contains("refresh_requested") &&
                  store.formatPlainText("ocr").contains("elapsedMs=4002"),
              "clipboard issue and OCR filters");
    }
    {
        QFile file(current);
        check(file.open(QIODevice::ReadOnly) && !file.readAll().contains("PRIVATE"),
              "disk must exclude arbitrary summaries, metadata and codes");
    }
    OcrLogStore reload;
    reload.setDirectory(directory.path());
    const auto& entries = reload.entries();
    check(entries.size() == 500 && entries.back().reason == "refresh_requested" &&
              entries[498].repeatCount == 4 && entries[498].timestampMs == 5050,
          "repeating a reloaded tail must replace its JSONL record");
    const auto lock = CreateFileW(reinterpret_cast<LPCWSTR>(previous.utf16()), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
    check(lock != INVALID_HANDLE_VALUE, "could not lock previous log against deletion");
    const bool clearedWhileLocked = reload.clear();
    const bool previousRemains = QFile::exists(previous);
    CloseHandle(lock);
    check(!clearedWhileLocked && previousRemains && !QFile::exists(current),
          "clear must report the locked generation and still remove the other");
    check(reload.clear() && entries.empty() && !QFile::exists(current) && !QFile::exists(previous),
          "clear must remove both JSONL generations");
}
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    memoryOnly();
    persistence();
}
