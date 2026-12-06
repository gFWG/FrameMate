#include "resources/ModelCatalog.h"

namespace myasr::resources {
QString ModelSpec::url() const {
    return QStringLiteral("https://huggingface.co/ggerganov/whisper.cpp/resolve/")+revision+"/"+filename;
}
const QList<ModelSpec>& modelCatalog() {
    static const QString revision="f281eb45af861ab5e5297d23694b7d46e090c02c";
    static const QList<ModelSpec> catalog{
        {"tiny-q5_1","ggml-tiny-q5_1.bin",revision,32152673,"818710568da3ca15689e31a743197b520007872ff9576237bda97bd1b469c3d7",true},
        {"base-q5_1","ggml-base-q5_1.bin",revision,59707625,"422f1ae452ade6f30a004d7e5c6a43195e4433bc370bf23fac9cc591f01a8898",true},
        {"small-q5_1","ggml-small-q5_1.bin",revision,190085487,"ae85e4a935d7a567bd102fe55afc16bb595bdb618e11b2fc7591bc08120411bb",true}
    };
    return catalog;
}
QStringList localModelIds() {
    QStringList ids;
    for(const auto& spec:modelCatalog()) ids.append(spec.id);
    return ids;
}
}
