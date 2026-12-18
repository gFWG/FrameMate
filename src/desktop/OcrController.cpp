#include "desktop/OcrController.h"
#include "desktop/OcrOverlayWindow.h"
#include "desktop/DesktopViewModel.h"
#include "ocr/GameCapture.h"
#include "ocr/EngineModule.h"
#include "ocr/DialogueTracker.h"
#include "ocr/SentenceGate.h"
#include "ocr/StrokeChange.h"
#include "resources/ThreadReturn.h"
#include <QTimer>
#include <algorithm>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>
#include <windows.h>

namespace myasr::desktop {
namespace {
using Gate = ocr::SentenceGate;
using Clock = Gate::Clock;
using namespace std::chrono_literals;
constexpr auto stableWindow = 160ms;
constexpr auto fastRecheckDelay = 120ms;

// Only one request can be posted at a time. Load the optional libraries on
// this thread, never through PATH. Keep the module resident until process exit
// since Qt image/character storage can outlive the worker that produced it.
class Inference final : public QObject {
public:
    ocr::Engine* engine() {
        if (!backend_) {
            static std::mutex lock;
            static ocr::CreateEngine create{};
            std::lock_guard guard(lock);
            if (!create) {
                const auto module=ocr::loadEngineModule();
                if (!module) return nullptr;
                create=reinterpret_cast<ocr::CreateEngine>(GetProcAddress(module,"myasrCreateOcr"));
                if (!create) {
                    FreeLibrary(module);
                    return nullptr;
                }
            }
            backend_.reset(create());
        }
        return backend_.get();
    }
private:
    std::unique_ptr<ocr::Engine> backend_;
};

// A slow brightness change can leave identical gradients. Compare samples
// near the repaired strokes to the actual source, never to the painted overlay.
bool backgroundChanged(const QImage& previous,const QImage& next,const QImage& patch) {
    if (previous.size()!=next.size() || patch.size()!=next.size()) return false;
    int differences=0;
    for (int y=1;y<next.height();y+=5) {
        const auto* mask=reinterpret_cast<const QRgb*>(patch.constScanLine(y));
        for (int x=1;x<next.width();x+=5) {
            if (!mask[x]) continue;
            const auto a=previous.pixel(x,y), b=next.pixel(x,y);
            if (std::max({std::abs(qRed(a)-qRed(b)),std::abs(qGreen(a)-qGreen(b)),
                          std::abs(qBlue(a)-qBlue(b))})>18 && ++differences>=12) return true;
        }
    }
    return false;
}

}

struct OcrController::Impl {
    OcrController& q;
    DesktopViewModel& desktop;
    ocr::GameCapture capture;
    std::unique_ptr<OcrOverlayWindow> overlay;
    OcrStyle style;
    QStringList windows;
    QString error;
    bool ready{},mode{},allowed{},paused{},closing{},active{},releasing{},lookingUp{};
    bool show{true},busy{},pendingCalibration{},pendingPicker{},pausedBeforePicking{};
    QThread* thread{};
    Inference* worker{};
    QTimer timer;
    QTimer pickerDeadline;
    Gate gate;
    ocr::StrokeChange strokes;
    ocr::InkPattern ink;
    ocr::DialogueTracker dialogue;
    QPoint offset, applied;
    QImage latest,source;
    ocr::Page page;
    struct Pending {
        ocr::Page page;
        ocr::InkPattern pattern;
        Clock::time_point since{};
        bool confirmed{};
        bool needsCheck{};
        bool repairing{};
        bool repairedOnce{};
        quint64 revision{};
    };
    std::optional<Pending> pending;
    quint64 pendingRevision{};
    bool displayedConfirmed{};
    bool emptyRetried{};
    Clock::time_point lastFrameChangeAt{};
    std::vector<core::Annotation> words;
    quint64 sequence{},dictionaryRevision{},calibrationRevision{};
    OcrUpdate pendingUpdate{OcrUpdate::Dialogue};
    QSize region;

