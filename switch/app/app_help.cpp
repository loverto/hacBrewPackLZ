#include "ui_i18n.h"
// Help: a few lines on what people most often need to know, what to try next when something fails, a report of what happened
// that can be sent without any keys in it, and spotting an official update installed over a game this tool rebuilt.
#include <ctime>

#include "app_internal.h"

#include "../core/nca.h"

namespace hbp {

using namespace app;

namespace app {

// The same topics as docs/help.md, which says more, and which each one's code leads to.
const HelpTopic HelpTopics[] = {
    {TextId::m_a_game_won_t_start,
     TextId::m_help_body_start_failure,
     "a-game-wont-start"},
    {TextId::m_updating_a_compressed_game,
     TextId::m_help_body_updating,
     "updating-a-game"},
    {TextId::m_a_key_is_missing,
     TextId::m_help_body_keys,
     "missing-keys"},
    {TextId::m_a_ticket_is_missing,
     TextId::m_help_body_tickets,
     "missing-tickets"},
    {TextId::m_why_some_games_barely_shrink,
     TextId::m_help_body_minimal_savings,
     "games-that-barely-shrink"},
    {TextId::m_installing_from_a_pc_or_phone,
     TextId::m_help_body_sending,
     "sending-games-to-the-switch"},
    {TextId::m_where_things_are,
     TextId::m_help_body_file_paths,
     "where-things-are"},
    {TextId::m_help_topic_sd_safety,
     TextId::m_help_body_sd_card,
     "keeping-the-sd-card-safe"},
};
const size_t HelpTopicCount = sizeof(HelpTopics) / sizeof(HelpTopics[0]);

/// What the file system's own error code (2002-NNNN) in a failure means, where nothing in its words says: each number, or range of them, as
/// the system's list of them has it. The first code with a meaning goes; null if there's none. As Help.FileSystemCodeReason on the PC.
static TextId reasonForFileSystemCode(const std::string& failure) {
    for (size_t at = failure.find("(2002-"); at != std::string::npos; at = failure.find("(2002-", at + 6)) {
        if (at + 11 > failure.size() || failure[at + 10] != ')')
            continue;
        int code = 0;
        bool digits = true;
        for (size_t i = at + 6; i < at + 10; i++) {
            digits = digits && failure[i] >= '0' && failure[i] <= '9';
            code = code * 10 + (failure[i] - '0');
        }
        if (!digits)
            continue;
        if (code == 1)
            return TextId::m_a_file_it_needed_isn_t_there_any_more;
        if (code == 2)
            return TextId::m_reason_other_file_same_name;
        if (code == 7)
            return TextId::m_a_file_it_needed_was_in_use_try_again;
        if (code >= 30 && code <= 45)
            return TextId::m_there_isn_t_enough_free_space;
        if (code == 1004)
            return TextId::m_this_game_s_ticket_is_missing;
        if (code >= 2000 && code <= 2499)
            return TextId::m_the_sd_card_couldn_t_be_reached_check_it_s_in_properly;
        if (code >= 2500 && code <= 2999)
            return TextId::m_the_game_card_couldn_t_be_read_check_it_s_in_properly;
        if (code >= 3200 && code <= 3499)
            return TextId::m_there_isn_t_enough_memory;
        if (code >= 3500 && code <= 3999)
            return TextId::m_the_console_s_own_storage_couldn_t_be_reached_restart_it;
        // The SD card's FAT itself, before the rest of what says data is corrupted.
        if (code >= 4681 && code <= 4699)
            return TextId::m_the_sd_card_s_file_system_is_damaged_check_it_on_a_pc;
        if (code >= 4000 && code <= 4999)
            return TextId::m_damaged_dump_or_download_it_again;
    }
    return TextId::Count;
}

TextId plainReasonId(const std::string& failure) {
    auto has = [&](const char* text) { return failure.find(text) != std::string::npos; };
    // The card's own trouble first, as some of it says "damaged" too.
    if (has("file system it was writing to is damaged"))
        return TextId::m_the_sd_card_s_file_system_is_damaged_check_it_on_a_pc;
    // What was just written came back damaged, whatever the system's words for it (DamagedData).
    if (has("What was just written came back damaged"))
        return TextId::m_the_sd_card_may_be_failing_check_it_on_a_pc;
    if (has("(2001-0123)"))
        return TextId::m_the_sd_card_stopped_answering_open_the_app_again;
    if (has("(2001-0106)") || has("(2001-0105)"))
        return TextId::m_the_sd_card_was_busy_try_again;
    // Before anything the firmware's own error, which follows, could be taken for (Replacer::checkConsole, checkNewCopy). The words before 1.6
    // too, as a report from an older version still says them.
    if (has("can't start compressed games yet") || has("firmware won't read compressed games"))
        return TextId::m_this_console_can_t_start_compressed_games_yet;
    if (has("doesn't read back the same"))
        return TextId::m_the_sd_card_may_be_failing_check_it_on_a_pc;
    if (has("differently from"))
        return TextId::m_the_new_copy_didn_t_come_out_right_so_the_original_stays;
    if (has("isn't a readable NCA3") || has("header_key"))
        return TextId::m_your_keys_can_t_open_this_game;
    if (has("not in your keys") || has("not in the keyset"))
        return TextId::m_your_keys_are_too_old_for_this_game;
    if (has("needs a title key") || has("personalized ticket"))
        return TextId::m_this_game_s_ticket_is_missing;
    // Where an update laid over its game fails its hash check, which of the two it was (NcaFile::whyMismatch). Where that can't be told, it
    // says it could be either, as every such failure before 1.5.3 did.
    if (has("so the game is damaged"))
        return TextId::m_reason_damaged_game;
    // An update whose table leaves part of its section out stops there, before any hash check: the update is damaged too.
    if (has("so the update is damaged") || has("isn't covered by the update's table"))
        return TextId::m_reason_damaged_update;
    if (has("made for a different copy of the game"))
        return has("not the original") ? TextId::m_reason_wrong_update_use_original : TextId::m_reason_wrong_update_get_matching;
    if (has("doesn't belong to this base game"))
        return TextId::m_reason_wrong_update_or_corrupt;
    // An update over a game compressed or repacked with an earlier update in it and no map, which that update's file or the original game makes
    // up for (checkUpdateFits). A saved error from before can still say it "doesn't fit it by itself".
    if (has("in it already, so it doesn't have all of the original game") || has("doesn't fit it by itself"))
        return TextId::m_reason_need_earlier_update;
    // A game compressed or repacked that doesn't have all of the original game an update needs. Saved errors from before can still say "the
    // compressed copy doesn't have", or that the update "doesn't fit the compressed copy".
    if (has("compressed game doesn't have") || has("repacked game doesn't have") || has("cut-down game doesn't have") || has("game that's installed doesn't have") ||
        has("compressed copy doesn't have") || has("doesn't fit the compressed copy"))
        return TextId::m_update_original_on_sd;
    if (has("can't be added to the game that's installed") || has("doesn't fit the game that's installed"))
        return TextId::m_reason_installed_wrong_update;
    if (has("enough room") || has("not enough space"))
        return TextId::m_there_isn_t_enough_free_space;
    if (has("Couldn't tell how much room is left"))
        return TextId::m_reason_free_space_query_failed;
    if (has("enough memory") || has("enough free memory"))
        return TextId::m_there_isn_t_enough_memory;
    if (has("can't be found any more"))
        return TextId::m_the_pc_it_was_on_stopped_sharing_it;
    // The system's own code, where the words don't say.
    if (const TextId coded = reasonForFileSystemCode(failure); coded != TextId::Count)
        return coded;
    // Anything else that stops a DLC going into its game's file (saveNsps), as on the PC. With the setting off, the game is made without it.
    if (failure.rfind("Its DLC", 0) == 0)
        return TextId::m_a_dlc_is_damaged_get_it_again_or_turn_off_game_and_dlc_in_one;
    if (has("damaged") || has("hash check failed") || has("doesn't match") || has("lies outside") || has("cut short") || has("BKTR") ||
        has("ended earlier than expected"))
        return TextId::m_damaged_dump_or_download_it_again;
    return TextId::Count;
}

std::string plainReason(const std::string& failure) {
    const auto id = plainReasonId(failure);
    return uiText(id == TextId::Count ? TextId::m_reason_no_summary : id);
}

std::string plainReasonOrRaw(const std::string& failure) {
    const auto id = plainReasonId(failure);
    return id == TextId::Count ? failure : uiText(id);
}

std::string withNextStep(const std::string& failure) {
    auto has = [&](const char* text) { return failure.find(text) != std::string::npos; };
    const char* next = nullptr;
    if (has("isn't a readable NCA3") || has("header_key"))
        next = "Your keys file may not be this console's, or may be damaged: dump it again with Lockpick_RCM.";
    else if (has("not in your keys"))
        next = "Update the console's system version, then dump your keys again with Lockpick_RCM.";
    else if (has("needs a title key") || has("personalized ticket"))
        next = "Use a copy of the game that has its ticket, or open this app on the system the game was bought on.";
    else if (has("so the game is damaged"))
        next = "Dump or download the game again.";
    else if (has("so the update is damaged") || has("isn't covered by the update's table"))
        next = "Download the update again.";
    else if (has("made for a different copy of the game"))
        next = has("not the original") ? "Give the original game, or the earlier update's file too." : "Get the update made for this one.";
    // "a part", as a game compressed or repacked says when it doesn't have one an update reads, in this wording or the one before 1.5. An update
    // that can't be made part of an installed game says "parts", with what to do already.
    else if (has("doesn't belong to this base game") || has("a part of the original game that the"))
        next = "If the game was compressed or repacked with an earlier update in it, or its developer compressed it, the original game is needed for this update.";
    else if (has("BKTR") || has("damaged") || has("doesn't match") || has("lies outside the file") || has("cut short"))
        next = uiText(TextId::m_dump_or_download_it_again_and_check_that_an_update_is_for_this);
    else if (has("Something unexpected went wrong"))
        next = "Please report it, from + and then Help.";
    if (!next || has(next))
        return failure;
    std::string text = failure;
    while (!text.empty() && (text.back() == '.' || text.back() == ' '))
        text.pop_back();
    return text + ". " + next;
}

}  // namespace app

namespace {

/// Every key's value taken out, whatever the case it's in, which nothing here should ever have written down, but a report
/// is sent to someone else, so it's made sure of.
std::string withoutKeys(std::string text, const std::vector<std::string>& secrets) {
    std::set<std::string> known(secrets.begin(), secrets.end());
    std::set<size_t> lengths;
    for (auto& secret : secrets)
        lengths.insert(secret.size());
    auto isHex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); };
    size_t i = 0;
    while (i < text.size()) {
        if (!isHex(text[i])) {
            i++;
            continue;
        }
        size_t end = i;
        while (end < text.size() && isHex(text[end]))
            end++;
        std::string run = text.substr(i, end - i);
        for (auto& c : run)
            c = (char)tolower((unsigned char)c);
        bool found = false;
        for (size_t length : lengths) {
            for (size_t at = 0; at + length <= run.size() && !found; at++) {
                if (known.count(run.substr(at, length))) {
                    text.replace(i, end - i, uiText(TextId::m_key_left_out));
                    end = i + strlen(uiText(TextId::m_key_left_out));
                    found = true;
                }
            }
            if (found)
                break;
        }
        i = end;
    }
    return text;
}

