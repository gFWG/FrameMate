#include "resources/ThreadReturn.h"
#include "resources/SettingsStore.h"
#include "resources/ModelStore.h"
#include "resources/SettingsCodec.h"
#include "desktop/DesktopViewModel.h"
#include "lexicon/VocabularyIndex.h"
#include <QCoreApplication>
#include <QGuiApplication>
#include <QScreen>
#include <QFontDatabase>
#include <QRawFont>
#include <algorithm>

#include <QDir>
#include <QFile>
#include <windows.h>
#include <QJsonDocument>
#include <QQmlContext>
#include <QSaveFile>
#include <QThread>
#include <atomic>
#include <mutex>

using namespace myasr::resources;
using namespace myasr::desktop;

namespace {
const QStringList ocrFields{"display.mode","ocr.fontFamilies","ocr.fontSizePt","ocr.foreground",
                            "ocr.fontWeight","ocr.letterSpacing","ocr.outlineWidth","ocr.shadow"};
struct SettingsEdit {
    quint64 id;
    QVariantMap changes;
    KeyEdit intent;
    QString key;
};
// Normalize owned fields and retain extensions in recognized settings objects.
QString readSettings(const QString& path,QJsonObject& disk) {
    QFile file(path);
    const auto nativePath=QDir::toNativeSeparators(path).toStdWString();
    if(GetFileAttributesW(nativePath.c_str())==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND)
        return {};
    if(!file.open(QIODevice::ReadOnly)) return QStringLiteral("读取设置失败：")+file.errorString();
    const auto bytes=file.readAll();
    if(file.error()!=QFileDevice::NoError) return QStringLiteral("读取设置失败：")+file.errorString();
    QJsonParseError error;
    const auto doc=QJsonDocument::fromJson(bytes,&error);
    if(error.error!=QJsonParseError::NoError || !doc.isObject()) return QStringLiteral("设置文件损坏，根节点须为 JSON 对象");
    auto root=doc.object();
    if(root.contains("schemaVersion") && root["schemaVersion"]!=QJsonValue(1) && root["schemaVersion"]!=QJsonValue(2))
        return QStringLiteral("设置文件版本不受支持");
    const auto defaults=codec::defaults();
    const bool missingOcrFonts=codec::field(root,"ocr.fontFamilies").isUndefined();
    const bool missingOcrSize=codec::field(root,"ocr.fontSizePt").isUndefined();
    const bool missingOcrColor=codec::field(root,"ocr.foreground").isUndefined();
    QString issue;
    if(!root.contains("schemaVersion") || root["schemaVersion"]==QJsonValue(1)) {
        if(root.contains("segmentation") && !root["segmentation"].isObject())
            issue=QStringLiteral("无效设置组：segmentation");
        auto segmentation=root["segmentation"].toObject();
        for(const auto& key:QStringList{"vadEnabled","endSilenceMs","fixedWindowMs"}) {
            const auto value=segmentation.value(key);
            for(const auto& route:QStringList{"local","cloudFile","cloudRealtime"}) {
                const auto path="segmentation."+route+"."+key;
                if(!value.isUndefined()) codec::assign(root,path,value);
            }
        }
        segmentation=root["segmentation"].toObject();
        segmentation.remove("vadEnabled");
        segmentation.remove("endSilenceMs");
        segmentation.remove("fixedWindowMs");
        root["segmentation"]=segmentation;
    }
    for(auto group=defaults.begin();group!=defaults.end();++group) {
        if(!group.value().isObject()) continue;
        auto fields=group.value().toObject();
        if(root.contains(group.key()) && !root[group.key()].isObject())
            issue=QStringLiteral("无效设置组：")+group.key();
        for(auto it=fields.begin();it!=fields.end();++it) {
            const auto name=group.key()+"."+it.key();
            if(group.key()=="segmentation") {
                const auto route=codec::field(root,name);
                if(!route.isUndefined() && !route.isObject()) issue=QStringLiteral("无效设置组：")+name;
                const auto routeDefaults=it.value().toObject();
                for(auto item=routeDefaults.begin();item!=routeDefaults.end();++item) {
                    const auto path=name+"."+item.key();
                    const auto value=codec::field(root,path);
                    if(!codec::valid(path,value)) {
                        if(!value.isUndefined()) issue=QStringLiteral("无效字段：")+path;
                        codec::assign(root,path,item.value());
                    }
                }
                continue;
            }
            const auto value=codec::field(root,name);
            if(!codec::valid(name,value)) {
                if(!value.isUndefined() && (group.key()!="display" || name=="display.mode")) {
                    issue=QStringLiteral("无效字段：")+name;
                    if(name=="recognition.language") {
                        const auto detail=codec::cloudIssue(root);
                        if(!detail.isEmpty()) issue=detail;
                    }
                }
                codec::assign(root,name,it.value());
            }
        }
    }
    if(missingOcrFonts) codec::assign(root,"ocr.fontFamilies",codec::field(root,"display.fontFamilies"));
    if(missingOcrSize) codec::assign(root,"ocr.fontSizePt",codec::field(root,"display.fontSizePt"));
    if(missingOcrColor) codec::assign(root,"ocr.foreground",codec::field(root,"display.foreground"));
    const auto languageIssue=codec::cloudIssue(root);
    if(!languageIssue.isEmpty()) {
        issue=languageIssue;
        // Offer the standard repair draft. Only an explicit confirmed save commits it.
        codec::assign(root,"recognition.language",codec::field(defaults,"recognition.language"));
    }
    root["schemaVersion"]=2;
    disk=root;
    return issue;
}
QString writeSettings(const QString& path,const QJsonObject& image) {
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if(!file.open(QIODevice::WriteOnly)) return file.errorString();
    const auto data=QJsonDocument(image).toJson();
    if(file.write(data)!=data.size() || !file.commit()) return file.errorString();
    return {};
}
}