    Impl(OcrController& owner, DesktopViewModel& model) : q(owner), desktop(model) {
        timer.setTimerType(Qt::PreciseTimer);
        timer.setSingleShot(true);
        connect(&timer,&QTimer::timeout,&q,[this]{ schedule(); });
        pickerDeadline.setSingleShot(true);
        pickerDeadline.setInterval(10000);
        connect(&pickerDeadline,&QTimer::timeout,&q,[this] {
            if (!pendingPicker) return;
            pendingPicker=false;
            paused=pausedBeforePicking;
            error=QStringLiteral("暂时无法开始窗口选择，请重试");
            emit q.changed();
            emit q.pickingFinished(false);
        });
        connect(&capture,&ocr::GameCapture::changed,&q,[this]{
            sync();
            emit q.changed();
        });
        connect(&capture,&ocr::GameCapture::initialSelectionCancelled,&q,[this] {
            if (!closing) desktop.command(DesktopViewModel::Settings);
        });
        connect(&capture,&ocr::GameCapture::pickingFinished,&q,[this](bool selected) {
            pickerDeadline.stop();
            pendingPicker=false;
            if (selected) {
                show=true;
                if (overlay) overlay->setContentVisible(true);
            } else if (pausedBeforePicking && mode && !closing && !releasing) {
                paused=true;
                capture.setEnabled(false);
            }
            emit q.changed();
            emit q.pickingFinished(selected);
        });
        connect(&capture, &ocr::GameCapture::frame, &q, [this](QImage frame) {
            if (!active || frame.size() != region) return;
            if (latest.isNull()) emit q.dialoguePending();
            latest = std::move(frame);
            const auto now = Clock::now();
            bool changed = strokes.update(latest);
            if (changed) emptyRetried = false;
            if (pending) {
                const auto match = pending->pattern.locate(latest);
                if (!match) {
                    resetPending();
                } else if (match->strengthening) {
                    pending->needsCheck = true;
                    pending->since = now;
                    gate.requestFollowUp(now, fastRecheckDelay);
                } else if (!pending->confirmed && pending->pattern.hasNewInk(latest, match->offset)) {
                    pending->needsCheck = true;
                    gate.requestFollowUp(now, fastRecheckDelay);
                }
            }
            if (!page.rows.empty()) {
                const auto match = ink.locate(latest);
                if (!match) {
                    clearPage();
                    gate.onDialogueCleared(now);
                    changed = true;
                    emit q.dialoguePending();
                } else {
                    offset = match->offset;
                    if (match->strengthening || (!displayedConfirmed && ink.hasNewInk(latest, offset)))
                        gate.requestFollowUp(now, fastRecheckDelay);
                }
            }
            if (changed) lastFrameChangeAt = now;
            gate.observe(now, changed, hasLayout());
            schedule();
        });
    }
    bool hasLayout() const { return overlay && overlay->hasLayout(); }