/// Every 8 bytes of every key, as a register would show them either way round, which is how much of a key a crash report's
/// registers could hold. Only stretches that look like key, as some keys hold long runs of zeros, which ordinary numbers would match.
std::set<std::string> keyHalves(const std::vector<std::string>& secrets) {
    std::set<std::string> halves;
    for (auto& secret : secrets) {
        for (size_t at = 0; at + 16 <= secret.size(); at += 2) {
            std::string forward = secret.substr(at, 16);
            std::set<std::string> different;
            int zeros = 0;
            for (size_t i = 0; i < 16; i += 2) {
                different.insert(forward.substr(i, 2));
                zeros += forward.compare(i, 2, "00") == 0 ? 1 : 0;
            }
            if (different.size() < 5 || zeros > 2)
                continue;
            std::string backward;
            for (size_t i = 16; i >= 2; i -= 2)
                backward += forward.substr(i - 2, 2);
            halves.insert(forward);
            halves.insert(backward);
        }
    }
    return halves;
}

/// Atmosphère's own reports of what crashed lately, the newest few. What they copy out of memory is left out, as memory could
/// hold anything, and so is any register that holds part of a key.
std::string crashReports(const std::vector<std::string>& folders, const std::vector<std::string>& secrets) {
    constexpr size_t Newest = 5;
    constexpr long long MonthSeconds = 30LL * 24 * 3600;
    constexpr size_t MostLines = 300;
    struct Found {
        long long when;
        std::string path, name;
    };
    std::vector<Found> found;
    long long now = (long long)time(nullptr);
    for (auto& folder : folders) {
        try {
            if (!sys::isDirectory(folder))
                continue;
            for (auto& entry : sys::list(folder, false)) {
                if (entry.isDirectory || !endsWithNoCase(entry.name, ".log"))
                    continue;
                // Named for when it happened, in seconds, then what crashed.
                long long when = atoll(entry.name.c_str());
                bool dated = when > 1000000000LL && when < 4000000000LL;
                if (dated && now > 1000000000LL && now - when > MonthSeconds)
                    continue;
                found.push_back(Found{when, joinPath(folder, entry.name), fileNameOf(folder) + "/" + entry.name});
            }
        } catch (const ToolError&) {
        }
    }
    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.when > b.when; });
    if (found.size() > Newest)
        found.resize(Newest);

    std::set<std::string> halves = keyHalves(secrets);
    auto isHex = [](char c) { return isxdigit((unsigned char)c) != 0; };
    std::string text;
    for (auto& report : found) {
        std::string contents;
        try {
            contents = readTextFile(report.path);
        } catch (const ToolError& e) {
            text += "--- " + report.name + ": couldn't be read, " + e.what() + "\n";
            continue;
        }
        text += "--- " + report.name + "\n";
        size_t lines = 0, dumped = 0;
        forEachLine(contents, [&](std::string line) {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            // A line of memory is bytes, two hex digits each, a row of them.
            int bytes = 0;
            for (size_t i = 0; i + 1 < line.size(); i++) {
                if (isHex(line[i]) && isHex(line[i + 1]) && (i == 0 || line[i - 1] == ' ') && (i + 2 == line.size() || line[i + 2] == ' '))
                    bytes++;
            }
            if (bytes >= 8) {
                dumped++;
                return;
            }
            if (lines >= MostLines)
                return;
            // Registers are 16 hex digits.
            for (size_t i = 0; i < line.size();) {
                if (!isHex(line[i])) {
                    i++;
                    continue;
                }
                size_t end = i;
                while (end < line.size() && isHex(line[end]))
                    end++;
                std::string run = line.substr(i, end - i);
                for (auto& c : run)
                    c = (char)tolower((unsigned char)c);
                if (run.size() == 16 && halves.count(run)) {
                    line.replace(i, end - i, "[left out]");
                    end = i + strlen("[left out]");
                }
                i = end;
            }
            text += line + "\n";
            lines++;
        });
        if (dumped > 0)
            text += format("(%d lines copied out of memory left out)\n", (int)dumped);
    }
    return found.empty() ? uiText(TextId::m_none_from_the_last_month) : text;
}

