#pragma once
#include "core/Route.h"
#include <span>
#include <string_view>

namespace myasr::cloud {
enum class LanguageField { MultipartLanguages, RealtimeLanguages, RealtimeLanguage };
struct CloudModelSpec {
    core::Route route;
    std::string_view id;
    bool isDefault;
    LanguageField field;
    std::span<const std::string_view> languages;
    bool supports(std::string_view language) const;
};
std::span<const CloudModelSpec> models();
const CloudModelSpec *findModel(core::Route, std::string_view id);
std::string_view defaultModel(core::Route);
} // namespace myasr::cloud
