#pragma once
#include "desktop/AppComposition.h"
#include "resources/Diagnostics.h"
#include "resources/ModelStore.h"
#include "resources/SettingsStore.h"

namespace myasr::desktop {
// Production and offline replays share every owner above the native device,
// decoder and transport boundaries. Declaration order also defines teardown.
struct RuntimeOptions {
    CaptureFactory capture;
    local::EngineFactory decoder = local::whisperEngine;
    DesktopQuery desktop;
    lexicon::LexiconAnalyze analyze;
    QList<resources::ModelSpec> catalog = resources::modelCatalog();
    Clock clock = std::chrono::steady_clock::now;
    resources::ValidateDictionary validateDictionary;
};
class AppRuntime {
public:
    AppRuntime(QString directory,bool writable,std::unique_ptr<net::Transport>,RuntimeOptions = {});
    ~AppRuntime();
    bool start();
    AppComposition& app() { return composition_; }
    resources::SettingsStore& settings() { return settings_; }
    resources::ModelStore* models() { return models_.get(); }
private:
    std::unique_ptr<net::Transport> transport_;
    std::unique_ptr<resources::Diagnostics> diagnostics_;
    AppComposition composition_;
    std::unique_ptr<resources::ModelStore> models_;
    resources::SettingsStore settings_;
    bool started_{},repairShown_{},modeRestored_{};
};
}
