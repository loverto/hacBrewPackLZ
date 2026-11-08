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
    {"A game won't start",
     "Compressed games need firmware 12.0.0 or newer, and sigpatches. Without them, the console says the game is damaged or asks "
     "for a system update.\n\nAn official update installed over a compressed game stops it starting, as an update only fits the "
     "original game it was made for. That game is on Installed games, to do: compressing it makes the update part of it.\n\nIf it's "
     "neither, report the problem, with the game and the error code.",
     "a-game-wont-start"},
    {"Updating a compressed game",
     "An update installed over a compressed game stops it starting until it's made part of it, which compressing that game on "
     "Installed games does. Or put the update's file where this app looks, such as the SD card or a PC sharing it, and it's on Game "
     "files as an update for the installed game: X makes it part of the game, compressed. The original game isn't needed, except for "
     "some games compressed before version 1.5, and for games their developer compressed, such as many newer ones. It says so when it "
     "is.\n\nTo stop the console updating games by itself, turn off Auto-Update Software in System Settings, under System.",
     "updating-a-game"},
    {"A key is missing",
     "\"Not in your keys\" means your keys are older than the game. Update the console's firmware, run Lockpick_RCM again, and use "
     "the new prod.keys, at sdmc:/switch/prod.keys. A game that wanted keys is tried again each time this opens.",
     "missing-keys"},
    {"A ticket is missing",
     "\"Needs a title key\" or \"personalized ticket\" means the game's ticket isn't there. Use a copy of the game that has its ticket. "
     "A game bought on this console has its ticket on the system it was bought on, sysMMC or emuMMC: open this app there.",
     "missing-tickets"},
    {"Why some games barely shrink",
     "Many newer games are already packed tightly, or keep most of their data where compression doesn't reach. Each game's saving "
     "is worked out before anything's done, and games under the minimum saving, in Settings, are left unticked. One a first look "
     "isn't sure of may save more: Thorough analysis reads every game in full by itself while the app is open, those first, and ticks "
     "the ones worth it.",
     "games-that-barely-shrink"},
    {"Installing from a PC or phone",
     "Run Send to Switch on the PC, or in the Android app, on the same Wi-Fi as the Switch. Its games come up on Game files: tick "
     "them and press X. From Windows, a USB cable works too, with the WinUSB driver from Zadig.",
     "sending-games-to-the-switch"},
    {"Where things are",
     "NSPs this saves go to sdmc:/hacBrewPackLZ, unless Settings says somewhere else. The log is "
     "sdmc:/switch/hacBrewPackLZ/log.txt, and a report goes beside it. Game files leaves out the system's folders and apps' "
     "own things deep in switch: Where to look, in the + menu, says which, and can look through one folder all the way down.",
     "where-things-are"},
};
const size_t HelpTopicCount = sizeof(HelpTopics) / sizeof(HelpTopics[0]);

std::string withNextStep(const std::string& failure) {
    auto has = [&](const char* text) { return failure.find(text) != std::string::npos; };
    const char* next = nullptr;
    if (has("isn't a readable NCA3") || has("header_key"))
        next = "Your keys file may not be this console's, or may be damaged: dump it again with Lockpick_RCM.";
    else if (has("not in your keys"))
        next = "Update the console's firmware, then dump your keys again with Lockpick_RCM.";
    else if (has("needs a title key") || has("personalized ticket"))
        next = "Use a copy of the game that has its ticket, or open this app on the system the game was bought on.";
    else if (has("doesn't belong to this base game") || has("the compressed copy doesn't have"))
        next = "If the game was compressed with an earlier update in it before version 1.5, or its developer compressed it, the original game is needed for this update.";
    else if (has("BKTR") || has("damaged") || has("doesn't match") || has("lies outside the file") || has("cut short"))
        next = "Dump or download it again, and check that an update is for this game's version.";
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
                    text.replace(i, end - i, "[key left out]");
                    end = i + strlen("[key left out]");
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
    return found.empty() ? "None from the last month.\n" : text;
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
    dialog->title = topic.title;
    forEachLine(topic.text, [&](const std::string& line) {
        if (!line.empty())
            dialog->paragraphs.push_back(line);
    });
    dialog->qr = std::string(HelpPage) + "#" + topic.anchor;
    dialog->qrCaption = "More on a phone";
    dialog->choices = {{"OK", nullptr}};
    dialog->cancelChoice = 0;
    _menu.reset();
    _dialog = std::move(dialog);
    _dirty = true;
}