const char* stateName(int state) {
    static const char* const names[] = {"ready", "working", "done", "failed"};
    return state >= 0 && state < 4 ? names[state] : "?";
}

}  // namespace

void App::showHelpTopic(size_t index) {
    if (index >= HelpTopicCount)
        return;
    const HelpTopic& topic = HelpTopics[index];
    auto dialog = std::make_unique<Dialog>();
    dialog->title = topic.title.c_str();
    forEachLine(topic.text.c_str(), [&](const std::string& line) {
        if (!line.empty())
            dialog->paragraphs.push_back(line);
    });
    dialog->qr = std::string(HelpPage) + "#" + topic.anchor;
    dialog->qrCaption = uiText(TextId::m_more_on_a_phone);
    dialog->choices = {{"OK", nullptr}};
    dialog->cancelChoice = 0;
    _menu.reset();
    _dialog = std::move(dialog);
    _dirty = true;
}

namespace app {

/// Where reports go: the report service in report-service/. With no address, reports are saved on the SD card.
constexpr const char* ReportServiceUrl = "https://hacbrewpacklz-reports.hacbrewpacklz.workers.dev";

/// Somewhere else to send them, for testing, or "none" for nowhere.
std::string reportAddress() {
    const char* test = getenv("HBP_TEST_REPORT_SITE");
    if (test && std::string(test) == "none")
        return "";
    return test && *test ? test : ReportServiceUrl;
}

std::string jsonString(const std::string& text) {
    std::string out = "\"";
    for (unsigned char c : text) {
        if (c == '"' || c == '\\')
            out += '\\', out += (char)c;
        else if (c == '\n')
            out += "\\n";
        else if (c == '\r')
            out += "\\r";
        else if (c == '\t')
            out += "\\t";
        else if (c < 0x20)
            out += format("\\u%04x", c);
        else
            out += (char)c;
    }
    return out + "\"";
}

/// A string or a number from a reply, which is all there is to them.
std::string jsonValue(const std::string& json, const char* name) {
    std::string key = std::string("\"") + name + "\":";
    size_t at = json.find(key);
    if (at == std::string::npos)
        return "";
    at += key.size();
    if (at < json.size() && json[at] == '"') {
        size_t end = json.find('"', at + 1);
        return end == std::string::npos ? "" : json.substr(at + 1, end - at - 1);
    }
    size_t end = json.find_first_of(",}", at);
    return json.substr(at, end == std::string::npos ? std::string::npos : end - at);
}

}  // namespace app