struct SettingsStore::Impl {
    SettingsStore& store;
    AppComposition& app;
    const QString path;
    const bool lockHeld;
    const ValidateDictionary validate;
    QThread thread;
    myasr::resources::ThreadReturn nativeReturn{thread};
    bool threadStopping{}, threadReturned{};
    QObject* worker=new QObject;
    // Accessed only by the worker, including failed-Clear masking.
    QJsonObject disk=codec::defaults();
    quint64 revision{},setId{},dictionaryRevision{};
    bool publishInitial{};
    // Published on acceptance, before the controller cancels any cloud run.
    std::atomic<quint64> clearId{};
    // GUI-thread state.
    quint64 nextId{},formId{};
    QSet<quint64> accepted;
    QHash<quint64,QVariantMap> acceptedChanges;
    QVariantMap ocrValues;
    std::mutex candidatesMutex;
    QHash<quint64,DictionaryCandidate> candidates;
    bool formInstalled{};
    bool started{},reading{},readingDictionary{},ready{},repair{},closing{},didSave{};
    DictVersion publishedDictionary;
    QString problem, dictionaryProblem;
    QVariantMap repairValues;
    bool repairHasKey{};
    Impl(SettingsStore& s,AppComposition& a,QString p,bool locked,ValidateDictionary v)
        :store(s),app(a),path(std::move(p)),lockHeld(locked),validate(std::move(v)) {
        worker->moveToThread(&thread);
        QObject::connect(&thread,&QThread::finished,worker,&QObject::deleteLater);
        thread.start();
    }
    void accept(QVariantMap changes, KeyEdit intent,QString key,bool explicitSave) {
        const auto id=++nextId;
        accepted.insert(id);
        acceptedChanges.insert(id,changes);
        if(explicitSave) {
            formId=id;
            problem.clear();
        }
        if(intent==KeyEdit::Clear) {
            clearId.store(id);
            repairHasKey=false;
            app.dispatch(ClearCredential{id});
        }
        QMetaObject::invokeMethod(worker,[this,edit=SettingsEdit{id,std::move(changes),intent,
                                                               std::move(key)}]{
            write(edit);
        });
        emit store.changed();
    }
    std::optional<DictionaryCandidate> buildCandidate(quint64 id, QString source, QString& error) {
        try {
            if (validate) return validate(id, source, error);
            if (source.isEmpty())
                source=QDir(QCoreApplication::applicationDirPath()).filePath("resources/vocabulary.csv");
            auto index=lexicon::VocabularyIndex::load(source, error);
            if (index) return DictionaryCandidate{{}, {}, std::move(index)};
        } catch (...) {
            error=QStringLiteral("无法构建词表索引");
        }
        return std::nullopt;
    }
    void assignVersion(DictionaryCandidate& candidate) {
        if (!candidate.version.value) candidate.version={++dictionaryRevision};
        else dictionaryRevision=std::max(dictionaryRevision,candidate.version.value);
    }
    void publish(DictionaryCandidate& candidate) {
        if (closing || candidate.version <= publishedDictionary) return;
        publishedDictionary=candidate.version;
        dictionaryProblem.clear();
        if (candidate.index) app.setDictionaryIndex(candidate.version,std::move(candidate.index));
        if (candidate.publish) candidate.publish();
    }
    void write(const SettingsEdit& edit) {
        const auto fail=[&](QString msg){ app.inbox().post(SettingsFailed{edit.id,msg.toStdString()}); };
        auto next=disk;
        for(auto it=edit.changes.begin();it!=edit.changes.end();++it) {
            const auto value=QJsonValue::fromVariant(it.value());
            if(it.key()=="cloud.apiKey" || !codec::valid(it.key(),value)) {
                fail(QStringLiteral("请检查字段：")+it.key());
                return;
            }
            codec::assign(next,it.key(),value);
        }
        const auto cloudProblem=codec::cloudIssue(next);
        if(!cloudProblem.isEmpty()) { fail(cloudProblem); return; }
        if(edit.intent==KeyEdit::Set && (edit.key.isEmpty() || !codec::valid("cloud.apiKey",edit.key))) {
            fail(QStringLiteral("密钥须由不含空格的可见 ASCII 字符组成"));
            return;
        }
        std::optional<DictionaryCandidate> candidate;
        if(edit.changes.contains("dictionary.csvPath")) {
            QString error;
            candidate=buildCandidate(edit.id,codec::field(next,"dictionary.csvPath").toString(),error);
            if(!candidate) {
                fail(error.isEmpty()?QStringLiteral("词表校验器未就绪"):error);
                return;
            }
        }
        const auto revoked=clearId.load();
        const bool newKey=edit.intent==KeyEdit::Set && edit.id>revoked;
        if(newKey) codec::assign(next,"cloud.apiKey",edit.key);
        else if(revoked && setId<=revoked) codec::assign(next,"cloud.apiKey","");
        const auto error=writeSettings(path,next);
        if(!error.isEmpty()) { fail(QStringLiteral("保存失败：")+error); return; }
        disk=next;
        if(newKey) setId=edit.id;
        if(candidate) assignVersion(*candidate);
        const auto version=candidate?std::optional(candidate->version):std::nullopt;
        if(candidate) {
            std::lock_guard lock(candidatesMutex);
            candidates.insert(edit.id,std::move(*candidate));
        }
        auto saved=codec::decode(next);
        if(publishInitial) {
            app.inbox().post(SettingsLoaded{saved});
            publishInitial=false;
        }
        app.inbox().post(SettingsCommitted{edit.id,++revision,std::move(saved),edit.intent,version});
    }
};

