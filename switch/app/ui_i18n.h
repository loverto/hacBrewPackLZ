#pragma once

#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>

namespace hbp {
#define HBP_UI_DECLARE_MESSAGES
#include "ui_messages.generated.inc"
#undef HBP_UI_DECLARE_MESSAGES

// Presentation only. Game names, paths, installed content and engine decisions are not translated.
void setUiSystemLanguage(std::string_view tag);
void selectUiLanguage(std::string_view preference);
bool usesSimplifiedChineseUi();
bool usesCjkLineBreaks();
bool isUiLanguagePreference(std::string_view preference);
std::string_view nextUiLanguage(std::string_view preference, int direction);
const char* uiLanguageLabel(std::string_view preference);
enum class UiPlural { One, Few, Many, Other };
UiPlural uiPluralFor(std::string_view tag, long long count);
TextId uiCountForm(long long count, TextId one, TextId other,
                   TextId few = TextId::Count, TextId many = TextId::Count);
const char* uiText(TextId message);
// Translate a known engine label only when drawing it; never change the raw work/step IDs.
std::string_view uiJobLabel(std::string_view label);
struct UiArgument { std::string_view name; std::string value; };
std::string uiFormat(TextId message, std::initializer_list<UiArgument> args);

inline std::string uiArg(std::string_view value) { return std::string(value); }
template<class T, std::enable_if_t<std::is_arithmetic_v<T>, int> = 0>
std::string uiArg(T value) { return std::to_string(value); }
}