/// A name this copy made up for itself the first time, so the service can tell one console from another and nothing more.
std::string App::deviceName() {
    std::string path = _platform.dataFolder() + "/device.txt";
    if (sys::exists(path)) {
        std::string known = readSaved("device.txt");
        while (!known.empty() && (known.back() == '\n' || known.back() == '\r'))
            known.pop_back();
        if (known.size() == 32)
            return known;
    }
    u8 bytes[16];
    sys::randomBytes(bytes, sizeof(bytes));
    std::string made;
    for (u8 b : bytes)
        made += format("%02x", b);
    try {
        sys::File file(path, sys::File::Mode::Create);
        file.write(0, made.data(), made.size());
        file.flush();
    } catch (const ToolError&) {
    }
    return made;
}

/// Straight to the developer, with what the person typed, and what came of it said once it's back. With nowhere to send it, or no internet,
/// it's saved on the SD card instead.
void App::reportProblem(const std::string& kind, const std::string& fingerprint, const std::string& about, bool askWhatHappened) {
    if (_reporting)
        return;
    if (!askWhatHappened) {
        sendReport(kind, fingerprint, about, "");
        return;
    }
    // The system's keyboard holds up the screen for as long as it's open, which isn't the app not answering.
    _watchPaused = true;
    std::optional<std::string> typed = _platform.typeText(uiText(TextId::m_what_were_you_doing_which_game_and_what_you_pressed), 500);
    _aliveAt = sys::now();
    _watchPaused = false;
    // Cancelling the keyboard cancels the report.
    if (!typed)
        return;
    // Then it's asked, with B as no. The keyboard's own buttons aren't the ones anyone goes by, and B on it had the report sent.
    std::string said = *typed;
    bool sending = !reportAddress().empty() && _platform.isOnline();
    auto dialog = std::make_unique<Dialog>();
    dialog->title = sending ? uiText(TextId::m_send_this_report) : uiText(TextId::m_save_this_report);
    dialog->paragraphs.push_back(sending ? uiText(TextId::m_it_goes_straight_to_the_developer_with_the_version_your_settin)
                                         : uiText(TextId::m_it_s_saved_on_the_sd_card_with_the_version_your_settings_the_l));
    if (!said.empty()) {
        // Not cut in the middle of a letter.
        size_t most = said.size();
        if (most > 200) {
            most = 200;
            while (most > 0 && ((unsigned char)said[most] & 0xC0) == 0x80)
                most--;
        }
        dialog->paragraphs.push_back(uiFormat(TextId::m_report_user_text, {{"text", uiArg(said.substr(0, most) + (most < said.size() ? "..." : ""))}}));
    }
    dialog->choices.push_back({sending ? uiText(TextId::m_send_it) : uiText(TextId::m_save_it), [this, kind, fingerprint, about, said] { sendReport(kind, fingerprint, about, said); }});
    dialog->choices.push_back({uiText(TextId::m_cancel), nullptr});
    dialog->cancelChoice = 1;
    _menu.reset();
    _dialog = std::move(dialog);
    _dirty = true;
}