    void resetPending() {
        pending.reset();
        ++pendingRevision;
    }
    void clearPage(OcrUpdate update = OcrUpdate::Dialogue) {
        ++sequence;
        pendingUpdate = update;
        page = {};
        ink = {};
        dialogue = {};
        resetPending();
        displayedConfirmed = false;
        emptyRetried = false;
        offset = applied = {};
        words.clear();
        source = {};
        if (overlay) overlay->setPage({}, {}, OcrUpdate::Repaint);
    }
    void stop() {
        active = false;
        timer.stop();
        gate.stop();
        strokes.reset();
        latest = {};
        lastFrameChangeAt = {};
        clearPage();
        if (overlay) overlay->suspend();
    }
    void sync() {
        if (calibrationRevision!=capture.calibrationRevision()) {
            calibrationRevision=capture.calibrationRevision();
            if (active) stop(); // invalidate the old ticket even for an equal-sized ROI
            if (overlay) overlay->resetCalibration();
        }
        if (!mode || !allowed || paused || releasing || closing || !capture.running()) {
            if (active) stop();
            return;
        }
        const auto rect=capture.screenRect();
        if (active && rect.size()!=region) stop();
        if (!overlay) {
            overlay=std::make_unique<OcrOverlayWindow>(desktop);
            connect(overlay.get(),&OcrOverlayWindow::toggleRequested,&q,[this] {
                show=!show;
                overlay->setContentVisible(show);
            });
            connect(overlay.get(),&OcrOverlayWindow::pauseRequested,&q,&OcrController::togglePause);
            connect(overlay.get(),&OcrOverlayWindow::refreshRequested,&q,[this] {
                if (!active || latest.isNull() || !gate.refresh(Clock::now())) return;
                clearPage(OcrUpdate::Refresh);
                gate.setSteady(false, Clock::now());
                schedule();
            });
            connect(overlay.get(),&OcrOverlayWindow::calibrateRequested,&q,&OcrController::calibrate);
            overlay->setStyle(style);
        }
        if (!active) {
            region=rect.size();
            active=true;
            gate.beginRun();
            overlay->setContentVisible(show);
        }
        if (!overlay->present(rect)) fail("无法创建 OCR 浮窗，请检查显示环境");
    }
    void enable() {
        const bool enabled=mode && allowed && !paused && !closing && !releasing;
        capture.setEnabled(enabled);
        if (enabled && pendingPicker) {
            pendingPicker=false;
            pickerDeadline.stop();
            capture.startPicking();
        }
        if (enabled && pendingCalibration) {
            pendingCalibration=false;
            capture.calibrate();
        }
        sync();
    }
    void fail(QString message) {
        paused=true;
        error=std::move(message);
        stop();
        // A failure can originate inside a capture signal.
        QTimer::singleShot(0,&q,[this]{enable();emit q.changed();});
    }
    void schedule() {
        if (!active) return;
        timer.stop();
        const auto now = Clock::now();
        if (pending && !pending->repairing) {
            const auto match = pending->pattern.locate(latest);
            if (!match) {
                resetPending();
            } else {
                const bool manualReady = pendingUpdate == OcrUpdate::Refresh &&
                                         !pending->needsCheck && !match->strengthening;
                const bool stableReady = !pending->needsCheck && !match->strengthening &&
                                         (pending->pattern.reliable() || pending->confirmed) &&
                                         now - pending->since >= stableWindow;
                if (manualReady || stableReady) {
                    if (!pending->repairedOnce &&
                        (!match->offset.isNull() ||
                         backgroundChanged(pending->pattern.source(), latest, pending->page.patch))) {
                        if (!busy) {
                            pending->repairing = true;
                            pending->repairedOnce = true;
                            submit({}, pending->revision, match->offset);
                            return;
                        }
                    } else {
                        auto candidate = std::move(*pending);
                        resetPending();
                        publishPending(std::move(candidate), match->offset, {}, {}, false);
                    }
                }
            }
        }
        if (busy) return;
        if (const auto ticket = gate.takeReady(now)) {
            submit(ticket);
            return;
        }
        auto wakeup = gate.deadline();
        if (pending && !pending->needsCheck && !pending->repairing) {
            const auto stable = pending->since + stableWindow;
            if (!wakeup || stable < *wakeup) wakeup = stable;
        }
        if (wakeup) {
            const auto remaining = *wakeup > now
                ? std::max(1ms, std::chrono::ceil<std::chrono::milliseconds>(*wakeup - now))
                : 0ms;
            timer.start(remaining);
        }
        // Repaints share the worker with recognition and use the newest frame.
        if (!page.rows.empty() && !pending &&
            (offset != applied || backgroundChanged(source, latest, page.patch))) {
            submit({});
        }
    }
    void startWorker() {
        if (thread) return;
        thread=new QThread(&q);
        auto fence=std::make_shared<resources::ThreadReturn>(*thread);
        worker=new Inference;
        worker->moveToThread(thread);
        connect(thread,&QThread::finished,worker,&QObject::deleteLater);
        connect(thread,&QThread::finished,&q,[this,fence]{
            fence->after(&q,[this]{
                thread->deleteLater();
                thread=nullptr;
                worker=nullptr;
                busy=releasing=false;
                gate=Gate();
                enable();
                emit q.returned();
            });
        },Qt::QueuedConnection);
        thread->start();
    }
    void release() {
        pendingCalibration=false;
        pickerDeadline.stop();
        const bool cancelPending=std::exchange(pendingPicker,false);
        capture.setEnabled(false);
        if (cancelPending) emit q.pickingFinished(false);
        capture.clear();
        stop();
        windows.clear();
        if (thread && !releasing) {
            releasing=true;
            thread->quit();
        }
    }
    void publishPending(Pending candidate, QPoint currentOffset, const QImage& repairFrame,
                        QPoint repairOffset, bool repaired) {
        ink = std::move(candidate.pattern);
        offset = currentOffset;
        applied = repaired ? repairOffset : QPoint{};
        source = repaired ? repairFrame : ink.source();
        displayedConfirmed = false;
        dialogue = {};
        ++sequence;
        words.clear();
        page = std::move(candidate.page);
        overlay->setPage(page, words, std::exchange(pendingUpdate, OcrUpdate::Dialogue));
        gate.setSteady(hasLayout(), Clock::now());
        if (hasLayout()) emit q.analysisRequested();
    }
    void recognizePage(ocr::Page result, const QImage& frame, const Gate::Ticket& ticket) {
        using Action = ocr::DialogueTracker::Action;
        using Relation = ocr::DialogueTracker::Relation;
        const auto now = Clock::now();
        if (result.rows.empty()) {
            if (page.rows.empty()) {
                if (!pending && !emptyRetried) {
                    emptyRetried = true;
                    gate.requestFollowUp(now, stableWindow);
                } else if (!pending) {
                    overlay->setPage({}, {}, std::exchange(pendingUpdate, OcrUpdate::Dialogue));
                }
            } else {
                const auto action = dialogue.compare(page.rows, result.rows, ink.reliable());
                if (action == Action::Clear) {
                    clearPage();
                    gate.onDialogueCleared(now);
                } else if (action == Action::Confirm) {
                    gate.requestFollowUp(now, fastRecheckDelay);
                }
            }
            return;
        }

        emptyRetried = false;
        ocr::InkPattern pattern(frame, result);
        const auto match = pattern.locate(latest);
        if (!match) return;
        const bool growing = match->strengthening || pattern.hasNewInk(latest, match->offset);
        dialogue = {};

        bool isMinorEdit = false;
        if (!page.rows.empty()) {
            const auto relation = ocr::DialogueTracker::classify(page.rows, result.rows);
            if (relation == Relation::Same) {
                resetPending();
                displayedConfirmed = !growing;
                ink = std::move(pattern);
                offset = match->offset;
                applied = {};
                source = frame;
                if (hasLayout() && offset.isNull()) {
                    page.patch = std::move(result.patch);
                    overlay->replacePatch(page.patch);
                }
                if (growing) gate.requestFollowUp(now, fastRecheckDelay);
                gate.setSteady(hasLayout(), now);
                return;
            }
            if (relation == Relation::Growth) {
                clearPage(pendingUpdate);
                gate.onDialogueCleared(now);
            }
            isMinorEdit = relation == Relation::MinorEdit;
        }

        const auto newText = ocr::textOf(result.rows);
        if (pending && ocr::textOf(pending->page.rows) == newText) {
            pending->page = std::move(result);
            pending->pattern = std::move(pattern);
            pending->confirmed = true;
            pending->needsCheck = match->strengthening;
            pending->repairing = false;
            if (match->strengthening) pending->since = now;
            pending->revision = ++pendingRevision;
        } else {
            const auto since = lastFrameChangeAt == ticket.frameChanged ? ticket.frameChanged : ticket.submitted;
            const bool needsVerify = growing || !pattern.reliable() || isMinorEdit;
            pending = Pending{std::move(result), std::move(pattern), since, false, needsVerify,
                              false, false, ++pendingRevision};
        }
        if (pending->needsCheck) gate.requestFollowUp(now, fastRecheckDelay);
    }
    void completePendingRepair(quint64 revision, QImage patch, const QImage& frame, QPoint shift) {
        if (!pending || !pending->repairing || pending->revision != revision) return;
        pending->repairing = false;
        const auto match = pending->pattern.locate(latest);
        if (!match) {
            resetPending();
            return;
        }
        // Capture may have observed more ink while the repair was running.
        if (pending->needsCheck || match->strengthening) return;

        const bool repaired = !patch.isNull();
        if (repaired) pending->page.patch = std::move(patch);
        auto candidate = std::move(*pending);
        resetPending();
        publishPending(std::move(candidate), match->offset, frame, shift, repaired);
    }
    void submit(std::optional<Gate::Ticket> ticket, std::optional<quint64> repairRevision = {},
                QPoint repairOffset = {}) {
        startWorker();
        busy = true;
        const auto shift = repairRevision ? repairOffset : offset;
        QImage mask;
        if (!ticket) mask = repairRevision ? pending->pattern.maskAt(shift) : ink.maskAt(shift);
        QMetaObject::invokeMethod(worker, [this, ticket, repairRevision, seq = sequence, frame = latest, shift, mask] {
            ocr::Page result;
            bool ok = false;
            try {
                if (auto* engine = worker->engine()) {
                    if (ticket) result = engine->recognize(frame);
                    else result.patch = engine->repaint(frame, mask);
                    ok = true;
                }
            } catch (...) { /* A backend failure disables this capture, never voice. */ }
            QMetaObject::invokeMethod(&q, [this, ticket, repairRevision, seq, frame, shift, ok,
                                          result = std::move(result)]() mutable {
                busy = false;
                const bool current = !ticket || gate.complete(*ticket);
                const bool currentRepair = !repairRevision || (pending && pending->revision == *repairRevision);
                if (active && current && currentRepair && seq == sequence) {
                    if (!ok) {
                        fail("OCR 引擎或模型不可用，请检查程序文件后继续");
                        return;
                    }
                    if (ticket) {
                        recognizePage(std::move(result), frame, *ticket);
                    } else if (repairRevision) {
                        completePendingRepair(*repairRevision, std::move(result.patch), frame, shift);
                    } else {
                        source = frame;
                        applied = shift;
                        if (!result.patch.isNull()) {
                            page.patch = std::move(result.patch);
                            overlay->replacePatch(page.patch);
                        }
                    }
                }
                schedule();
            }, Qt::QueuedConnection);
        }, Qt::QueuedConnection);
    }

};

OcrController::OcrController(DesktopViewModel& model) : d(std::make_unique<Impl>(*this,model)) {}
OcrController::~OcrController() {
    if (d->thread) {
        d->thread->quit();
        d->thread->wait();
    }
}

bool OcrController::ocrMode() const { return d->mode; }
QStringList OcrController::windows() const { return d->windows; }
int OcrController::selected() const { return d->capture.selected(); }
bool OcrController::calibrated() const { return d->capture.calibrated(); }
bool OcrController::paused() const { return d->paused; }
bool OcrController::picking() const { return d->pendingPicker || d->capture.picking(); }
QString OcrController::targetTitle() const { return d->capture.targetTitle(); }
QString OcrController::status() const {
    if (!d->error.isEmpty()) return d->error;
    if (d->paused) return "识别已暂停，继续后切回游戏";
    if (!d->allowed || d->releasing) return "等待桌面可用和上一会话结束";
    return d->capture.status();
}
void OcrController::restore(bool mode) {
    d->ready=true;
    d->mode=mode;
    if (mode) refreshWindows();
    emit changed();
}
void OcrController::setOcrMode(bool enabled) {
    if (d->closing || !d->ready || enabled==d->mode) return;
    d->mode=enabled;
    d->allowed=false;
    d->paused=false;
    d->error.clear();
    if (!enabled) d->release();
    emit modeChanged(enabled);
    if (enabled) refreshWindows();
    emit changed();
}
void OcrController::refreshWindows() {
    if (!d->mode || d->closing) return;
    d->windows=d->capture.refreshWindows();
    emit changed();
}
void OcrController::selectWindow(int index) {
    if (!d->mode || d->closing) return;
    d->paused=d->pendingCalibration=false;
    d->error.clear();
    d->show=true;
    d->capture.select(index);
    d->enable();
    emit changed();
}
void OcrController::calibrate() {
    if (!d->mode || d->closing || selected()<0) return;
    d->paused=false;
    d->error.clear();
    d->pendingCalibration=true;
    d->enable();
    emit changed();
}
void OcrController::startPicking() {
    if (d->closing || !d->ready) { emit pickingFinished(false); return; }
    if (picking()) return;
    if (!d->mode) setOcrMode(true);
    if (!d->mode) { emit pickingFinished(false); return; }
    d->pausedBeforePicking=d->paused;
    d->paused=false;
    d->pendingCalibration=false;
    d->error.clear();
    d->pendingPicker=true;
    d->enable();
    if (d->pendingPicker) d->pickerDeadline.start();
    emit changed();
}
void OcrController::stopCapture() {
    if (!d->mode || d->closing) return;
    const bool pending=std::exchange(d->pendingPicker,false);
    d->pickerDeadline.stop();
    d->pendingCalibration=false;
    d->paused=false;
    d->error.clear();
    d->capture.clear();
    d->stop();
    if (pending) emit pickingFinished(false);
    emit changed();
}
void OcrController::returnToTarget() {
    if (!d->mode || d->closing || selected()<0) return;
    d->paused=false;
    d->error.clear();
    d->enable();
    d->capture.returnToTarget();
    emit changed();
}
void OcrController::togglePause() {
    if (!d->mode || d->closing || !calibrated()) return;
    d->paused=!d->paused;
    d->error.clear();
    d->enable();
    emit changed();
}
void OcrController::setAvailable(bool allow) {
    if (d->allowed==allow) return;
    d->allowed=allow;
    d->enable();
    emit changed();
}
void OcrController::setStyle(const QVariantMap& values) {
    OcrStyle next{values.value("ocr.fontFamilies").toStringList(),values.value("ocr.fontSizePt").toDouble(),
                  QColor(values.value("ocr.foreground").toString())};
    next.fontWeight=values.value("ocr.fontWeight",600).toInt();
    next.letterSpacing=values.value("ocr.letterSpacing",0).toDouble();
    next.outlineWidth=values.value("ocr.outlineWidth",0).toDouble();
    next.outlineColor=QColor(values.value("ocr.outlineColor").toString());
    next.shadow=values.value("ocr.shadow",true).toBool();
    next.lookupUnderline=values.value("display.lookupUnderline",true).toBool();
    if (d->style==next || next.families.isEmpty() || !next.ink.isValid() || next.points<8 || next.points>72) return;
    d->style=std::move(next);
    if (d->overlay) d->overlay->setStyle(d->style);
    if (needsAnalysis()) emit analysisRequested();
}
bool OcrController::idle() const { return !d->thread && !d->lookingUp && !d->capture.running(); }
void OcrController::shutdown() {
    d->closing=true;
    d->release();
}
void OcrController::dictionaryChanged() {
    ++d->dictionaryRevision;
    d->words.clear();
    if (d->active) d->overlay->setPage(d->page,{},OcrUpdate::Repaint);
}
bool OcrController::needsAnalysis() const {
    return d->active && d->overlay->hasLayout() && !d->lookingUp && d->words.size()<d->page.rows.size();
}
void OcrController::analyzeNext(lexicon::LexiconWorker& worker,core::DictVersion version,
                                std::shared_ptr<const lexicon::VocabularyIndex> index) {
    if (!needsAnalysis() || worker.busy()) return;
    const auto text=d->page.rows[d->words.size()].text.toStdString();
    d->lookingUp=true;
    worker.analyzeText(text,std::move(index),[this,version,seq=d->sequence,dict=d->dictionaryRevision](lexicon::Analysis result) {
        d->lookingUp=false;
        if (seq==d->sequence && dict==d->dictionaryRevision && d->active) {
            d->words.push_back({version,std::move(result.spans)});
            d->overlay->setPage(d->page,d->words,OcrUpdate::Repaint);
        }
        emit returned();
        emit analysisRequested();
    });
}
}
