#include "resources/SettingsCodec.h"
#include "resources/ModelCatalog.h"
#include <QDir>
#include <QJsonArray>
#include <QRegularExpression>
#include <cmath>

namespace myasr::resources::codec {
using namespace core;
namespace {
const QStringList routes{"local","cloudFile","cloudRealtime"};
const QStringList languages{"ja","en","zh"};
const QStringList localModels=localModelIds();
QStringList modelIds(Route route) {
    QStringList ids;
    for (const auto& spec : cloud::models()) if(spec.route==route) ids << QString::fromUtf8(spec.id);
    return ids;
}
bool finite(QJsonValue v) { return v.isDouble() && std::isfinite(v.toDouble()); }
bool range(QJsonValue v,double low,double high,bool integer=false) {
    return finite(v) && v.toDouble()>=low && v.toDouble()<=high &&
           (!integer || std::floor(v.toDouble())==v.toDouble());
}
}
QVariantMap options() {
    QVariantMap byModel;
    for(const auto& spec:cloud::models()) {
        QStringList codes;
        for(auto code:spec.languages) codes << QString::fromUtf8(code);
        byModel.insert(QString::fromUtf8(spec.id),codes);
    }
    return {{"recognition.route",routes},{"recognition.language",languages},{"cloudLanguages",byModel},
            {"recognition.localModelId",localModels},{"recognition.fileModelId",modelIds(Route::CloudFile)},
            {"recognition.realtimeModelId",modelIds(Route::CloudRealtime)}};
}
QVariantMap fields(const SettingsView& s) {
    const auto& d=s.display;
    QStringList fonts;
    for (const auto& f:d.fontFamilies) fonts << QString::fromStdString(f);
    QVariantMap out{
        {"recognition.route",routes.at(static_cast<int>(s.route))},
        {"recognition.language",QString::fromStdString(s.language)},
        {"recognition.localModelId",QString::fromStdString(s.localModel)},
        {"recognition.fileModelId",QString::fromStdString(s.fileModel)},
        {"recognition.realtimeModelId",QString::fromStdString(s.realtimeModel)},
        {"segmentation.vadEnabled",s.vadEnabled},{"segmentation.endSilenceMs",s.endSilenceMs},
        {"segmentation.fixedWindowMs",s.fixedWindowMs},{"dictionary.csvPath",QVariant{}},
        {"display.historyLimit",int(d.historyLimit)},{"display.fontFamilies",fonts},
        {"display.fontSizePt",d.fontSizePt},{"display.foreground",QString::fromStdString(d.foreground)},
        {"display.background",QString::fromStdString(d.background)},
        {"display.backgroundOpacity",d.backgroundOpacity},{"display.geometry",QVariant{}}};
    if(s.dictionaryPath) out["dictionary.csvPath"]=QString::fromStdString(*s.dictionaryPath);
    if(d.geometry) {
        const auto& g=*d.geometry;
        out["display.geometry"]=QVariantMap{{"screenName",QString::fromStdString(g.screenName)},
            {"leftDip",g.leftDip},{"bottomGapDip",g.bottomGapDip},{"widthDip",g.widthDip}};
    }
    return out;
}
QJsonValue field(const QJsonObject& root,const QString& path) {
    return root.value(path.section('.',0,0)).toObject().value(path.section('.',1));
}
void assign(QJsonObject& root,const QString& path,const QJsonValue& value) {
    const auto group=path.section('.',0,0);
    auto object=root[group].toObject();
    const auto name=path.section('.',1);
    if(path=="display.geometry" && value.isObject()) {
        auto geom=object[name].toObject();
        const auto update=value.toObject();
        for(auto it=update.begin();it!=update.end();++it) geom[it.key()]=it.value();
        object[name]=geom;
    } else object[name]=value;
    root[group]=object;
}
QJsonObject defaults() {
    QJsonObject obj{{"schemaVersion",1}};
    const auto values=fields({});
    for(auto it=values.begin();it!=values.end();++it) assign(obj,it.key(),QJsonValue::fromVariant(it.value()));
    assign(obj,"cloud.apiKey","");
    return obj;
}
bool valid(const QString& name,const QJsonValue& v) {
    static const auto choices=options();
    // Check the selected language against the final route and model once all fields are present.
    if(name=="recognition.language") return v.isString();
    if(name.startsWith("recognition.") && choices.contains(name)) return v.isString() && choices[name].toStringList().contains(v.toString());
    if(name=="cloud.apiKey") {
        if(!v.isString()) return false;
        for(auto c:v.toString()) if(c.category()==QChar::Other_Control) return false;
        return true;
    }
    if(name=="segmentation.vadEnabled") return v.isBool();
    if(name=="segmentation.endSilenceMs") return range(v,100,2000,true);
    if(name=="segmentation.fixedWindowMs") return range(v,1000,10000,true);
    if(name=="display.historyLimit") return range(v,1,50,true);
    if(name=="display.fontSizePt") return range(v,8,72);
    if(name=="display.backgroundOpacity") return range(v,0,1);
    if(name=="display.background" || name=="display.foreground") {
        static const QRegularExpression color("^#[a-fA-F0-9]{6}$");
        return v.isString() && color.match(v.toString()).hasMatch();
    }
    if(name=="display.fontFamilies") {
        if(!v.isArray() || v.toArray().isEmpty()) return false;
        for(auto val:v.toArray()) if(!val.isString() || val.toString().trimmed().isEmpty()) return false;
        return true;
    }
    if(name=="dictionary.csvPath") return v.isNull() || (v.isString() && QDir::isAbsolutePath(v.toString()));
    if(name=="display.geometry") {
        const auto g=v.toObject();
        return v.isNull() || (g["screenName"].isString() && finite(g["leftDip"]) &&
            finite(g["bottomGapDip"]) && finite(g["widthDip"]) && g["widthDip"].toDouble()>0);
    }
    return false;
}
QString cloudIssue(const QJsonObject& root) {
    const auto route=static_cast<Route>(routes.indexOf(field(root,"recognition.route").toString()));
    const auto language=field(root,"recognition.language").toString();
    if(route==Route::Local)
        return languages.contains(language)?QString{}:QStringLiteral("请检查 recognition.language");
    const auto id=field(root,route==Route::CloudFile?"recognition.fileModelId":"recognition.realtimeModelId").toString();
    const auto* spec=cloud::findModel(route,id.toStdString());
    if(spec && spec->supports(language.toStdString())) return {};
    return QStringLiteral("请检查模型 %1 的 recognition.language（%2）").arg(id,language);
}
SessionSettings decode(const QJsonObject& root) {
    const auto get=[&](const char* k){return field(root,k);};
    const auto str=[&](const char* k){return get(k).toString().toStdString();};
    SessionSettings s;
    s.route=static_cast<Route>(routes.indexOf(get("recognition.route").toString()));
    s.language=str("recognition.language");
    s.localModel=str("recognition.localModelId");
    s.fileModel=str("recognition.fileModelId");
    s.realtimeModel=str("recognition.realtimeModelId");
    s.vadEnabled=get("segmentation.vadEnabled").toBool();
    s.endSilenceMs=get("segmentation.endSilenceMs").toInt();
    s.fixedWindowMs=get("segmentation.fixedWindowMs").toInt();
    s.cloudKey=str("cloud.apiKey");
    if(!get("dictionary.csvPath").isNull()) s.dictionaryPath=str("dictionary.csvPath");
    auto& d=s.display;
    d.historyLimit=get("display.historyLimit").toInt();
    d.fontFamilies.clear();
    for(auto f:get("display.fontFamilies").toArray()) d.fontFamilies.push_back(f.toString().toStdString());
    d.fontSizePt=get("display.fontSizePt").toDouble();
    d.foreground=str("display.foreground");
    d.background=str("display.background");
    d.backgroundOpacity=get("display.backgroundOpacity").toDouble();
    auto g=get("display.geometry").toObject();
    if(!g.isEmpty()) d.geometry=Geometry{g["screenName"].toString().toStdString(),g["leftDip"].toDouble(),
        g["bottomGapDip"].toDouble(),g["widthDip"].toDouble()};
    return s;
}
}