/// What's in a report goes to the developer, or is saved where it can be posted from, with what was typed first.
void App::sendReport(const std::string& kind, const std::string& fingerprint, const std::string& about, const std::string& said) {
    if (_reporting)
        return;
    std::string report = reportText();
    if (reportAddress().empty() || !_platform.isOnline()) {
        saveReport(said);
        return;
    }
    _reporting = true;
    _reportThread.join();
    showMessage(uiText(TextId::m_sending_the_report), uiText(TextId::m_it_goes_straight_to_the_developer_with_the_version_your_settin));
    _reportThread.start([this, said, report, kind, fingerprint, about] {
        constexpr size_t Most = 800000;
        std::string body = report.size() > Most ? "[...]\n" + report.substr(report.size() - Most) : report;
        std::string title = !about.empty() ? about : said.empty() ? std::string(uiText(TextId::m_a_report_from_the_switch)) : said.substr(0, 80);
        std::string json = "{\"app\":\"hacBrewPackLZ\",\"version\":" + jsonString(AppVersion) + ",\"platform\":\"Switch\",\"kind\":" + jsonString(kind) +
            ",\"fingerprint\":" + jsonString(fingerprint) + ",\"title\":" + jsonString(title) + ",\"said\":" + jsonString(said) + ",\"report\":" + jsonString(body) +
            ",\"device\":" + jsonString(deviceName()) + ",\"count\":1}";
        std::string noticeTitle, noticeText;
        try {
            auto reply = _platform.post(reportAddress() + "/report", json, [] { return true; });
            std::string text(reply.second.begin(), reply.second.end());
            std::string status = jsonValue(text, "status");
            if (reply.first == 200 && status == "received") {
                noticeTitle = uiText(TextId::m_report_sent);
                noticeText = uiFormat(TextId::m_dialog_report_id, {{"id", uiArg(jsonValue(text, "id"))}});
            } else if (reply.first == 200 && (status == "fixed" || status == "known")) {
                std::string fixedIn = jsonValue(text, "fixedIn");
                noticeTitle = uiText(TextId::m_a_known_problem);
                noticeText = status == "fixed" && !fixedIn.empty() ? uiFormat(TextId::m_dialog_fixed_version, {{"version", uiArg(fixedIn)}}) : uiText(TextId::m_it_s_known_and_being_worked_on);
            } else {
                std::string why = jsonValue(text, "error");
                throw ToolError(why.empty() ? uiFormat(TextId::m_the_report_service_said_ld, {{"arg1", uiArg(reply.first)}}) : why);
            }
        } catch (const std::exception& e) {
            logLine(std::string("The report couldn't be sent: ") + e.what());
            noticeTitle = uiText(TextId::m_report_saved_instead);
            noticeText = uiFormat(TextId::m_dialog_report_saved, {{"reason", uiArg(e.what())}, {"path", uiArg(_platform.dataFolder() + "/report.txt")}});
            try {
                std::string text = said.empty() ? report : "What I was doing: " + said + "\n\n" + report;
                sys::File file(_platform.dataFolder() + "/report.txt", sys::File::Mode::Create);
                file.write(0, text.data(), text.size());
                file.flush();
            } catch (const ToolError& saving) {
                noticeText = uiFormat(TextId::m_dialog_report_failed, {{"reason", uiArg(saving.what())}});
            }
        }
        {
            sys::Lock lock(_mutex);
            _updateNoticeTitle = noticeTitle;
            _updateNoticeText = noticeText;
            _dirty = true;
        }
        _reporting = false;
    }, -1, 1 << 18);
}