SettingsStore::SettingsStore(AppComposition& app,QString path,bool lockHeld,ValidateDictionary validate)
    :d(std::make_unique<Impl>(*this,app,std::move(path),lockHeld,std::move(validate))) {
    connect(&d->thread,&QThread::finished,this,[this]{
        d->nativeReturn.after(this,[this]{d->threadReturned=true;d->app.checkFinished();});
    },Qt::QueuedConnection);
    app.setCanFinish([this]{
        if (pending() || d->readingDictionary || !d->closing) return false;
        if (!d->threadStopping) { d->threadStopping=true; d->thread.quit(); }
        return d->threadReturned;
    });
    connect(&app,&AppComposition::geometryEdited,this,[this]{saveGeometry(d->app.geometry());});
    connect(&app,&AppComposition::exiting,this,[this]{d->closing=true; emit changed();});
    connect(&app,&AppComposition::sessionChanged,this,&SettingsStore::changed);
    connect(&app,&AppComposition::saveSucceeded,this,[this](quint64 id){
        if(!d->accepted.remove(id)) return;
        const auto changes=d->acceptedChanges.take(id);
        for(auto it=changes.begin();it!=changes.end();++it)
            if(it.key()=="display.mode" || it.key().startsWith("ocr.")) d->ocrValues[it.key()]=it.value();
        if(changes.contains("display.mode")) d->problem.clear();
        DictionaryCandidate candidate;
        {
            std::lock_guard lock(d->candidatesMutex);
            candidate=d->candidates.take(id);
        }
        d->publish(candidate);
        if(id==d->formId) {
            d->formId=0;
            d->didSave=true;
            d->repair=false;
            d->app.setSettingsRepairRequired(false);
            d->problem.clear();
            emit saved();
        }
        emit changed();
    });
    connect(&app,&AppComposition::saveFailed,this,[this](quint64 id,QString message,bool revoked){
        if(!d->accepted.remove(id)) return;
        const auto changes=d->acceptedChanges.take(id);
        if(id==d->formId) d->formId=0;
        d->problem=std::move(message);
        if(changes.contains("display.mode")) d->problem+=QStringLiteral("。当前模式未记住，下次启动将使用上次成功保存的模式。");
        if(revoked) d->problem+=QStringLiteral("。本次运行已撤销密钥，磁盘可能仍有旧值，请重试清除。");
        emit changed();
    });
}
SettingsStore::~SettingsStore() {
    if(d->formInstalled) d->app.setSettingsWindow({});
    d->app.setCanFinish([]{return true;});
    d->thread.quit();
    d->thread.wait();
}
void SettingsStore::load() {
    if(d->started) return;
    d->started=true;
    if(!d->lockHeld) {
        d->app.setSettingsRepairRequired(true);
        d->problem=QStringLiteral("无法取得用户目录独占锁，请检查权限并重新打开应用");
        emit changed();
        return;
    }
    d->reading=true;
    d->readingDictionary=true;
    QMetaObject::invokeMethod(d->worker,[this]{
        auto error=readSettings(d->path,d->disk);
        // readSettings preserves validated fields and leaves unsupported roots at defaults.
        auto saved=codec::decode(d->disk);
        const auto source=codec::field(d->disk,"dictionary.csvPath").toString();
        auto values=codec::fields(saved);
        for(const auto& field:ocrFields)
            values[field]=codec::field(d->disk,field).toVariant();
        const bool hasValidatedKey=!saved.cloudKey.empty();
        if(error.isEmpty()) d->app.inbox().post(SettingsLoaded{std::move(saved)});
        else d->publishInitial=true;
        QMetaObject::invokeMethod(this,[this,error,values,hasValidatedKey]{
            d->reading=false;
            d->ready=true;
            d->repair=!error.isEmpty();
            d->repairValues=values;
            for(const auto& field:ocrFields)
                d->ocrValues[field]=values.value(field);
            d->repairHasKey=d->repair && hasValidatedKey;
            d->app.setSettingsRepairRequired(d->repair);
            d->problem=error;
            emit changed();
            d->app.checkFinished();
        });
        QString issue;
        auto candidate=d->buildCandidate(0,source,issue);
        if(candidate) d->assignVersion(*candidate);
        QMetaObject::invokeMethod(this,[this,candidate=std::move(candidate),issue=std::move(issue)]() mutable {
            d->readingDictionary=false;
            if (!d->closing && !d->publishedDictionary.value) {
                if (candidate) {
                    d->publish(*candidate);
                    d->app.dispatch(DictionaryPublished{candidate->version});
                } else {
                    d->dictionaryProblem=issue.isEmpty() ? QStringLiteral("词表不可用")
                        : QStringLiteral("词表不可用。%1").arg(issue);
                }
            }
            emit changed();
            d->app.checkFinished();
        });
    });
}
bool SettingsStore::installForm(ModelStore* models, QObject* ocrController) {
    auto window=std::make_unique<QQuickView>();
    window->setTitle(QStringLiteral("MyASR 工作台"));
    window->setResizeMode(QQuickView::SizeRootObjectToView);
    window->rootContext()->setContextProperty("desktop",&d->app.desktop());
    window->rootContext()->setContextProperty("settingsStore",this);
    window->rootContext()->setContextProperty("modelStore",static_cast<QObject*>(models));
    window->rootContext()->setContextProperty("ocrController",ocrController);
    window->setSource(QUrl("qrc:/desktop/Settings.qml"));
    if(window->status()!=QQuickView::Ready) return false;
    d->formInstalled=true;
    // QScreen geometry and QWindow sizes are both in device-independent pixels.
    // Leave room for the title bar and taskbar on smaller displays.
    const auto* screen = window->screen();
    const QSize available = screen ? screen->availableGeometry().size() : QSize(1245, 890);
    const QSize initial(std::min(1000, std::max(1, available.width() * 9 / 10)),
                        std::min(700, std::max(1, available.height() * 9 / 10)));
    window->setMinimumSize({std::min(480, initial.width()), std::min(400, initial.height())});
    window->create();
    window->resize(initial);
    d->app.setSettingsWindow(std::move(window));
    return true;
}
bool SettingsStore::ready() const {return d->ready && !d->closing;}
bool SettingsStore::needsRepair() const {return d->repair;}
bool SettingsStore::saving() const {return d->formId!=0;}
bool SettingsStore::hasKey() const {return d->repair ? d->repairHasKey : d->app.snapshot().hasCredential;}
int SettingsStore::pending() const {return int(d->accepted.size())+d->reading;}
QString SettingsStore::dictionaryMessage() const {
    const auto tokenizerIssue=d->app.tokenizerIssue();
    if (!tokenizerIssue.isEmpty()) return tokenizerIssue;
    if (d->readingDictionary && !d->publishedDictionary.value) return QStringLiteral("正在读取词表");
    return d->dictionaryProblem;
}
QString SettingsStore::problem() const { return d->problem; }
QString SettingsStore::message() const {
    if(saving()) return QStringLiteral("正在保存");
    if(!d->problem.isEmpty()) return d->problem;
    const auto state=d->app.snapshot();
    if(!d->didSave) {
        if(!state.loaded) return QStringLiteral("正在读取设置");
        return {};
    }
    if(d->ocrValues.value("display.mode").toString()=="ocr") return QStringLiteral("已保存");
    if(state.phase==Phase::Waiting) return QStringLiteral("已保存，等待就绪。")+
        desktop::sessionStatus(state);
    if(state.phase==Phase::Preparing || state.phase==Phase::Starting || state.phase==Phase::Draining)
        return QStringLiteral("正在应用");
    if(state.phase==Phase::Paused) return QStringLiteral("已保存，恢复显示并解锁后应用");
    return QStringLiteral("已保存");
}
QVariantMap SettingsStore::values() const {
    const auto saved=d->app.snapshot().saved;
    auto result=saved ? codec::fields(*saved) : d->repairValues.isEmpty()?codec::fields({}):d->repairValues;
    for(auto it=d->ocrValues.begin();it!=d->ocrValues.end();++it) result[it.key()]=it.value();
    return result;
}
QVariantMap SettingsStore::options() const {return codec::options();}
void SettingsStore::saveGeometry(const Geometry& g) {
    if(!ready() || d->repair || !d->app.snapshot().loaded) return;
    d->accept({{"display.geometry",QVariantMap{{"screenName",QString::fromStdString(g.screenName)},
        {"leftDip",g.leftDip},{"bottomGapDip",g.bottomGapDip},{"widthDip",g.widthDip}}}},KeyEdit::Keep,{},false);
}
void SettingsStore::saveMode(QString mode) {
    if(!ready() || d->repair || !d->app.snapshot().loaded) return;
    d->accept({{"display.mode",std::move(mode)}},KeyEdit::Keep,{},false);
}
void SettingsStore::submit(QVariantMap changes,KeyEdit intent,QString key,bool repair) {
    if(!ready() || (d->repair && (!repair || saving()))) return;
    d->accept(std::move(changes),intent,std::move(key),true);
}
void SettingsStore::save(QVariantMap changes,QString intent,QString key,bool repair) {
    if(saving()) return;
    submit(std::move(changes),intent=="set"?KeyEdit::Set:intent=="clear"?KeyEdit::Clear:KeyEdit::Keep,
           std::move(key),repair);
}
QFont SettingsStore::previewFont(QStringList families,double points) const {
    QFont font(families);
    font.setPointSizeF(points);
    return font;
}
QFont SettingsStore::previewFont(QStringList families,double points,int weight,double letterSpacing) const {
    QFont font(families);
    font.setPointSizeF(points);
    font.setWeight(static_cast<QFont::Weight>(weight));
    font.setLetterSpacing(QFont::AbsoluteSpacing,letterSpacing);
    return font;
}
QStringList SettingsStore::availableFonts(QString language) const {
    const auto script=language=="ja" ? QFontDatabase::Japanese
        : language=="zh" ? QFontDatabase::SimplifiedChinese : QFontDatabase::Latin;
    const auto sample=language=="ja" ? QString::fromUtf8("あア日")
        : language=="zh" ? QString::fromUtf8("汉中") : QStringLiteral("Aa0");
    QStringList result;
    for(const auto& family:QFontDatabase::families(script)) {
        if(family.startsWith('@') || QFontDatabase::isPrivateFamily(family) ||
           !QFontDatabase::isSmoothlyScalable(family)) continue;
        const auto raw=QRawFont::fromFont(QFont(family),script);
        if(!raw.isValid()) continue;
        bool supported=true;
        for(const auto c:sample.toUcs4())
            if(!raw.supportsCharacter(c)) { supported=false; break; }
        if(supported && !result.contains(family,Qt::CaseInsensitive)) result.append(family);
    }
    if(result.isEmpty() && script!=QFontDatabase::Latin) return availableFonts(QStringLiteral("en"));
    std::sort(result.begin(),result.end(),[](const QString& a,const QString& b) {
        return QString::localeAwareCompare(a,b)<0;
    });
    // Prefer the existing application default when it is actually installed.
    const auto preferred=result.indexOf(QStringLiteral("Yu Gothic UI"));
    if(preferred>0) result.move(preferred,0);
    return result;
}
QString SettingsStore::localPath(QUrl url) const {return QDir::cleanPath(url.toLocalFile());}