namespace app {

/// Where reports go. Until the report service is set up, it's empty, and reports are saved on the SD card, as they always were.
constexpr const char* ReportServiceUrl = "";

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
    std::optional<std::string> typed = _platform.typeText("What were you doing? Which game, and what you pressed", 500);
    _aliveAt = sys::now();
    _watchPaused = false;
    // Cancelling the keyboard cancels the report.
    if (!typed)
        return;
    // Then it's asked, with B as no. The keyboard's own buttons aren't the ones anyone goes by, and B on it had the report sent.
    std::string said = *typed;
    bool sending = !reportAddress().empty() && _platform.isOnline();
    auto dialog = std::make_unique<Dialog>();
    dialog->title = sending ? "Send this report?" : "Save this report?";
    dialog->paragraphs.push_back(sending ? "It goes straight to the developer, with the version, your settings, the lists and what the app said, and no keys."
                                         : "It's saved on the SD card, with the version, your settings, the lists and what the app said, and no keys.");
    if (!said.empty()) {
        // Not cut in the middle of a letter.
        size_t most = said.size();
        if (most > 200) {
            most = 200;
            while (most > 0 && ((unsigned char)said[most] & 0xC0) == 0x80)
                most--;
        }
        dialog->paragraphs.push_back("What you wrote: " + said.substr(0, most) + (most < said.size() ? "..." : ""));
    }
    dialog->choices.push_back({sending ? "Send it" : "Save it", [this, kind, fingerprint, about, said] { sendReport(kind, fingerprint, about, said); }});
    dialog->choices.push_back({"Cancel", nullptr});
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
    showMessage("Sending the report", "It goes straight to the developer, with the version, your settings, the lists and what the app said, and no keys. "
        "What came of it shows here once it's back.");
    _reportThread.start([this, said, report, kind, fingerprint, about] {
        constexpr size_t Most = 800000;
        std::string body = report.size() > Most ? "[...]\n" + report.substr(report.size() - Most) : report;
        std::string title = !about.empty() ? about : said.empty() ? std::string("A report from the Switch") : said.substr(0, 80);
        std::string json = "{\"app\":\"hacBrewPackLZ\",\"version\":" + jsonString(AppVersion) + ",\"platform\":\"Switch\",\"kind\":" + jsonString(kind) +
            ",\"fingerprint\":" + jsonString(fingerprint) + ",\"title\":" + jsonString(title) + ",\"said\":" + jsonString(said) + ",\"report\":" + jsonString(body) +
            ",\"device\":" + jsonString(deviceName()) + ",\"count\":1}";
        std::string noticeTitle, noticeText;
        try {
            auto reply = _platform.post(reportAddress() + "/report", json, [] { return true; });
            std::string text(reply.second.begin(), reply.second.end());
            std::string status = jsonValue(text, "status");
            if (reply.first == 200 && status == "received") {
                noticeTitle = "Report sent";
                noticeText = "Sent as report " + jsonValue(text, "id") + ". Thanks: it goes straight to the developer.";
            } else if (reply.first == 200 && (status == "fixed" || status == "known")) {
                std::string fixedIn = jsonValue(text, "fixedIn");
                noticeTitle = "A known problem";
                noticeText = status == "fixed" && !fixedIn.empty() ? "It's fixed in version " + fixedIn + ". Updating to it should sort it out." : "It's known, and being worked on.";
            } else {
                std::string why = jsonValue(text, "error");
                throw ToolError(why.empty() ? format("The report service said %ld", reply.first) : why);
            }
        } catch (const std::exception& e) {
            logLine(std::string("The report couldn't be sent: ") + e.what());
            noticeTitle = "Report saved instead";
            noticeText = std::string("It couldn't be sent (") + e.what() + "), so it's saved as " + _platform.dataFolder() + "/report.txt";
            try {
                std::string text = said.empty() ? report : "What I was doing: " + said + "\n\n" + report;
                sys::File file(_platform.dataFolder() + "/report.txt", sys::File::Mode::Create);
                file.write(0, text.data(), text.size());
                file.flush();
            } catch (const ToolError& saving) {
                noticeText = std::string("It couldn't be sent or saved: ") + saving.what();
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
        dialog->title = "Report saved";
        dialog->paragraphs.push_back("It's at " + path + ", with what's on the lists, what happened, the app's log and what Atmosph\xC3\xA8re says crashed lately. None of your keys are in it.");
        dialog->paragraphs.push_back("Post it, and what you were doing, as a new issue on GitLab, which needs an account there. The code opens that page on a phone.");
        dialog->qr = NewIssuePage;
        dialog->qrCaption = "New issue";
    } catch (const ToolError& e) {
        dialog->title = "The report couldn't be saved";
        dialog->paragraphs.push_back(e.what());
    }
    dialog->choices = {{"OK", nullptr}};
    dialog->cancelChoice = 0;
    _menu.reset();
    _dialog = std::move(dialog);
    _dirty = true;
}

/// Rebuilt by this tool means generation 0 keys, the only ones it writes, along with either compressed data, which no game that old
/// has, or a version of its own, which only comes from an update made part of it. Read once a game, and remembered.
bool App::updatedOverRebuilt(const InstalledGame& game) {
    const InstalledMeta* base = nullptr;
    bool patched = false;
    for (auto& meta : game.metas) {
        if (meta.key.type == Cnmt::MetaApplication)
            base = &meta;
        else if (meta.key.type == Cnmt::MetaPatch)
            patched = true;
    }
    if (!base || !patched || base->storage == Storage::GameCard || !_console || _keyset.empty())
        return false;
    std::string key = rebuiltKey(fingerprintOf(game));
    {
        sys::Lock lock(_mutex);
        auto found = _cache.find(key);
        if (found != _cache.end())
            return found->second == "1";
    }
    bool rebuilt = false;
    for (auto& content : base->contents) {
        if (content.type != Cnmt::ContentTypeProgram)
            continue;
        try {
            TicketStore none(_keyset);
            NcaFile nca(_console->openContent(base->storage, content.id, content.size), content.id.hex() + ".nca", _keyset, none);
            bool compressed = false;
            for (int i = 0; i < NcaFile::SectionCount; i++)
                compressed = compressed || (nca.section(i) && nca.section(i)->hasCompression());
            rebuilt = nca.generationIndex() == 0 && (compressed || base->key.version > 0);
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
    if (!job.update || updateFits(job))
        return;
    bool copy = false, mapped = false;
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
    }
    u32 inIt = job.main->meta.version;
    if (copy && inIt > 0 && !mapped) {
        throw ToolError(installedOverIt
            ? format("This copy has update v%u in it already, and the new update doesn't fit it by itself, so the game won't start. Remove the new update, and put its file on Game files with update v%u's file or the original game", inIt, inIt)
            : format("The installed copy has update v%u in it already, and this update doesn't fit it by itself. Put update v%u's file on Game files too, or the original game", inIt, inIt));
    }
    if (copy) {
        throw ToolError(installedOverIt ? "This update doesn't fit the compressed copy, so the game won't start. Remove the update, and put its file on Game files with the original game"
                                        : "This update doesn't fit the compressed copy that's installed. Put the original game on Game files with it");
    }
    throw ToolError("This update doesn't fit the game that's installed, so it can't be made part of it");
}

}  // namespace hbp