std::string App::reportText() {
    std::string text = format("hacBrewPackLZ %s, a report of what happened\n", AppVersion);
    time_t now = time(nullptr);
    char when[64] = {};
    if (struct tm* local = localtime(&now))
        strftime(when, sizeof(when), "%Y-%m-%d %H:%M", local);
    text += format("Made %s\n%s\n", when, _platform.aboutSystem().c_str());

    std::string settings;
    try {
        settings = readSaved("settings.txt");
    } catch (const ToolError&) {
    }
    text += "\n== Settings\n" + settings;

    {
        sys::Lock lock(_mutex);
        static const char* const tabs[TabCount] = {"Installed games", "Game files"};
        for (int tab = 0; tab < TabCount; tab++) {
            text += format("\n== %s\n", tabs[tab]);
            for (auto& row : _rows) {
                if (row.tab != tab)
                    continue;
                text += format("%s  %s  %s  %s, %s", row.key.c_str(), row.name.c_str(), row.version.c_str(), stateName((int)row.state), formatSize(row.now).c_str());
                if (row.hasEstimate)
                    text += format(", %s after", formatSize(row.estimate.outputBytes).c_str());
                if (!row.ticked)
                    text += ", not ticked";
                text += "\n";
                for (auto* said : {&row.blocked, &row.message, &row.belowMinimum}) {
                    if (!said->empty())
                        text += "    " + *said + "\n";
                }
            }
        }
        if (!_results.empty()) {
            text += "\n== The last job: " + _resultsTitle + " " + _resultsDetail + "\n";
            for (auto& result : _results)
                text += result.name + ": " + result.outcome + (result.message.empty() ? "" : " (" + result.message + ")") + "\n";
        }
    }

    try {
        text += "\n== How opening went\n" + readTextFile(_platform.dataFolder() + "/opening.txt");
    } catch (const ToolError&) {
        text += "(not there)\n";
    }
    std::vector<std::string> secrets = _keyset.secrets();
    text += "\n== What Atmosph\xC3\xA8re says crashed lately\n" + crashReports(_platform.crashReportFolders(), secrets);
    {
        sys::Lock lock(_logMutex);
        text += format("\n== The last %d lines of what the app has said\n", (int)_recentLog.size());
        for (auto& line : _recentLog)
            text += line;
    }
    // The end of the time before's log, as what went wrong is often in it: opening the app again to report it starts a new one.
    try {
        std::string before = readTextFile(_platform.dataFolder() + "/log before.txt");
        constexpr int Lines = 150;
        size_t from = before.size();
        for (int lines = 0; from > 0 && lines <= Lines; from--) {
            if (before[from - 1] == '\n')
                lines++;
        }
        if (from > 0)
            from++;
        text += "\n== The end of the log of the time before\n" + before.substr(std::min(from, before.size()));
    } catch (const ToolError&) {
        text += "\n== The end of the log of the time before\n(not there)\n";
    }
    return withoutKeys(text, secrets);
}

