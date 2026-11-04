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
     "original game it was made for. The list says so on that game. Remove the update, or compress the original game together with "
     "it.\n\nIf it's neither, report the problem, with the game and the error code.",
     "a-game-wont-start"},
    {"Updating a compressed game",
     "Don't install a new update over a compressed game. Put the original game and the new update where this app looks, such as "
     "the SD card or a PC sharing them, and compress them together from Game files. That takes the place of the installed "
     "copy.\n\nTo stop the console updating games by itself, turn off Auto-Update Software in System Settings, under System.",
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
     "is worked out before anything's done, and games under the minimum saving, in Settings, are left unticked.",
     "games-that-barely-shrink"},
    {"Installing from a PC or phone",
     "Run Send to Switch on the PC, or in the Android app, on the same Wi-Fi as the Switch. Its games come up on Game files: tick "
     "them and press X. From Windows, a USB cable works too, with the WinUSB driver from Zadig.",
     "sending-games-to-the-switch"},
    {"Where things are",
     "NSPs this saves go to sdmc:/hacBrewPackLZ, unless Settings says somewhere else. The log is "
     "sdmc:/switch/hacBrewPackLZ/log.txt, and a report goes beside it.",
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
    else if (has("BKTR") || has("damaged") || has("doesn't match") || has("lies outside the file") || has("cut short"))
        next = "The file may be damaged or incomplete: dump or download it again, and check an update is for this game's version.";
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
    {
        sys::Lock lock(_logMutex);
        text += format("\n== The last %d lines of what the app has said\n", (int)_recentLog.size());
        for (auto& line : _recentLog)
            text += line;
    }
    return withoutKeys(text, _keyset.secrets());
}

void App::saveReport() {
    std::string path = _platform.dataFolder() + "/report.txt";
    auto dialog = std::make_unique<Dialog>();
    try {
        std::string text = reportText();
        {
            sys::File file(path, sys::File::Mode::Create);
            file.write(0, text.data(), text.size());
            file.flush();
        }
        sys::commit(path);
        logLine("Report saved to " + path);
        dialog->title = "Report saved";
        dialog->paragraphs.push_back("It's at " + path + ", with what's on the lists, what happened and the app's log. None of your keys are in it.");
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

}  // namespace hbp
