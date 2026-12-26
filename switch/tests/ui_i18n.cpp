#include "../app/ui_i18n.h"
#include <cassert>
#include <string>

using namespace hbp;

static std::string overviewLine(TextId id, const char* size) {
    return uiFormat(id, {{"size", uiArg(size)}});
}
static std::string games(int n) {
    return uiFormat(uiCountForm(n, TextId::m_game_count_one, TextId::m_game_count_other),
                    {{"count", uiArg(n)}});
}
static std::string maybeSaveMore(int n) {
    return uiFormat(uiCountForm(n, TextId::m_overview_may_save_more_one, TextId::m_overview_may_save_more_other),
                    {{"count", uiArg(n)}});
}

int main() {
    for (const auto locale : {"ja", "ko", "zh-Hans", "zh-Hant"}) {
        for (const int n : {0, 1, 2}) assert(uiPluralFor(locale, n) == UiPlural::Other);
    }
    assert(uiPluralFor("fr", 0) == UiPlural::One && uiPluralFor("fr", 1) == UiPlural::One);
    assert(uiPluralFor("fr", 2) == UiPlural::Other);
    assert(uiPluralFor("ru", 1) == UiPlural::One && uiPluralFor("ru", 21) == UiPlural::One);
    assert(uiPluralFor("ru", 2) == UiPlural::Few && uiPluralFor("ru", 22) == UiPlural::Few);
    for (const int n : {0, 5, 11, 12, 14, 111}) assert(uiPluralFor("ru", n) == UiPlural::Many);
    assert(uiPluralFor("pt-PT", 0) == UiPlural::Other && uiPluralFor("pt-BR", 0) == UiPlural::One);

    setUiSystemLanguage("zh-Hans-CN");
    selectUiLanguage("auto");
    assert(usesSimplifiedChineseUi());
    assert(std::string(uiText(TextId::m_interface_language)) == "界面语言");
    assert(overviewLine(TextId::m_overview_save_at_least, "5.2 GB") == "至少可节省 5.2 GB");
    assert(overviewLine(TextId::m_overview_free_at_least, "80 MB") == "至少可释放 80 MB");
    assert(games(0) == "0 个游戏" && games(1) == "1 个游戏" && games(22) == "22 个游戏");
    assert(uiFormat(TextId::m_list_version_with_update, {{"version", uiArg("1.2.3")}}) == "版本 1.2.3（含更新）");
    assert(uiFormat(TextId::m_list_loc_named, {{"location", uiArg("USB-A")}}) == "位于 USB-A");
    assert(maybeSaveMore(2) == "2 个游戏可能还能省空间，完整分析后可确认");
    assert(std::string(uiText(TextId::m_view_to_do)) == "待处理");
    assert(std::string(uiText(TextId::m_may_save_more_thorough_analysis_measures_it)) == "可能还能省空间，完整分析后可确认");
    assert(std::string(uiText(TextId::m_help_body_sd_card)).find("虚报容量") != std::string::npos);
    assert(uiFormat(TextId::m_remove_confirm_many_folders, {{"action", uiArg("删除")}, {"count", uiArg(3)}}) == "确定删除 3 个文件夹吗？");
    assert(uiFormat(TextId::m_details_system_too_old, {{"required", uiArg("21.0.0")}, {"current", uiArg("20.5.0")}}) == "需要 21.0.0，当前为 20.5.0");
    assert(uiFormat(TextId::m_sd_capacity_vs_claimed, {{"actual", uiArg("32 GB")}, {"claimed", uiArg("256 GB")}}) == "实测约 32 GB，并非标示的 256 GB。");
    assert(uiFormat(TextId::m_update_getting_version, {{"version", uiArg("1.5.7")}}) == "正在下载 1.5.7");
    assert(uiFormat(TextId::m_battery_stopped_before_next, {{"percent", uiArg(14)}}).find("14%") != std::string::npos);

    assert(uiFormat(TextId::m_progress_analyzing, {{"name", uiArg("sdmc:/我的游戏 {percent}.nsp")}})
        == "正在分析 sdmc:/我的游戏 {percent}.nsp");
    assert(uiFormat(TextId::m_saving_files_position, {{"total", uiArg(12)}, {"current", uiArg(2)}})
        == "正在保存第 2 / 12 个文件");
    assert(uiCountForm(1, TextId::m_file_count_one, TextId::m_file_count_other) == TextId::m_file_count_other);

    selectUiLanguage("en");
    assert(!usesSimplifiedChineseUi());
    assert(std::string(uiText(TextId::m_interface_language)) == "Interface language");
    assert(overviewLine(TextId::m_overview_save_at_least, "5.2 GB") == "You can save at least 5.2 GB");
    assert(games(0) == "0 games" && games(1) == "1 game" && games(22) == "22 games");
    assert(uiFormat(TextId::m_list_version_with_update, {{"version", uiArg("1.2.3")}}) == "Version 1.2.3 with its update");
    assert(uiFormat(TextId::m_list_loc_named, {{"location", uiArg("USB-A")}}) == "On USB-A");
    assert(maybeSaveMore(1) == "1 may save more: Thorough analysis measures it");
    assert(maybeSaveMore(2) == "2 may save more: Thorough analysis measures them");
    assert(std::string(uiText(TextId::m_view_to_do)) == "To do");
    assert(std::string(uiText(TextId::m_help_body_sd_card)).find("fake card") != std::string::npos);
    assert(uiCountForm(1, TextId::m_file_count_one, TextId::m_file_count_other) == TextId::m_file_count_one);
    const auto plural = uiCountForm(2, TextId::m_file_count_one, TextId::m_file_count_other);
    assert(uiFormat(plural, {{"count", uiArg(2)}}) == "2 files");

    setUiSystemLanguage("zh-TW");
    selectUiLanguage("auto");
    assert(!usesSimplifiedChineseUi());
    assert(usesCjkLineBreaks());
    assert(std::string(uiText(TextId::m_interface_language)) == "介面語言");
    assert(overviewLine(TextId::m_overview_save_at_least, "5.2 GB") == "至少可節省 5.2 GB");
    assert(games(0) == "0 個遊戲" && games(1) == "1 個遊戲" && games(22) == "22 個遊戲");
    assert(uiFormat(TextId::m_list_version_with_update, {{"version", uiArg("1.2.3")}}) == "版本 1.2.3（含更新）");
    assert(uiFormat(TextId::m_list_loc_named, {{"location", uiArg("USB-A")}}) == "位於 USB-A");
    assert(maybeSaveMore(2) == "2 個遊戲可能還能節省空間，可用完整分析測量");
    assert(std::string(uiText(TextId::m_view_to_do)) == "待處理");
    assert(std::string(uiText(TextId::m_help_body_sd_card)).find("虛報容量") != std::string::npos);
    assert(uiCountForm(1, TextId::m_file_count_one, TextId::m_file_count_other) == TextId::m_file_count_other);
    setUiSystemLanguage("zh-CN");
    selectUiLanguage("auto");
    assert(usesSimplifiedChineseUi());
    struct LocaleSample { const char* setting; const char* system; const char* nativeName; const char* continueAction; };
    const LocaleSample samples[] = {
        {"en", "en-GB", "English", "Keep going"},
        {"de", "de", "Deutsch", "Fortfahren"},
        {"es", "es-419", "Español", "Continuar"},
        {"fr", "fr-CA", "Français", "Continuer"},
        {"it", "it", "Italiano", "Continua"},
        {"ja", "ja", "日本語", "続行する"},
        {"ko", "ko", "한국어", "계속 진행"},
        {"nl", "nl", "Nederlands", "Doorgaan"},
        {"pt", "pt-BR", "Português", "Continuar"},
        {"ru", "ru", "Русский", "Продолжить"},
        {"zh-Hans", "zh-CN", "简体中文", "继续"},
        {"zh-Hant", "zh-TW", "繁體中文", "繼續"},
    };
    auto cursor = std::string_view("auto");
    for (const auto& sample : samples) {
        cursor = nextUiLanguage(cursor, 1);
        assert(cursor == sample.setting);
        assert(isUiLanguagePreference(sample.setting));
        assert(std::string(uiLanguageLabel(sample.setting)) == sample.nativeName);
        selectUiLanguage(sample.setting);
        assert(std::string(uiText(TextId::m_keep_going)) == sample.continueAction);
        setUiSystemLanguage(sample.system);
        selectUiLanguage("auto");
        assert(std::string(uiText(TextId::m_keep_going)) == sample.continueAction);
    }
    assert(nextUiLanguage(cursor, 1) == "auto");
    assert(nextUiLanguage("auto", -1) == "zh-Hant");
    selectUiLanguage("ko");
    assert(usesCjkLineBreaks() && std::string(uiText(TextId::m_stop_now)) == "지금 중지");
    selectUiLanguage("en");
    const std::string fallback = uiText(TextId::m_reason_damaged_update);
    selectUiLanguage("de");
    assert(!usesCjkLineBreaks() && std::string(uiText(TextId::m_reason_damaged_update)) != fallback);
    setUiSystemLanguage("unsupported-Locale");
    selectUiLanguage("auto");
    assert(std::string(uiText(TextId::m_reason_damaged_update)) == fallback);
    selectUiLanguage("zh-Hans");
    assert(uiFormat(TextId::m_inside_search_trail, {{"query",uiArg("内容.txt")}}) == "“内容.txt”的搜索结果");
    assert(uiFormat(TextId::m_inside_found_count, {{"count",uiArg(0)}}) == "找到 0 项");
    assert(uiFormat(uiCountForm(2,TextId::m_inside_item_count_one,TextId::m_inside_item_count_other), {{"count",uiArg(2)}}) == "2 项");
    selectUiLanguage("fr");
    assert(uiFormat(TextId::m_inside_found_count, {{"count",uiArg(23)}}) == "Résultats : 23");
    selectUiLanguage("zh-Hans");
    assert(uiJobLabel("Compressing") == "正在压缩");
    assert(uiJobLabel("Repacking") == "正在重新打包");
    assert(uiJobLabel("Renaming it") == "正在重命名");
    assert(uiJobLabel("Writing test files") == "正在写入测试文件");
    assert(uiJobLabel("Checking the game data") == uiText(TextId::m_checking_the_game_data));
    assert(uiJobLabel("Custom diagnostic 0x1234") == "Custom diagnostic 0x1234");
    selectUiLanguage("ja");
    assert(uiJobLabel("Repacking") == "再パック中");
    assert(!isUiLanguagePreference("xxx"));
}
