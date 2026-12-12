#include "resources/ThreadReturn.h"
#include "lexicon/LexiconWorker.h"

#include "lexicon/VocabularyIndex.h"
#include <QThread>

using namespace myasr::lexicon;

struct LexiconWorker::Impl {
    struct Engine : QObject {
        QString directory;
        LexiconAnalyze analyzeOverride;
        std::unique_ptr<Tokenizer> tokenizer;

        Analysis run(std::string_view text, const VocabularyIndex& index) {
            if (analyzeOverride) return analyzeOverride(text, index);
            if (!tokenizer) tokenizer = std::make_unique<Tokenizer>(directory);
            return tokenizer->analyze(text, index);
        }
    };

    QThread thread;
    myasr::resources::ThreadReturn nativeReturn{thread};
    bool stopping{},returned{};
    Engine* engine = new Engine;
    Completed completed;

    Impl(QString directory, LexiconAnalyze analyze, Completed done) : completed(std::move(done)) {
        engine->directory = std::move(directory);
        engine->analyzeOverride = std::move(analyze);
        engine->moveToThread(&thread);
        QObject::connect(&thread, &QThread::finished, engine, &QObject::deleteLater);
        thread.start();
    }
    ~Impl() {
        thread.quit();
        thread.wait();
    }
};

LexiconWorker::LexiconWorker(QString directory, LexiconAnalyze analyze, Completed done)
    : d(std::make_unique<Impl>(std::move(directory), std::move(analyze), std::move(done))) {}
LexiconWorker::~LexiconWorker() = default;

bool LexiconWorker::finishShutdown(std::function<void()> returned) {
    if (busy_) return false;
    if (!d->stopping) {
        d->stopping=true;
        connect(&d->thread,&QThread::finished,this,[this,done=std::move(returned)]{
            d->nativeReturn.after(this,[this,done]{d->returned=true;done();});
        },Qt::QueuedConnection);
        d->thread.quit();
    }
    return d->returned;
}
void LexiconWorker::analyze(core::HistoryId id, core::DictVersion version, std::string original,
                           std::shared_ptr<const VocabularyIndex> index) {
    analyzeText(std::move(original),std::move(index),[this,id,version](Analysis result){
        d->completed({id, version, std::move(result.spans)}, std::move(result.resourceError));
    });
}

void LexiconWorker::analyzeText(std::string original, std::shared_ptr<const VocabularyIndex> index,
                                std::function<void(Analysis)> completed) {
    if (busy_) return;
    busy_ = true;
    auto* engine = d->engine;
    QMetaObject::invokeMethod(engine, [this, engine, completed=std::move(completed),
                                       text=std::move(original), index=std::move(index)] {
        Analysis result;
        try {
            result = engine->run(text, *index);
        } catch (...) {
            // Settle unexpected per-sentence failures as an empty result, too.
        }
        QMetaObject::invokeMethod(this, [this, completed, result=std::move(result)]() mutable {
            busy_ = false;
            completed(std::move(result));
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}
