#include "ui_i18n.h"

namespace hbp {
namespace {
struct LocaleTable { std::string_view tag; const char* const* strings; };
#include "ui_messages.generated.inc"
const LocaleTable* systemLocale = &LocaleTables[0];
const LocaleTable* currentLocale = &LocaleTables[0];

const LocaleTable& lookupLocale(std::string_view tag) {
    if (tag == "zh-CN" || tag == "zh-SG" || tag == "zh") tag = "zh-Hans";
    if (tag == "zh-TW" || tag == "zh-HK" || tag == "zh-MO") tag = "zh-Hant";
    for (;;) {
        for (const auto& table : LocaleTables)
            if (table.tag == tag) return table;
        const auto cut = tag.rfind('-');
        if (cut == std::string_view::npos) break;
        tag = tag.substr(0, cut);
    }
    return LocaleTables[0]; // English is always the first table.
}
}

void setUiSystemLanguage(std::string_view tag) {
    systemLocale = &lookupLocale(tag);
    currentLocale = systemLocale;
}

void selectUiLanguage(std::string_view preference) {
#ifdef HBP_FORCE_ZH
    currentLocale = &lookupLocale("zh-Hans");
#else
    currentLocale = preference == "auto" ? systemLocale : &lookupLocale(preference);
#endif
}

bool usesSimplifiedChineseUi() { return currentLocale->tag == "zh-Hans"; }

bool usesCjkLineBreaks() {
    const auto language = currentLocale->tag.substr(0, currentLocale->tag.find('-'));
    return language == "zh" || language == "ja" || language == "ko";
}

static size_t preferenceIndex(std::string_view tag) {
    for (size_t i = 0; i < sizeof(LocaleTables) / sizeof(LocaleTables[0]); ++i)
        if (LocaleTables[i].tag == tag) return i + 1;
    return 0;
}

bool isUiLanguagePreference(std::string_view tag) {
    return tag == "auto" || preferenceIndex(tag) != 0;
}

std::string_view nextUiLanguage(std::string_view tag, int direction) {
    constexpr size_t choices = 1 + sizeof(LocaleTables) / sizeof(LocaleTables[0]);
    const size_t index = (preferenceIndex(tag) + (direction < 0 ? choices - 1 : 1)) % choices;
    return index ? LocaleTables[index - 1].tag : std::string_view("auto");
}

const char* uiLanguageLabel(std::string_view tag) {
    const auto index = preferenceIndex(tag);
    if (!index) return uiText(TextId::m_system_default);
    const char* name = LocaleTables[index - 1].strings[static_cast<size_t>(TextId::m_locale_native_name)];
    return name ? name : LocaleTables[index - 1].tag.data();
}

// Integer counts only: floating point quantities are not part of the picker or job counters.
UiPlural uiPluralFor(std::string_view tag, long long count) {
    const auto language = tag.substr(0, tag.find('-'));
    const auto n = count < 0 ? static_cast<unsigned long long>(-(count + 1)) + 1ULL
                             : static_cast<unsigned long long>(count);
    if (language == "zh" || language == "ja" || language == "ko") return UiPlural::Other;
    if (language == "ru") {
        const auto units = n % 10, teens = n % 100;
        if (units == 1 && teens != 11) return UiPlural::One;
        if (units >= 2 && units <= 4 && (teens < 12 || teens > 14)) return UiPlural::Few;
        return UiPlural::Many;
    }
    if (language == "fr" || (language == "pt" && tag != "pt-PT"))
        return n < 2 ? UiPlural::One : UiPlural::Other;
    return n == 1 ? UiPlural::One : UiPlural::Other;
}

TextId uiCountForm(long long count, TextId one, TextId other, TextId few, TextId many) {
    switch (uiPluralFor(currentLocale->tag, count)) {
        case UiPlural::One: return one;
        case UiPlural::Few: return few == TextId::Count ? other : few;
        case UiPlural::Many: return many == TextId::Count ? other : many;
        default: return other;
    }
}

const char* uiText(TextId message) {
    const auto index = static_cast<size_t>(message);
    const char* value = currentLocale->strings[index];
    return value ? value : LocaleTables[0].strings[index];
}

std::string_view uiJobLabel(std::string_view label) {
    struct Mapping { std::string_view raw; TextId message; };
    static constexpr Mapping labels[] = {
        {"Compress", TextId::m_compress},
        {"Repacking", TextId::m_job_repacking},
        {"Compressing", TextId::m_job_compressing},
        {"Measure it", TextId::m_job_measure},
        {"Copy it across", TextId::m_copy_it_across},
        {"Look it over", TextId::m_look_it_over},
        {"Write it", TextId::m_write_it},
        {"Check every byte", TextId::m_check_every_byte},
        {"Get it ready for the console", TextId::m_get_it_ready_for_the_console},
        {"Check what's written", TextId::m_check_what_s_written},
        {"Read it back", TextId::m_read_it_back},
        {"Swap it in", TextId::m_swap_it_in},
        {"Write", TextId::m_write_it},
        {"Read back", TextId::m_read_it_back},
        {"Delete", TextId::m_delete},
        {"Fixing it", TextId::m_job_fixing},
        {"Renaming it", TextId::m_job_renaming},
        {"Writing test files", TextId::m_job_write_test},
        {"Reading them back", TextId::m_job_read_test},
        {"Deleting them", TextId::m_job_delete_test},
        {"Putting them back on the home menu", TextId::m_job_restore_home},
        {"Getting its files ready", TextId::m_job_prepare_files},
        {"Making its folders", TextId::m_job_make_folders},
        {"Taking a sample of the game data", TextId::m_job_sample_data},
        {"Swapping in the new copy", TextId::m_job_swap_new_copy},
        {"Checking the game data", TextId::m_checking_the_game_data},
        {"Checking its other parts", TextId::m_checking_its_other_parts},
        {"Checking what was written", TextId::m_checking_what_was_written},
        {"Checking every byte", TextId::m_checking_every_byte},
        {"Checking every byte of the new copy", TextId::m_checking_every_byte},
        {"Compressing the game data", TextId::m_compressing_the_game_data},
        {"Measuring the game data", TextId::m_measuring_the_game_data},
        {"Writing", TextId::m_writing},
        {"Deleting", TextId::m_deleting},
        {"Extracting", TextId::m_extracting},
        {"Extracting its program", TextId::m_extracting},
        {"Extracting its other parts", TextId::m_extracting},
        {"Extracting the game data", TextId::m_extracting},
        {"Reading all of it", TextId::m_reading_all_of_it},
        {"Getting it ready for the console", TextId::m_getting_it_ready_for_the_console},
        {"Hashing what's still in memory", TextId::m_hashing},
        {"Hashing", TextId::m_hashing},
        {"Having the console", TextId::m_having_the_console},
        {"Reading the new copy", TextId::m_reading_the_new_copy},
        {"Reading its list of files", TextId::m_finding_its_files},
        {"Looking through its files", TextId::m_finding_its_files},
    };
    for (const auto& entry : labels)
        if (entry.raw == label) return uiText(entry.message);
    return label;
}

std::string uiFormat(TextId message, std::initializer_list<UiArgument> args) {
    std::string_view pattern(uiText(message));
    std::string result;
    for (size_t pos = 0; pos < pattern.size();) {
        auto open = pattern.find('{', pos);
        if (open == std::string_view::npos) { result.append(pattern.substr(pos)); break; }
        result.append(pattern.substr(pos, open - pos));
        auto close = pattern.find('}', open + 1);
        if (close == std::string_view::npos) { result.append(pattern.substr(open)); break; }
        auto name = pattern.substr(open + 1, close - open - 1);
        bool found = false;
        for (const auto& arg : args)
            if (arg.name == name) { result.append(arg.value); found = true; break; }
        if (!found) result.append(pattern.substr(open, close - open + 1));
        pos = close + 1;
    }
    return result;
}
}
