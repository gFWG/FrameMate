#include "cloud/CloudModelSpec.h"
#include <algorithm>
using myasr::core::Route;
namespace myasr::cloud {
namespace {
constexpr std::string_view verifiedLanguages[]{"ja", "en", "zh"};
constexpr CloudModelSpec table[]{
    {Route::CloudFile, "gpt-transcribe", true, LanguageField::MultipartLanguages, verifiedLanguages},
    {Route::CloudRealtime, "gpt-live-transcribe", true, LanguageField::RealtimeLanguages, verifiedLanguages},
    {Route::CloudRealtime, "gpt-realtime-whisper", false, LanguageField::RealtimeLanguage,
     verifiedLanguages}};
} // namespace
bool CloudModelSpec::supports(std::string_view language) const {
    return std::ranges::find(languages, language) != languages.end();
}
std::span<const CloudModelSpec> models() { return table; }
const CloudModelSpec *findModel(Route route, std::string_view id) {
    for (const auto &model : table)
        if (model.route == route && model.id == id)
            return &model;
    return nullptr;
}
std::string_view defaultModel(Route route) {
    for (const auto &model : table)
        if (model.route == route && model.isDefault)
            return model.id;
    return {};
}
} // namespace myasr::cloud
