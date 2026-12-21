#include "desktop/AppRuntime.h"
#include "desktop/DesktopViewModel.h"
#include "desktop/OcrController.h"
#include "desktop/WorkbenchWindow.h"
#include <QDir>
#include <QNetworkInformation>

namespace myasr::desktop {
AppRuntime::AppRuntime(QString directory,bool writable,std::unique_ptr<net::Transport> transport,RuntimeOptions options)
    : transport_(std::move(transport)),
      diagnostics_(writable ? std::make_unique<resources::Diagnostics>(QDir(directory).filePath("logs")) : nullptr),
      composition_({},std::move(options.clock),std::move(options.desktop),std::move(options.analyze)),
      models_(writable ? std::make_unique<resources::ModelStore>(directory,*transport_,std::move(options.catalog)) : nullptr),
      settings_(composition_,QDir(directory).filePath("settings.json"),writable,std::move(options.validateDictionary)) {
    if (writable) composition_.ocr().setLogDirectory(QDir(directory).filePath("logs"));
    if(QNetworkInformation::loadDefaultBackend()) {
        auto* network=QNetworkInformation::instance();
        using Reachability=QNetworkInformation::Reachability;
        QObject::connect(network,&QNetworkInformation::reachabilityChanged,&composition_,
            [this,wasOnline=network->reachability()==Reachability::Online](Reachability state) mutable {
                const bool online=state==Reachability::Online;
                const bool restored=online && !wasOnline;
                wasOnline=online;
                if(restored) composition_.dispatch(ConditionChanged{WaitReason::Network});
            });
    }
    if(diagnostics_) composition_.inbox().setMetrics(*diagnostics_);
    composition_.installRoutes(*transport_,std::move(options.capture),std::move(options.decoder));
    composition_.setModelStore(models_.get());
    composition_.setFinalCleanup([wire=transport_.get(),log=diagnostics_.get()]{
        wire->shutdown();
        if(log) log->finish();
    });
}
AppRuntime::~AppRuntime() {
    // Settings, models, diagnostics and transport must still exist for receipts
    // queued to the composition when the caller ends this scope early.
    composition_.finishBeforeDestruction();
}
bool AppRuntime::start() {
    if (started_) return true;
    // No endpoint or cloud preparation before both file and session receipts.
    composition_.deferVoice();
    auto& ocr=composition_.ocr();
    if(!composition_.start(false)) return false;
    installWorkbench(composition_, settings_, models_.get(), &ocr);
    started_=true;
    QObject::connect(&ocr,&OcrController::modeChanged,&settings_,[this](bool enabled){
        settings_.saveMode(enabled ? "ocr" : "voice");
    });
    QObject::connect(&settings_,&resources::SettingsStore::saved,&ocr,[this]{
        composition_.ocr().setStyle(settings_.values());
    });
    QObject::connect(&settings_,&resources::SettingsStore::changed,&composition_,[this]{
        if (modeRestored_) return;
        if (composition_.snapshot().phase==core::Phase::Exiting) return;
        if (settings_.needsRepair()) {
            if (!repairShown_) {
                repairShown_=true;
                composition_.desktop().command(DesktopViewModel::Settings);
            }
            return;
        }
        if (!settings_.ready() || !composition_.snapshot().loaded) return;
        modeRestored_=true;
        const auto values=settings_.values();
        composition_.ocr().setStyle(values);
        composition_.restoreMode(values.value("display.mode").toString()=="ocr");
    });
    settings_.load();
    return true;
}
}
