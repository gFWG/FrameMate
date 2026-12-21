#pragma once
#include "ocr/OcrEngine.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <windows.h>

namespace myasr::ocr {
// Windows can supply an older onnxruntime.dll from System32 if the local
// copy is missing. Both the package probe and live OCR require our own copy.
inline HMODULE loadEngineModule() {
    const QDir app(QCoreApplication::applicationDirPath());
    if (!QFileInfo(app.filePath("onnxruntime.dll")).isFile()) return nullptr;
    const auto file=QDir::toNativeSeparators(app.filePath("myasr_ocr_engine.dll")).toStdWString();
    return LoadLibraryExW(file.c_str(),nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
}

inline bool verifyEngineModule(HMODULE module) {
    if (!module || !GetProcAddress(module, createEngineSymbol)) return false;
    using SelfTest = bool (*)() noexcept;
    const auto selfTest = reinterpret_cast<SelfTest>(GetProcAddress(module, "myasrOcrSelfTest"));
    return selfTest && selfTest();
}
}
