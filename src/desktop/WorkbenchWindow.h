#pragma once

namespace myasr::resources {
class SettingsStore;
class ModelStore;
}

namespace myasr::desktop {
class AppComposition;
class OcrController;

// Register the workbench without constructing a window or a QML engine.
void installWorkbench(AppComposition&, resources::SettingsStore&,
                      resources::ModelStore* models = nullptr, OcrController* ocr = nullptr);
}