void App::saveReport(const std::string& said) {
    std::string path = _platform.dataFolder() + "/report.txt";
    auto dialog = std::make_unique<Dialog>();
    try {
        std::string text = said.empty() ? reportText() : "What I was doing: " + said + "\n\n" + reportText();
        {
            sys::File file(path, sys::File::Mode::Create);
            file.write(0, text.data(), text.size());
            file.flush();
        }
        sys::commit(path);
        logLine("Report saved to " + path);
        dialog->title = uiText(TextId::m_report_saved);
        dialog->paragraphs.push_back(uiFormat(TextId::m_report_path_details, {{"path", uiArg(path)}, {"details", uiArg(uiText(TextId::m_with_what_s_on_the_lists_what_happened_the_app_s_log_and_what))}}));
        dialog->paragraphs.push_back(uiText(TextId::m_post_it_and_what_you_were_doing_as_a_new_issue_on_gitlab_which));
        dialog->qr = NewIssuePage;
        dialog->qrCaption = uiText(TextId::m_report_open_issue);
    } catch (const ToolError& e) {
        dialog->title = uiText(TextId::m_the_report_couldn_t_be_saved);
        dialog->paragraphs.push_back(e.what());
    }
    dialog->choices = {{"OK", nullptr}};
    dialog->cancelChoice = 0;
    _menu.reset();
    _dialog = std::move(dialog);
    _dirty = true;
}

/// Rebuilt by this tool means generation 0 keys, the only ones it writes, along with either compressed data, which no game that old
/// has, or a version of its own, which only comes from an update made part of it.
bool App::rebuiltHere(const InstalledGame& game, const InstalledMeta& base) {
    if (base.storage == Storage::GameCard || !_console || _keyset.empty())
        return false;
    std::string key = rebuiltKey(fingerprintOf(game));
    {
        sys::Lock lock(_mutex);
        auto found = _cache.find(key);
        if (found != _cache.end())
            return found->second == "1";
    }
    bool rebuilt = false;
    for (auto& content : base.contents) {
        if (content.type != Cnmt::ContentTypeProgram)
            continue;
        try {
            TicketStore none(_keyset);
            NcaFile nca(_console->openContent(base.storage, content.id, content.size), content.id.hex() + ".nca", _keyset, none);
            bool compressed = false;
            for (int i = 0; i < NcaFile::SectionCount; i++)
                compressed = compressed || (nca.section(i) && nca.section(i)->hasCompression());
            rebuilt = nca.generationIndex() == 0 && (compressed || base.key.version > 0);
        } catch (const ToolError& e) {
            // Not remembered, as it may read next time.
            logLine(format("%016llx's program couldn't be read to see if it's been rebuilt: %s", (unsigned long long)game.applicationId, e.what()));
            return false;
        }
        break;
    }
    sys::Lock lock(_mutex);
    _cache[key] = rebuilt ? "1" : "0";
    saveCacheSoonLocked();
    return rebuilt;
}

bool App::updatedOverRebuilt(const InstalledGame& game) {
    const InstalledMeta* base = nullptr;
    bool patched = false;
    for (auto& meta : game.metas) {
        if (meta.key.type == Cnmt::MetaApplication)
            base = &meta;
        else if (meta.key.type == Cnmt::MetaPatch)
            patched = true;
    }
    return base && patched && rebuiltHere(game, *base);
}

/// What a game's record asks of the system, as the console goes by it. Zero if it doesn't say.
static u32 recordedSystem(const Bytes& record) {
    return record.size() >= 8 + 0xC && rd16(record.data()) >= 0xC ? rd32(record.data() + 8 + 8) : 0;
}

/// Two things on a copy's record stop it starting, though the copy is whole. Before version 1.5, a copy rebuilt from a game that's only whole
/// with its update kept saying so, as that game does, so the console asks for an update. And a copy made in place of a game that an installer
/// such as DBI had let start on an older system took the system version from the game's files, so the console asks for a system update: that's
/// what 1.5.0 test 2 and older did. With an update installed, it has what it asks for: an update over a copy is for judgeUpdateOver.
void App::judgeMark(InstalledGame& game) {
    if (!game.blocked.empty())
        return;
    const InstalledMeta* base = nullptr;
    for (auto& meta : game.metas) {
        if (meta.key.type == Cnmt::MetaPatch)
            return;
        if (meta.key.type == Cnmt::MetaApplication)
            base = &meta;
    }
    if (!base)
        return;
    // A copy can only ask for a version the console doesn't have once the console is new enough to read compressed games at all: lowering what
    // it asks for wouldn't make it start before that.
    u32 system = _platform.systemVersion();
    bool compacted = base->attributes & Cnmt::AttributeCompacted;
    if ((!compacted && system < CompressionMinSystemVersion) || !rebuiltHere(game, *base))
        return;
    if (system >= CompressionMinSystemVersion) {
        try {
            u32 asks = recordedSystem(_console->getMeta(base->storage, base->key));
            // By major, minor and micro version, as what follows is the build of a version, which the console doesn't go by.
            if ((asks >> 16) > (system >> 16)) {
                game.asksSystem = asks;
                game.markedIncomplete = true;
            }
        } catch (const ToolError& e) {
            logLine(format("%016llx's record couldn't be read to see what it asks of the system: %s", (unsigned long long)game.applicationId, e.what()));
        }
    }
    if (!compacted)
        return;
    // This tool never writes part of a game, but it's the console's own record that changes, so the copy is looked at to be sure it's whole.
    // Only games that say they need their update get this far, which is a few at most.
    for (auto& content : base->contents) {
        if (content.type == Cnmt::ContentTypeMeta)
            continue;
        try {
            TicketStore none(_keyset);
            NcaFile nca(_console->openContent(base->storage, content.id, content.size), content.id.hex() + ".nca", _keyset, none);
            for (int i = 0; i < NcaFile::SectionCount; i++) {
                if (nca.section(i) && nca.section(i)->hasSparse()) {
                    logLine(format("%016llx says it needs its update, and part of it is left out, so it does", (unsigned long long)game.applicationId));
                    return;
                }
            }
        } catch (const ToolError& e) {
            logLine(format("%016llx says it needs its update, and couldn't be read to see if it's whole: %s", (unsigned long long)game.applicationId, e.what()));
            return;
        }
    }
    game.markedIncomplete = true;
}

