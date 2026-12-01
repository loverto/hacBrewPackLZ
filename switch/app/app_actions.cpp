// What people can do: ticking games, the + menu and the questions it asks, choosing a folder, and the settings.
#include "app_internal.h"

#include <cmath>
#include <utility>

#include "../core/remote.h"

namespace hbp {

using namespace app;

void App::showMessage(const std::string& title, const std::string& text) {
    auto dialog = std::make_unique<Dialog>();
    dialog->title = title;
    dialog->paragraphs = {text};
    dialog->choices = {{"OK", nullptr}};
    dialog->cancelChoice = 0;
    _dialog = std::move(dialog);
    _dirty = true;
}

void App::showToast(const std::string& text, double seconds, const char* button, size_t buttonAt, size_t labelLength) {
    _toast = text;
    _toastUntil = _time + seconds;
    _toastButton = button;
    _toastButtonAt = buttonAt;
    _toastLabelLength = labelLength;
    _toastButtonWith = button ? text : std::string();
    _dirty = true;
}

void App::showAbout() {
    auto dialog = std::make_unique<Dialog>();
    dialog->title = format("hacBrewPackLZ %s", AppVersion);
    dialog->paragraphs.push_back("Stores games compressed, in a form the Switch itself reads, so they take up less room and play the same.");
    dialog->paragraphs.push_back("Keys: " + (_keysPath.empty() ? std::string("not found") : _keysPath));
    if (_log)
        dialog->paragraphs.push_back("What it does is written to " + _logPath);
    dialog->paragraphs.push_back("Free software under the GNU General Public License, version 2. USB drives are read with libusbhsfs, NTFS-3G and lwext4, under the same licence. Bytes and text inside games are shown in Inconsolata, under the SIL Open Font License 1.1.");
    dialog->choices = {{"OK", nullptr}};
    dialog->cancelChoice = 0;
    _dialog = std::move(dialog);
    _dirty = true;
}

// -------------------------------------------------------------------------------------------------------------------
// Ticking

void App::toggleRow(int index) {
    sys::Lock lock(_mutex);
    auto rows = visibleRowsLocked(_tab);
    if (index < 0 || index >= (int)rows.size())
        return;
    Row& row = *rows[(size_t)index];
    if (!row.blocked.empty())
        return;
    tickByHandLocked(row, !row.ticked);
    row.tickedAt = _time;
    takeTicksLocked(&row);
    _dirty = true;
}

int App::shownIndexOf(const std::string& key) {
    sys::Lock lock(_mutex);
    auto rows = visibleRowsLocked(_tab);
    for (int i = 0; i < (int)rows.size(); i++) {
        if (rows[(size_t)i]->key == key)
            return i;
    }
    return -1;
}

void App::tickByHandLocked(Row& row, bool ticked) {
    row.ticked = ticked;
    row.byHand = true;
    row.lostTick = false;
    _savedTicks.erase(row.key);
}

/// True if it said the note about ticks, rather than leave the button to say what it did.
bool App::tickAll(bool ticked) {
    sys::Lock lock(_mutex);
    for (auto* row : visibleRowsLocked(_tab)) {
        if (row->blocked.empty())
            tickByHandLocked(*row, ticked);
    }
    _dirty = true;
    return takeTicksLocked(nullptr);
}

/// A game ticked or unticked by hand makes the ticks on its list the person's (Row::yours), Installed games and Game files each on their own.
/// A game still waiting for its first look, that nobody ticked or unticked, only has a placeholder tick: its first look decides it, and then
/// it's held too (Row::yoursAfterLook). One hidden under 1 MB that was never looked at turns up later, so it's unticked, as one that comes
/// onto the list afterwards is (bringIn). Y then offers Worth it only, which hands the list back. The first time after the app opens that this
/// stops a game being ticked by itself, a note says so, with Worth it only drawn as Y is at the bottom: one whose first look would tick it,
/// or, measuring with Thorough, one still to be read in full, or whose first look may leave it to be. Not with compression off, when Y has no
/// Worth it only. True if it's said.
bool App::takeTicksLocked(const Row* changed) {
    bool wouldTick = false;
    for (auto& row : _rows) {
        if (row.tab != _tab || row.yours)
            continue;
        // While just one game is being done, by the tick it had before, which is put back afterwards.
        auto saved = _savedTicks.find(row.key);
        bool ticked = saved != _savedTicks.end() ? saved->second.first : row.ticked, byHand = saved != _savedTicks.end() ? saved->second.second : row.byHand;
        bool hidden = _settings.hideSmall && row.tiny;
        bool firstLook = !hidden && row.ready && !row.hasEstimate && row.blocked.empty() && row.state == RowState::Ready;
        bool waiting = firstLook || (_settings.thorough && unmeasuredLocked(row));
        // A game its makers compressed is only ever ticked by hand, so the app wouldn't have ticked it.
        bool theirs = row.byMakers || (row.hasEstimate && row.estimate.byMakers && !row.estimate.alreadyCompressed);
        wouldTick = wouldTick || (&row != changed && waiting && !theirs && (!ticked || (_settings.thorough && firstLook && !byHand)));
        // One that couldn't be done when the list became the person's, as it's blocked, or hidden under 1 MB, was never shown ticked, so it's
        // unticked and theirs. Its first look, once it can be done, doesn't tick it.
        if ((hidden || !row.blocked.empty()) && !row.hasEstimate && !byHand) {
            row.ticked = false;
            row.yours = true;
        } else if (!row.hasEstimate && !byHand && (row.state == RowState::Ready || row.state == RowState::Working)) {
            row.yoursAfterLook = true;
        } else {
            row.yours = true;
        }
    }
    // Y goes on from where it was once Worth it only has been offered.
    if (!_listYours[_tab] && _settings.compress) {
        _tickSkipped[_tab] = _tickStep[_tab];
        _tickStep[_tab] = (int)TickAction::WorthIt;
    }
    _listYours[_tab] = true;
    if (!wouldTick || _ticksNoted || !_settings.compress)
        return false;
    _ticksNoted = true;
    const std::string note = "Nothing else gets ticked by itself now. Worth it only turns that back on.";
    const std::string label = tickActionLabel(TickAction::WorthIt);
    showToast(note, 5, "Y", note.find(label), label.size());
    return true;
}

/// Ticks what's worth it, and hands ticking on the list back to the app, until a game on it is ticked or unticked by hand again.
void App::tickWorthIt() {
    sys::Lock lock(_mutex);
    handBackLocked(_tab);
    judgeAllLocked();
}

/// Ticking on the list goes back to the app: a game ticked or unticked by hand keeps its tick, and every other is the app's to judge.
void App::handBackLocked(int tab) {
    _listYours[tab] = false;
    for (auto& row : _rows) {
        if (row.tab != tab)
            continue;
        // Doing just one game first puts back what that changed.
        auto saved = _savedTicks.find(row.key);
        if (saved != _savedTicks.end()) {
            restoreTickLocked(row, saved->second);
            _savedTicks.erase(saved);
        }
        row.yours = row.yoursAfterLook = false;
        if (!leftOffListLocked(row))
            row.byHand = false;
    }
    // A game off the list for now comes back as the app's to tick, unless it was ticked or unticked by hand.
    for (auto held = _heldTicks.begin(); held != _heldTicks.end();) {
        if (held->first.rfind(format("%d ", tab), 0) != 0) {
            ++held;
            continue;
        }
        held->second.yours = held->second.yoursAfterLook = false;
        held = held->second.byHand ? std::next(held) : _heldTicks.erase(held);
    }
}

/// A list that's the person's and has no games left once they've deleted, uninstalled or hidden them one at a time hands ticking back, as
/// Remove all does on the PC. A game that comes onto it next is ticked as on a fresh list, and Y starts again from where it was before the list
/// became theirs. Not while a game that went off it while it was theirs is only away for now, on a drive or PC that's gone (keepTickLocked), nor
/// while the list is still coming up or the card turned it down, as the games may still be there.
void App::handBackIfEmptyLocked(int tab) {
    if (!_listYours[tab])
        return;
    for (auto& row : _rows) {
        if (row.tab == tab && inViewLocked(row, View::Everything))
            return;
    }
    std::string onTab = format("%d ", tab);
    for (auto& held : _heldTicks) {
        if (held.first.rfind(onTab, 0) == 0 && (held.second.yours || held.second.yoursAfterLook))
            return;
    }
    handBackLocked(tab);
    if (_tickSkipped[tab] >= 0)
        _tickStep[tab] = _tickSkipped[tab];
    _tickSkipped[tab] = -1;
    judgeAllLocked();
}

bool App::tickActionChangesLocked(TickAction action) {
    // On a list that's the person's, it always hands ticking back, even if no tick changes.
    if (action == TickAction::WorthIt && _listYours[_tab])
        return true;
    for (auto* row : visibleRowsLocked(_tab)) {
        if (!row->blocked.empty())
            continue;
        bool wanted = action == TickAction::All || (action == TickAction::WorthIt && worthTicking(*row));
        if (row->ticked != wanted)
            return true;
    }
    return false;
}

/// How many ways the button goes round. With compression off, no game saves anything to go by, so there's nothing between all and none.
int App::tickActionCount() const { return _settings.compress ? 3 : 2; }

/// What pressing the button would do next, leaving out whatever wouldn't change anything.
App::TickAction App::nextTickActionLocked() {
    static const TickAction order[] = {TickAction::All, TickAction::None, TickAction::WorthIt};
    // On a list that's the person's it's Worth it only, as the note says, compression turned on since included.
    if (_listYours[_tab] && _settings.compress)
        return TickAction::WorthIt;
    int count = tickActionCount();
    for (int i = 0; i < count; i++) {
        TickAction action = order[(_tickStep[_tab] + i) % count];
        if (tickActionChangesLocked(action))
            return action;
    }
    return order[_tickStep[_tab] % count];
}

const char* App::tickActionLabel(TickAction action) {
    switch (action) {
        case TickAction::All:
            return "Tick all";
        case TickAction::None:
            return "Untick all";
        case TickAction::WorthIt:
            break;
    }
    return "Worth it only";
}

void App::cycleTicks() {
    TickAction action;
    {
        sys::Lock lock(_mutex);
        action = nextTickActionLocked();
        _tickStep[_tab] = action == TickAction::WorthIt && _tickSkipped[_tab] >= 0 ? _tickSkipped[_tab] : ((int)action + 1) % tickActionCount();
        _tickSkipped[_tab] = -1;
    }
    switch (action) {
        case TickAction::All:
            if (!tickAll(true))
                showToast("Everything ticked");
            break;
        case TickAction::None:
            if (!tickAll(false))
                showToast("Nothing ticked");
            break;
        case TickAction::WorthIt:
            tickWorthIt();
            showToast("Only what's worth it ticked");
            break;
    }
}

/// What's done to ticked games, done to the one given, the game that was selected or on the screen, leaving the rest ticked as they were
/// afterwards. By its key, as the list may have moved it since.
void App::onlyThis(const std::string& key, std::function<void()> action) {
    // Moved out of the view meanwhile, as measuring moves a game found not worth it to Done, it's done from Everything, with the pointer on it.
    if (shownIndexOf(key) < 0) {
        showList(_tab, View::Everything);
        _focus[_tab] = std::max(shownIndexOf(key), 0);
        keepFocusVisible();
    }
    if (shownIndexOf(key) < 0) {
        showMessage("That game isn't on the list now", "It may have been on a drive or PC that's gone. Refresh the list, in the + menu, to look for it again.");
        return;
    }
    onlyThese({key}, std::move(action));
}

/// Only the games given are ticked, for as long as it takes to act on them, as the overview does with what it counts. Done again before the
/// ticks are put back, what was ticked before either is what's put back.
void App::onlyThese(const std::vector<std::string>& keys, std::function<void()> action) {
    {
        sys::Lock lock(_mutex);
        for (auto* row : visibleRowsLocked(_tab)) {
            _savedTicks.emplace(row->key, std::make_pair(row->ticked, row->byHand));
            row->ticked = std::find(keys.begin(), keys.end(), row->key) != keys.end();
            row->byHand = true;
        }
        _dirty = true;
    }
    action();
}

/// The ticks as they were before doing just one game, once that's done. Not on a game the person has ticked or unticked since (tickByHandLocked),
/// one a job has done, or one that can't be done any more, which stays unticked.
void App::restoreTicks() {
    sys::Lock lock(_mutex);
    for (auto& saved : _savedTicks) {
        if (Row* row = findLocked(saved.first))
            restoreTickLocked(*row, saved.second);
    }
    _savedTicks.clear();
    judgeAllLocked();
}

void App::restoreTickLocked(Row& row, std::pair<bool, bool> saved) {
    if (row.state == RowState::Done)
        return;
    row.byHand = saved.second;
    bool usable = (row.blocked.empty() || passingBlock(row.blocked)) && !(row.state == RowState::Failed && cantBeUsed(row.message));
    row.ticked = usable && saved.first;
    // A tick a damaged DLC takes is kept for turning Game and DLC in one file off.
    if (saved.first && !usable && row.stoppedByItsDlc())
        row.lostTick = true;
}

std::vector<std::string> App::tickedGames() {
    std::vector<std::string> keys;
    sys::Lock lock(_mutex);
    for (auto* row : visibleRowsLocked(_tab)) {
        if (row->ready && row->ticked && row->blocked.empty() && row->extracted.empty())
            keys.push_back(row->key);
    }
    return keys;
}

// -------------------------------------------------------------------------------------------------------------------
// The lists

void App::setTab(int tab) {
    if (tab < 0 || tab >= TabCount)
        return;
    if (_overview) {
        _overview = false;
        _dirty = true;
    }
    if (tab == _tab)
        return;
    _tab = tab;
    _focusShown = _focus[tab];
    _scrollShown = _scroll[tab];
    _dirty = true;
    // A list that hasn't come up yet goes first, as it's what's being looked at. What it took the place of picks up again by itself afterwards.
    if (!_scanned[tab] && _jobKind == JobKind::Scanning && _scanningTab != tab)
        _scanStop = true;
}

void App::goToPosition(int position) {
    if (position == 0) {
        _overview = true;
        _dirty = true;
    } else {
        setTab(position - 1);
    }
}

/// A list shown from the overview, on the games the line chosen there counts.
void App::showList(int tab, View view) {
    {
        sys::Lock lock(_mutex);
        if (_view[tab] != view) {
            _view[tab] = view;
            _focus[tab] = 0;
            _scroll[tab] = 0;
        }
    }
    setTab(tab);
    _focusShown = _focus[tab];
    _scrollShown = _scroll[tab];
}

/// To do, then Done, then Everything, the way they're laid out along the top of the list. At either end there's nowhere further to go.
/// With compression off nothing is done but what's been done since the app opened, which To do still shows, so there's no Done to go to.
void App::stepView(int direction) {
    auto views = viewsOffered();
    auto at = std::find(views.begin(), views.end(), _view[_tab]);
    if (at == views.end()) {
        setView(views.front());
        return;
    }
    int index = (int)(at - views.begin()) + direction;
    if (index >= 0 && index < (int)views.size())
        setView(views[(size_t)index]);
}

std::vector<App::View> App::viewsOffered() const { return {View::ToDo, View::Done, View::Everything}; }

void App::setView(View view) {
    sys::Lock lock(_mutex);
    int tab = _tab;
    if (_view[tab] == view)
        return;
    auto before = visibleRowsLocked(tab);
    // A view without the game, only gone through, with the pointer still at its top where the change put it, keeps the game to go back to:
    // right twice from To do to Everything goes through Done.
    bool goneThrough = _anchorKept[tab] && _focus[tab] == 0;
    if (!before.empty() && !goneThrough) {
        int focus = std::max(0, std::min(_focus[tab], (int)before.size() - 1));
        _viewAnchor[tab] = before[(size_t)focus]->key;
        _anchorOnScreen[tab] = focus * (double)RowH - _scroll[tab];
    }
    const std::string& key = _viewAnchor[tab];
    double onScreen = _anchorOnScreen[tab];
    _view[tab] = view;
    _settings.view[tab] = (int)view;
    _viewsChanged = true;

    // The same game if this view has it too, where it was on the screen, with the rest of the view around it. Otherwise the view starts at
    // its top: where a game that isn't in it was says nothing about where anything in it is, and the end of it, which the game after it
    // would often have been, is the last place anyone looks.
    int count = 0, found = -1;
    for (auto& row : _rows) {
        if (row.tab != tab || !inViewLocked(row, view))
            continue;
        if (!key.empty() && row.key == key)
            found = count;
        count++;
    }
    double most = std::max(0.0, (double)count * RowH - ListH);
    _focus[tab] = std::max(found, 0);
    _anchorKept[tab] = found < 0 && !key.empty();
    _focusSeen[tab] = _focus[tab];
    _scroll[tab] = found < 0 ? 0.0 : std::max(0.0, std::min(most, found * (double)RowH - onScreen));
    _focusShown = _focus[tab];
    _scrollShown = _scroll[tab];
    _dirty = true;
}

// -------------------------------------------------------------------------------------------------------------------
// The overview

/// What the ticked installed games on one place save, which is space freed there once each is replaced. Saving NSPs of them frees nothing.
i64 App::freedOnLocked(Storage storage) const {
    if (!replacesInstalled())
        return 0;
    i64 saved = 0;
    for (auto& row : _rows) {
        if (row.tab == TabInstalled && row.storage == storage && row.ticked && row.blocked.empty() && row.hasEstimate && inViewLocked(row, View::ToDo))
            saved += row.sureSaved();
    }
    return std::max<i64>(saved, 0);
}

/// Where game files are looked for, as said on the overview and on an empty list.
std::string App::whereGameFilesAre() const {
    if (!_settings.filesFolder.empty())
        return _settings.filesFolder;
    bool usb = false;
    for (auto& drive : _drives)
        usb = usb || drive.isUsb;
    std::vector<std::string> places;
    if (_settings.fromSd)
        places.push_back("the SD card");
    if (_settings.fromUsb && usb)
        places.push_back("the USB drive");
    if (_settings.fromPcNetwork || _settings.fromPcCable)
        places.push_back("PCs sharing their games");
    if (_settings.fromGameCard && _console)
        places.push_back("the game card");
    if (places.empty())
        return "nowhere";
    std::string listed;
    for (size_t i = 0; i < places.size(); i++)
        listed += (i == 0 ? "" : i + 1 == places.size() ? " and " : ", ") + places[i];
    return listed;
}

/// Whatever the overview goes by, boiled down to a number that changes when any of it does. Working it out goes through every game but
/// only looks, so it's cheap enough to do each time the screen is drawn, unlike the overview itself.
u64 App::overviewKeyLocked() const {
    u64 key = 1469598103934665603ull;
    auto mix = [&](u64 value) {
        key ^= value;
        key *= 1099511628211ull;
    };
    mix(_rows.size());
    for (auto& row : _rows) {
        mix((u64)row.tab | (u64)row.state << 4 | (u64)row.ticked << 8 | (u64)row.hasEstimate << 9 | (u64)row.ready << 10 | (u64)row.blocked.empty() << 11 |
            (u64)row.tiny << 12 | (u64)row.storage << 16 | (u64)(row.hasEstimate && row.estimate.alreadyCompressed) << 24 | (u64)row.markedIncomplete << 25);
        mix((u64)row.now);
        mix(row.hasEstimate ? (u64)row.estimate.outputBytes ^ (u64)row.estimate.inputBytes << 1 : 0);
        mix(row.application ^ row.titleId << 1 ^ (u64)row.gameVersion << 7);
        mix((u64)(uintptr_t)row.icon.get());
        mix(std::hash<std::string>{}(row.name));
    }
    mix((u64)_settings.compress | (u64)_settings.hideSmall << 1 | (u64)_settings.installFiles << 2 | (u64)_settings.replaceInstalled << 3 |
        (u64)_settings.installToConsole << 4 | (u64)_settings.fromSd << 5 | (u64)_settings.fromUsb << 6 | (u64)_settings.fromPcNetwork << 7 |
        (u64)_settings.fromPcCable << 8 | (u64)(_console != nullptr) << 9 | (u64)_scanned[0] << 10 | (u64)_scanned[1] << 11 | (u64)_analystRunning << 12 |
        (u64)_platform.firmwareReadsCompression() << 13);
    mix(std::hash<std::string>{}(_settings.filesFolder));
    mix((u64)_jobKind.load() | (u64)_scanningTab.load() << 8 | (u64)_drives.size() << 16);
    for (i64 value : {_freeSd, _totalSd, _freeNand, _totalNand, _freeUsb, _totalUsb})
        mix((u64)value);
    return key;
}

const App::Overview& App::overviewLocked() {
    u64 key = overviewKeyLocked();
    if (!_overviewCached || key != _overviewCacheKey) {
        _overviewCache = workOutOverviewLocked();
        _overviewCacheKey = key;
        _overviewCached = true;
    }
    return _overviewCache;
}

/// What reading a game's data in full takes, in bytes a second: what this console has done since the app opened, starting from what one was
/// seen to do, as if it had done that for half a minute. Reading games installed on the SD card, a console measured about 54 MB/s, and with
/// every block compressed it's about half that.
double App::measureRateLocked(bool exact) const {
    constexpr double Seen[2] = {54.0 * (1 << 20), 27.0 * (1 << 20)};
    constexpr double PriorSeconds = 30;
    int i = exact ? 1 : 0;
    return (Seen[i] * PriorSeconds + _measuredBytes[i]) / (PriorSeconds + _measuredSeconds[i]);
}

/// About how long reading what's left takes, on one list: each game's data at the speed this console reads it, less what's been read of the
/// one being measured, so the time goes down as it reads, however big the game.
std::string App::measureTimeLocked(int tab) {
    double seconds = 0;
    for (auto& row : _rows) {
        if (row.tab != tab || !unmeasuredLocked(row))
            continue;
        double bytes = (double)row.measureBytes();
        if (row.state == RowState::Working && _analystRunning && _analystMeasuring)
            bytes -= (double)measuringDoneLocked();
        seconds += std::max(bytes, 0.0) / measureRateLocked(row.measuredExactly());
    }
    int minutes = (int)ceil(seconds / 60);
    return minutes <= 1 ? "about a minute" : minutes < 60 ? format("about %d minutes", minutes) : format("about %d h %d min", minutes / 60, minutes % 60);
}

/// What there is to do on each list, counted as the lists count it: what's ticked to do, what that comes to and the games saving the most,
/// what's done, and, when game files are saved as NSPs, the compressed ones whose game isn't installed that way, which can still be installed.
App::Overview App::workOutOverviewLocked() {
    Overview o;
    JobKind kind = _jobKind;
    i64 frees = 0, smaller = 0;
    bool anyAtLeast = false;
    int tickedAll = 0, toDoAll = 0, doneAll = 0, wontStartAll = 0;
    bool looking = false;
    for (int tab = 0; tab < TabCount; tab++) {
        OverviewCard& card = o.cards[tab];
        auto add = [&](OverviewLine::Kind lineKind, const std::string& text, const std::string& sub = "") -> OverviewLine& {
            OverviewLine line;
            line.tab = tab;
            line.kind = lineKind;
            line.text = text;
            line.sub = sub;
            card.lines.push_back(line);
            return card.lines.back();
        };
        if (tab == TabInstalled && !_console) {
            add(OverviewLine::Nothing, "The console's games can't be read", _platform.consoleProblem());
            continue;
        }
        bool scanning = !_scanned[tab] || kind == JobKind::Starting || (kind == JobKind::Scanning && _scanningTab == tab);
        looking = looking || scanning;
        bool savesNsps = tab == TabFiles && !installsGameFiles();
        bool canInstall = savesNsps && _console && _settings.compress && _platform.firmwareReadsCompression();
        int all = 0, toDo = 0, ticked = 0, done = 0, unknown = 0, notSure = 0, wontStart = 0, developer = 0;
        std::vector<std::string> developerKeys;
        i64 saved = 0, now = 0, known = 0, freed = 0;
        bool atLeast = false;
        std::vector<const Row*> savers;
        std::vector<std::string> toInstall;
        int unmeasured = 0;
        for (auto& row : _rows) {
            if (row.tab != tab)
                continue;
            all++;
            if (row.markedIncomplete && row.blocked.empty() && row.state != RowState::Working)
                wontStart++;
            if (inViewLocked(row, View::Everything)) {
                card.games++;
                card.bytes += row.now;
            }
            // What analysis hasn't read in full yet, which it goes on to.
            if (unmeasuredLocked(row))
                unmeasured++;
            if (inViewLocked(row, View::Done)) {
                done++;
                // What compressing has freed so far, which each copy says.
                freed += row.state == RowState::Done ? row.freed : row.hasEstimate ? row.estimate.freedBytes : 0;
                // This tool's copy that could be made again waits under Done until that's known to be worth it, and counts for Measure.
                if (row.notSure && row.ownCopyAgain() && row.blocked.empty())
                    notSure++;
                // DLC on its own isn't a game that can be found installed.
                bool dlcAlone = row.extracted.empty() && row.titleId != row.application;
                if (canInstall && row.state == RowState::Ready && row.blocked.empty() && isCompressed(row) && !dlcAlone && !installedCompressedLocked(row))
                    toInstall.push_back(row.key);
            }
            if (!inViewLocked(row, View::ToDo))
                continue;
            toDo++;
            // What a first look can't vouch for has a line of its own, which measures it.
            if (row.hasEstimate && row.notSure && row.blocked.empty())
                notSure++;
            // So does what its developer or another tool compressed that's worth compressing again, as it's left unticked: its updates would
            // then need the original game.
            if (!row.ticked && row.blocked.empty() && row.hasEstimate && row.estimate.byMakers && !row.estimate.alreadyCompressed && !row.notSure && _settings.compress) {
                developer++;
                developerKeys.push_back(row.key);
            }
            if (!row.ticked || !row.blocked.empty())
                continue;
            ticked++;
            // A packed file being installed counts as what it takes installed as it is, as its figures do.
            now += row.hasEstimate && row.estimate.packedBytes > 0 ? row.estimate.inputBytes : row.now;
            if (!row.hasEstimate) {
                unknown++;
                continue;
            }
            known += row.estimate.packedBytes > 0 ? row.estimate.inputBytes : row.now;
            saved += row.sureSaved();
            atLeast = atLeast || row.estimate.atLeast();
            if (row.sureSaved() > 0)
                savers.push_back(&row);
        }
        if (scanning && all == 0) {
            add(OverviewLine::Looking, tab == TabInstalled ? "Looking at what's installed" : "Looking for game files",
                tab == TabInstalled ? "" : "Going through " + whereGameFilesAre() + " for NSP, NSZ, XCI and XCZ files.");
            continue;
        }
        bool freesSpace = tab == TabInstalled && replacesInstalled();
        if (ticked > 0) {
            // The word is the one X goes by, and what follows says where the games end up, which is easily forgotten.
            const char* word = tab == TabFiles && installsGameFiles() ? "install" : _settings.compress ? "compress" : "repack";
            OverviewLine& line = add(OverviewLine::ToDo, format("%d to %s", ticked, word));
            line.acts = true;
            line.saved = saved;
            line.atLeast = atLeast;
            line.count = ticked;
            if (unknown > 0) {
                line.sub = unknown == ticked ? "Working out what they save" : format("Still working out %d of them", unknown);
            } else {
                const char* where = freesSpace ? "after"
                    : tab == TabFiles && installsGameFiles() ? (_settings.installToConsole ? "on the console" : "on the SD card")
                    : _settings.compress ? "as compressed NSPs" : "as NSPs";
                line.sub = format("%s now, %s %s", formatSize(now).c_str(), formatSize(std::max<i64>(now - saved, 0)).c_str(), where);
            }
            if (known > 0 && saved > 0)
                line.share = (double)saved / (double)known;
            (freesSpace ? frees : smaller) += std::max<i64>(saved, 0);
            anyAtLeast = anyAtLeast || atLeast;
            std::stable_sort(savers.begin(), savers.end(), [](const Row* a, const Row* b) { return a->estimate.sureSavedBytes() > b->estimate.sureSavedBytes(); });
            for (size_t i = 0; i < savers.size() && i < 3; i++)
                card.biggest.push_back(OverviewGame{savers[i]->key, savers[i]->name, savers[i]->icon, savers[i]->tile, savers[i]->estimate.sureSavedBytes()});
            // The rest of what the line counts, so what's shown and what's more always add up to it.
            card.more = ticked - (int)card.biggest.size();
        } else if (toDo > 0) {
            add(OverviewLine::ToDo, format("%d %s, none ticked", toDo, toDo == 1 ? "game" : "games"), "Open the list to tick the ones to do");
        }
        // What its developer or another tool compressed, worth compressing again but not ticked, first of what's at the bottom, as it's to do:
        // A opens the list, where each says why it isn't ticked. Who compressed it is for Details.
        if (developer > 0) {
            add(OverviewLine::Developer, developer == 1 ? std::string("1 not ticked: its updates would then need the original game")
                                                        : format("%d not ticked: their updates would then need the original game", developer))
                .keys = developerKeys;
        }
        // Copies an older version left saying they need their update come first of what's at the bottom, as those games don't start at all.
        if (wontStart > 0)
            add(OverviewLine::WontStart, format("%d won't start as %s", wontStart, wontStart == 1 ? "it is" : "they are"));
        // Thorough, how far reading every game in full has got. Quick, the games a first look can't vouch for, which stay as they are unless
        // they're ticked, and which Thorough would read.
        if (_settings.compress && (_settings.thorough ? unmeasured > 0 : notSure > 0)) {
            std::string text = _settings.thorough ? format("Measuring for exact figures: %d left", unmeasured)
                                                  : format("%d may save more: Thorough analysis measures %s", notSure, notSure == 1 ? "it" : "them");
            OverviewLine& line = add(OverviewLine::NotSure, text);
            line.acts = true;
            line.count = _settings.thorough ? unmeasured : notSure;
            // Worked out again each time it's drawn, as it goes down while a game is read.
            if (_settings.thorough)
                line.sub = measureTimeLocked(tab);
        }
        if (!toInstall.empty()) {
            OverviewLine& line = add(OverviewLine::ToInstall, format("%d compressed, not installed", (int)toInstall.size()));
            line.keys = toInstall;
            line.acts = true;
        }
        // Each game is counted once: one that can still be installed has its own line.
        done -= (int)toInstall.size();
        if (done > 0)
            add(OverviewLine::Done, freed > 0 && tab == TabInstalled ? format("%d done, %s freed", done, formatSize(freed).c_str()) : format("%d done", done));
        if (card.lines.empty()) {
            // Looking everywhere, some folders are left out, which is worth knowing when a game isn't found.
            std::string sub = all > 0 || tab == TabInstalled ? ""
                            : "NSP, NSZ, XCI and XCZ files on " + whereGameFilesAre() + " show up here." +
                                  (_settings.filesFolder.empty() ? " Some folders are left out: Where to look says which." : "");
            OverviewLine& line = add(OverviewLine::Nothing, all > 0 ? "Nothing to do here" : tab == TabInstalled ? "No games are installed" : "No game files found", sub);
            line.sources = tab == TabFiles && all == 0;
        }
        tickedAll += ticked;
        toDoAll += toDo;
        doneAll += done;
        wontStartAll += wontStart;
    }

    // The one number that matters most: space freed on the console, or else how much smaller game files come out.
    if (frees > 0)
        o.headline = (anyAtLeast ? "You can free at least " : "You can free ") + formatSize(frees);
    else if (smaller > 0)
        o.headline = (anyAtLeast ? "You can save at least " : "You can save ") + formatSize(smaller);
    else if (looking)
        o.headline = "Looking at your games";
    else if (_analystRunning)
        o.headline = "Working out what you can save";
    // With nothing to free, a game that won't start matters more than anything else that could be said.
    else if (wontStartAll > 0)
        o.headline = wontStartAll == 1 ? "1 game won't start as it is" : format("%d games won't start as they are", wontStartAll);
    else if (tickedAll > 0)
        o.headline = tickedAll == 1 ? "1 game is ready" : format("%d games are ready", tickedAll);
    else if (toDoAll > 0)
        o.headline = "Nothing is ticked";
    else if (doneAll > 0)
        o.headline = "Everything is done";
    else
        o.headline = "Nothing to do yet";

    // Where that space comes back, place by place. Game files never move these: new NSPs are written, and installing takes space.
    auto meter = [&](const char* label, i64 free, i64 total, i64 freed) {
        if (free >= 0 && total > 0)
            o.meters.push_back(OverviewMeter{label, free, total, freed});
    };
    meter("SD card", _freeSd, _totalSd, freedOnLocked(Storage::Sd));
    meter("Console", _freeNand, _totalNand, freedOnLocked(Storage::Nand));
    meter("USB drive", _freeUsb, _totalUsb, 0);
    return o;
}

void App::openOverviewLine(const OverviewLine& line) {
    // The games a line is about, where it's a few that would be hard to find on a long list: the pointer goes to the first of them, whose
    // own line says why it's there.
    if (line.kind == OverviewLine::Developer && !line.keys.empty()) {
        openOverviewGame(line.tab, line.keys[0]);
        return;
    }
    showList(line.tab, line.kind == OverviewLine::Done || line.kind == OverviewLine::ToInstall ? View::Done : View::ToDo);
}

/// X does what X does on the list, to just what the line counts, without leaving the overview, which is where the app comes back to.
void App::actOnOverviewLine(const OverviewLine& line) {
    if (!line.acts)
        return;
    {
        sys::Lock lock(_mutex);
        View view = line.kind == OverviewLine::ToInstall ? View::Done : View::ToDo;
        if (_view[line.tab] != view) {
            _view[line.tab] = view;
            _focus[line.tab] = 0;
            _scroll[line.tab] = 0;
        }
        _tab = line.tab;
        _focusShown = _focus[_tab];
        _scrollShown = _scroll[_tab];
    }
    if (line.kind == OverviewLine::ToInstall)
        onlyThese(line.keys, [this] { pressInstall(); });
    else
        pressCompress();
}

int App::primaryLine(const OverviewCard& card) {
    for (size_t i = 0; i < card.lines.size(); i++) {
        if (card.lines[i].kind == OverviewLine::ToDo && card.lines[i].acts)
            return (int)i;
    }
    for (size_t i = 0; i < card.lines.size(); i++) {
        if (card.lines[i].kind == OverviewLine::ToInstall && card.lines[i].acts)
            return (int)i;
    }
    return -1;
}

std::string App::actLabel(const OverviewLine& line) const {
    bool installing = line.kind == OverviewLine::ToInstall || (line.tab == TabFiles && installsGameFiles());
    int count = line.kind == OverviewLine::ToInstall ? (int)line.keys.size() : line.count;
    return format("%s %d %s", installing ? "Install" : _settings.compress ? "Compress" : "Repack", count, count == 1 ? "game" : "games");
}

/// A on one of the games under a line opens its list on what's to do, with the pointer on that game.
void App::openOverviewGame(int tab, const std::string& key) {
    showList(tab, View::ToDo);
    sys::Lock lock(_mutex);
    auto rows = visibleRowsLocked(tab);
    for (size_t i = 0; i < rows.size(); i++) {
        if (rows[i]->key != key)
            continue;
        _focus[tab] = (int)i;
        _focusSeen[tab] = (int)i;
        keepFocusVisible();
        _focusShown = _focus[tab];
        _scrollShown = _scroll[tab];
        _dirty = true;
        break;
    }
}

void App::pressOverviewStop(const OverviewStop& stop, const OverviewLine& line) {
    switch (stop.kind) {
        case OverviewStop::Act:
            actOnOverviewLine(line);
            break;
        case OverviewStop::Game:
            openOverviewGame(stop.tab, stop.key);
            break;
        case OverviewStop::Sources:
            openMenu(MenuSources);
            break;
        default:
            // A line of compressed files to install installs them, as it says. Choose, and the other lines, open the list on what they count.
            if (stop.kind == OverviewStop::Line && line.kind == OverviewLine::ToInstall)
                actOnOverviewLine(line);
            else if (stop.kind == OverviewStop::Line && line.kind == OverviewLine::NotSure)
                explainMeasuring(line.tab);
            else if (stop.kind == OverviewStop::Line && line.kind == OverviewLine::WontStart)
                askToFixMarks();
            else
                openOverviewLine(line);
            break;
    }
}

void App::pointOverviewAt(const OverviewStop& stop, const OverviewLine& line) {
    _overviewAt.tab = stop.tab;
    _overviewAt.kind = line.kind;
    _overviewAt.stop = stop.kind;
    _overviewAt.game = stop.key;
}

const char* App::viewName(View view) {
    switch (view) {
        case View::Done:
            return "Done";
        case View::Everything:
            return "Everything";
        default:
            return "To do";
    }
}

std::string App::sortDescription() {
    switch (_settings.sort) {
        case 0:
            return _sortedByGain[_tab] ? "best saving first" : "by name until they're analyzed";
        case 1:
            return "largest first";
        default:
            return "by name";
    }
}

void App::changeSort(int direction) {
    _settings.sort = (_settings.sort + direction + 3) % 3;
    saveSettings();
    sys::Lock lock(_mutex);
    _focus[TabInstalled] = _focus[TabFiles] = 0;
    sortRowsLocked();
    _dirty = true;
}

void App::hideFocused() {
    sys::Lock lock(_mutex);
    auto rows = visibleRowsLocked(_tab);
    int index = _focus[_tab];
    if (index < 0 || index >= (int)rows.size())
        return;
    std::string key = rows[(size_t)index]->key;
    _hidden.insert(key);
    saveHiddenLocked();
    _rows.erase(std::remove_if(_rows.begin(), _rows.end(), [&](const Row& r) { return r.key == key; }), _rows.end());
    handBackIfEmptyLocked(_tab);
    _focus[_tab] = std::max(0, std::min(index, (int)rows.size() - 2));
    _listChanged = true;
    _dirty = true;
}

void App::showHidden() {
    quietenWorker();
    {
        sys::Lock lock(_mutex);
        _hidden.clear();
        saveHiddenLocked();
    }
    _scanned[TabInstalled] = !_console;
    forgetFileScan();
}

/// The list of game files shows what's known of under where it now looks straight away, and looks through it all again.
void App::lookElsewhere() {
    forgetFileScan();
    std::vector<std::string> roots = fileRoots();
    sys::Lock lock(_mutex);
    showIndexRowsLocked(indexedPathsLocked(roots), false);
}

void App::chooseFilesFolder() {
    browse("Where to look for game files", _settings.filesFolder, "Look everywhere", [this](const std::string& path) {
        quietenWorker();
        _settings.filesFolder = path;
        saveSettings();
        lookElsewhere();
    });
}

/// Turns one of the places the list looks on or off, and looks again.
void App::toggleSource(bool& source) {
    quietenWorker();
    source = !source;
    saveSettings();
    lookElsewhere();
}

/// The way a PC on both is read changes for what's read next: connections made the other way are let go, and its games are listed again the
/// new way.
void App::toggleWifiFirst() {
    quietenWorker();
    _settings.wifiFirst = !_settings.wifiFirst;
    saveSettings();
    remote::setWifiFirst(_settings.wifiFirst);
    remote::forgetLinks();
    lookElsewhere();
}

/// Forgets what was worked out for what's ticked, or for everything if nothing is, so that it gets worked out again. A list being looked
/// through gives way first, as what it comes up with goes by what's known, and so does the analyst if it's working on one of these. A game
/// being read in full that isn't one of them goes on, and these get their first looks in the middle of it (firstLooksWhileMeasuring): giving
/// way, it would start over.
void App::analyzeAgain() {
    if (_jobKind == JobKind::Scanning) {
        _scanStop = true;
        _worker.join();
    }
    // What's ticked on the list, or all of it if nothing is, and whether anything was.
    auto chosenLocked = [this](bool& anyTicked) {
        auto rows = visibleRowsLocked(_tab);
        anyTicked = std::any_of(rows.begin(), rows.end(), [](const Row* row) { return row->ticked && row->blocked.empty(); });
        std::vector<Row*> chosen;
        for (auto* row : rows) {
            if (row->blocked.empty() && (!anyTicked || row->ticked))
                chosen.push_back(row);
        }
        return chosen;
    };
    bool anyTicked = false, workingOnOne = false;
    {
        sys::Lock lock(_mutex);
        for (auto* row : chosenLocked(anyTicked))
            workingOnOne = workingOnOne || row->state == RowState::Working;
    }
    if (workingOnOne)
        stopAnalyst();
    int count = 0;
    {
        sys::Lock lock(_mutex);
        for (auto* row : chosenLocked(anyTicked)) {
            _cache.erase(cacheKey(*row));
            _cache.erase(cacheKey(*row) + OneFileFailure);
            _cache.erase(dlcFailureKeyLocked(*row));
            _previousAnswers.erase(cacheKey(*row));
            // It keeps its place until its new answer, rather than the list going by name until every game on it has one.
            if (row->hasEstimate)
                row->kept = Row::Kept{gainRank(*row), row->estimate.sureSavedFraction(), isCompressed(*row)};
            row->hasEstimate = false;
            row->belowMinimum.clear();
            if (row->state == RowState::Failed)
                row->state = RowState::Ready;
            row->message.clear();
            // Its failure is gone, and with it what a damaged DLC took.
            row->lostTick = false;
            // Ticks that are the person's stay as they left them, whoever's list it is.
            if (!anyTicked && !row->chosen())
                row->ticked = row->state != RowState::Done;
            count++;
        }
        _cacheChanged = true;
        sortRowsLocked();
        _dirty = true;
    }
    _autoAnalyze[_tab] = true;
    showToast(count == 1 ? "Analyzing it again" : format("Analyzing %d games again", count));
}

/// Whether the list on the screen is being looked through right now, which B stops.
bool App::lookingThroughThisList() const { return _jobKind == JobKind::Scanning && _scanningTab == _tab; }

/// A big USB drive, or a PC sharing a lot, can take a while to go through. What's been found by then stays, ready to work with.
void App::stopLooking() {
    if (!lookingThroughThisList())
        return;
    _scanStoppedByHand = true;
    _scanStop = true;
    _dirty = true;
}

void App::refreshList() {
    quietenWorker();
    if (_tab == TabInstalled) {
        _scanned[_tab] = !_console;
    } else {
        // Asking for it is asking for all of it to be looked at again, even what doesn't look like it's changed.
        std::vector<std::string> roots = fileRoots();
        {
            sys::Lock lock(_mutex);
            for (auto& item : _fileIndex) {
                if (isWithinAny(item.first, roots))
                    item.second.size = -1;
            }
        }
        forgetFileScan();
    }
    showToast("Looking through the list again");
}

// -------------------------------------------------------------------------------------------------------------------
// Jobs, and the questions before them

void App::stopAnalyzing() {
    _autoAnalyze[_tab] = false;
    _sink->stop = true;
}

void App::lookAgain() {
    quietenWorker();
    _scanned[TabInstalled] = !_console;
    forgetFileScan();
    showToast("Looking for games again");
}

void App::stopMeasuring() {
    _autoAnalyze[TabInstalled] = _autoAnalyze[TabFiles] = false;
    _sink->stop = true;
}

void App::goOnMeasuring() { _autoAnalyze[TabInstalled] = _autoAnalyze[TabFiles] = true; }

bool App::stopAsked() const { return _sink->stop; }

/// Whoever wants to get on with it needn't wait: what's still unknown gets worked out as each game's turn comes, and a list coming up gives
/// way and picks up again afterwards. Only with nothing ticked yet does the list on the screen get to come up first.
void App::doWhenFree(std::function<void()> action) {
    bool toAnalyze;
    {
        sys::Lock lock(_mutex);
        toAnalyze = !keysToAnalyzeLocked(_tab).empty();
    }
    bool ready = canActNow();
    if (_jobKind == JobKind::Scanning && (ready || _scanningTab != _tab))
        _scanStop = true;
    // Analysis that was going on by itself only gives way, and goes on again afterwards. Reading a game in full goes on while what was asked
    // for is asked about, and only gives way once a job starts: stopped, that game starts over, and it may be most of the way through.
    bool measuring = _analystRunning && _analystMeasuring;
    if (_autoAnalyze[_tab] && !measuring && (_analystRunning || toAnalyze || !_scanned[_tab]))
        _analysisPausedTab = _tab;
    if (_analystRunning && !measuring)
        stopAnalyzing();
    else if (!measuring && (toAnalyze || !_scanned[_tab]))
        _autoAnalyze[_tab] = false;
    if ((!busy() || (measuring && !_workerRunning)) && ready) {
        confirmTicked();
        action();
    } else {
        _afterWork = std::move(action);
    }
}

/// Whether there's something to act on yet: the list on the screen has come up, or games on it are ticked already. Game files that are
/// only remembered from last time count, as what's left of them gets looked at before anything is done.
bool App::canActNow() {
    if (_scanned[_tab])
        return true;
    sys::Lock lock(_mutex);
    for (auto* row : visibleRowsLocked(_tab)) {
        if (row->ticked && row->blocked.empty() && (row->ready || row->tab == TabFiles))
            return true;
    }
    return false;
}

/// A list of game files that gave way part way through shows some of them as they were last time. Those that are ticked can be acted on all
/// the same, as long as all their files are still there.
void App::confirmTicked() {
    if (_scanned[_tab] || _tab != TabFiles)
        return;
    std::vector<std::pair<std::string, std::vector<std::string>>> toCheck;
    {
        sys::Lock lock(_mutex);
        for (auto* row : visibleRowsLocked(_tab)) {
            if (!row->ticked || !row->blocked.empty() || row->ready)
                continue;
            std::vector<std::string> files = row->dlcFiles;
            for (auto* file : {&row->mainFile, &row->updateFile, &row->extracted}) {
                if (!file->empty())
                    files.push_back(*file);
            }
            toCheck.emplace_back(row->key, std::move(files));
        }
    }
    for (auto& [key, files] : toCheck) {
        bool there = !files.empty();
        for (auto& file : files) {
            try {
                there = there && sys::exists(file);
            } catch (const ToolError&) {
                there = false;
            }
        }
        if (!there)
            continue;
        sys::Lock lock(_mutex);
        for (auto& row : _rows) {
            if (row.tab == TabFiles && row.key == key)
                row.ready = true;
        }
    }
}

void App::pressCompress() {
    _installNow = false;
    _keepGamesWithoutUpdates = false;
    doWhenFree([this] { askToCompress(); });
}

void App::pressInstall() {
    _installNow = true;
    _keepGamesWithoutUpdates = false;
    doWhenFree([this] { askToCompress(); });
}

void App::pressQuit() {
    // Just looking to see if there's a newer version isn't anything to bring up, only getting one is.
    bool updating;
    {
        sys::Lock lock(_mutex);
        updating = _updating && _updateState.rfind("Getting", 0) == 0;
    }
    bool analyzing = _analystRunning;
    auto dialog = std::make_unique<Dialog>();
    dialog->title = "Quit hacBrewPackLZ?";
    if (analyzing)
        dialog->paragraphs.push_back("It's still analyzing. What's been worked out so far is kept, and the rest gets done next time.");
    else if (updating)
        dialog->paragraphs.push_back("It's in the middle of updating itself. That gets stopped, and tried again next time.");
    dialog->choices.push_back({analyzing || updating ? "Keep going" : "Stay", nullptr});
    dialog->choices.push_back({"Quit", [this] { _quit = true; }});
    dialog->cancelChoice = 0;
    // B and then A to leave, and B twice comes back to where it was.
    dialog->focus = 1;
    _dialog = std::move(dialog);
    _dirty = true;
}

void App::beginJob(JobKind kind, const std::vector<std::string>& keys, std::function<void()> work) {
    // "First time on this console?" is said until a job of them has really started, not when one was only asked about.
    if (kind == JobKind::Compressing && !_settings.warned) {
        _settings.warned = true;
        saveSettings();
    }
    prepareJob(keys, kind);
    _screen = Screen::Job;
    runInBackground(kind, std::move(work));
}

void App::beginCompress(const std::vector<std::string>& keys) {
    bool anyway = std::exchange(_goOnAnywayJob, false);
    // What stays free is set on the worker as the job starts, and put back when it ends, so nothing before or after it goes by it.
    if (!keys.empty())
        beginJob(JobKind::Compressing, keys, [this, keys, anyway] {
            keepingTheLeast = anyway;
            compress(keys);
        });
}

void App::beginCheck() {
    if (_workerRunning)
        return;
    std::vector<std::string> keys = tickedGames();
    if (keys.empty())
        showMessage("Nothing is ticked", "Press A on the games you want to check, then try again.");
    else
        beginJob(JobKind::Checking, keys, [this, keys] { check(keys); });
}

void App::beginExtract() {
    if (_workerRunning)
        return;
    std::vector<std::string> keys = tickedGames();
    if (keys.empty())
        showMessage("Nothing is ticked", "Press A on the games you want to extract, then try again.");
    else
        beginJob(JobKind::Extracting, keys, [this, keys] { extract(keys); });
}

/// With compression off, a game only comes out any smaller by having an update made part of it, so there's nothing in it for the others. They
/// may well be ticked for something else, so nothing happens to them without asking. True if it has asked.
bool App::askAboutGamesWithoutUpdates() {
    if (_settings.compress || _keepGamesWithoutUpdates)
        return false;
    // A compressed game doesn't come out the same size but bigger, uncompressed, and is only ticked by someone who wants that.
    auto sameSize = [](const Row& row) {
        bool grows = row.compressedFile || (row.hasEstimate && row.estimate.savedFraction() < -NothingToGain);
        return row.ticked && row.blocked.empty() && !row.hasUpdate && row.extracted.empty() && !grows;
    };
    std::vector<std::string> names;
    {
        sys::Lock lock(_mutex);
        for (auto* row : visibleRowsLocked(_tab)) {
            bool beingInstalled = row->tab != TabInstalled && goesOnConsole(*row);
            if (sameSize(*row) && !beingInstalled)
                names.push_back(row->name);
        }
    }
    if (names.empty())
        return false;

    auto dialog = std::make_unique<Dialog>();
    bool one = names.size() == 1;
    dialog->title = one ? "This game has no update" : format("%d games have no update", (int)names.size());
    dialog->paragraphs.push_back(std::string("With compression off, repacking only makes a game smaller by making its update part of it. ") + (one ? "This one would come out the same size, and it would take time for nothing, so it can be unticked." : "These would come out the same size, and it would take time for nothing, so they can be unticked."));
    dialog->paragraphs.push_back(someNames(names, 3) + ".");
    dialog->choices.push_back({one ? "Untick it" : "Untick them", [this, sameSize] {
        bool anyLeft = false;
        {
            sys::Lock lock(_mutex);
            // The person's answer, as unticking them by hand would be. Doing just one game, the rest of the list isn't taken by it.
            bool justOne = !_savedTicks.empty();
            for (auto* row : visibleRowsLocked(_tab)) {
                if (sameSize(*row))
                    tickByHandLocked(*row, false);
                anyLeft = anyLeft || (row->ticked && row->blocked.empty());
            }
            if (!justOne)
                takeTicksLocked(nullptr);
            _dirty = true;
        }
        if (anyLeft)
            askToCompress();
        else
            showMessage("Nothing left to repack", "None of the games that were ticked has an update to make part of it.");
    }});
    dialog->choices.push_back({one ? "Repack it too" : "Repack them too", [this] {
        _keepGamesWithoutUpdates = true;
        askToCompress();
    }});
    dialog->choices.push_back({"Cancel", nullptr});
    dialog->cancelChoice = 2;
    _dialog = std::move(dialog);
    _dirty = true;
    return true;
}

std::vector<std::string> App::notSureKeysLocked(int tab, bool readyOnly) {
    std::vector<const Row*> rows;
    for (auto& row : _rows) {
        if (readyOnly && row.state != RowState::Ready)
            continue;
        // This tool's copy that could be made again waits under Done, and is measured all the same.
        if (row.tab == tab && row.hasEstimate && row.notSure && row.blocked.empty() && (inViewLocked(row, View::ToDo) || (row.ownCopyAgain() && inViewLocked(row, View::Done))))
            rows.push_back(&row);
    }
    // The nearer a first look puts one to being worth it, the likelier reading all of it finds it is, so stopping part way leaves the least behind.
    std::stable_sort(rows.begin(), rows.end(), [](const Row* a, const Row* b) { return a->estimate.savedFraction() > b->estimate.savedFraction(); });
    std::vector<std::string> keys;
    for (auto* row : rows)
        keys.push_back(row->key);
    return keys;
}

/// Whether reading a game in full would say more than its first look did: not once it's measured, compressed already, or sure to grow, which
/// is a fact about the file, nor what isn't to be done at all.
bool App::unmeasuredLocked(const Row& row) {
    // The one being read in full counts too, until it's done. One under 1 GB measured before those were measured exactly is read once more.
    if (!row.hasEstimate || (row.estimate.measured && !row.measureAgain) || row.estimate.alreadyCompressed || !row.blocked.empty() || !row.ready ||
        (row.state != RowState::Ready && row.state != RowState::Working))
        return false;
    // Growing on a first look's say is no fact: such games, compressed, came to a few kilobytes less, so they're measured like any other. An
    // NSZ made into a file, compared with that file, does grow.
    if (row.estimate.sureToGrow(_settings.compress))
        return false;
    // Nor is one that reading in full can need a temporary copy on the SD card for: a number isn't worth wearing the card for.
    if (temporaryCopy(row) > 0)
        return false;
    // Wherever it's shown: what's under Done, such as this tool's copy that could be made again, is measured all the same.
    return inViewLocked(row, View::Everything);
}

std::string App::nothingToGainReason(const Row& row, const SizeEstimate& estimate) {
    if (row.tab != TabInstalled || !estimate.alreadyCompressed)
        return "";
    return estimate.freedBytes > 0 ? "Already compressed: nothing to gain" : "Nothing to gain: no game data to compress";
}

/// What's compressed already by this version, or has no game data to compress, has nothing to gain whoever ticked it. One ticked by itself
/// that's settled as not worth it is left out too, as the job would leave it out. One whose tick is the person's otherwise is done whatever it
/// saves.
std::string App::leftAsItIsLocked(const Row& row) {
    if (!_settings.compress || !row.hasEstimate)
        return "";
    std::string why = nothingToGainReason(row, row.estimate);
    if (why.empty() && !row.chosen() && !_installNow && !row.notSure && !row.belowMinimum.empty() && !compressedToInstallLocked(row))
        why = row.belowMinimum;
    // One its developer or another tool compressed is made again only when it's ticked by hand, as compressOne has it.
    bool asItIs = row.tab != TabInstalled && goesOnConsole(row);
    if (why.empty() && !row.byHand && !_installNow && !asItIs && row.estimate.byMakers && !row.estimate.alreadyCompressed)
        why = UpdatesNeedOriginal;
    return why;
}

bool App::firstLooksLeftLocked() {
    for (int tab = 0; tab < TabCount; tab++) {
        if (_scanningTab == tab || (!_scanned[tab] && (_scanWanted[tab] || _overview)) || (_scanned[tab] && _autoAnalyze[tab] && !keysToAnalyzeLocked(tab).empty()))
            return true;
    }
    return false;
}

std::vector<std::string> App::measureKeysLocked(int tab) {
    if (!_settings.compress)
        return {};
    // The games it could change the answer for first, then the rest, the smallest first in each: more of them get their exact figures sooner,
    // and what gives way part way through, which starts that game over, costs the least.
    std::vector<const Row*> doubtful, rest;
    for (auto& key : notSureKeysLocked(tab, true)) {
        if (const Row* row = findLocked(key))
            doubtful.push_back(row);
    }
    for (auto& row : _rows) {
        if (row.tab == tab && !row.notSure && row.state == RowState::Ready && unmeasuredLocked(row))
            rest.push_back(&row);
    }
    auto bytes = [](const Row* row) { return row->estimate.romFsBytes > 0 ? row->estimate.romFsBytes : row->now; };
    auto smallestFirst = [&](const Row* a, const Row* b) { return bytes(a) < bytes(b); };
    std::stable_sort(doubtful.begin(), doubtful.end(), smallestFirst);
    std::stable_sort(rest.begin(), rest.end(), smallestFirst);
    std::vector<std::string> keys;
    for (auto* row : doubtful)
        keys.push_back(row->key);
    for (auto* row : rest)
        keys.push_back(row->key);
    return keys;
}

/// What the line about measuring on a list's card is: what goes on, what it has left, and how it's turned off or on, which is where that's
/// found, when it matters.
void App::explainMeasuring(int tab) {
    int left = 0, doubtful = 0;
    i64 bytes = 0;
    std::string time;
    {
        sys::Lock lock(_mutex);
        for (auto& row : _rows) {
            if (row.tab != tab || !unmeasuredLocked(row))
                continue;
            left++;
            doubtful += row.notSure ? 1 : 0;
            bytes += row.measureBytes();
        }
        time = measureTimeLocked(tab);
    }
    auto dialog = std::make_unique<Dialog>();
    if (_settings.thorough) {
        dialog->title = "Measuring for exact figures";
        dialog->paragraphs.push_back("A first look at each game is quick, but only reading all of it says what it saves: to the byte for a game under 1 GB, and "
                                     "within a fraction of a percent for a bigger one. That goes on by itself while the app is open, the games it could change the "
                                     "answer for first, ticking the ones worth it until you tick or untick a game yourself, and gives way to anything you start. Nothing is written "
                                     "but what it finds.");
        if (left > 0)
            dialog->paragraphs.push_back(format("%d %s left on this list, %s of game data, which takes %s at the speed it's reading.", left,
                                                left == 1 ? "game is" : "games are", formatSize(bytes).c_str(), time.c_str()));
        dialog->paragraphs.push_back("Turned off, games a first look can't vouch for stay unticked, and are left as they are unless you tick them. Analysis, in "
                                     "Settings, turns it back on.");
        dialog->choices.push_back({"Keep measuring", nullptr});
        dialog->choices.push_back({"Turn it off", [this] {
            _settings.thorough = false;
            saveSettings();
            if (_analystRunning && _analystStartedMeasuring)
                stopAnalyst();
            _dirty = true;
        }});
        dialog->cancelChoice = 0;
    } else {
        bool one = doubtful == 1;
        dialog->title = one ? "A game may save more" : "Games that may save more";
        dialog->paragraphs.push_back(one ? "A first look can't tell what this game saves, so it isn't ticked, and compressing leaves it as it is. Ticked by hand, it's "
                                           "compressed whatever it saves."
                                         : "A first look can't tell what these games save, so they aren't ticked, and compressing leaves them as they are. Ticked by "
                                           "hand, one is compressed whatever it saves.");
        dialog->paragraphs.push_back("Thorough analysis reads every game in full by itself while the app is open, writing nothing, and ticks the ones worth it, "
                                     "until you tick or untick a game yourself. It's Analysis, in Settings.");
        dialog->choices.push_back({"Turn it on", [this] {
            _settings.thorough = true;
            saveSettings();
            _dirty = true;
        }});
        dialog->choices.push_back({"OK", nullptr});
        dialog->cancelChoice = 1;
    }
    _dialog = std::move(dialog);
    _dirty = true;
}

/// Said after what more needs to be free, when that's for a temporary copy as well as the game.
static const char* const CopyCounted = " That includes room for a temporary copy while a game packed solid is worked on.";

/// What's said about what always stays free, when it's the 2% of the console's storage (roomToKeepOn), and what else can be done then.
static std::string keptToo(i64 kept, i64 total, bool replacing) {
    if (kept <= RoomToKeep)
        return "";
    return format(" %s always stays free there while this app works.%s", keptFree(kept, total).c_str(), replacing ? " Or compress them on a PC." : "");
}

/// What's said when what more needs to be free is for a game not analyzed yet: what its copy is counted at, and when it helps, what to do.
static std::string guessSaid(i64 guessed, const std::string& name, bool one, bool tryAgain) {
    if (guessed <= 0)
        return "";
    return format(" %s isn't analyzed yet, so its copy is counted at up to %s.%s", one ? "It" : name.c_str(), formatSize(guessed).c_str(),
                  tryAgain ? " Try again once it's analyzed." : "");
}

void App::askToCompress(bool toConsole) {
    if (_workerRunning)
        return;
    if (askAboutGamesWithoutUpdates())
        return;

    int count = 0, unknown = 0, extracted = 0, onConsole = 0, toFile = 0, developer = 0;
    i64 saved = 0;
    bool atLeast = false;
    // What's ticked and left as it is all the same, said here rather than found out at the end, and what its developer compressed, which
    // compressed again here needs its original to be updated.
    std::vector<std::string> leftNames;
    bool nothingToGain = true;
    std::string leftWhy, developerName;
    {
        sys::Lock lock(_mutex);
        for (auto* row : visibleRowsLocked(_tab)) {
            if (!row->ticked || !row->blocked.empty())
                continue;
            std::string why = leftAsItIsLocked(*row);
            if (!why.empty()) {
                leftNames.push_back(row->name);
                leftWhy = why;
                nothingToGain = nothingToGain && !row->underMinimum;
                continue;
            }
            count++;
            extracted += row->extracted.empty() ? 0 : 1;
            if (goesOnConsole(*row))
                onConsole++;
            else
                toFile++;
            if (row->hasEstimate) {
                saved += row->sureSaved();
                atLeast = atLeast || row->estimate.atLeast();
                // Repacked, it's unpacked, and its developer's packing is gone just the same. A game file installed with compression off goes
                // in as it is, packing and all.
                bool asItIs = !_settings.compress && row->tab == TabFiles && goesOnConsole(*row);
                if (row->estimate.byMakers && !row->estimate.alreadyCompressed && !asItIs) {
                    developer++;
                    developerName = row->name;
                }
            } else {
                unknown++;
            }
        }
    }
    bool replacing = _tab == TabInstalled && replacesInstalled();
    bool installing = _tab != TabInstalled && onConsole > 0;
    std::string word = installing ? "Install" : verb();
    std::string lower = word;
    lower[0] = (char)tolower((u8)lower[0]);
    std::string leftSaid = leftNames.empty() ? ""
                         : leftNames.size() == 1 ? format("%s is left as it is. %s.", leftNames[0].c_str(), leftWhy.c_str())
                         : someNames(leftNames, 3) + (nothingToGain ? " are left as they are: they have nothing to gain." : " are left as they are, as each says on the list.");
    if (count == 0) {
        if (!leftNames.empty())
            showMessage("Nothing to " + lower, leftSaid);
        else
            showMessage("Nothing is ticked", "Press A on the games you want to " + lower + ", then try again.");
        return;
    }

    if (onConsole > 0 && _settings.compress && !_platform.firmwareReadsCompression()) {
        showMessage("This system version is too old", "Compressed games need system version 12.0.0 or newer. Saving an NSP still works: you can choose that in the settings.");
        return;
    }

    // Better said now than found out part of the way through.
    std::string folder = nspFolder();
    if (toFile > 0) {
        sys::makeDirectories(folder);
        if (!sys::isDirectory(folder)) {
            showMessage("That folder can't be reached", "NSPs are set to go in " + folder + ", which isn't there. If it's on a USB drive, plug it in. You can choose another folder in the settings.");
            return;
        }
    }
    // Gone on with on a nearly full card, what stays free is RoomToKeep, for this question and the job it starts only.
    bool anyway = std::exchange(_goOnAnyway, false);
    keepingTheLeast = anyway;
    _consoleOnce = toConsole;
    RoomPlan plan = planRoom();
    _consoleOnce = false;
    keepingTheLeast = false;
    // The SD card hasn't room for some of them, and the console has: they can go there instead, this time.
    if (installing && !toConsole && !_settings.installToConsole && !plan.wontFit.empty() && plan.reason == "the SD card") {
        _consoleOnce = true;
        RoomPlan there = planRoom();
        _consoleOnce = false;
        if (there.wontFit.size() < plan.wontFit.size()) {
            auto offer = std::make_unique<Dialog>();
            offer->title = "Install to the console instead?";
            offer->paragraphs.push_back(format("%s: %s more needs to be free on the SD card, and the console has room.%s%s", someNames(plan.wontFit, 3).c_str(),
                                               formatSize(plan.mostNeeded).c_str(),
                                               guessSaid(plan.guessed, plan.guessedName, plan.wontFit.size() == 1, false).c_str(),
                                               keptToo(plan.kept, plan.keptTotal, false).c_str()));
            offer->paragraphs.push_back("This is for now. Where games go is Install games to, in Settings.");
            offer->choices.push_back({"Install to the console", [this] { askToCompress(true); }});
            offer->choices.push_back({"Not now", nullptr});
            offer->cancelChoice = 1;
            _dialog = std::move(offer);
            _dirty = true;
            return;
        }
    }
    std::string notFitting = someNames(plan.wontFit, 3);
    bool tooLarge = plan.reason.find("can't hold") != std::string::npos;
    // What's left out only for the 2% that stays free would fit keeping RoomToKeep: going on is the person's call, said plainly first.
    if (!anyway && !tooLarge && !plan.wontFit.empty() && plan.kept > RoomToKeep) {
        keepingTheLeast = true;
        _consoleOnce = toConsole;
        RoomPlan loose = planRoom();
        _consoleOnce = false;
        keepingTheLeast = false;
        if (loose.wontFit.size() < plan.wontFit.size()) {
            std::vector<std::string> only;
            for (auto& name : plan.wontFit) {
                if (std::find(loose.wontFit.begin(), loose.wontFit.end(), name) == loose.wontFit.end())
                    only.push_back(name);
            }
            bool card = plan.reason == "the SD card";
            auto warning = std::make_unique<Dialog>();
            warning->title = card ? "The SD card is nearly full" : "The console's memory is nearly full";
            warning->paragraphs.push_back(format("%s: less than %s would be left free on %s. %s Free up room first if you can.", someNames(only, 3).c_str(),
                                                 keptFree(plan.kept, plan.keptTotal).c_str(), plan.reason.c_str(),
                                                 card ? "A big job on a card this full is hard on it, most of all with emuMMC." : "A big job on storage this full is hard on it."));
            warning->paragraphs.push_back(format("Going on still keeps %s free this time.", formatSize(RoomToKeep).c_str()));
            warning->choices.push_back({"Not now", nullptr});
            warning->choices.push_back({"Go on anyway", [this, toConsole] {
                _goOnAnyway = true;
                askToCompress(toConsole);
            }});
            warning->cancelChoice = 0;
            _dialog = std::move(warning);
            _dirty = true;
            return;
        }
    }
    int going = (int)plan.order.size();
    if (going == 0) {
        if (tooLarge)
            showMessage("That won't fit", notFitting + ": " + plan.reason + ". FAT32 stops at 4 GB, so exFAT or NTFS is what it takes.");
        else
            showMessage("There isn't enough room", format("%s: %s more needs to be free on %s.%s%s%s", notFitting.c_str(), formatSize(plan.mostNeeded).c_str(), plan.reason.c_str(),
                                                          plan.countsCopy ? CopyCounted : "",
                                                          guessSaid(plan.guessed, plan.guessedName, plan.wontFit.size() == 1, true).c_str(),
                                                          keptToo(plan.kept, plan.keptTotal, replacing).c_str()));
        return;
    }

    auto dialog = std::make_unique<Dialog>();
    dialog->title = going == 1 ? word + " this game?" : format("%s these %d games?", word.c_str(), going);
    auto say = [&](const std::string& paragraph) { dialog->paragraphs.push_back(paragraph); };
    if (saved > 0 && replacing)
        say(format(unknown > 0 ? "This frees %s%s, and whatever the ones not analyzed yet gain." : "This frees %s%s.", atLeast ? "at least " : "", formatSize(saved).c_str()));
    if (replacing) {
        // What happens to each, and what to know about what it becomes: two short paragraphs rather than a page.
        say(format("Each is replaced by a %s copy, only once the copy is written and checked. Save data isn't touched.", _settings.compress ? "compressed" : "repacked"));
        say("They'll need sigpatches to start, and updates need making part of them here.");
        if (!_settings.warned)
            say("First time on this console? Try one small game first.");
    } else if (_tab == TabInstalled) {
        say("The installed games stay as they are, and no space is freed. An NSP of each is saved in " + folder + ".");
    } else if (installing) {
        std::string then = _settings.deleteInstalled ? "Once it's in, the file is deleted." : "The file itself isn't changed.";
        std::string where = toConsole || _settings.installToConsole ? "on the console" : "on the SD card";
        say((_settings.compress ? "Each one is compressed, unless it already is, and installed " + where : "Each one is installed " + where + " as it is") + ", taking the place of any older copy of the game. " + then + " Games stored this way need sigpatches to start.");
    } else if (extracted < count) {
        say(std::string(_settings.compress ? "A compressed NSP" : "An NSP") + " of each is saved in " + folder + ". The file itself isn't changed.");
    }
    if (extracted > 0 && !installing)
        say(std::string(extracted == 1 ? "An NSP of the extracted game" : "An NSP of each extracted game") + " is saved in " + folder + ", and the folders aren't changed.");
    if (!notFitting.empty())
        say(notFitting + (tooLarge ? ": " + plan.reason + ", so left out."
                                   : format(": left out, as %s more would have to be free on %s.%s%s%s", formatSize(plan.mostNeeded).c_str(), plan.reason.c_str(),
                                            plan.countsCopy ? CopyCounted : "",
                                            guessSaid(plan.guessed, plan.guessedName, plan.wontFit.size() == 1, true).c_str(),
                                            keptToo(plan.kept, plan.keptTotal, false).c_str())));
    if (!leftSaid.empty())
        say(leftSaid);
    // A solid NSZ with more to keep aside than there's memory for can take a temporary copy on the SD card, which is said now, as it wears the card.
    std::vector<std::string> copyNames;
    i64 mostCopy = 0;
    // A game made one with its update keeps only the parts of the original game that update reads, and a later update can read others. Said
    // once, however many such games the job has. On Game files with Delete it on, an original's file deleted once it's in is the bigger loss,
    // so that's said first. Then an update file by itself, installed over its game, replaces the installed original, as Installed games does.
    // A game on Installed games has no file, so there nothing is deleted.
    int merged = 0;
    bool overInstalled = false, originalDeleted = false;
    {
        sys::Lock lock(_mutex);
        for (auto& key : plan.order) {
            const Row* row = findLocked(key);
            i64 copy = row ? temporaryCopy(*row) : 0;
            if (copy > 0) {
                copyNames.push_back(row->name);
                mostCopy = std::max(mostCopy, copy);
            }
            if (!row || !row->hasUpdate)
                continue;
            merged++;
            overInstalled = overInstalled || (row->overInstalled && goesOnConsole(*row));
            originalDeleted = originalDeleted || (_settings.deleteInstalled && goesOnConsole(*row) && !row->overInstalled && !row->mainFile.empty() &&
                                                  !remote::isRemote(row->mainFile) && !isCardPath(row->mainFile));
        }
    }
    if (copyNames.size() == 1)
        say(format("%s is packed solid, so it can need a temporary copy of up to %s on the SD card while it's worked on. The copy is deleted afterwards.", copyNames[0].c_str(),
                   formatSize(mostCopy).c_str()));
    else if (copyNames.size() > 1)
        say(format("%s are packed solid, so each can need a temporary copy on the SD card while it's worked on, up to %s. Each copy is deleted afterwards.",
                   someNames(copyNames, 3).c_str(), formatSize(mostCopy).c_str()));
    // An official update patches the bytes its developer stored, which compressing again here doesn't keep, and which can't be made again.
    const char* again = _settings.compress ? "compressed again" : "repacked";
    if (developer == 1)
        say(developerName + format(": once it's %s here, its updates need the original game file.", again));
    else if (developer > 1)
        say(format("%d of them: once one is %s here, its updates need the original game file.", developer, again));
    if (merged > 0)
        say(originalDeleted ? "A later update may need the original game, and its file is deleted once it's in. Copy it to a PC first, or change Once a file "
                              "is installed, in Settings."
            : replacing || overInstalled ? "A later update may need the original game, which this replaces. Keep its file if you have one."
                                         : "A later update may need the original game: keep its file.");
    // Only what's ticked is done. Thorough, the games a first look can't vouch for that are still to be read in full may be ticked afterwards,
    // which is worth knowing before pressing it, unless their ticks are the person's. Not when what's ticked is to be installed as it is.
    int toMeasure = 0;
    if (_settings.compress && _settings.thorough && !_installNow) {
        sys::Lock lock(_mutex);
        for (auto& row : _rows)
            toMeasure += row.tab == _tab && row.notSure && !row.ticked && !row.chosen() && unmeasuredLocked(row) ? 1 : 0;
    }
    if (toMeasure == 1)
        say("Another game may save more, and is still to be measured: it's ticked if it's worth it.");
    else if (toMeasure > 1)
        say(format("%d other games may save more, and are still to be measured: those worth it get ticked.", toMeasure));
    if (_memoryLimited)
        say("This was opened from the album, which leaves little memory to work with. For big games, hold R while starting a game to open it instead.");
    int battery = _platform.batteryPercent();
    if (battery >= 0 && battery < 30 && !_platform.isCharging())
        say(format("The battery is at %d%%. It's best to plug the console in: this can take a while.", battery));

    std::vector<std::string> keys = plan.order;
    dialog->choices.push_back({word, [this, keys, toConsole, anyway] {
        _consoleOnce = toConsole;
        _goOnAnywayJob = anyway;
        beginCompress(keys);
    }});
    dialog->choices.push_back({"Not now", nullptr});
    dialog->cancelChoice = 1;
    _dialog = std::move(dialog);
    _dirty = true;
}

/// What the check does, how long it takes and how much it writes, and what it can do to a fake card, before anything is written. A card
/// without room for it is told so instead.
void App::askToCheckCard() {
    _menu.reset();
    if (_workerRunning && _jobKind != JobKind::Scanning) {
        showMessage("After the work", "The SD card can be checked once the work going on now is done.");
        return;
    }
    i64 free = cardCheckFree(), total = cardCheckTotal();
    CardCheckSizes sizes = cardCheckSizes();
    CardCheckPlan plan = planCardCheck(free, sizes);
    if (free < 0) {
        showMessage("The SD card won't say how much is free", "Nothing was written. Try again in a moment.");
        return;
    }
    if (plan.files == 0) {
        showMessage("Not enough free space to check", format("The check needs %s free on the SD card, and there's %s. Free some space, then try again.",
                                                             formatSize(sizes.file + sizes.keep).c_str(), formatSize(free).c_str()));
        return;
    }
    auto dialog = std::make_unique<Dialog>();
    dialog->title = "Check the SD card";
    dialog->paragraphs.push_back("This writes test files into the free space, reads them back and deletes them. It finds a fake card, which says it holds more "
                                 "than it does, and parts that fail. It also measures how fast the card really is.");
    dialog->paragraphs.push_back(format("About %s. It writes about %s.", aboutHowLong(plan.seconds).c_str(), formatSize(plan.written).c_str()));
    dialog->paragraphs.push_back("On a fake card, this can leave the card unreadable, as filling it would. Back it up on a PC first if you can.");
    dialog->picture = Dialog::Picture::CardCheck;
    dialog->choices.push_back({"Start", [this, free, total] { startCardCheck(free, total); }});
    dialog->choices.push_back({"Not now", nullptr});
    dialog->cancelChoice = 1;
    _dialog = std::move(dialog);
    _dirty = true;
}

void App::askToStop() {
    int left;
    {
        sys::Lock lock(_mutex);
        left = _jobCount - _jobIndex;
    }
    auto dialog = std::make_unique<Dialog>();
    if (_jobKind == JobKind::CardCheck) {
        dialog->title = "Stop checking?";
        dialog->paragraphs = {"Its test files are deleted. Nothing else on the card is touched."};
        dialog->choices.push_back({"Keep going", nullptr});
        dialog->choices.push_back({"Stop now", [this] { _sink->stop = true; }});
        dialog->cancelChoice = 0;
        _dialog = std::move(dialog);
        _dirty = true;
        return;
    }
    dialog->title = "Stop?";
    dialog->paragraphs = {"The game being worked on stays exactly as it was. Games already finished stay as they are now."};
    dialog->choices.push_back({"Keep going", nullptr});
    if (left > 0 && !_stopAfterGame)
        dialog->choices.push_back({"After this game", [this] { _stopAfterGame = true; }});
    dialog->choices.push_back({"Stop now", [this] { _sink->stop = true; }});
    dialog->cancelChoice = 0;
    _dialog = std::move(dialog);
    _dirty = true;
}

void App::askToRemove(bool allTicked) {
    std::vector<std::string> keys, names, others;
    bool installed = false, anyFolder = false, anyFile = false;
    i64 bytes = 0, rowFileBytes = 0;
    {
        sys::Lock lock(_mutex);
        auto rows = visibleRowsLocked(_tab);
        int index = _focus[_tab];
        auto filesOf = [](const Row& row) {
            std::vector<std::string> files{row.mainFile};
            if (!row.updateFile.empty())
                files.push_back(row.updateFile);
            files.insert(files.end(), row.dlcFiles.begin(), row.dlcFiles.end());
            return files;
        };
        std::set<std::string> files;
        for (int i = 0; i < (int)rows.size(); i++) {
            const Row& row = *rows[(size_t)i];
            if (allTicked ? !(row.ticked && row.blocked.empty()) : i != index)
                continue;
            keys.push_back(row.key);
            names.push_back(row.name);
            installed = installed || row.tab == TabInstalled;
            anyFolder = anyFolder || !row.extracted.empty();
            bool file = row.tab != TabInstalled && row.extracted.empty();
            anyFile = anyFile || file;
            if (file) {
                rowFileBytes += row.now;
                for (auto& path : filesOf(row))
                    files.insert(path);
            } else {
                bytes += row.now;
            }
        }
        // A file can hold more than one game, each a row of its own, and deleting it takes them all: they're named, and what goes is the files.
        bool sized = !files.empty();
        i64 fileBytes = 0;
        for (auto& path : files) {
            auto known = _fileIndex.find(path);
            sized = sized && known != _fileIndex.end() && known->second.size >= 0;
            fileBytes += sized ? known->second.size : 0;
        }
        bytes += sized ? fileBytes : rowFileBytes;
        for (auto& row : _rows) {
            if (row.tab != TabFiles || !row.extracted.empty() || std::find(keys.begin(), keys.end(), row.key) != keys.end())
                continue;
            auto rowFiles = filesOf(row);
            if (std::any_of(rowFiles.begin(), rowFiles.end(), [&](const std::string& path) { return files.count(path) > 0; }))
                others.push_back(row.name);
        }
    }
    if (keys.empty())
        return;
    bool one = keys.size() == 1;
    std::string what = installed ? "Uninstall" : "Delete";
    std::string things = installed ? (one ? "game" : "games") : anyFolder && anyFile ? "items" : anyFolder ? (one ? "folder" : "folders") : (one ? "file" : "files");
    auto dialog = std::make_unique<Dialog>();
    dialog->title = one ? what + " " + names[0] + "?" : format("%s %d %s?", what.c_str(), (int)keys.size(), things.c_str());
    // Most of a list can be ticked without anyone having ticked it, so it says exactly what's about to go.
    if (!one)
        dialog->paragraphs.push_back(someNames(names, 6) + ".");
    if (!others.empty())
        dialog->paragraphs.push_back(std::string(one && !anyFolder ? "Its file holds " : "Their files hold ") + someNames(others, 6) + " as well, which " +
                                     (others.size() == 1 ? "goes" : "go") + (one && !anyFolder ? " with it." : " with them."));
    dialog->paragraphs.push_back(installed ? format("This takes %s off the console, with updates and DLC. Save data stays.", formatSize(bytes).c_str()) : format("This deletes %s. It can't be undone.", formatSize(bytes).c_str()));
    dialog->choices.push_back({one ? "Keep it" : "Keep them", nullptr});
    dialog->choices.push_back({what, [this, keys] {
        doWhenFree([this, keys] {
            beginJob(JobKind::Removing, keys, [this, keys] { remove(keys); });
            _autoAnalyze[_tab] = true;
        });
    }});
    dialog->cancelChoice = 0;
    dialog->focus = 0;
    _dialog = std::move(dialog);
    _dirty = true;
}

void App::askToRename(bool allTicked) {
    std::vector<std::string> keys;
    {
        sys::Lock lock(_mutex);
        auto rows = visibleRowsLocked(_tab);
        int index = _focus[_tab];
        for (int i = 0; i < (int)rows.size(); i++) {
            if (allTicked ? rows[(size_t)i]->ticked && rows[(size_t)i]->blocked.empty() : i == index)
                keys.push_back(rows[(size_t)i]->key);
        }
    }
    // Only those it renames, so what came of it lists just them, and the first as an example of what it does.
    std::vector<std::string> renaming;
    std::vector<std::pair<std::string, std::string>> plan;
    for (auto& key : keys) {
        auto one = renamePlan({key});
        if (!one.empty()) {
            renaming.push_back(key);
            plan.push_back(one[0]);
        }
    }
    if (plan.empty())
        return;
    bool one = plan.size() == 1;
    auto dialog = std::make_unique<Dialog>();
    dialog->title = one ? std::string("Rename this file?") : format("Rename %d files?", (int)plan.size());
    dialog->paragraphs.push_back(fileNameOf(plan[0].first));
    dialog->paragraphs.push_back("\xE2\x86\x92 " + fileNameOf(plan[0].second));
    dialog->choices.push_back({one ? "Keep the name" : "Keep the names", nullptr});
    dialog->choices.push_back({"Rename", [this, renaming] {
        doWhenFree([this, renaming] { beginJob(JobKind::Renaming, renaming, [this, renaming] { rename(renaming); }); });
    }});
    dialog->cancelChoice = 0;
    dialog->focus = 0;
    _dialog = std::move(dialog);
    _dirty = true;
}

/// The copies an older version left saying they need their update: why they don't start, and that fixing them changes nothing else.
void App::askToFixMarks() {
    std::vector<std::string> keys, names;
    int asksSystem = 0;
    u32 asked = 0;
    {
        sys::Lock lock(_mutex);
        for (auto& row : _rows) {
            if (row.tab == TabInstalled && row.markedIncomplete && row.blocked.empty() && row.state != RowState::Working) {
                keys.push_back(row.key);
                names.push_back(row.name);
                if (row.asksSystem) {
                    asksSystem++;
                    asked = std::max(asked, row.asksSystem);
                }
            }
        }
    }
    if (keys.empty())
        return;
    bool one = keys.size() == 1;
    int marked = (int)keys.size() - asksSystem;
    auto dialog = std::make_unique<Dialog>();
    dialog->title = one ? names[0] + " won't start as it is" : format("%d games won't start as they are", (int)keys.size());
    std::string console = versionName(_platform.systemVersion());
    if (asksSystem > 0) {
        // Said for one, and for several each say what they ask for in their own row, so it's the newest the dialog names.
        dialog->paragraphs.push_back(
            one ? format("This copy asks for system version %s, and this console has %s, so the console asks for a system update and won't start it. The "
                         "game started on this console before, but the copy asks for the version in the game's files.",
                         versionName(asked).c_str(), console.c_str())
                : asksSystem == (int)keys.size()
                ? format("These copies ask for a newer system version than this console's %s, up to %s, so the console asks for a system update and won't "
                         "start them. The games started on this console before, but each copy asks for the version in the "
                         "game's files.", console.c_str(), versionName(asked).c_str())
                : format("%d of these copies ask for a newer system version than this console's %s, up to %s, so the console asks for a system update. "
                         "The games started on this console before, but each copy asks for the version in the game's files.",
                         asksSystem, console.c_str(), versionName(asked).c_str()));
    }
    if (marked > 0) {
        dialog->paragraphs.push_back(
            one ? std::string("This copy was made from a game that's only whole with its update, and it still says so. The copy is whole, but "
                              "the console goes by what it says: it asks for an update and won't start it.")
                : marked == (int)keys.size()
                ? std::string("These copies were made from games that are only whole with their update, and they still say so. The copies "
                              "are whole, but the console goes by what they say: it asks for an update and won't start them.")
                : format("%d of them were made from games that are only whole with their update, and still say so: the console "
                         "asks for an update and won't start them.", marked));
    }
    if (!one)
        dialog->paragraphs.push_back(someNames(names, 6) + ".");
    dialog->paragraphs.push_back(one ? "Fixing it puts that right on the console's record of the game, in a moment. Nothing else changes."
                                     : "Fixing them puts that right on the console's record of each game, in a moment. Nothing else changes.");
    dialog->choices.push_back({"Not now", nullptr});
    dialog->choices.push_back({one ? "Fix it" : "Fix them", [this, keys] {
        // As with what the overview's buttons do, the list it's done on is the one behind it.
        {
            sys::Lock lock(_mutex);
            _tab = TabInstalled;
            _focusShown = _focus[_tab];
            _scrollShown = _scroll[_tab];
        }
        doWhenFree([this, keys] { beginJob(JobKind::Fixing, keys, [this, keys] { fixMarks(keys); }); });
    }});
    dialog->cancelChoice = 0;
    dialog->focus = 1;
    _dialog = std::move(dialog);
    _dirty = true;
}

/// Games whose files are all still installed but which the home menu no longer lists, as after the console's own list was damaged and made
/// afresh. Putting them back on the list is all they need.
void App::askToBringBack() {
    int count;
    {
        sys::Lock lock(_mutex);
        count = (int)_missing.size();
    }
    if (count == 0)
        return;
    bool one = count == 1;
    auto dialog = std::make_unique<Dialog>();
    dialog->title = one ? std::string("Missing from the home menu") : std::string("Games missing from the home menu");
    dialog->paragraphs.push_back(one ? std::string("A game is installed, but the home menu doesn't show it.")
                                     : format("%d games are installed, but the home menu doesn't show them.", count));
    dialog->paragraphs.push_back(one ? "Bringing it back puts it on the home menu again, with its update and DLC. Its files stay as they are."
                                     : "Bringing them back puts each one on the home menu again, with its update and DLC. Their files stay as they are.");
    dialog->choices.push_back({"Not now", nullptr});
    dialog->choices.push_back({one ? "Bring it back" : "Bring them back", [this] {
        doWhenFree([this] {
            std::vector<MissingGame> games;
            {
                sys::Lock lock(_mutex);
                games = _missing;
                _results.clear();
                _jobKeys.clear();
                _jobCount = (int)games.size();
                _jobIndex = 0;
                _jobSteps.clear();
                _jobStep = -1;
                _jobTitle = "Bringing games back";
                _jobDetail.clear();
                _jobIcon = nullptr;
                _jobTile = Color{};
            }
            _screen = Screen::Job;
            runInBackground(JobKind::Fixing, [this, games] { bringBack(games); });
        });
    }});
    dialog->cancelChoice = 0;
    dialog->focus = 1;
    _dialog = std::move(dialog);
    _dirty = true;
}

// -------------------------------------------------------------------------------------------------------------------
// The + menu

/// What the menu needs to know about the list, to offer only what makes sense for it.
struct App::MenuFacts {
    size_t hidden = 0;
    size_t toAnalyze = 0;
    int rows = 0;
    int ticked = 0;
    bool anyFile = false;
    /// What removing the selected game, or the ticked ones, is called here.
    std::string removeThis;
    std::string removeTicked;
    /// Renaming the selected game's file, or the ticked games' files, would give one of them the name File names gives it.
    bool renameThis = false, renameTicked = false;
    std::string aboutName;
    std::vector<std::string> about;
    /// The game that's selected, which This game acts on, wherever the list moves it meanwhile.
    std::string focusedKey;
    /// It can be opened, for its details and to look inside, which say what About this game did and more.
    bool canLook = false;
};

App::MenuFacts App::menuFacts() {
    MenuFacts facts;
    sys::Lock lock(_mutex);
    facts.hidden = _hidden.size();
    facts.toAnalyze = keysToAnalyzeLocked(_tab).size();
    // Thorough, what's still to be read in full is analyzing that's left too.
    if (_settings.thorough && _settings.compress)
        facts.toAnalyze += measureKeysLocked(_tab).size();
    bool tickedFolder = false, tickedFile = false;
    std::vector<std::string> tickedKeys;
    auto shown = visibleRowsLocked(_tab);
    for (auto* row : shown) {
        facts.rows++;
        bool isTicked = row->ticked && row->blocked.empty();
        facts.ticked += isTicked ? 1 : 0;
        if (isTicked)
            tickedKeys.push_back(row->key);
        facts.anyFile = facts.anyFile || row->extracted.empty();
        tickedFolder = tickedFolder || (isTicked && !row->extracted.empty());
        tickedFile = tickedFile || (isTicked && row->extracted.empty());
    }
    int index = _focus[_tab];
    if (index >= 0 && index < (int)shown.size()) {
        const Row& focused = *shown[(size_t)index];
        facts.about = focused.notes;
        // What stops it comes first, said in full, as the list only has room for the start of it.
        if (!focused.blocked.empty())
            facts.about.insert(facts.about.begin(), focused.blocked);
        else if (focused.state == RowState::Failed && !focused.message.empty())
            facts.about.insert(facts.about.begin(), focused.message);
        else if (focused.updateOverCopy && focused.state != RowState::Done)
            facts.about.insert(facts.about.begin(), UpdateToMakePartAbout);
        facts.aboutName = focused.name;
        facts.focusedKey = focused.key;
        facts.canLook = canLookInside(focused);
        if (focused.state != RowState::Working)
            facts.removeThis = focused.tab == TabInstalled ? (_console ? "Uninstall this game" : "") : !focused.extracted.empty() ? "Delete this folder" : "Delete this file";
        facts.renameThis = focused.state != RowState::Working && !renamePlanLocked({focused.key}).empty();
    }
    facts.renameTicked = !renamePlanLocked(tickedKeys).empty();
    if (_tab == TabInstalled)
        facts.removeTicked = _console ? "Uninstall the ticked games" : "";
    else
        facts.removeTicked = tickedFolder && tickedFile ? "Delete the ticked files and folders" : tickedFolder ? "Delete the ticked folders" : "Delete the ticked files";
    return facts;
}

void App::openMenu(int page, int root) {
    if (root < 0)
        root = page;
    MenuFacts facts = menuFacts();
    auto menu = std::make_unique<Menu>();
    auto add = [&](const std::string& label, std::function<void()> action) {
        Menu::Item item;
        item.label = label;
        item.action = std::move(action);
        menu->items.push_back(std::move(item));
    };
    auto addSetting = [&](const std::string& label, std::function<std::string()> value, std::function<void(int)> change) {
        Menu::Item item;
        item.label = label;
        item.value = std::move(value);
        item.change = std::move(change);
        menu->items.push_back(std::move(item));
    };
    auto addPage = [&](const std::string& label, int to) { add(label + " ...", [this, to, root] { openMenu(to, root); }); };

    switch (page) {
        case MenuSources: {
            auto source = [&](const std::string& label, bool Settings::*flag) {
                addSetting(label, [this, flag]() -> std::string { return _settings.*flag ? "Shown" : "Not shown"; }, [this, flag](int) { toggleSource(_settings.*flag); });
            };
            source("The SD card", &Settings::fromSd);
            source("USB drives", &Settings::fromUsb);
            source("PCs on the network", &Settings::fromPcNetwork);
            source("A PC on the USB cable", &Settings::fromPcCable);
            if (_console)
                source("The game card", &Settings::fromGameCard);
            // Only worth asking while both are looked in: a PC on both is then only listed once, the way this says.
            if (_settings.fromPcNetwork && _settings.fromPcCable)
                addSetting("A PC on both", [this]() -> std::string { return _settings.wifiFirst ? "Wi-Fi first" : "USB cable first"; }, [this](int) { toggleWifiFirst(); });
            add(_settings.filesFolder.empty() ? "Only look in one folder" : "Look in one folder: " + _settings.filesFolder, [this] { chooseFilesFolder(); });
            // Looking everywhere leaves some folders out, to be quick and easy on the SD card, and a game kept in one would otherwise just
            // never show up, with nothing to say why.
            if (_settings.filesFolder.empty()) {
                add("What's left out", [this] {
                    _menu.reset();
                    showMessage("What's left out", "Looking everywhere leaves out the folders of the system and of custom firmware (Nintendo, emuMMC, "
                                                   "atmosphere and bootloader), config, SaltySD and hidden folders, as games aren't kept there. In switch, each "
                                                   "app's folder and the folders straight inside it are looked in, but not the app's own things deeper down.\n\n"
                                                   "To look in one of those, choose it with Only look in one folder: a folder you choose is looked through all "
                                                   "the way down.");
                });
            }
            break;
        }
        case MenuThisGame:
            // Details, whatever the game: its own page where it can be opened, and what's noted about it where it can't (an extracted game,
            // which is a folder already, and an update file over an installed game), so "its details" always means the same place.
            if (facts.canLook) {
                add("Details", [this] { openInside(true); });
                add("Look inside", [this] { openInside(false); });
            } else if (!facts.about.empty()) {
                add("Details", [this, about = facts.about, name = facts.aboutName] {
                    _menu.reset();
                    showMessage(name, joined(about, "\n\n"));
                });
            }
            if (_tab != TabInstalled && _console)
                add("Install this game", [this, key = facts.focusedKey] { onlyThis(key, [this] { pressInstall(); }); });
            if (facts.anyFile) {
                add("Extract this game", [this, key = facts.focusedKey] { onlyThis(key, [this] { doWhenFree([this] { beginExtract(); }); }); });
                add("Check this game for damage", [this, key = facts.focusedKey] { onlyThis(key, [this] { doWhenFree([this] { beginCheck(); }); }); });
            }
            add("Analyze this game again", [this, key = facts.focusedKey] { onlyThis(key, [this] { analyzeAgain(); }); });
            add("Hide this game from the list", [this] { hideFocused(); });
            // Only for a copy made here whose name isn't the one File names gives it.
            if (facts.renameThis)
                add("Rename the file", [this] { askToRename(false); });
            if (!facts.removeThis.empty())
                add(facts.removeThis, [this] { askToRemove(false); });
            break;
        case MenuTicked:
            if (facts.anyFile) {
                add("Extract the ticked games", [this] { doWhenFree([this] { beginExtract(); }); });
                add("Check the ticked games for damage", [this] { doWhenFree([this] { beginCheck(); }); });
            }
            add("Analyze the ticked games again", [this] { analyzeAgain(); });
            if (facts.renameTicked)
                add("Rename ticked", [this] { askToRename(true); });
            if (!facts.removeTicked.empty())
                add(format("%s (%d)", facts.removeTicked.c_str(), facts.ticked), [this] { askToRemove(true); });
            break;
        case MenuInside: {
            // What Details and Look inside can do, as their buttons say, and what there's no room for along the bottom.
            bool opened = false, asBytes = false, deeper = false, saving = false;
            std::string action, key;
            {
                sys::Lock lock(_mutex);
                if (_inside) {
                    key = _inside->key;
                    opened = _inside->ready && _inside->problem.empty();
                    asBytes = _inside->asBytes;
                    deeper = _inside->folder != 0 || _inside->foundFrom >= 0;
                    saving = _inside->saving;
                }
                action = detailsActionLocked();
            }
            if (_screen == Screen::Details) {
                if (opened)
                    add("Look inside", [this] { goInside(); });
                if (!action.empty()) {
                    add(action + " this game", [this, key] {
                        closeInside();
                        onlyThis(key, [this] { pressCompress(); });
                    });
                }
                // Extracting and checking it, as This game has them, so a game's own page has all that can be done to it, as in every version.
                if (facts.anyFile) {
                    add("Extract this game", [this, key] {
                        closeInside();
                        onlyThis(key, [this] { doWhenFree([this] { beginExtract(); }); });
                    });
                    add("Check this game for damage", [this, key] {
                        closeInside();
                        onlyThis(key, [this] { doWhenFree([this] { beginCheck(); }); });
                    });
                }
                if (facts.renameThis) {
                    add("Rename the file", [this] {
                        closeInside();
                        askToRename(false);
                    });
                }
            } else if (opened && !saving) {
                add("Save it to the SD card", [this] {
                    sys::Lock lock(_mutex);
                    saveInsideFocusedLocked();
                });
                add("Find a file by name", [this] { findInside(); });
                add(asBytes ? "Show files as what they are" : "Show files as bytes", [this] {
                    sys::Lock lock(_mutex);
                    toggleInsideBytesLocked();
                });
                if (deeper) {
                    add("Back to the top", [this] {
                        sys::Lock lock(_mutex);
                        insideToTopLocked();
                    });
                }
                add("Details", [this] {
                    sys::Lock lock(_mutex);
                    if (_inside) {
                        _inside->fromDetails = true;
                        _screen = Screen::Details;
                        _dirty = true;
                    }
                });
            }
            addPage("Help", MenuHelp);
            break;
        }
        case MenuResults:
            // What's worth doing about what just happened: telling about it when something went wrong, and the help.
            add("Report a problem", [this] { reportProblem(); });
            addPage("Help", MenuHelp);
            break;
        case MenuHelp:
            add("Report a problem", [this] { reportProblem(); });
            if (_console)
                add("Check the SD card", [this] { askToCheckCard(); });
            // What there is to know about this app, and getting its newest version, are here, where people look for them.
            add("Check for a new version", [this] {
                _menu.reset();
                startUpdateCheck(true);
            });
            add(format("About hacBrewPackLZ %s", AppVersion), [this] {
                _menu.reset();
                showAbout();
            });
            for (size_t i = 0; i < HelpTopicCount; i++)
                add(HelpTopics[i].title, [this, i] { showHelpTopic(i); });
            break;
        case MenuList: {
            add("Refresh the list", [this] { refreshList(); });
            if (facts.rows > 0 && facts.ticked == 0)
                add("Analyze every game again", [this] { analyzeAgain(); });
            if (facts.hidden > 0)
                add(format("Show the hidden games again (%d)", (int)facts.hidden), [this] { showHidden(); });
            break;
        }
        default:
            // The overview isn't a list, so all there is to choose from it is what applies everywhere: where games are looked for, looking
            // again for what's been plugged in or shared since, the measuring that goes on by itself, help and the settings.
            if (_overview) {
                addPage("Where to look", MenuSources);
                add("Look again", [this] {
                    _menu.reset();
                    lookAgain();
                });
                bool measuring = _analystRunning && _analystMeasuring;
                bool stopped = _settings.thorough && _settings.compress && !_autoAnalyze[TabInstalled] && !_autoAnalyze[TabFiles];
                if (measuring) {
                    add("Stop measuring", [this] {
                        _menu.reset();
                        stopMeasuring();
                    });
                } else if (stopped) {
                    add("Go on measuring", [this] {
                        _menu.reset();
                        goOnMeasuring();
                    });
                }
                addPage("Help", MenuHelp);
                add("Settings ...", [this] { openSettings(); });
                break;
            }
            addSetting("Sort by", [this]() -> std::string {
                static const char* const names[] = {"Best saving", "Size", "Name"};
                return names[_settings.sort];
            }, [this](int direction) { changeSort(direction); });
            if (facts.ticked > 0 && _tab != TabInstalled && _console)
                add("Install the ticked games", [this] { pressInstall(); });
            if (_analystRunning && _analyzingTab == _tab)
                add(_analystMeasuring ? "Stop measuring" : "Stop analyzing", [this] { stopAnalyzing(); });
            else if (!_autoAnalyze[_tab] && facts.toAnalyze > 0)
                add(format("Go on analyzing (%d left)", (int)facts.toAnalyze), [this] { _autoAnalyze[_tab] = true; });
            if (_tab != TabInstalled)
                addPage("Where to look", MenuSources);
            if (facts.rows > 0)
                addPage("This game", MenuThisGame);
            if (facts.ticked > 0)
                addPage(format("Ticked games (%d)", facts.ticked), MenuTicked);
            addPage("The list", MenuList);
            addPage("Help", MenuHelp);
            add("Settings ...", [this] { openSettings(); });
            break;
    }
    menu->page = page;
    menu->root = root;
    // It opens where it is, rather than coming from wherever it was last time.
    _glideList = -1;
    _menu = std::move(menu);
    _dirty = true;
}

// -------------------------------------------------------------------------------------------------------------------
// Choosing a folder

void App::browse(const std::string& title, const std::string& start, const std::string& useDefaultLabel, std::function<void(const std::string&)> choose) {
    _browser.reset(new Browser);
    _glideList = -1;
    _browser->title = title;
    _browser->useDefaultLabel = useDefaultLabel;
    _browser->choose = std::move(choose);
    _browseFrom = _screen;
    _screen = Screen::Browse;
    _drives = _platform.drives();
    browseTo(!start.empty() && sys::isDirectory(start) ? start : std::string());
}

void App::browseTo(std::string path) {
    Browser& browser = *_browser;
    browser.path = path;
    browser.entries.clear();
    browser.problem.clear();
    browser.focus = 0;
    browser.scroll = 0;
    _dirty = true;

    if (path.empty()) {
        for (auto& drive : _platform.drives())
            browser.entries.push_back(Browser::Entry{drive.name, drive.root, ""});
        // A PC running hacbrewpacklz send, over the network or a cable.
        for (auto& peer : remote::peers())
            browser.entries.push_back(Browser::Entry{peer.name, "pc:" + peer.id + "/", ""});
        return;
    }

    std::vector<std::string> names;
    try {
        for (auto& entry : sys::list(path)) {
            if (entry.isDirectory)
                names.push_back(entry.name);
        }
    } catch (const ToolError& e) {
        // Most likely a PC that isn't there, or isn't answering.
        browser.problem = e.what();
        logLine(path + ": " + e.what());
        return;
    }
    std::sort(names.begin(), names.end(), lessNoCase);
    auto skip = _platform.foldersToSkip();
    // Saying which are games means looking inside each, which is only worth it for a folder of a sensible size.
    constexpr size_t MostToLookInto = 256;
    for (auto& name : names) {
        std::string full = joinPath(path, name);
        if (std::any_of(skip.begin(), skip.end(), [&](const std::string& s) { return equalsNoCase(full, s); }))
            continue;
        std::string note;
        try {
            note = names.size() <= MostToLookInto && ExtractedGame::isOne(full) ? "Extracted game" : "";
        } catch (const ToolError&) {
        }
        browser.entries.push_back(Browser::Entry{name, full, note});
    }
}

void App::browseInto(int index) {
    if (index >= 0 && index < (int)_browser->entries.size())
        browseTo(_browser->entries[(size_t)index].path);
}

void App::closeBrowser() {
    _browser.reset();
    _screen = _browseFrom;
    _dirty = true;
}

void App::browseUp() {
    std::string from = _browser->path;
    if (from.empty()) {
        closeBrowser();
        return;
    }
    bool isRoot = false;
    for (auto& drive : _platform.drives())
        isRoot = isRoot || equalsNoCase(drive.root, from);
    // A PC's own folder, pc:<name>/, is as far up as it goes there.
    isRoot = isRoot || (remote::isRemote(from) && from.find('/') == from.size() - 1);
    std::string to;
    if (!isRoot) {
        size_t slash = from.find_last_of('/');
        if (slash != std::string::npos) {
            to = from.substr(0, slash);
            // Up to a root keeps the slash that makes it one.
            if (!to.empty() && (to.back() == ':' || (remote::isRemote(to) && to.find('/') == std::string::npos)))
                to += '/';
        }
        for (auto& drive : _platform.drives()) {
            if (equalsNoCase(drive.root, to + "/"))
                to = drive.root;
        }
    }
    browseTo(to);
    for (size_t i = 0; i < _browser->entries.size(); i++) {
        if (equalsNoCase(_browser->entries[i].path, from))
            _browser->focus = (int)i;
    }
}

/// The folder being looked at, or with an empty path, whatever's usual. By value, as it's usually the browser's own, which goes first.
void App::browseChoose(std::string path) {
    auto choose = _browser->choose;
    closeBrowser();
    choose(path);
}

void App::browseUse() {
    if (!_browser->path.empty())
        browseChoose(_browser->path);
}

void App::browseUseDefault() {
    if (!_browser->useDefaultLabel.empty())
        browseChoose("");
}

// -------------------------------------------------------------------------------------------------------------------
// Settings, and the welcome screen

std::string App::shownFolder(const std::string& path, const char* otherwise) {
    if (path.empty())
        return otherwise;
    for (auto& drive : _platform.drives()) {
        if (startsWithNoCase(path, drive.root)) {
            std::string rest = path.substr(drive.root.size());
            return drive.name + ": /" + (rest.empty() || rest[0] != '/' ? rest : rest.substr(1));
        }
    }
    return path;
}

static std::function<std::string()> onOff(const bool& setting) {
    return [&setting] { return setting ? std::string("On") : std::string("Off"); };
}

App::OptionItem App::installedGamesOption(const char* section) {
    return OptionItem{section, "Installed games", "Replacing frees the space, once the new copy has been written. Saving an NSP leaves the game as it is and frees nothing.",
                      [this] { return replacesInstalled() ? std::string("Replace them") : std::string("Save an NSP"); },
                      [this](int) {
                          _settings.replaceInstalled = !_settings.replaceInstalled;
                          saveSettings();
                      }};
}

App::OptionItem App::gameFilesOption(const char* section, const char* help) {
    return OptionItem{section, "Game files and folders", help,
                      [this] { return _settings.installFiles ? std::string("Install them") : std::string("Save an NSP"); },
                      [this](int) {
                          _settings.installFiles = !_settings.installFiles;
                          saveSettings();
                          // What's ticked, and what's done, depends on whether game files get installed, and so does which copy of a game is
                          // used, as only saving NSPs puts a game's DLC in its file.
                          sys::Lock lock(_mutex);
                          if (_scanned[TabFiles])
                              showIndexRowsLocked(_listedPaths, true);
                          judgeAllLocked();
                      }};
}

App::OptionItem App::nspFolderOption(const char* section) {
    return OptionItem{section, "NSP files go in", "Press A to choose a folder, on the SD card or a USB drive.",
                      [this] { return shownFolder(nspFolder(), ""); },
                      [this](int) {
                          browse("Where NSP files go", nspFolder(), "Use the usual folder", [this](const std::string& path) {
                              _settings.nspFolder = path;
                              saveSettings();
                          });
                      },
                      true};
}

App::OptionItem App::minimumSavingOption(const char* section) {
    return OptionItem{section, "Minimum saving", "Games measured to save less than this go under Done, so the time goes where it gains the most. You can still tick them yourself.",
                      [this] { return _settings.minSaving == 0 ? std::string("Off") : format("%d%%", _settings.minSaving); },
                      [this](int direction) {
                          _settings.minSaving = nextChoice(MinSavingChoices, _settings.minSaving, direction);
                          saveSettings();
                          sys::Lock lock(_mutex);
                          judgeAllLocked();
                      },
                      false, true};
}

App::OptionItem App::autoUpdateOption(const char* section) {
    return OptionItem{section, "Keep this app up to date", "Each time it opens, it looks for a newer version and installs it, if the console is online. Whatever it gets has to carry the right signature.", onOff(_settings.autoUpdate),
                      [this](int) {
                          _settings.autoUpdate = !_settings.autoUpdate;
                          saveSettings();
                      }};
}

/// What's being worked out at the moment is for the settings as they were, and everything that was worked out for them has to be again.
void App::compressionChanged() {
    quietenWorker();
    saveSettings();
    sys::Lock lock(_mutex);
    for (auto& row : _rows) {
        row.hasEstimate = false;
        row.belowMinimum.clear();
        // Done was for the settings as they were, as on the PC.
        if (row.state == RowState::Failed || row.state == RowState::Done) {
            row.state = RowState::Ready;
            row.message.clear();
        }
        recallEstimateLocked(row);
    }
    // Which of this tool's copies stay as they are depends on the level too, as their marks say, which is read again from what's known about
    // the files, writing nothing.
    if (_scanned[TabFiles])
        showIndexRowsLocked(_listedPaths, true);
    judgeAllLocked();
    // What's hidden as done, or comes back, depends on it, and the list shows what's on it in order.
    sortRowsLocked();
    _dirty = true;
    _autoAnalyze[TabInstalled] = _autoAnalyze[TabFiles] = true;
}

void App::buildOptions() {
    _options.clear();
    auto add = [this](const char* section, const char* label, const char* help, std::function<std::string()> value, std::function<void(int)> change, bool action = false) {
        _options.push_back(OptionItem{section, label, help, std::move(value), std::move(change), action});
    };
    auto toggle = [this](bool& setting) {
        return [this, &setting](int) {
            setting = !setting;
            saveSettings();
        };
    };

    const char* section = "Which games are worth it";
    _options.push_back(minimumSavingOption(section));
    add(section, "Analysis", "Thorough goes on after its quick first look at each game to read every game in full while the app is open, the games it could change the answer for first, so every figure is exact and the ones worth it are ticked, until you tick or untick a game yourself. It gives way to anything you start, and writes nothing but what it finds. Quick stops at the first look, and games it can't vouch for stay unticked.",
        [this] { return _settings.thorough ? std::string("Thorough") : std::string("Quick"); }, [this](int) {
            _settings.thorough = !_settings.thorough;
            saveSettings();
            // Back to quick, measuring that was going on by itself stops, even beside a list being looked through, which picks up again, and
            // even while it waits for a first look in the middle of it.
            if (!_settings.thorough && _analystRunning && _analystStartedMeasuring)
                stopAnalyst();
            sys::Lock lock(_mutex);
            _dirty = true;
        });
    add(section, "Hide games under 1 MB", "Leaves out games that small with no update or DLC, like shortcuts to homebrew apps on the HOME Menu.", onOff(_settings.hideSmall), [this](int) {
        _settings.hideSmall = !_settings.hideSmall;
        saveSettings();
        sys::Lock lock(_mutex);
        _dirty = true;
    });

    section = "Compression";
    add(section, "Compression", "Off, games are repacked just as they are, with an update made part of the game. That's quicker, and a game only comes out smaller if it had an update.", onOff(_settings.compress), [this](int) {
        _settings.compress = !_settings.compress;
        compressionChanged();
        // What only goes with compressing comes and goes with it.
        _rebuildOptions = true;
    });
    add(section, "Compression level", "1 and 2 are LZ4, the fastest. 3 to 12 are LZ4 HC, smaller and slower to pack. 9 is a good balance. Each level has "
        "to be analyzed on its own.", [this] { return format("%d", _settings.level); }, [this](int direction) {
        _settings.level = std::max(1, std::min(12, _settings.level + direction));
        compressionChanged();
    });
    _options.back().repeats = true;

    section = "What to do with them";
    _options.push_back(installedGamesOption(section));
    _options.push_back(gameFilesOption(section, "Saving leaves an NSP in the NSP folder. Installing puts the game where Install games to says, ready to play. The + menu can also install what's ticked, whatever this says."));
    add(section, "Game and DLC in one file", "When saving an NSP: on, the game's file holds its DLC too, so emulators find it without installing it, and DLC without their game go together in one file. Off, each DLC gets a file of its own. Installed games keep their DLC apart, as the console does.",
        onOff(_settings.dlcInGameFile), [this](int) {
            _settings.dlcInGameFile = !_settings.dlcInGameFile;
            saveSettings();
            // Which copy of a game is used, and what's left to do with it, depend on it.
            sys::Lock lock(_mutex);
            // Turned off, as its row says to, a game a damaged DLC stopped is to do again, with the tick that took away, as on the PC. So is one
            // off the list for now, as on a USB drive that's out, for when it's back. Turning it on doesn't mend the DLC, so nothing is tried
            // again then, which would only write the game for nothing.
            if (!_settings.dlcInGameFile) {
                for (auto& row : _rows) {
                    if (row.stoppedByItsDlc()) {
                        row.state = RowState::Ready;
                        row.message.clear();
                    }
                    // With the setting off, no damaged DLC stops a game's file, so every mark goes and gives its tick back, even after a retry
                    // that was stopped or failed for a reason that passes. A game that can't be used for another reason stays unticked.
                    bool usable = (row.blocked.empty() || passingBlock(row.blocked)) && !(row.state == RowState::Failed && cantBeUsed(row.message));
                    row.ticked = row.ticked || (row.lostTick && usable);
                    row.lostTick = false;
                }
                for (auto& held : _heldTicks) {
                    held.second.ticked = held.second.ticked || held.second.lostTick;
                    held.second.lostTick = false;
                }
            }
            if (_scanned[TabFiles])
                showIndexRowsLocked(_listedPaths, true);
        });
    add(section, "Install games to", "Where a game from a file or folder goes. A game that's already installed stays where it is when it's replaced.",
        [this] { return _settings.installToConsole ? std::string("Console") : std::string("SD card"); }, toggle(_settings.installToConsole));
    add(section, "Once a file is installed", "Deleting frees the room the file took up, and only happens once the game has been installed and checked. Nothing else ever touches a file.",
        [this] { return _settings.deleteInstalled ? std::string("Delete it") : std::string("Keep it"); }, toggle(_settings.deleteInstalled));
    add(section, "Run the processor faster", "Takes less time and uses more battery while it works, the way the console does while loading a game.", onOff(_settings.boost), toggle(_settings.boost));

    section = "Folders";
    _options.push_back(nspFolderOption(section));
    add(section, "Extracted games go in", "Press A to choose a folder, on the SD card or a USB drive. They're on the list of game files from there.", [this] { return shownFolder(extractFolder(), ""); }, [this](int) {
        browse("Where extracted games go", extractFolder(), "Use the usual folder", [this](const std::string& path) {
            quietenWorker();
            _settings.extractFolder = path;
            saveSettings();
            forgetFileScan();
        });
    }, true);

    // Each part of a game's file name, with what a name is like as they're ticked now, which changes as one is. The example is the one 1.6.0
    // shows, with its real values, as on the PC.
    section = "File names";
    std::string example = fileNameForGame("DAVE THE DIVER", 0x010097F018538000ULL, 3080192, 6, true,
                                          NameParts{_settings.nameId, _settings.nameVersion, _settings.nameDlc, _settings.nameLz4, _settings.nameReadable}, "1.0.6.1267");
    std::string nameHelp = "Whether new and renamed files' names have it.\nLike: " + example;
    std::string versionHelp = "Readable is the version the game shows. Number is the one the console counts, for tools that read it from names.\nLike: " + example;
    auto namePart = [this](bool& setting) {
        return [this, &setting](int) {
            setting = !setting;
            saveSettings();
            _rebuildOptions = true;
        };
    };
    add(section, "Title ID", nameHelp.c_str(), onOff(_settings.nameId), namePart(_settings.nameId));
    add(section, "Version", versionHelp.c_str(), [this] { return std::string(!_settings.nameVersion ? "Off" : _settings.nameReadable ? "Readable" : "Number"); },
        [this](int direction) {
            // Readable, Number and Off, in turn either way, as the PC's choice goes.
            int at = !_settings.nameVersion ? 2 : _settings.nameReadable ? 0 : 1;
            at = (at + (direction < 0 ? 2 : 1)) % 3;
            _settings.nameVersion = at != 2;
            _settings.nameReadable = at == 0;
            saveSettings();
            _rebuildOptions = true;
        });
    add(section, "How many DLC", nameHelp.c_str(), onOff(_settings.nameDlc), namePart(_settings.nameDlc));
    add(section, "[LZ4]", nameHelp.c_str(), onOff(_settings.nameLz4), namePart(_settings.nameLz4));

    section = "This app";
    _options.push_back(autoUpdateOption(section));
    _options.push_back(sendProblemsOption(section));
    add(section, "Keep a log", "Writes what the app does to a file on the SD card, which is what to look at or send if something goes wrong. It takes a little more writing to the card.", onOff(_settings.writeLog), [this](int) {
        _settings.writeLog = !_settings.writeLog;
        saveSettings();
        {
            sys::Lock lock(_logMutex);
            _log.reset();
            _logPath.clear();
            _logUnwritten.clear();
        }
        if (_settings.writeLog) {
            _logPosition = 0;
            openLog();
        }
    });
    add(section, "Check for a new version", "Looks for a newer version on GitLab, and installs it if there is one.", [this] {
        sys::Lock lock(_mutex);
        return _updateState;
    }, [this](int) { startUpdateCheck(true); }, true);
    add(section, "Welcome screen", "Shows what came up the first time this was opened, with the most important settings all in one place.", [] { return std::string(); }, [this](int) {
        _welcomeFocus = 0;
        _welcomeFromSettings = true;
        _screen = Screen::Welcome;
        _dirty = true;
    }, true);
    add(section, "About", "The version, where the keys came from, and where the log is.", [] { return std::string(); }, [this](int) { showAbout(); }, true);

    // What most people will never need to change is out of the way until it's asked for.
    static const char* const Rarely[] = {"Keep a log", "Hide games under 1 MB", "Compression", "Compression level", "Game and DLC in one file", "Title ID", "Version", "How many DLC", "[LZ4]", "Once a file is installed", "Run the processor faster", "Keep this app up to date", "Send problem reports", "Check for a new version", "Welcome screen", "About"};
    if (!_settings.moreSettings) {
        _options.erase(std::remove_if(_options.begin(), _options.end(), [](const OptionItem& item) {
            return std::any_of(std::begin(Rarely), std::end(Rarely), [&](const char* label) { return item.label == label; });
        }), _options.end());
    }
    // With compression off, nothing gets compressed or saves anything to go by, so these have nothing to say.
    static const char* const OnlyWhenCompressing[] = {"Minimum saving", "Analysis", "Compression level"};
    if (!_settings.compress) {
        _options.erase(std::remove_if(_options.begin(), _options.end(), [](const OptionItem& item) {
            return std::any_of(std::begin(OnlyWhenCompressing), std::end(OnlyWhenCompressing), [&](const char* label) { return item.label == label; });
        }), _options.end());
    }
    _options.push_back(OptionItem{"", _settings.moreSettings ? "Fewer settings" : "More settings", "Compression level, keeping this app up to date and the rest of what rarely needs changing.", [] { return std::string(); }, [this](int) {
        _settings.moreSettings = !_settings.moreSettings;
        saveSettings();
        _rebuildOptions = true;
    }, true});
}

/// What most people will want a say in, all in one place, the first time this opens. All of it can be changed later in Settings, from the + menu.
void App::buildWelcome() {
    _welcome.clear();
    const char* section = "When compressing";
    _welcome.push_back(installedGamesOption(section));
    _welcome.push_back(gameFilesOption(section, "Installing puts the game on the console, ready to play, compressed as it's installed. Saving leaves an NSP in the NSP folder."));
    _welcome.push_back(nspFolderOption(section));
    _welcome.push_back(minimumSavingOption("Which games are worth it"));
    _welcome.push_back(autoUpdateOption("This app"));
    _welcome.push_back(sendProblemsOption("This app"));
    _welcome.push_back(OptionItem{"", "Start", "All of this can be changed later in Settings, from the + menu.", [] { return std::string(); }, [this](int) { finishWelcome(); }, true});
}

void App::finishWelcome() {
    _settings.welcomed = true;
    // Sending problems is on the welcome, so that's asked too.
    _settings.problemsAsked = true;
    saveSettings();
    _screen = _welcomeFromSettings ? Screen::Settings : Screen::Main;
    _welcomeFromSettings = false;
    _dirty = true;
}

void App::openSettings() {
    _menu.reset();
    _screen = Screen::Settings;
    _dirty = true;
}

void App::closeSettings() {
    _screen = Screen::Main;
    _dirty = true;
}

}  // namespace hbp
