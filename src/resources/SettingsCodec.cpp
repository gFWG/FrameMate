#include "resources/SettingsCodec.h"
#include "resources/ModelCatalog.h"
#include "net/WinHttpTransport.h"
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
        {"dictionary.csvPath",QVariant{}},
        {"display.historyLimit",int(d.historyLimit)},{"display.fontFamilies",fonts},
        {"display.fontSizePt",d.fontSizePt},{"display.secondaryFontSizePt",d.secondaryFontSizePt},
        {"display.fontWeight",d.fontWeight},{"display.letterSpacing",d.letterSpacing},
        {"display.outlineWidth",d.outlineWidth},{"display.shadow",d.shadow},
        {"display.outlineColor",QString::fromStdString(d.outlineColor)},
        {"display.lookupUnderline",d.lookupUnderline},
        {"display.lookupFontSizePt",d.lookupFontSizePt},{"display.foreground",QString::fromStdString(d.foreground)},
        {"display.background",QString::fromStdString(d.background)},
        {"display.backgroundOpacity",d.backgroundOpacity},{"display.theme",QString::fromStdString(d.theme)}, {"display.geometry",QVariant{}},
        {"display.mode","voice"}, {"ocr.fontFamilies",fonts}, {"ocr.fontSizePt",d.fontSizePt},
        {"ocr.fontWeight",600},{"ocr.letterSpacing",0.0},{"ocr.outlineWidth",0.0},{"ocr.shadow",true},
        {"ocr.outlineColor",QString{}},
        {"ocr.foreground",QString::fromStdString(d.foreground)}};
    const auto addSegmentation=[&](const QString& route,const SegmentationSettings& value) {
        const auto prefix="segmentation."+route+".";
        out[prefix+"vadEnabled"]=value.vadEnabled;
        out[prefix+"endSilenceMs"]=value.endSilenceMs;
        out[prefix+"fixedWindowMs"]=value.fixedWindowMs;
    };
    addSegmentation("local",s.localSegmentation);
    addSegmentation("cloudFile",s.cloudFileSegmentation);
    addSegmentation("cloudRealtime",s.cloudRealtimeSegmentation);
    if(s.dictionaryPath) out["dictionary.csvPath"]=QString::fromStdString(*s.dictionaryPath);
    if(d.geometry) {
        const auto& g=*d.geometry;
        out["display.geometry"]=QVariantMap{{"screenName",QString::fromStdString(g.screenName)},
            {"leftDip",g.leftDip},{"bottomGapDip",g.bottomGapDip},{"widthDip",g.widthDip}};
    }
    return out;
}
QJsonValue field(const QJsonObject& root,const QString& path) {
    QJsonValue value(root);
    for(const auto& part:path.split('.')) value=value.toObject().value(part);
    return value;
}
void assign(QJsonObject& root,const QString& path,const QJsonValue& value) {
    const auto parts=path.split('.');
    const auto set=[&](auto&& self,QJsonObject& object,int index)->void {
        const auto& name=parts[index];
        if(index+1==parts.size()) {
            if(path=="display.geometry" && value.isObject()) {
                auto geom=object[name].toObject();
                const auto update=value.toObject();
                for(auto it=update.begin();it!=update.end();++it) geom[it.key()]=it.value();
                object[name]=geom;
            } else object[name]=value;
        } else {
            auto child=object[name].toObject();
            self(self,child,index+1);
            object[name]=child;
        }
    };
    set(set,root,0);
}
QJsonObject defaults() {
    QJsonObject obj{{"schemaVersion",2}};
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
        const auto key=v.toString().toUtf8().toStdString();
        return key.empty() || net::validToken(key);
    }
    for(const auto& route:routes) {
        const auto prefix="segmentation."+route+".";
        if(name==prefix+"vadEnabled") return v.isBool();
        if(name==prefix+"endSilenceMs") return range(v,100,2000,true);
        if(name==prefix+"fixedWindowMs") return range(v,1000,10000,true);
    }
    if(name=="display.theme") return v.isString() && QStringList{"system","light","dark"}.contains(v.toString());
    if(name=="display.mode") return v.isString() && QStringList{"voice","ocr"}.contains(v.toString());
    if(name=="display.historyLimit") return range(v,1,50,true);
    if(name=="display.fontWeight" || name=="ocr.fontWeight")
        return range(v,400,700,true) && v.toInt()%100==0;
    if(name=="display.letterSpacing" || name=="ocr.letterSpacing") return range(v,-1,5);
    if(name=="display.outlineWidth" || name=="ocr.outlineWidth") return range(v,0,3);
    if(name=="display.shadow" || name=="ocr.shadow" || name=="display.lookupUnderline") return v.isBool();
    if(name=="display.fontSizePt" || name=="display.secondaryFontSizePt" || name=="display.lookupFontSizePt" || name=="ocr.fontSizePt") return range(v,8,72);
    if(name=="display.backgroundOpacity") return range(v,0,1);
    const bool outlineColor=name=="display.outlineColor" || name=="ocr.outlineColor";
    if(outlineColor || name=="display.background" || name=="display.foreground" || name=="ocr.foreground") {
        static const QRegularExpression color("^#[a-fA-F0-9]{6}$");
        return v.isString() && ((outlineColor && v.toString().isEmpty()) || color.match(v.toString()).hasMatch());
    }
    if(name=="display.fontFamilies" || name=="ocr.fontFamilies") {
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
    const auto decodeSegmentation=[&](const QString& route,SegmentationSettings& value) {
        const auto prefix="segmentation."+route+".";
        value.vadEnabled=field(root,prefix+"vadEnabled").toBool();
        value.endSilenceMs=field(root,prefix+"endSilenceMs").toInt();
        value.fixedWindowMs=field(root,prefix+"fixedWindowMs").toInt();
    };
    decodeSegmentation("local",s.localSegmentation);
    decodeSegmentation("cloudFile",s.cloudFileSegmentation);
    decodeSegmentation("cloudRealtime",s.cloudRealtimeSegmentation);
    s.cloudKey=str("cloud.apiKey");
    if(!get("dictionary.csvPath").isNull()) s.dictionaryPath=str("dictionary.csvPath");
    auto& d=s.display;
    d.historyLimit=get("display.historyLimit").toInt();
    d.fontFamilies.clear();
    for(auto f:get("display.fontFamilies").toArray()) d.fontFamilies.push_back(f.toString().toStdString());
    d.fontSizePt=get("display.fontSizePt").toDouble();
    d.secondaryFontSizePt=get("display.secondaryFontSizePt").toDouble();
    d.lookupFontSizePt=get("display.lookupFontSizePt").toDouble();
    d.fontWeight=get("display.fontWeight").toInt();
    d.letterSpacing=get("display.letterSpacing").toDouble();
    d.outlineWidth=get("display.outlineWidth").toDouble();
    d.outlineColor=str("display.outlineColor");
    d.shadow=get("display.shadow").toBool();
    d.lookupUnderline=get("display.lookupUnderline").toBool();
    d.foreground=str("display.foreground");
    d.background=str("display.background");
    d.backgroundOpacity=get("display.backgroundOpacity").toDouble();
    d.theme=str("display.theme");
    auto g=get("display.geometry").toObject();
    if(!g.isEmpty()) d.geometry=Geometry{g["screenName"].toString().toStdString(),g["leftDip"].toDouble(),
        g["bottomGapDip"].toDouble(),g["widthDip"].toDouble()};
    return s;
}
}
