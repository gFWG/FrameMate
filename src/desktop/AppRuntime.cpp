#include "desktop/AppRuntime.h"
#include <QDir>
#include <QNetworkInformation>

namespace myasr::desktop {
AppRuntime::AppRuntime(QString directory,bool writable,std::unique_ptr<net::Transport> transport,RuntimeOptions options)
    : transport_(std::move(transport)),
      diagnostics_(writable ? std::make_unique<resources::Diagnostics>(QDir(directory).filePath("logs")) : nullptr),
      composition_({},std::move(options.clock),std::move(options.desktop),std::move(options.analyze)),
      models_(writable ? std::make_unique<resources::ModelStore>(directory,*transport_,std::move(options.catalog)) : nullptr),
      settings_(composition_,QDir(directory).filePath("settings.json"),writable,std::move(options.validateDictionary)) {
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
    if(!composition_.start(false) || !settings_.installForm(models_.get())) return false;
    settings_.load();
    return true;
}
}