/// An update newer than what's in the copy is made part of it by compressing the game, the same as an update's file would be. One that's no
/// newer has nothing to add to it, and only stops it starting until it's taken away.
void App::judgeUpdateOver(InstalledGame& game) {
    if (!game.blocked.empty() || !updatedOverRebuilt(game))
        return;
    u32 copy = 0, update = 0;
    for (auto& meta : game.metas) {
        if (meta.key.type == Cnmt::MetaApplication)
            copy = std::max(copy, meta.key.version);
        else if (meta.key.type == Cnmt::MetaPatch)
            update = std::max(update, meta.key.version);
    }
    if (update > copy)
        game.updateOverCopy = true;
    else
        game.blocked = UpdateNoNewer;
}

/// Found out when the game's analyzed, as that reads it anyway, rather than part way through compressing it. A copy made with an update in it
/// before version 1.5 doesn't say where that update kept the original's parts, which a newer one reads, so that update's own file has to say,
/// and a copy of a game its makers compressed doesn't hold the original as it was stored, which takes the original.
void App::checkUpdateFits(const TitleJob& job, bool installedOverIt) {
    std::string mismatch;
    if (!job.update || updateFits(job, &mismatch))
        return;
    bool copy = false, mapped = false, compressedCopy = false;
    for (auto& content : job.contents) {
        if (!content.base)
            continue;
        mapped = mapped || !content.base->keptOriginal.empty();
        if (content.type != Cnmt::ContentTypeProgram)
            continue;
        bool compressed = false;
        for (int i = 0; i < NcaFile::SectionCount; i++)
            compressed = compressed || (content.base->section(i) && content.base->section(i)->hasCompression());
        copy = content.base->generationIndex() == 0 && (compressed || job.main->meta.version > 0);
        compressedCopy = compressed;
    }
    // A game made with compression off, with an update in it, is said as what it is: repacked.
    const char* kind = compressedCopy ? "compressed" : uiText(TextId::m_repacked_ebf489b);
    u32 inIt = job.main->meta.version;
    if (copy && inIt > 0 && !mapped) {
        throw ToolError(installedOverIt
            ? uiFormat(TextId::m_this_s_game_has_update_v_u_in_it_already_so_it_doesn_t_have_al, {{"arg1", uiArg(kind)} , {"arg2", uiArg(inIt)} , {"arg3", uiArg(inIt)}})
            : uiFormat(TextId::m_the_installed_s_game_has_update_v_u_in_it_already_so_it_doesn, {{"arg1", uiArg(kind)} , {"arg2", uiArg(inIt)} , {"arg3", uiArg(inIt)}}));
    }
    if (copy) {
        throw ToolError(installedOverIt ? uiFormat(TextId::m_this_update_needs_parts_of_the_original_game_that_the_s_game_d, {{"arg1", uiArg(kind)}})
                                        : uiFormat(TextId::m_the_s_game_that_s_installed_doesn_t_have_all_of_the_original_g, {{"arg1", uiArg(kind)}}));
    }
    // What the check found, without the file and offset it was found at, where it says the update is for another copy (whyMismatch).
    size_t found = mismatch.find("The game's data there");
    if (found != std::string::npos && mismatch.find("made for a different copy of the game") != std::string::npos)
        throw ToolError("This update can't be added to the game that's installed. " + mismatch.substr(found));
    throw ToolError("This update can't be added to the game that's installed: the game is damaged, or the update is for a different copy of it");
}

}  // namespace hbp
