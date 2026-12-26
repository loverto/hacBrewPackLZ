#include "ui_i18n.h"
// The work: analyzing what each game would gain, and compressing, installing, extracting, checking and removing games, with how far
// along it all is.
#include "app_internal.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <new>

#include "../core/cardcheck.h"
#include "../core/remote.h"

namespace hbp {

using namespace app;

namespace {

constexpr const char* StepCompress = "Compress";
/// Reading all of it, writing nothing, for a game a first look can't vouch for, before anything of it is written.
constexpr const char* StepMeasure = "Measure it";
/// Installing what's already compressed only copies it across, without compressing any of it again.
constexpr const char* StepCopy = "Copy it across";
constexpr const char* StepPrepare = "Look it over";
constexpr const char* StepWrite = "Write it";
constexpr const char* StepCheck = "Check every byte";
constexpr const char* StepHash = "Get it ready for the console";
constexpr const char* StepCheckNsp = "Check what's written";
constexpr const char* StepFirmware = "Read it back";
constexpr const char* StepSwap = "Swap it in";
/// Check the SD card's three steps.
constexpr const char* StepWriteTest = "Write";
constexpr const char* StepReadTest = "Read back";
constexpr const char* StepDeleteTest = "Delete";

/// The card check's test files, in a folder of their own on the SD card. A request the system turns down (2001-0106) is asked again a
/// second later, as it goes through in the end; only one turned down again and again is given up on.
class CardCheckOnCard : public CardCheckFiles {
public:
    CardCheckOnCard(std::string folder, std::function<bool()> stopAsked) : _folder(std::move(folder)), _stop(std::move(stopAsked)) {}

    void create(int file, i64 size) override {
        _open.reset();
        again([&] { _open.reset(new sys::File(path(file), sys::File::Mode::Sized, size)); });
        _openFile = file;
    }

    void write(int file, i64 at, const u8* data, size_t size) override {
        if (!_open || _openFile != file)
            throw ToolError("A test file was written to before it was made");
        again([&] { _open->write(at, data, size); });
    }

    void close(int) override {
        if (!_open)
            return;
        again([&] { _open->flush(); });
        _open->close();
        _open.reset();
    }

    void read(int file, i64 at, u8* data, size_t size) override {
        again([&] {
            sys::File reading(path(file), sys::File::Mode::Read);
            reading.read(at, data, size);
        });
    }

private:
    std::string path(int file) const { return _folder + format("/test %05d.bin", file); }

    template <typename Attempt>
    void again(Attempt attempt) {
        for (int tries = 1;; tries++) {
            try {
                attempt();
                return;
            } catch (const ToolError& e) {
                if (!refusedBySystem(e.what()) || tries >= 10 || _stop())
                    throw;
                sys::sleepMs(1000);
            }
        }
    }

    std::string _folder;
    std::function<bool()> _stop;
    std::unique_ptr<sys::File> _open;
    int _openFile = -1;
};

const char* notEnoughMemory() { return uiText(TextId::m_there_isn_t_enough_memory_for_this_one); }
const char* const Unexpected = "Something unexpected went wrong: ";

/// What the heap was like the last time memory ran out, as it ran out, before anything was let go. The handler that takes it can't allocate.
std::atomic<i64> g_ranOutInUse{-1};
std::atomic<i64> g_ranOutFree{-1};
std::atomic<int> g_ranOutTimes{0};

void ranOut() {
    sys::HeapUse use = sys::heapUse(false);
    g_ranOutInUse = use.inUse;
    g_ranOutFree = use.free;
    g_ranOutTimes++;
    throw std::bad_alloc();
}

}  // namespace

void App::watchMemory() { std::set_new_handler(ranOut); }

std::string App::memoryNote() {
    sys::HeapUse after = sys::heapUse(true);
    if (after.inUse < 0)
        return std::string();
    std::string label;
    {
        sys::Lock lock(_mutex);
        label = _jobLabel;
    }
    std::string note = uiText(TextId::m_memory_ran_out);
    if (!label.empty())
        note += " during \"" + label + "\"";
    // Ran out of more than once, it's the last time that's said.
    if (g_ranOutTimes.exchange(0) > 0)
        note += uiFormat(TextId::m_with_s_in_use_and_s_free, {{"arg1", uiArg(formatSize(g_ranOutInUse).c_str())} , {"arg2", uiArg(formatSize(g_ranOutFree).c_str())}});
    note += uiFormat(TextId::m_then_s_in_use_s_free_s_of_it_in_one_piece, {{"arg1", uiArg(formatSize(after.inUse).c_str())} , {"arg2", uiArg(formatSize(after.free).c_str())} , {"arg3", uiArg(formatSize(after.largestPiece).c_str())}});
    if (std::string where = sys::refusedAllocations(); !where.empty())
        note += "; " + where;
    return note;
}

struct App::LoadedGame {
    InstalledGame game;
    std::shared_ptr<InstalledArchive> archive;
    std::unique_ptr<TitleSet> set;
};

std::unique_ptr<App::LoadedGame> App::loadGame(u64 application) {
    auto loaded = std::make_unique<LoadedGame>();
    loaded->game = _console->describe(application);
    // An update newer than a copy this rebuilt is made part of it. One that isn't would be laid over data it was never made for.
    judgeUpdateOver(loaded->game);
    if (loaded->game.blocked == UpdateNoNewer)
        throw ToolError(UpdateNoNewer);
    {
        // What it's called goes into the names of files made from it, and is already known.
        sys::Lock lock(_mutex);
        if (Row* row = findLocked(format("%016llx", (unsigned long long)application)))
            loaded->game.name = row->name;
    }
    loaded->archive = std::make_shared<InstalledArchive>(*_console, loaded->game);
    loaded->set.reset(new TitleSet(_keyset));
    _console->addTitleKeys(loaded->set->tickets(), _keyset);
    loaded->set->add(loaded->archive);
    loaded->set->group();
    for (auto& problem : loaded->set->problems)
        logLine(problem.message);
    if (loaded->set->jobs.empty())
        throw ToolError(loaded->set->problems.empty() ? std::string(uiText(TextId::m_this_game_holds_nothing_that_can_be_rebuilt)) : loaded->set->problems[0].message);

    // DLC that can't be read can stay as it is, but there's no saying anything about a game without the game itself.
    bool hasBase = std::any_of(loaded->game.metas.begin(), loaded->game.metas.end(), [](const InstalledMeta& meta) { return meta.key.type == Cnmt::MetaApplication; });
    bool baseLoaded = std::any_of(loaded->set->jobs.begin(), loaded->set->jobs.end(), [](const TitleJob& job) { return job.isBaseGame(); });
    if (hasBase && !baseLoaded)
        throw ToolError(loaded->set->problems.empty() ? std::string(uiText(TextId::m_its_base_game_can_t_be_read)) : loaded->set->problems[0].message);
    return loaded;
}

// -------------------------------------------------------------------------------------------------------------------
// Analyzing

/// What compressing a title comes to, from a first look or from reading all of it. One that compressing leaves as it is (asItIs) isn't read: a
/// copy this tool made says what compressing it freed. Anything else compressed before, by this tool, its developer or another tool, is worked
/// out like any other game, as made again it can come out smaller, and who made it goes in the log.
SizeEstimate App::workOutJob(const TitleJob& job, const ConvertOptions& options, bool measure, bool asItIs) {
    if (asItIs) {
        SizeEstimate same = alreadyCompressedEstimate(job, options);
        same.measured = measure;
        return same;
    }
    SizeEstimate estimate = measure ? measureTitle(job, options) : estimateTitle(job, options);
    estimate.wasCompressed = hasCompressedGameData(job);
    bool ours = estimate.wasCompressed && isMadeByThisTool(job);
    estimate.byMakers = estimate.wasCompressed && !ours;
    // With an update made part of it, what the copy says it came to before is only part of what it is now.
    if (ours && !job.update)
        estimate.freedBytes = freedBy(job, options);
    if (estimate.wasCompressed && !measure)
        logLine(job.displayName() + ": compressed before, by " + makerOf(job));
    return estimate;
}

/// What the PC sharing a game says it comes to, worked out the same way, with these settings. False if it can't say, as an older version
/// can't, and it's to be worked out here. Measured, the PC reads all of it, far faster than across the network. A PC from before that answers
/// with its first look, which says it isn't measured.
bool App::estimateOnPc(const Row& row, SizeEstimate& estimate, bool measure) {
    std::vector<std::string> paths;
    if (!row.extracted.empty()) {
        paths.push_back(row.extracted);
    } else {
        paths.push_back(row.mainFile);
        if (!row.updateFile.empty() && row.updateFile != row.mainFile)
            paths.push_back(row.updateFile);
        for (auto& dlc : row.dlcFiles) {
            if (std::find(paths.begin(), paths.end(), dlc) == paths.end())
                paths.push_back(dlc);
        }
    }
    std::string settings = format("%d\t%d\t%d\t%016llx", _settings.level, _settings.blockSize, _settings.compress ? 1 : 0, (unsigned long long)row.application);
    if (measure)
        settings += "\t1";
    std::string answer;
    try {
        if (!remote::estimate(paths, settings, answer, [] { checkStop(); }))
            return false;
    } catch (const ToolError&) {
        return false;
    }
    long long in = 0, out = 0, margin = 0, romFs = 0, stored = 0, freed = 0, installed = 0;
    int compressed = 0, measured = 0, byMakers = 0, was = 0;
    int fields = sscanf(answer.c_str(), "%lld %lld %lld %lld %lld %d %d %lld %d %lld %d", &in, &out, &margin, &romFs, &stored, &compressed, &measured, &freed, &byMakers,
                        &installed, &was);
    if (fields < 6)
        return false;
    // A PC from before 1.5.2, without the eleventh, says compressed for anything all compressed, whoever made it, which is worked out here.
    if (compressed && fields < 11)
        return false;
    estimate = SizeEstimate();
    estimate.measured = measured != 0;
    estimate.freedBytes = freed;
    estimate.byMakers = byMakers != 0;
    estimate.wasCompressed = fields >= 11 ? was != 0 : estimate.byMakers;
    // What a packed file takes installed as it is, which an older PC doesn't say.
    if (fields >= 10 && installed > 0) {
        estimate.packedBytes = row.now;
        estimate.installedBytes = installed + std::max<i64>(row.now - in, 0);
    }
    estimate.inputBytes = row.now;
    // Whatever the PC didn't go through stays just as big as it is, the same as here.
    estimate.outputBytes = out + std::max<i64>(row.now - in, 0);
    estimate.marginBytes = margin;
    estimate.romFsBytes = romFs;
    estimate.romFsStoredBytes = stored;
    estimate.alreadyCompressed = compressed != 0;
    logLine(format(estimate.measured ? "Measured on the PC: %s" : "Analyzed on the PC: %s", row.name.c_str()));
    return true;
}

/// DLC without their game that one file holds together, with Game and DLC in one file, and that this tool made: there's nothing to make of them
/// when all of each is compressed already, as on the PC (TitleSet.DlcHeld).
static bool heldTogether(const std::vector<const TitleJob*>& jobs, const ConvertOptions& options) {
    if (!options.dlcInGameFile || jobs.size() < 2)
        return false;
    bool ours = false;
    for (const TitleJob* job : jobs) {
        if (job->isBaseGame() || job->main->archive != jobs[0]->main->archive)
            return false;
        ours = ours || isMadeByThisTool(*job);
    }
    return ours;
}

/// A DLC this tool compressed, all of it, beside its game's copy that's made again: on the console, and in a file of its own with Game and DLC in
/// one file off, it's left as it is (compressInstalled, saveNsps), as made again it would only be written over with the same bytes. As this
/// tool's DLC with --separatedlc on the PC.
static bool ownDlcStays(const TitleJob& job, const ConvertOptions& options) {
    return !job.isBaseGame() && isMadeByThisTool(job) && allCompressedAsItIs(job, options);
}

SizeEstimate App::estimateRow(const Row& row) { return workOutRow(row, false); }

SizeEstimate App::measureRow(const Row& row) { return workOutRow(row, true); }

SizeEstimate App::workOutRow(const Row& row, bool measure) {
    ConvertOptions options = convertOptions();
    // A game under 1 GB is measured exactly, every block compressed: it takes little longer, and a margin would be most of what it saves.
    if (measure && row.now < MeasureExactlyBelow)
        options.measureEvery = 1;
    // A game file that's installed has what's compressed in it copied across as it is, whoever compressed it, so that's what it comes to.
    bool installing = row.tab != TabInstalled && goesOnConsole(row);
    std::string where = !row.extracted.empty() ? row.extracted : row.mainFile;
    // A PC sharing the game works it out far faster than reading samples of it across the network would, and reading all of it far faster still.
    SizeEstimate fromPc;
    if (row.tab != TabInstalled && remote::isRemote(where) && estimateOnPc(row, fromPc, measure) && fromPc.measured == measure && !(installing && fromPc.wasCompressed))
        return fromPc;
    // Only a USB drive can be a hard drive. A large game on the SD card can be slow to read as well, but that's not from going looking.
    auto drives = _platform.drives();
    options.noSeekTime = std::none_of(drives.begin(), drives.end(), [&](const Drive& drive) { return drive.isUsb && startsWithNoCase(where, drive.root); });
    if (!row.extracted.empty())
        return estimateBuild(openExtracted(row.extracted), options, measure);
    if (row.tab != TabInstalled && row.dlcFiles.empty()) {
        // Held for as long as it's read: a first look taken in the middle of reading it in full opens another file, which the one kept open for
        // the next time gives way to.
        OpenedJob opened = openJob(row);
        const TitleJob& job = *opened.job;
        // What's installed may be a copy this compressed, which an update doesn't always fit.
        if (row.overInstalled)
            checkUpdateFits(job, false);
        return workOutJob(job, options, measure, installing ? allCompressedAsItIs(job, options) : staysAsItIs(job, options, false, false));
    }

    // A base game with its update and each DLC come to one row.
    std::vector<const TitleJob*> jobs;
    std::shared_ptr<void> keep;
    if (row.tab != TabInstalled) {
        OpenedJobs opened = openJobs(row);
        jobs = opened.jobs;
        keep = opened.set;
    } else {
        auto loaded = loadGame(row.application);
        for (auto& job : loaded->set->jobs) {
            // An update that went in over a copy this compressed is made part of it, if it fits.
            if (loaded->game.updateOverCopy)
                checkUpdateFits(job, true);
            jobs.push_back(&job);
        }
        keep = std::shared_ptr<LoadedGame>(std::move(loaded));
    }
    // Its DLC go with the game's copy when that stays as it is, as compressing leaves them (staysAsItIs), and so do DLC one file holds together.
    // The game's copy stays as it is too when it's only made again to give a DLC a file of its own, as saveNsps leaves it, and this tool's DLC
    // stays as it is beside its game made again, on the console and in a file of its own (ownDlcStays). A DLC with no file of its own gets one.
    bool gameKept = false, hasGame = false;
    for (const TitleJob* job : jobs) {
        hasGame = hasGame || job->isBaseGame();
        gameKept = gameKept || (job->isBaseGame() && (!row.dlcWithoutFile.empty() || staysAsItIs(*job, options, false, false)));
    }
    bool held = row.tab != TabInstalled && heldTogether(jobs, options);
    bool ownApart = row.tab == TabInstalled || (hasGame && !options.dlcInGameFile);
    SizeEstimate total;
    double margin = 0;
    i64 covered = 0;
    // DLC with no game data to it says nothing either way.
    bool anyCompressed = false, anyNot = false, anyPacked = false;
    // Compressed before, and by whom, as far as making it again goes: a part compressing leaves as it is, such as this tool's copy beside a
    // DLC that's to go in its file, doesn't count, unless all of it is left as it is.
    bool anyWas = false, anyByMakers = false, againWas = false, againByMakers = false;
    for (const TitleJob* job : jobs) {
        bool needsFile = std::find(row.dlcWithoutFile.begin(), row.dlcWithoutFile.end(), job->main->meta.titleId) != row.dlcWithoutFile.end();
        bool asItIs = installing ? allCompressedAsItIs(*job, options)
                    : job->isBaseGame() ? gameKept
                                        : !needsFile && (staysAsItIs(*job, options, gameKept, held) || (ownApart && ownDlcStays(*job, options)));
        SizeEstimate one = workOutJob(*job, options, measure, asItIs);
        anyCompressed = anyCompressed || one.alreadyCompressed;
        // A part with no game data compressing would touch, such as DLC with a few hundred bytes of it, says nothing either way. Any other part
        // that isn't compressed makes a game that isn't, whatever a first look says it gains, as only reading all of it can say it gains
        // nothing: a first look under half a percent made a whole game with DLC count as compressed. One compressed before, by anyone, that
        // compressing doesn't leave as it is, is to be looked at too.
        anyNot = anyNot || (one.wasCompressed && !one.alreadyCompressed) || (!one.alreadyCompressed && one.romFsBytes > 0);
        anyWas = anyWas || one.wasCompressed;
        anyByMakers = anyByMakers || one.byMakers;
        againWas = againWas || (one.wasCompressed && !one.alreadyCompressed);
        againByMakers = againByMakers || (one.byMakers && !one.alreadyCompressed);
        // What's installed as it is, for a row with a packed file in it: each packed part unpacked, and the rest as it is.
        total.installedBytes += one.packedBytes > 0 ? one.installedBytes : one.inputBytes;
        anyPacked = anyPacked || one.packedBytes > 0;
        total.freedBytes += one.freedBytes;
        total.outputBytes += one.outputBytes;
        total.romFsBytes += one.romFsBytes;
        total.romFsStoredBytes += one.romFsStoredBytes;
        margin += (double)one.marginBytes * (double)one.marginBytes;
        covered += job->inputBytes;
    }
    total.marginBytes = (i64)sqrt(margin);
    total.alreadyCompressed = anyCompressed && !anyNot;
    // Any part made again that its developer or another tool compressed makes it so for the whole, as making that part again is what has its
    // updates need the original.
    total.wasCompressed = total.alreadyCompressed ? anyWas : againWas;
    total.byMakers = total.alreadyCompressed ? anyByMakers : againByMakers;
    total.measured = measure;
    total.inputBytes = row.now;
    // Whatever couldn't be gone through stays just as big as it is.
    total.outputBytes += std::max<i64>(row.now - covered, 0);
    if (anyPacked) {
        total.packedBytes = row.now;
        total.installedBytes += std::max<i64>(row.now - covered, 0);
    } else {
        total.installedBytes = 0;
    }
    return total;
}

void App::analyze(const std::vector<std::string>& keys, bool measuring) {
    // Gone through by place, as games looked at in the middle of measuring join it (firstLooksWhileMeasuring).
    _analysisQueue = keys;
    _analysisAt = 0;
    {
        sys::Lock lock(_mutex);
        _analysisCount = (int)keys.size();
        _analysisIndex = 0;
        // Measuring goes by the game data read, as one game can be thousands of times the size of another.
        _analysisBytesTotal = _analysisBytesBefore = _analysisRowBytes = 0;
        _analysisImagesDone = _analysisImageDone = _analysisImageTotal = 0;
        for (auto& key : keys) {
            if (const Row* row = measuring ? findLocked(key) : nullptr)
                _analysisBytesTotal += row->measureBytes();
        }
    }
    int tab = -1;
    struct Sorted {
        App& app;
        int& tab;
        // However it ended, what's known by now goes in order.
        ~Sorted() {
            sys::Lock lock(app._mutex);
            if (tab >= 0)
                app._sortedByGain[tab] = true;
            app.sortRowsLocked();
            if (app._cacheChanged)
                app.saveCacheLocked();
            app.closeOpenJob();
            app._dirty = true;
        }
    } sorted{*this, tab};

    for (_analysisAt = 0; _analysisAt < _analysisQueue.size(); _analysisAt++) {
        // A copy, as the queue can grow while this one is worked out.
        std::string key = _analysisQueue[_analysisAt];
        checkStop();
        // A list that's come up, or games that have, get their first looks before anything more is read in full.
        if (measuring) {
            sys::Lock lock(_mutex);
            if (firstLooksLeftLocked())
                return;
        }
        // Reading games in full by itself waits while the battery's low.
        if (measuring && !batteryTooLow().empty()) {
            _measureAgainAt = sys::now() + 60;
            logLine("Measuring waits while the battery is low");
            return;
        }
        workOutOne(key, measuring, tab);
    }
}

/// One game's first look, or reading it in full, and what it comes to.
void App::workOutOne(const std::string& key, bool measuring, int& tab) {
    Row copy;
    {
        sys::Lock lock(_mutex);
        _analysisIndex++;
        Row* found = findLocked(key);
        if (!found)
            return;
        found->state = RowState::Working;
        copy = *found;
        tab = copy.tab;
        _analysisTitle = copy.name;
        _analysisBytesBefore += _analysisRowBytes;
        _analysisRowBytes = measuring ? copy.measureBytes() : 0;
        _analysisImagesDone = _analysisImageDone = _analysisImageTotal = 0;
        _dirty = true;
    }

    std::string failure;
    bool mayWorkNextTime = false;
    SizeEstimate estimate;
    double analyzeStarted = sys::now();
    try {
        logLine((measuring ? "Measuring " : "Analyzing ") + copy.name);
        // For the tests, measuring slowly enough to be seen going on, giving way and taking first looks in the middle, as reading does, and a
        // first look slowly enough for something to be done while it's taken.
        if (const char* slow = getenv(measuring ? "HBP_TEST_SLOW_MEASURE" : "HBP_TEST_SLOW_LOOK"); slow && *slow) {
            for (int waited = 0; waited < atoi(slow); waited += 10) {
                checkStop();
                firstLooksWhileMeasuring();
                sys::sleepMs(10);
            }
        }
        estimate = measuring ? measureRow(copy) : estimateRow(copy);
        logLine(format("%s took %.2f s", copy.name.c_str(), sys::now() - analyzeStarted));
    } catch (const ToolError& e) {
        failure = withNextStep(e.what());
        // A drive that's been taken out can come back, where a game with no key for it will still have none.
        // Keys dumped again, or a ticket installed since, can change it too, and a game that can't be read for that is turned down straight away.
        mayWorkNextTime = failure.find("Couldn't read") != std::string::npos || failure.find("being looked through") != std::string::npos || wantsKeys(failure);
        logLine(copy.name + ": " + failure);
    } catch (const std::bad_alloc&) {
        failure = notEnoughMemory();
        mayWorkNextTime = true;
        logLine(copy.name + ": " + failure);
        if (std::string note = memoryNote(); !note.empty())
            logLine(note);
    } catch (const Cancelled&) {
        sys::Lock lock(_mutex);
        if (Row* found = findLocked(key))
            found->state = RowState::Ready;
        throw;
    }

    sys::Lock lock(_mutex);
    // How fast this console measures, which the time left goes by, from each game read in full.
    if (measuring && failure.empty()) {
        _measuredBytes[copy.measuredExactly() ? 1 : 0] += (double)copy.measureBytes();
        _measuredSeconds[copy.measuredExactly() ? 1 : 0] += sys::now() - analyzeStarted;
    }
    Row* found = findLocked(key);
    if (!found)
        return;
    found->state = failure.empty() ? RowState::Ready : RowState::Failed;
    found->message = failure;
    if (failure.empty()) {
        // Where it is on the list on the screen, or would be: how many are shown above it. The pointer stays on the game it's on, whether
        // this one goes from the list above it or comes onto it there, unless it's at the top of a list that isn't the person's, which is
        // where the best one is (focusedKeysLocked).
        int above = 0;
        for (auto& row : _rows) {
            if (&row == found)
                break;
            above += row.tab == _tab && !leftOffListLocked(row) ? 1 : 0;
        }
        bool wasShown = !leftOffListLocked(*found);
        found->hasEstimate = true;
        found->estimate = estimate;
        found->measureAgain = false;
        // The options may have been changed by now.
        judgeLocked(*found, convertOptions());
        if (found->tab == TabInstalled)
            judgeFilesOfLocked(found->application);
        rememberEstimateLocked(*found);
        _resortWanted = true;
        bool shown = !leftOffListLocked(*found);
        if (found->tab == _tab && _tab < TabCount && shown != wasShown) {
            if (wasShown && above < _focus[_tab])
                _focus[_tab]--;
            else if (shown && above <= _focus[_tab] && (_focus[_tab] > 0 || _listYours[_tab]))
                _focus[_tab]++;
        }
    } else {
        // A tick that's the person's stays, unless the game can't be done at all.
        if (!found->chosen() || cantBeUsed(failure))
            found->ticked = false;
        // Reading a game in full that turns out damaged would only go the same way each time the app opened, after minutes of reading,
        // so that's remembered too, until it's analyzed again by hand or the game changes.
        if (!mayWorkNextTime)
            rememberFailureLocked(*found, failure);
    }
    _dirty = true;
}

/// Reading a game in full can take minutes, and given way to, that game starts over. A game that needs a first look meanwhile, asked to be
/// worked out again or just come onto a list, gets it there and then, with the reading waiting where it is, and what the screen says about
/// the reading put back afterwards. Only between one part of what the analyst reads and the next, and never from inside a first look.
void App::firstLooksWhileMeasuring() {
    if (!_analystMeasuring || _lookingWhileMeasuring)
        return;
    double now = sys::now();
    if (now - _firstLooksCheckedAt < 0.25)
        return;
    _firstLooksCheckedAt = now;
    std::vector<std::string> keys;
    int lookTab = -1;
    {
        sys::Lock lock(_mutex);
        // The list on the screen first, as when they're taken by themselves.
        for (int i = 0; i < TabCount && keys.empty(); i++) {
            int each = _tab >= 0 && _tab < TabCount ? (_tab + i) % TabCount : i;
            if (_scanned[each] && _autoAnalyze[each] && _scanningTab != each) {
                keys = keysToAnalyzeLocked(each);
                lookTab = each;
            }
        }
    }
    if (keys.empty())
        return;

    struct Shown {
        int index, count, tab;
        std::string title;
        i64 bytesTotal, bytesBefore, rowBytes, imagesDone, imageDone, imageTotal;
    };
    Shown shown;
    {
        sys::Lock lock(_mutex);
        shown = Shown{_analysisIndex, _analysisCount, _analyzingTab.load(), _analysisTitle, _analysisBytesTotal, _analysisBytesBefore,
                      _analysisRowBytes, _analysisImagesDone, _analysisImageDone, _analysisImageTotal};
        // The footer goes on showing the reading as it was, as the looks take a second each and the games in their rows say so.
        _measuringShown = MeasuringShown{_analysisTitle, _analysisIndex, _analysisCount, _analyzingTab.load(), analysisFractionLocked()};
        _lookingWhileMeasuring = true;
        _analysisIndex = 0;
        _analysisCount = (int)keys.size();
        _analysisBytesTotal = _analysisBytesBefore = _analysisRowBytes = 0;
        _analysisImagesDone = _analysisImageDone = _analysisImageTotal = 0;
        _analyzingTab = lookTab;
        _analystMeasuring = false;
        _dirty = true;
    }
    // However they end, even stopped, the reading is what's shown again.
    struct Restore {
        App& app;
        const Shown& shown;
        ~Restore() {
            sys::Lock lock(app._mutex);
            app._analysisIndex = shown.index;
            app._analysisCount = shown.count;
            app._analysisTitle = shown.title;
            app._analysisBytesTotal = shown.bytesTotal;
            app._analysisBytesBefore = shown.bytesBefore;
            app._analysisRowBytes = shown.rowBytes;
            app._analysisImagesDone = shown.imagesDone;
            app._analysisImageDone = shown.imageDone;
            app._analysisImageTotal = shown.imageTotal;
            app._analyzingTab = shown.tab;
            app._analystMeasuring = true;
            app._lookingWhileMeasuring = false;
            app._dirty = true;
        }
    } restore{*this, shown};
    logLine("Measuring " + shown.title + " waits for " + (keys.size() == 1 ? std::string("a first look") : uiFormat(TextId::m_d_first_looks, {{"arg1", uiArg((int)keys.size())}})));
    int tab = -1;
    for (auto& key : keys) {
        checkStop();
        workOutOne(key, false, tab);
    }
    // The games just looked at join this run right after the one being read, as what was asked for goes first, and the count says so: it
    // used to say 1 of 1 while they waited for a run of their own.
    {
        sys::Lock lock(_mutex);
        size_t next = std::min(_analysisAt + 1, _analysisQueue.size()), at = next;
        for (auto& key : keys) {
            Row* row = findLocked(key);
            if (!row || row->tab != shown.tab || !unmeasuredLocked(*row) ||
                std::find(_analysisQueue.begin() + (std::ptrdiff_t)next, _analysisQueue.end(), key) != _analysisQueue.end())
                continue;
            _analysisQueue.insert(_analysisQueue.begin() + (std::ptrdiff_t)at++, key);
            shown.count++;
            shown.bytesTotal += row->measureBytes();
        }
    }
    logLine("Measuring " + shown.title + " goes on");
}

// -------------------------------------------------------------------------------------------------------------------
// Making room

i64 App::sizeOf(Storage storage) { return _console ? std::max<i64>(_console->totalBytes(storage), 0) : 0; }

i64 App::cardSizeFor(const std::string& folder) { return folder.rfind("sdmc:", 0) == 0 ? std::max<i64>(sys::totalSpace("sdmc:/"), 0) : 0; }

/// What's said about the 2% of the console's storage that stays free, when that's what it is.
static std::string keptSaid(i64 keep, i64 total) {
    return keep > RoomToKeep ? format(". %s always stays free there while this app works", keptFree(keep, total).c_str()) : "";
}

/// Refuses early rather than run out of room halfway. The new copy goes beside the old one, wherever that is.
void App::needRoom(Storage storage, i64 output, i64 copy) {
    i64 total = sizeOf(storage), keep = roomToKeepOn(total);
    i64 needed = output + copy + keep;
    i64 free = _console ? _console->freeBytes(storage) : sys::freeSpace(_platform.dataFolder());
    if (free >= needed)
        return;
    if (copy > 0)
        throw ToolError(format("It needs %s free on %s while it works, %s of it for a temporary copy of its solid NSZ, and there's %s%s", formatSize(needed).c_str(),
                               storageName(storage), formatSize(copy).c_str(), formatSize(free).c_str(), keptSaid(keep, total).c_str()));
    throw ToolError(format("It needs %s free on %s while it works, and there's %s%s. Compressing smaller games first can make room", formatSize(needed).c_str(),
                           storageName(storage), formatSize(free).c_str(), keptSaid(keep, total).c_str()));
}

void App::needRoomIn(const std::string& folder, i64 output, i64 copy) {
    sys::makeDirectories(folder);
    if (!sys::isDirectory(folder))
        throw ToolError("The folder " + folder + " can't be reached. If it's on a USB drive, is the drive plugged in?");
    if (output >= sys::largestFile(folder))
        throw ToolError(uiFormat(TextId::m_it_comes_to_s_and_s_can_t_hold_a_file_that_large_fat32_stops_a, {{"arg1", uiArg(formatSize(output).c_str())} , {"arg2", uiArg(folder.c_str())}}));
    i64 total = cardSizeFor(folder), keep = roomToKeepOn(total);
    i64 needed = output + copy + keep;
    i64 free = sys::freeSpace(folder);
    if (free >= needed)
        return;
    if (copy > 0)
        throw ToolError(format("It needs %s free in %s, %s of it for a temporary copy of its solid NSZ, and there's %s%s", formatSize(needed).c_str(), folder.c_str(),
                               formatSize(copy).c_str(), formatSize(free).c_str(), keptSaid(keep, total).c_str()));
    throw ToolError(format("It needs %s free in %s, and there's %s%s", formatSize(needed).c_str(), folder.c_str(), formatSize(free).c_str(), keptSaid(keep, total).c_str()));
}

i64 App::solidMemory() { return std::max<i64>(sys::spareMemory() - (256LL << 20), 0); }

i64 App::temporaryCopy(const Row& row) { return row.solidBytes > 0 ? std::max<i64>(row.solidBytes - solidMemory(), 0) : 0; }

/// The game's copy that saving leaves as it is (keptBytes) takes no room. What's left is counted at no less than its size now and an eighth
/// more, as an estimate from a PC, or one remembered from before Game and DLC in one file was changed, can count the copy smaller than it is.
/// It's never counted at more than the whole estimate, copy and all, so a DLC that compresses well beside a small copy isn't turned down for
/// room, or FAT32's 4 GB, that it fits in.
i64 App::savingNeeds(const Row& row, const SizeEstimate& estimate) {
    i64 output = estimate.outputBytes + estimate.marginBytes;
    if (row.keptBytes <= 0)
        return output;
    i64 rest = row.now - row.keptBytes;
    return std::min(output, std::max(output - row.keptBytes, rest + rest / 8));
}

/// Somewhere on the SD card, where a temporary copy goes, rather than on a USB drive.
bool App::onTheSdCard(const std::string& path) {
    if (remote::isRemote(path))
        return false;
    auto drives = _platform.drives();
    return std::none_of(drives.begin(), drives.end(), [&](const Drive& drive) { return drive.isUsb && startsWithNoCase(path, drive.root); });
}

bool App::goesOnConsole(const Row& row) const {
    if (row.tab == TabInstalled)
        return replacesInstalled();
    return _console && (_installNow || _settings.installFiles);
}

/// An NSZ or XCZ, packed tighter than the console packs.
static bool packedTighter(const std::string& path) { return endsWithNoCase(path, ".nsz") || endsWithNoCase(path, ".xcz"); }

/// Goes through what's ticked to see what fits, in the order given unless what one game frees is what makes room for another.
App::RoomPlan App::planRoom() {
    struct Item {
        std::string key;
        std::string name;
        std::string pool;
        i64 peak = 0;
        i64 change = 0;
        /// A temporary copy on the SD card while it's worked on, wherever the game goes, which is gone again afterwards.
        i64 copy = 0;
        std::string tooLarge;
        /// What its copy is counted at when it isn't analyzed yet. Zero once it is.
        i64 guessed = 0;
    };

    std::string folder = nspFolder();
    auto poolOf = [&](const std::string& path) -> std::string {
        for (auto& drive : _drives) {
            if (drive.isUsb && startsWithNoCase(path, drive.root))
                return drive.root;
        }
        return "SD";
    };

    std::vector<Item> items;
    {
        sys::Lock lock(_mutex);
        for (const Row* row : visibleRowsLocked(_tab)) {
            // What's left as it is, the question says so, and it takes no room.
            if (!row->ticked || !row->blocked.empty() || !row->ready || !leftAsItIsLocked(*row).empty())
                continue;
            Item item;
            item.key = row->key;
            item.name = row->name;
            // Compressed, what's made can't come to much more than what it's made from, and not compressed, it's already been worked out. Not
            // analyzed yet, a game with nothing compressed in it counts 1% more, as what doesn't shrink is stored as it is, and one with
            // something compressed already counts an eighth more, as an NSZ or XCZ is packed tighter than the console packs. The job measures
            // each one before it writes anything (the owner, 2026-11-25).
            bool packed = row->compressedFile || row->compressedPart || row->compressionNotKnown || row->byMakers || row->solidBytes > 0 ||
                          packedTighter(row->mainFile) || packedTighter(row->updateFile) ||
                          std::any_of(row->dlcFiles.begin(), row->dlcFiles.end(), packedTighter);
            // Saved, the game's copy beside a DLC given a file of its own stays as it is (savingNeeds). Installed, it's written too.
            bool saving = !goesOnConsole(*row);
            i64 rest = row->now - (saving ? row->keptBytes : 0);
            i64 output = !row->hasEstimate ? rest + rest / (packed ? 8 : 100)
                       : saving            ? savingNeeds(*row, row->estimate)
                                           : row->estimate.outputBytes + row->estimate.marginBytes;
            item.guessed = row->hasEstimate ? 0 : output;
            item.peak = output;
            item.copy = temporaryCopy(*row);
            if (goesOnConsole(*row)) {
                bool toConsole = row->tab == TabInstalled || row->isHandoff() ? row->storage == Storage::Nand : _settings.installToConsole || _consoleOnce;
                item.pool = toConsole ? "Console" : "SD";
                item.change = (row->tab == TabInstalled ? row->now : 0) - output;
                if (row->tab != TabInstalled && row->extracted.empty() && _settings.deleteInstalled && !toConsole && poolOf(row->mainFile) == "SD")
                    item.change += row->now;
            } else {
                item.pool = poolOf(folder);
                item.change = -output;
                if (output >= sys::largestFile(folder))
                    item.tooLarge = uiFormat(TextId::m_s_can_t_hold_a_file_of_s, {{"arg1", uiArg(folder.c_str())} , {"arg2", uiArg(formatSize(output).c_str())}});
            }
            items.push_back(std::move(item));
        }
    }

    // What always stays free in each place, and how big that is: 2% of the console's storage, and RoomToKeep on a USB drive.
    std::map<std::string, i64> sizes;
    auto sizeIn = [&](const std::string& pool) -> i64 {
        auto found = sizes.find(pool);
        if (found != sizes.end())
            return found->second;
        i64 bytes = pool == "Console" ? sizeOf(Storage::Nand) : pool == "SD" ? (_console ? sizeOf(Storage::Sd) : cardSizeFor(folder)) : 0;
        return sizes[pool] = bytes;
    };
    auto keepIn = [&](const std::string& pool) { return roomToKeepOn(sizeIn(pool)); };
    for (auto& item : items)
        item.peak += keepIn(item.pool);

    std::map<std::string, i64> free;
    auto freeIn = [&](const std::string& pool) -> i64& {
        auto found = free.find(pool);
        if (found != free.end())
            return found->second;
        i64 bytes;
        if (pool == "Console")
            bytes = _console ? _console->freeBytes(Storage::Nand) : 0;
        else if (pool == "SD")
            bytes = _console ? _console->freeBytes(Storage::Sd) : sys::freeSpace(folder);
        else
            bytes = sys::freeSpace(pool);
        return free[pool] = bytes;
    };

    // How much more it needs, and where: none if it fits.
    auto shortOf = [&](const Item& item, std::string& where) -> i64 {
        where = item.pool;
        i64 missing = item.peak - freeIn(item.pool);
        if (item.copy > 0) {
            i64 onSd = item.copy + (item.pool == "SD" ? item.peak : keepIn("SD")) - freeIn("SD");
            if (onSd > missing) {
                missing = onSd;
                where = "SD";
            }
        }
        return missing;
    };

    RoomPlan plan;
    std::vector<bool> done(items.size(), false);
    for (bool progress = true; progress;) {
        progress = false;
        for (size_t i = 0; i < items.size(); i++) {
            if (done[i] || !items[i].tooLarge.empty())
                continue;
            std::string where;
            if (shortOf(items[i], where) <= 0) {
                freeIn(items[i].pool) += items[i].change;
                plan.order.push_back(items[i].key);
                done[i] = true;
                progress = true;
            }
        }
    }
    for (size_t i = 0; i < items.size(); i++) {
        if (done[i])
            continue;
        plan.wontFit.push_back(items[i].name);
        std::string where;
        i64 missing = shortOf(items[i], where);
        if (missing > plan.mostNeeded && items[i].tooLarge.empty()) {
            plan.kept = keepIn(where);
            plan.keptTotal = sizeIn(where);
            plan.guessed = items[i].guessed;
            plan.guessedName = items[i].name;
        }
        plan.mostNeeded = std::max(plan.mostNeeded, missing);
        plan.countsCopy = plan.countsCopy || (where == "SD" && items[i].copy > 0);
        if (!items[i].tooLarge.empty()) {
            plan.limit = RoomPlan::Limit::FileSize;
            plan.reason = items[i].tooLarge;
        } else if (plan.limit == RoomPlan::Limit::None) {
            plan.limit = where == "Console" ? RoomPlan::Limit::Console : where == "SD" ? RoomPlan::Limit::Sd : RoomPlan::Limit::Usb;
            plan.reason = uiText(plan.limit == RoomPlan::Limit::Console ? TextId::m_the_console
                                 : plan.limit == RoomPlan::Limit::Sd ? TextId::m_the_sd_card_1c12bd0 : TextId::m_the_usb_drive);
        }
    }
    return plan;
}

// -------------------------------------------------------------------------------------------------------------------
// How far along it is

std::vector<const char*> App::stepsFor(const Row& row) const {
    std::vector<const char*> steps = stepsOfWorkFor(row);
    // One a first look can't vouch for is read in full first, to know whether it's worth it.
    if (_settings.compress && row.hasEstimate && row.notSure && !row.chosen())
        steps.insert(steps.begin(), StepMeasure);
    return steps;
}

std::vector<const char*> App::stepsOfWorkFor(const Row& row) const {
    // Every new copy is checked: read back once, which it has to be anyway to work out its hash, compared as it is.
    if (goesOnConsole(row)) {
        if (_settings.compress) {
            // What this tool made said so when it was first come across, by what's in it.
            bool allMade = row.updateFile.empty() && row.compressedFile;
            const char* first = row.tab != TabInstalled && (isCompressed(row) || allMade) ? StepCopy : StepCompress;
            return {first, StepCheck, StepFirmware, StepSwap};
        }
        return {StepPrepare, StepWrite, StepCheck, StepFirmware, StepSwap};
    }
    if (_settings.compress)
        return {StepCompress, StepCheckNsp};
    return {StepPrepare, StepWrite};
}

/// What a game comes to in what has to be got through. The sizes of what's on the disk don't say much about that: a game with an update takes up
/// a good deal more than what gets compressed in the end, and what's kept in memory never has to be read back.
void App::workPlannedFor(const Row& row, JobKind kind, i64 (&planned)[2]) const {
    planned[0] = row.now;
    planned[1] = 0;
    // A game's data and the rest of it as they come out, which is all of it unpacked. For a game made one with its update, that can be half
    // of what it takes up on the disk.
    auto unpacked = [](const SizeEstimate& estimate) { return estimate.romFsBytes + std::max<i64>(estimate.outputBytes - estimate.romFsStoredBytes, 0); };
    if (kind == JobKind::Checking || kind == JobKind::Extracting) {
        // Checking reads all of it unpacked, and extracting writes it. A first look leaves the game data of a copy this compressed as it is,
        // so for one of those, it's what the game was before, which the copy says.
        if (row.hasEstimate)
            planned[0] = row.estimate.alreadyCompressed ? row.now + row.estimate.freedBytes : unpacked(row.estimate);
        return;
    }
    if (kind != JobKind::Compressing)
        return;
    i64 output = row.hasEstimate ? row.estimate.outputBytes : row.now;
    i64 gameData = row.hasEstimate ? row.estimate.romFsBytes : row.now;
    if (!_settings.compress) {
        // Its game data checked and its hash tree worked out, and then all of it written, as it comes out.
        planned[0] = gameData + output;
    } else if (row.hasEstimate) {
        // The game data compressed, and the rest of the game written as it is.
        planned[0] = unpacked(row.estimate);
    }
    // A new copy of a game on the console gets all of it read back, to be checked, and an NSP its compressed game data, for its hash.
    if (goesOnConsole(row) || (_settings.compress && gameData > 0))
        planned[1] = output;
    // One a first look can't vouch for is read in full first, as reading a copy back does.
    if (_settings.compress && row.hasEstimate && row.notSure && !row.chosen())
        planned[1] += row.estimate.romFsBytes > 0 ? row.estimate.romFsBytes : row.now;
}

void App::prepareJob(const std::vector<std::string>& keys, JobKind kind) {
    sys::Lock lock(_mutex);
    _results.clear();
    _resultsEmptyTitle = uiText(TextId::m_nothing_was_changed);
    _jobKeys = keys;
    _freeBefore[0] = _freeSd;
    _freeBefore[1] = _freeNand;
    _freeBefore[2] = _freeUsb;
    _jobCount = (int)keys.size();
    _jobIndex = 0;
    _jobFreed = 0;
    _jobSteps.clear();
    _jobStep = -1;
    _work[0] = _work[1] = Work();
    _gamePlanned[0] = _gamePlanned[1] = 0;
    _gameDoneBefore[0] = _gameDoneBefore[1] = 0;
    _gamesFinished = 0;
    _workKindNow = -1;
    _workLabel.clear();
    _workLastDone = 0;
    _workLastAt = sys::now();
    _overallShown = 0;
    for (auto& key : keys) {
        if (Row* found = findLocked(key)) {
            i64 planned[2];
            workPlannedFor(*found, kind, planned);
            _work[0].planned += planned[0];
            _work[1].planned += planned[1];
        }
    }
    if (Row* first = findLocked(keys[0])) {
        _jobTitle = first->name;
        _jobDetail = first->detail;
        _jobIcon = iconForJob(*first);
        _jobTile = first->tile;
    }
}

/// The large one if it's there already, and otherwise the one from the list, which is what the game looks like until the large one's been read.
std::shared_ptr<Image> App::iconForJob(const Row& row) {
    if (row.bigIcon)
        return row.bigIcon;
    return row.icon ? std::make_shared<Image>(row.icon->scaledTo(JobIconSize, JobIconSize)) : nullptr;
}

/// The large icon for the job screen, which only gets read when it's needed, as most of the list never goes through here.
void App::loadBigIcon(const Row& row) {
    if (row.bigIcon)
        return;
    Bytes jpeg;
    try {
        if (!row.extracted.empty()) {
            jpeg = ExtractedGame::readIcon(row.extracted);
        } else if (row.tab != TabInstalled) {
            jpeg = readTitleIcon(*openJob(row).job, false);
        } else if (_console) {
            InstalledGame game = _console->describe(row.application);
            _console->readControl(game);
            jpeg = game.icon;
        }
    } catch (const ToolError&) {
        return;
    }
    Image decoded;
    if (jpeg.empty() || !_platform.decodeIcon(jpeg, decoded))
        return;
    auto icon = std::make_shared<Image>(decoded.scaledTo(JobIconSize, JobIconSize));
    sys::Lock lock(_mutex);
    if (Row* found = findLocked(row.key))
        found->bigIcon = icon;
    _jobIcon = icon;
    _dirty = true;
}

void App::startGame(const Row& row, const std::vector<const char*>& steps) {
    {
        sys::Lock lock(_mutex);
        _jobTitle = row.name;
        _jobDetail = row.detail;
        _jobIcon = iconForJob(row);
        _jobTile = row.tile;
        _jobLabel = uiText(TextId::m_getting_ready);
        _jobFilesDone = _jobFilesTotal = 0;
        _jobDone = _jobTotal = 0;
        _jobRate = 0;
        _jobSteps = steps;
        _jobStep = steps.empty() ? -1 : 0;
        workPlannedFor(row, _jobKind, _gamePlanned);
        _gameDoneBefore[0] = _work[0].done;
        _gameDoneBefore[1] = _work[1].done;
        _dirty = true;
    }
    loadBigIcon(row);
}

/// Goes by what's actually been got through from here on, instead of what was expected, which a game that's left out or fails never gets to.
void App::endGameLocked() {
    for (int kind = 0; kind < 2; kind++) {
        _work[kind].planned += (_work[kind].done - _gameDoneBefore[kind]) - _gamePlanned[kind];
        _gamePlanned[kind] = 0;
    }
    _gamesFinished++;
}

void App::noteWorkLocked(const char* label, i64 done) {
    static const char* const firstPass[] = {"Deleting", "Compressing the game data", "Checking the game data", "Checking its other parts", "Writing", "Extracting", "Reading all of it"};
    static const char* const secondPass[] = {"Checking every byte", "Checking what was written", "Getting it ready for the console", "Measuring the game data"};
    int kind = -1;
    for (const char* prefix : firstPass)
        kind = strncmp(label, prefix, strlen(prefix)) == 0 ? 0 : kind;
    for (const char* prefix : secondPass)
        kind = strncmp(label, prefix, strlen(prefix)) == 0 ? 1 : kind;

    double now = sys::now();
    if (_workKindNow >= 0)
        _work[_workKindNow].seconds += now - _workLastAt;
    _workLastAt = now;
    _workKindNow = kind;
    // A part that starts again from nothing is another part of the game, the same as a DLC is.
    if (kind >= 0)
        _work[kind].done += _workLabel == label && done >= _workLastDone ? done - _workLastDone : done;
    _workLabel = label;
    _workLastDone = done;
}

/// How far through it all this is, going by how much has been got through and how long the rest takes at the rate it's going. Reading a byte
/// back takes less time than compressing one, so it counts for less. Each game counts for a little on top, for all that isn't either of those,
/// which the game under way earns as its own work goes: with small games that little is much of the bar, and all of it coming at once as a game
/// ends would hold the bar well short of the end until the job is over.
double App::overallLocked(double* secondsLeft) {
    constexpr double AssumedFirstPass = 24.0 * (1 << 20), AssumedSecondPass = 64.0 * (1 << 20);
    // What goes with compressing a game, which has nothing to do with how much of it there is. There's nothing like that to anything else.
    const double GameOverhead = _jobKind == JobKind::Compressing ? 32.0 * (1 << 20) : 0;
    auto rateOf = [this](int kind, double assumed) {
        const Work& work = _work[kind];
        return work.done >= (16 << 20) && work.seconds > 0.5 ? (double)work.done / work.seconds : assumed;
    };
    double first = rateOf(0, AssumedFirstPass);
    double second = rateOf(1, std::max(AssumedSecondPass, first * 2.5));
    double weight = first / second;
    double done = (double)_work[0].done + (double)_work[1].done * weight + _gamesFinished * GameOverhead;
    double gamePlanned = (double)_gamePlanned[0] + (double)_gamePlanned[1] * weight;
    if (gamePlanned > 0) {
        double gameDone = (double)(_work[0].done - _gameDoneBefore[0]) + (double)(_work[1].done - _gameDoneBefore[1]) * weight;
        done += std::min(gameDone / gamePlanned, 1.0) * GameOverhead;
    }
    double total = (double)std::max(_work[0].planned, _work[0].done) + (double)std::max(_work[1].planned, _work[1].done) * weight + _jobCount * GameOverhead;
    if (total > 0)
        _overallShown = std::max(_overallShown, std::min(done / total, 1.0));
    if (secondsLeft)
        *secondsLeft = std::max(total - done, 0.0) / first;
    return _overallShown;
}

/// Which of the steps shown on the screen that belongs to, and they only ever go forward.
void App::noteStepLocked(const char* label) {
    struct Stage {
        const char* prefix;
        const char* step;
    };
    static const Stage compressing[] = {
        {"Measuring the game data", StepMeasure},
        {"Compressing the game data", StepCompress},
        {"Writing", StepCompress},
        {"Writing", StepCopy},
        {"Checking what was written", StepCheckNsp},
        {"Hashing", StepHash},
        {"Hashing", StepCheckNsp},
        {"Getting it ready for the console", StepHash},
        {"Checking every byte", StepCheck},
        {"Having the console", StepFirmware},
        {"Reading the new copy", StepFirmware},
        {"Swapping", StepSwap},
    };
    static const Stage repacking[] = {
        {"Checking the game data", StepPrepare},
        {"Checking its other parts", StepPrepare},
        {"Writing", StepWrite},
        {"Checking every byte", StepCheck},
        {"Having the console", StepFirmware},
        {"Reading the new copy", StepFirmware},
        {"Swapping", StepSwap},
    };
    const Stage* stages = _settings.compress ? compressing : repacking;
    size_t count = _settings.compress ? sizeof(compressing) / sizeof(Stage) : sizeof(repacking) / sizeof(Stage);
    for (size_t k = 0; k < count; k++) {
        if (strncmp(label, stages[k].prefix, strlen(stages[k].prefix)) != 0)
            continue;
        for (size_t i = 0; i < _jobSteps.size(); i++) {
            if (_jobSteps[i] == stages[k].step)
                _jobStep = std::max(_jobStep, (int)i);
        }
    }
}

void App::finishJob(const std::string& title, const std::string& detail, const std::string& advice) {
    logLine(title + ": " + detail + (advice.empty() ? "" : " " + advice));
    sys::Lock lock(_mutex);
    _resultsTitle = title;
    _resultsDetail = detail;
    _resultsAdvice = advice;
    _resultsReady = true;
    _dirty = true;
}

/// What a damaged file system means for whoever's holding the console: the job stopped there, and the card wants looking at on a PC before
/// anything more goes on it. The system can say this of any card, worn out or not, and it's no use going on: what's written next can land
/// on top of something else.
static const char* const DamagedAdvice =
    "The system says the file system it was writing to is damaged, so nothing more was written. Back up the SD card on a PC and check it there. "
    "Then test it with Check the SD card, under Help in the + menu, or with H2testw or F3.";

/// The same when what was just written came back damaged (DamagedData): the card gave back something other than what went on it.
static const char* const DamagedDataAdvice =
    "What was just written came back damaged, so nothing more was written. Back up the SD card on a PC and check it there. "
    "Then test it with Check the SD card, under Help in the + menu, or with H2testw or F3.";

/// What to do about either, by which it was.
static const char* damageAdvice(const ToolError& e) { return dynamic_cast<const DamagedData*>(&e) ? DamagedDataAdvice : DamagedAdvice; }

/// How a job stopped by either is headed.
static const char* damageTitle(bool data) { return data ? "Stopped: data came back damaged" : uiText(TextId::m_stopped_a_damaged_file_system); }

// -------------------------------------------------------------------------------------------------------------------
// Compressing and installing

/// What's there already of a game about to be installed, which it takes the place of. That isn't what anyone wants if what's there is newer.
InstalledGame App::whatsInstalled(u64 application, u32 versionComing, bool wholeGame, u64 titleId) {
    InstalledGame game;
    try {
        game = _console->describe(application);
    } catch (const ToolError&) {
        // Not installed yet.
    }
    if (!game.blocked.empty())
        throw ToolError(game.blocked);
    game.applicationId = application;
    for (auto& meta : game.metas) {
        bool sameTitle = wholeGame ? meta.key.type != Cnmt::MetaAddOnContent : meta.key.id == titleId;
        if (sameTitle && meta.key.version > versionComing)
            throw ToolError(uiFormat(TextId::m_a_newer_version_of_this_is_already_installed_v_u_and_this_file, {{"arg1", uiArg(meta.key.version)} , {"arg2", uiArg(versionComing)}}));
    }
    return game;
}

/// What a power cut or a crash left half replaced is dealt with when the app opens. If that couldn't be done then, not even checking for it, it's
/// done before anything is replaced, as a new journal would take the place of the only record of it. Throws if it still can't be.
Replacer App::replacer() {
    Replacer replacing(*_console, _platform.dataFolder() + "/journal");
    if (!_journalChecked) {
        for (auto& line : replacing.recover()) {
            logLine(line);
            sys::Lock lock(_mutex);
            _notes.push_back(line + ".");
        }
        _journalChecked = true;
    }
    return replacing;
}

/// Whether this console can read what's made of a game only takes finding out the once, and before any time has gone on one. It takes
/// sigpatches compressed or not, and the only thing the test copy can't say anything about is a firmware too old for compression. False,
/// having said why, if it can't.
bool App::consoleReadsWhatsMade(const std::vector<std::string>& keys) {
    if (!_console || (!_settings.compress && !_platform.firmwareReadsCompression()))
        return true;
    std::set<Storage> needed;
    {
        sys::Lock lock(_mutex);
        for (auto& key : keys) {
            Row* found = findLocked(key);
            if (found && goesOnConsole(*found))
                needed.insert(found->tab == TabInstalled || found->isHandoff() ? found->storage : installTarget());
        }
    }
    for (Storage storage : needed) {
        if (_consoleChecked.count(storage))
            continue;
        try {
            if (const char* test = getenv("HBP_TEST_PROBLEM"); test && std::string(test) == "damaged check")
                throw DamagedFileSystem(uiText(TextId::m_couldn_t_finish_writing_the_new_copy_2002_4690));
            replacer().checkConsole(storage, convertOptions(), _keyset);
            _consoleChecked.insert(storage);
            logLine(uiFormat(TextId::m_this_console_reads_compressed_games_from_s, {{"arg1", uiArg(storageName(storage))}}));
        } catch (const Cancelled&) {
            finishJob(uiText(TextId::m_stopped), uiText(TextId::m_nothing_was_changed_54ca546));
            return false;
        } catch (const ToolError& e) {
            logLine(e.what());
            finishJob(uiText(TextId::m_nothing_was_changed), e.what(), saysFileSystemDamaged(e) ? damageAdvice(e) : "");
            return false;
        }
    }
    return true;
}

/// A long job on battery can run the console flat, which cuts the card off in the middle of writing. Before each game it stops while there's
/// still plenty left, saying why. Empty if it can go on.
std::string App::batteryTooLow() {
    constexpr int StopBelow = 15;
    int battery = _platform.batteryPercent();
    if (battery < 0 || battery >= StopBelow || _platform.isCharging())
        return "";
    return uiFormat(TextId::m_battery_stopped_before_next, {{"percent", uiArg(battery)}});
}

void App::compress(const std::vector<std::string>& keys) {
    double started = sys::now();
    // The console in place of the SD card is for this job alone.
    struct ConsoleOnce {
        std::atomic<bool>& flag;
        ~ConsoleOnce() { flag = false; }
    } consoleOnce{_consoleOnce};
    if (!consoleReadsWhatsMade(keys))
        return;

    bool stopped = false, damaged = false, damagedData = false;
    std::string lowBattery;
    std::vector<std::string> installed;
    bool savedFile = false;
    for (auto& key : keys) {
        if (_stopAfterGame) {
            stopped = true;
            break;
        }
        lowBattery = batteryTooLow();
        if (!lowBattery.empty()) {
            logLine(lowBattery);
            stopped = true;
            break;
        }
        Row copy;
        {
            sys::Lock lock(_mutex);
            _jobIndex++;
            Row* found = findLocked(key);
            if (!found)
                continue;
            found->state = RowState::Working;
            found->message.clear();
            copy = *found;
        }
        bool frees = copy.tab == TabInstalled && replacesInstalled();
        startGame(copy, stepsFor(copy));
        logLine(std::string(verbing()) + " " + copy.name);

        ResultLine result = resultFor(copy);
        bool leftOut = false;
        RowState state = RowState::Done;
        try {
            // For the tests, a game that can't be done, with a name and an error code in what it says, as real ones have.
            if (const char* test = getenv("HBP_TEST_PROBLEM"); test && std::string(test) == "job")
                throw ToolError("Couldn't write 'sdmc:/switch/hacBrewPackLZ/temp/game.nca' (2002-0002), for the tests");
            // And one where the system says the card's file system is damaged, as it said to someone whose card was failing.
            if (const char* test = getenv("HBP_TEST_PROBLEM"); test && std::string(test) == "damaged")
                throw ToolError(uiText(TextId::m_couldn_t_finish_writing_the_new_copy_2002_4690));
            // And one where what was just written comes back different, as a failing card gives it back (DamagedData).
            if (const char* test = getenv("HBP_TEST_PROBLEM"); test && std::string(test) == "damaged data")
                throw DamagedData("What was written to the SD card doesn't read back the same. The card may be failing");
            if(copy.handoffBundle) checkBundleHandoff(copy,true);
            if (copy.handoffRequest) {
                // The card may have changed while the confirmation was open.
                verifyHandoffPayload(copy.updateFile, *copy.handoffRequest);
                checkHandoffJob(copy);
            }
            compressOne(copy, result, leftOut);
            if (!leftOut && copy.isHandoff()) {
                try {
                    if(copy.handoffBundle) finishBundleHandoff(copy);
                    else finishHandoff(copy);
                } catch (const std::exception& e) {
                    // The game transaction already succeeded. Report the receipt separately, retaining the payload.
                    result.message = uiFormat(TextId::m_handoff_receipt_error, {{"reason", uiArg(e.what())}});
                    logLine(result.message);
                }
            }
            if (!leftOut && !copy.isHandoff() && copy.tab != TabInstalled && copy.extracted.empty() && goesOnConsole(copy))
                installed.push_back(copy.key);
        } catch (const Cancelled&) {
            stopped = true;
            state = RowState::Ready;
        } catch (const ToolError& e) {
            state = RowState::Failed;
            // A damaged file system stops the job here: going on to the next game would only write more to it.
            damaged = saysFileSystemDamaged(e);
            damagedData = dynamic_cast<const DamagedData*>(&e) != nullptr;
            result.message = damaged ? std::string(e.what()) + ". " + damageAdvice(e) : withNextStep(e.what());
            logLine(copy.name + ": " + result.message);
        } catch (const std::bad_alloc&) {
            state = RowState::Failed;
            result.message = _memoryLimited ? uiText(TextId::m_there_isn_t_enough_memory_for_this_one_here_hold_r_while_start) : notEnoughMemory();
            logLine(copy.name + ": " + result.message);
            if (std::string note = memoryNote(); !note.empty())
                logLine(note);
        } catch (const std::exception& e) {
            // Whatever it was, it's this game that couldn't be done, and the rest still get their turn, and their results.
            state = RowState::Failed;
            result.message = withNextStep(std::string(Unexpected) + e.what());
            logLine(copy.name + ": " + result.message);
        }
        if (state == RowState::Failed) {
            problemFound("failed-job", result.message);
            sendWaitingProblems();
        }

        savedFile = savedFile || (state == RowState::Done && !leftOut && !goesOnConsole(copy));

        // However it went, what's on the disks is different now, and a game with DLC may have got part of the way.
        i64 nowBytes = -1;
        try {
            updateFreeSpace();
            if (_console && frees && state != RowState::Done)
                nowBytes = _console->describe(copy.application).totalBytes();
        } catch (const ToolError&) {
        }

        sys::Lock lock(_mutex);
        Row* found = findLocked(key);
        bool partly = nowBytes >= 0 && nowBytes != copy.now;
        if (found) {
            found->state = stopped || leftOut ? RowState::Ready : state;
            // Done, its failure is forgotten (below), and so is what a damaged DLC took. Stopped or left out, the failure is still remembered and
            // comes back when the list is looked through again, so the mark stays for it.
            if (found->state == RowState::Done)
                found->lostTick = false;
            if (partly) {
                found->now = nowBytes;
                _listChanged = true;
            }
            // Done now, it isn't remembered as damaged any more.
            if (state == RowState::Done && _cache.erase(cacheKey(*found) + OneFileFailure) + _cache.erase(dlcFailureKeyLocked(*found)) > 0)
                saveCacheSoonLocked();
            if (leftOut) {
                judgeLocked(*found, convertOptions());
            } else if (state == RowState::Failed) {
                found->message = result.message;
                // A game that can't be done at all loses its tick. Anything else, such as a full or busy card, may go another way, so it stays
                // ticked for X to try again. A damaged DLC that stops its game's file can be left out by turning Game and DLC in one file off,
                // so what the game had on the list, rather than for doing just this game, is kept for that. A failure that may pass leaves an
                // earlier mark as it is.
                bool cant = cantBeUsed(result.message);
                auto lent = _savedTicks.find(found->key);
                if (cant) {
                    found->lostTick = result.message.rfind("Its DLC", 0) == 0 && ((lent != _savedTicks.end() ? lent->second.first : found->ticked) || found->lostTick);
                    found->ticked = false;
                }
                // A game still waiting for its first look when the list became the person's, which the job took, keeps the tick it failed
                // with as theirs, as any game whose job failed on a list that's theirs does, whether or not that look came first.
                if (found->yoursAfterLook) {
                    found->yoursAfterLook = false;
                    found->yours = true;
                }
                // Saved in one file with its DLC, or with the other DLC of a game that isn't there, a file found damaged would only be written
                // and thrown away again each time this opens, so that's remembered. So is the file of a DLC with none of its own, made with
                // the setting off. Trouble with the card, the room, memory or a PC may go another way next time.
                const auto reason = plainReasonId(result.message);
                bool oneFile = _settings.dlcInGameFile && !found->dlcFiles.empty();
                bool dlcApart = !_settings.dlcInGameFile && !found->dlcWithoutFile.empty();
                if (found->tab == TabFiles && (oneFile || dlcApart) && !goesOnConsole(copy) &&
                    (reason == TextId::m_a_dlc_is_damaged_get_it_again_or_turn_off_game_and_dlc_in_one ||
                     reason == TextId::m_damaged_dump_or_download_it_again)) {
                    _cache[oneFile ? cacheKey(*found) + OneFileFailure : dlcFailureKeyLocked(*found)] = RememberedFailure + result.message;
                    saveCacheSoonLocked();
                }
            } else if (state == RowState::Done && copy.tab == TabInstalled && !frees) {
                // An NSP saved of an installed game leaves the game as it was: it isn't compressed, and isn't done. The NSP is then on
                // Game files, compressed and ready to install, which it wouldn't be if this game counted as compressed.
                found->state = RowState::Ready;
                found->ticked = false;
                found->byHand = true;
                // Done by the job, it isn't ticked again when the ticks from before doing just this game are put back.
                _savedTicks.erase(found->key);
                found->notes.push_back("An NSP of it, compressed, has been saved in " + nspFolder() + uiText(TextId::m_it_s_on_game_files_to_install));
            } else if (state == RowState::Done) {
                found->ticked = false;
                found->byHand = false;
                found->belowMinimum.clear();
                // Back to what the game came to before it was ever compressed, for a copy an older version made.
                found->freed = frees ? result.before - result.after + (copy.hasEstimate ? copy.estimate.freedBytes : 0) : 0;
            }
            // Its game files are judged by how it's installed, which may just have changed: a compressed one is done once the game is
            // installed compressed, and stayed ticked to be installed until the app was opened again.
            if (found->tab == TabInstalled)
                judgeFilesOfLocked(found->application);
        }
        // A game left out wasn't touched, so it freed nothing: counted, it went down as freed in full.
        if (frees && ((state == RowState::Done && !leftOut) || partly))
            _jobFreed += result.before - (partly ? nowBytes : result.after);
        if (!stopped) {
            result.state = leftOut ? RowState::Ready : state;
            if (leftOut)
                result.outcome = uiText(TextId::m_left_out);
            else if (state == RowState::Done)
                result.outcome = frees || goesOnConsole(copy) ? uiFormat(TextId::m_now_s, {{"arg1", uiArg(formatSize(result.after).c_str())}}) : uiFormat(TextId::m_saved_as_s, {{"arg1", uiArg(formatSize(result.after).c_str())}});
            else
                result.outcome = partly ? uiText(TextId::m_partly_done) : uiText(TextId::m_not_changed);
            _results.push_back(result);
            endGameLocked();
        }
        _dirty = true;
        if (stopped || damaged)
            break;
    }

    if (_rescanInstalled.exchange(false))
        _scanned[TabInstalled] = false;
    // What's been saved belongs on the list of game files. Only it needs opening: going through every folder again for it took a while.
    if (savedFile)
        addSavedFiles();
    closeOpenJob();

    std::string detail = compressSummary(sys::now() - started);
    if (!lowBattery.empty())
        detail = lowBattery + " " + detail;
    // Nothing more is deleted from a damaged file system either: what it frees may be in use.
    if (_settings.deleteInstalled && !installed.empty() && !damaged) {
        deleteInstalledFiles(installed, detail);
    } else if (!_settings.deleteAsked && !installed.empty() && !damaged) {
        // Kept, the files are asked about the once, over what came of it.
        sys::Lock lock(_mutex);
        _installedKept = installed;
    }
    saveList();
    bool anyFailed = false, anyFinished = false;
    {
        sys::Lock lock(_mutex);
        for (auto& r : _results) {
            anyFailed = anyFailed || r.state == RowState::Failed;
            anyFinished = anyFinished || r.state == RowState::Done;
        }
        if (_cacheChanged)
            saveCacheLocked();
        // What's been done goes out of the way, and the next thing worth doing is what's in front of whoever comes back to the list.
        sortRowsLocked();
        if (anyFinished) {
            _focus[_tab] = 0;
            _scroll[_tab] = 0;
        }
    }
    try {
        updateFreeSpace();
    } catch (const ToolError&) {
    }
    finishJob(damaged ? damageTitle(damagedData) : stopped ? uiText(TextId::m_stopped) : anyFailed ? uiText(TextId::m_finished_with_problems) : uiText(TextId::m_finished), detail);
}

/// How it went, in a sentence.
std::string App::compressSummary(double seconds) {
    int finished = 0, failed = 0, left = 0, notWorthIt = 0;
    i64 freed;
    {
        sys::Lock lock(_mutex);
        for (auto& r : _results) {
            if (r.state == RowState::Done) {
                finished++;
            } else if (r.state == RowState::Failed) {
                failed++;
            } else {
                left++;
                notWorthIt += r.notWorthIt ? 1 : 0;
            }
        }
        freed = _jobFreed;
    }
    std::string detail = finished == 1 ? uiFormat(TextId::m_1_game_s, {{"arg1", uiArg(verbed())}}) : uiFormat(TextId::m_d_games_s, {{"arg1", uiArg(finished)} , {"arg2", uiArg(verbed())}});
    // Each says why on its own line: below the minimum, or nothing to gain at all.
    if (left > 0)
        detail += notWorthIt == left ? format(", %d left out as not worth it", left) : format(", %d left as %s", left, left == 1 ? "it was" : "they were");
    if (failed > 0)
        detail += uiFormat(TextId::m_d_couldn_t_be_done, {{"arg1", uiArg(failed)}});
    if (freed > 0)
        detail += uiFormat(TextId::m_s_freed, {{"arg1", uiArg(formatSize(freed).c_str())}});
    detail += format(" in %s.", formatElapsed(seconds).c_str());
    return detail;
}

/// Reads all of a game a first look can't vouch for, writing nothing, and keeps what it comes to, judged again by it. True if that leaves it
/// out, with the reason.
bool App::measureBeforeAnything(const Row& row, ResultLine& result) {
    ConvertOptions options = convertOptions();
    SizeEstimate estimate = measureRow(row);
    logLine(uiFormat(TextId::m_measured_s_s_now_s_after_give_or_take_s, {{"arg1", uiArg(row.name.c_str())} , {"arg2", uiArg(formatSize(estimate.inputBytes).c_str())} , {"arg3", uiArg(formatSize(estimate.outputBytes).c_str())} , {"arg4", uiArg(formatSize(estimate.marginBytes).c_str())}}));
    Row judged = row;
    judged.state = RowState::Ready;
    judged.hasEstimate = true;
    judged.estimate = estimate;
    sys::Lock lock(_mutex);
    if (Row* found = findLocked(row.key)) {
        found->hasEstimate = true;
        found->estimate = estimate;
        found->measureAgain = false;
        rememberEstimateLocked(*found);
        judgeLocked(*found, options);
    }
    judgeLocked(judged, options);
    if (judged.belowMinimum.empty())
        return false;
    result.message = judged.belowMinimum;
    result.notWorthIt = judged.underMinimum;
    return true;
}

void App::compressOne(const Row& row, ResultLine& result, bool& leftOut) {
    ConvertOptions options = convertOptions();
    // What it may keep of a solid NSZ in memory comes first: the new copy holds less of itself in memory, rather than leave that no room.
    if (row.solidBytes > 0)
        options.holdInMemory = std::max<i64>(options.holdInMemory - std::min(row.solidBytes, solidMemory()), 0);
    checkStop();

    // Installing something that's already compressed only takes copying it across.
    if (row.tab != TabInstalled && goesOnConsole(row))
        options.keepCompressed = true;

    // A title nobody has analyzed yet gets its answer now, so the time doesn't go on one that gains too little.
    SizeEstimate estimate = row.estimate;
    if (!row.hasEstimate) {
        estimate = estimateRow(row);
        sys::Lock lock(_mutex);
        // Now it's known to be compressed already, the screen says it's only being copied across.
        if (estimate.alreadyCompressed && options.keepCompressed) {
            for (auto& step : _jobSteps)
                step = step == StepCompress ? StepCopy : step;
        }
        if (Row* found = findLocked(row.key)) {
            found->hasEstimate = true;
            found->estimate = estimate;
            rememberEstimateLocked(*found);
        }
    }
    // An installed game compressed already by this version, or with no game data to compress, has nothing to gain, whoever ticked it, as
    // on the other versions. One its developer compressed is made again like any other game, ticked by hand, as it's never ticked by itself.
    if (std::string why = options.compress ? nothingToGainReason(row, estimate) : ""; !why.empty()) {
        leftOut = true;
        result.message = why;
        return;
    }
    // Asking for it to be installed is asking for it to be installed, whatever it would gain. One its developer or another tool compressed is
    // made again only when it's ticked by hand, whoever's list it's on, as its updates would then need the original game. It's never ticked by
    // itself, but an installed game is only known to be one once it's analyzed.
    if (!row.byHand && !_installNow && options.compress && !options.keepCompressed && estimate.byMakers && !estimate.alreadyCompressed) {
        leftOut = true;
        result.message = UpdatesNeedOriginal;
        return;
    }
    // One a first look can't vouch for is read in full first, and one whose tick is the person's is done whatever it saves.
    if (!row.chosen() && !_installNow) {
        Row judged = row;
        // As it was on the list. Marked as being worked on, a compressed game file didn't count as compressed, and so not as one to install:
        // every ticked one was left out as already compressed.
        judged.state = RowState::Ready;
        judged.hasEstimate = true;
        judged.estimate = estimate;
        {
            sys::Lock lock(_mutex);
            judgeLocked(judged, options);
        }
        // One a first look can't vouch for is read in full first, writing nothing, and done if that finds it's worth it. One that reading in
        // full can need a temporary copy on the SD card for goes by its first look, rather than have that copy written twice.
        if (judged.notSure && temporaryCopy(row) == 0) {
            if (measureBeforeAnything(row, result)) {
                leftOut = true;
                return;
            }
            sys::Lock lock(_mutex);
            if (Row* found = findLocked(row.key))
                estimate = found->estimate;
        } else if (!judged.notSure && !judged.belowMinimum.empty()) {
            leftOut = true;
            result.message = judged.belowMinimum;
            result.notWorthIt = judged.underMinimum;
            return;
        }
    }

    if (row.tab == TabInstalled)
        compressInstalled(row, estimate, options, result);
    else if (!row.extracted.empty())
        buildExtracted(row, estimate, options, result);
    else
        compressFiles(row, estimate, options, result);
}

/// A little over what a file is expected to come to, which decides what kind of file it gets: on a FAT32 card, one of 4 GB or more has to be
/// split. The estimate is for the whole row, a game with its update and DLC, so a file gets the share of it of the titles that go into it, one
/// or several, and never less than they come to now, as a DLC can compress less than the game does.
static i64 sizeHintFor(const SizeEstimate& estimate, i64 titleBytes) {
    i64 expected = estimate.outputBytes + estimate.marginBytes;
    if (estimate.inputBytes > 0 && titleBytes > 0)
        expected = std::max(titleBytes, (i64)((double)titleBytes * (double)expected / (double)estimate.inputBytes));
    return expected + expected / 16;
}

/// Where a file the app saves goes: the name given if nothing's there, or else the same with " (2)", " (3)" and on before ".nsp", as the PC
/// versions do. What's there already is somebody's, and may well be what this is being made from, such as an original game named the way this
/// names what it makes. A card that won't say whether a name is free stops it there, rather than anything being written over.
static std::string freeOutputPath(const std::string& folder, const std::string& fileName) {
    constexpr int MostCopies = 999;
    size_t dot = fileName.rfind('.');
    std::string stem = dot == std::string::npos ? fileName : fileName.substr(0, dot);
    std::string extension = dot == std::string::npos ? std::string() : fileName.substr(dot);
    for (int copy = 1; copy <= MostCopies; copy++) {
        std::string path = joinPath(folder, copy == 1 ? fileName : format("%s (%d)%s", stem.c_str(), copy, extension.c_str()));
        switch (sys::presence(path)) {
            case sys::Presence::Missing:
                return path;
            case sys::Presence::There:
                break;
            case sys::Presence::CantTell:
                throw ToolError(uiText(TextId::m_couldn_t_tell_whether) + path + uiText(TextId::m_is_there_already_so_nothing_was_saved_over_it_try_again_in_a_m));
        }
    }
    throw ToolError(uiFormat(TextId::m_s_has_d_files_called_s_already_with_a_number_after_it_delete_s, {{"arg1", uiArg(folder.c_str())} , {"arg2", uiArg(MostCopies)} , {"arg3", uiArg(stem.c_str())}}));
}

void App::compressInstalled(const Row& row, const SizeEstimate& estimate, const ConvertOptions& options, ResultLine& result) {
    if (!replacesInstalled()) {
        needRoomIn(nspFolder(), estimate.outputBytes + estimate.marginBytes);
        auto loaded = loadGame(row.application);
        std::vector<const TitleJob*> jobs;
        for (auto& job : loaded->set->jobs)
            jobs.push_back(&job);
        // All of an installed game is saved, whatever of it is compressed already, as before.
        saveNsps(jobs, *loaded->set, estimate, options, false, false, {}, result);
        return;
    }

    needRoom(row.storage, estimate.outputBytes);
    // A title at a time, reading the console afresh each time, as the last one will have changed what's there.
    Replacer replacing = replacer();
    std::set<u64> done;
    // Whether the game stays as it is, from what it was before anything was replaced, as its estimate had it.
    bool gameKept = false, judged = false;
    while (true) {
        auto loaded = loadGame(row.application);
        // The list may have been put together before it was known which game this app runs through, or which is open.
        if (!loaded->game.blocked.empty())
            throw ToolError(loaded->game.blocked);
        const TitleJob* job = nullptr;
        for (auto& candidate : loaded->set->jobs) {
            if (!done.count(candidate.main->meta.titleId)) {
                job = &candidate;
                break;
            }
        }
        if (!job)
            break;
        for (auto& candidate : loaded->set->jobs)
            gameKept = gameKept || (!judged && candidate.isBaseGame() && staysAsItIs(candidate, options, false, false));
        judged = true;
        done.insert(job->main->meta.titleId);
        // A DLC compressing wouldn't change, as it's only a few bytes, or compressed already beside a game that stays as it is, or this tool
        // compressed it, stays as it is rather than be swapped for the same. A DLC installed without its game is never compressed (rowFor).
        if (!job->isBaseGame() && (staysAsItIs(*job, options, gameKept, false) || ownDlcStays(*job, options)))
            continue;
        replacing.run(loaded->game, *job, options, _keyset);
    }
    InstalledGame now = _console->describe(row.application);
    result.after = now.totalBytes();

    // It's now what it is, and there's no need to go looking on the next start to find that out.
    sys::Lock lock(_mutex);
    if (Row* found = findLocked(row.key)) {
        applyContents(*found, now);
        found->estimate = SizeEstimate{result.after, result.after, 0, 0, 0, options.compress};
        found->estimate.wasCompressed = options.compress;
        // What compressing it has freed, which the copy goes on saying for as long as it's installed: what this freed, and for a copy an older
        // version made, what that had freed already, so it goes back to what the game came to before it was ever compressed.
        found->estimate.freedBytes = options.compress ? std::max<i64>(result.before - result.after + estimate.freedBytes, 0) : 0;
        found->hasEstimate = true;
        rememberEstimateLocked(*found);
        _listChanged = true;
    }
}

void App::buildExtracted(const Row& row, const SizeEstimate& estimate, const ConvertOptions& options, ResultLine& result) {
    ExtractedGame game = openExtracted(row.extracted);
    if (goesOnConsole(row)) {
        needRoom(installTarget(), estimate.outputBytes);
        InstalledGame there = whatsInstalled(row.application, game.version, true, game.titleId);
        result.after = replacer().run(there, game, options, _keyset, installTarget()).after;
        _rescanInstalled = true;
        return;
    }
    std::string folder = nspFolder();
    needRoomIn(folder, estimate.outputBytes + estimate.marginBytes);
    // Beside where it was extracted from, the game it came from may well be, under this very name.
    std::string path = freeOutputPath(folder, game.outputFileName(options));
    NspOutput nsp(path, game.contentCount(), sizeHintFor(estimate, game.inputBytes));
    TitleConverter(options, _keyset).build(game, nsp);
    result.after = nsp.outputBytes();
    logLine("Saved " + path);
    noteSaved(path);
}

/// The game first and then each of its DLC.
void App::compressFiles(const Row& row, const SizeEstimate& estimate, const ConvertOptions& options, ResultLine& result) {
    OpenedJobs opened = openJobs(row);
    bool installing = goesOnConsole(row);
    const Storage target = row.isHandoff() ? row.storage : installTarget();
    std::string folder = nspFolder();
    // A temporary copy of a solid NSZ goes on the SD card, beside the new copy if that's where it goes too.
    i64 copy = temporaryCopy(row);
    bool besideIt = installing ? target == Storage::Sd : onTheSdCard(folder);
    if (installing)
        needRoom(target, estimate.outputBytes, besideIt ? copy : 0);
    else
        needRoomIn(folder, savingNeeds(row, estimate), besideIt ? copy : 0);
    if (copy > 0 && !besideIt)
        needRoom(Storage::Sd, 0, copy);
    if (!installing) {
        saveNsps(opened.jobs, *opened.set, estimate, options, true, row.dlcNotInFile, row.dlcWithoutFile, result);
        return;
    }
    for (const TitleJob* job : opened.jobs) {
        checkStop();
        u32 version = job->update ? job->update->meta.version : job->main->meta.version;
        InstalledGame game = whatsInstalled(row.application, version, job->isBaseGame(), job->main->meta.titleId);
        result.after += replacer().run(game, *job, options, _keyset, target).after;
        _rescanInstalled = true;
    }
}

/// A game and its DLC saved as NSPs, as on the PC. With Game and DLC in one file on, the game's new file holds its DLC too, after it in title ID
/// order, and DLC without their game go together into one file, named after the first. Off, each DLC gets a file of its own. Once the game's
/// file is made, none of its DLC is left out, apart from one this tool compressed before with the setting off, which is a file of its own
/// already. For game files (leaveCompressed), what's already compressed otherwise stays where it is, as it is, unless their file is made again
/// to hold all of them (remake), or it's a DLC with no file of its own (needFile), and a file of DLC without their game holds all of them once
/// any of them is made.
void App::saveNsps(const std::vector<const TitleJob*>& jobs, const TitleSet& set, const SizeEstimate& estimate, const ConvertOptions& options, bool leaveCompressed,
                   bool remake, const std::vector<u64>& needFile, ResultLine& result) {
    auto gameAt = std::find_if(jobs.begin(), jobs.end(), [](const TitleJob* job) { return job->isBaseGame(); });
    const TitleJob* game = gameAt == jobs.end() ? nullptr : *gameAt;
    // As its estimate had it (staysAsItIs): the game's copy stays when making it again gains nothing, or it's only made again to give a DLC a
    // file of its own, and its DLC go with it then. So do DLC one file holds together.
    bool gameKept = game && (staysAsItIs(*game, options, false, false) || !needFile.empty()), held = !game && heldTogether(jobs, options);
    auto asItWas = [&](const TitleJob* job) {
        return leaveCompressed && !remake && (job == game ? gameKept : staysAsItIs(*job, options, gameKept, held)) &&
               std::find(needFile.begin(), needFile.end(), job->main->meta.titleId) == needFile.end();
    };
    bool gameMade = game && !asItWas(game);
    std::vector<const TitleJob*> dlc;
    for (const TitleJob* job : jobs) {
        if (job != game)
            dlc.push_back(job);
    }
    std::sort(dlc.begin(), dlc.end(), [](const TitleJob* a, const TitleJob* b) { return a->main->meta.titleId < b->main->meta.titleId; });
    if (remake && game)
        logLine("Its DLC isn't in its file, so the game's file is made again with it");
    // Each file to make, with the titles that go into it. The game's file, or with no game, one file of its DLC.
    bool together = options.dlcInGameFile && (gameMade || !game);
    bool anyMade = gameMade || std::any_of(dlc.begin(), dlc.end(), [&](const TitleJob* job) { return !asItWas(job); });
    std::vector<std::vector<const TitleJob*>> files;
    if (gameMade)
        files.push_back({game});
    else if (game)
        result.after += game->inputBytes;
    for (const TitleJob* job : dlc) {
        bool asItIs = gameMade ? leaveCompressed && options.compress && !options.dlcInGameFile && isMadeByThisTool(*job) : together ? !anyMade : asItWas(job);
        if (asItIs) {
            result.after += job->inputBytes;
        } else if (together) {
            if (files.empty())
                files.emplace_back();
            files[0].push_back(job);
        } else {
            files.push_back({job});
        }
    }

    std::string folder = nspFolder();
    for (auto& titles : files) {
        checkStop();
        int contents = 0;
        i64 bytes = 0;
        for (const TitleJob* title : titles) {
            contents += (int)title->contents.size();
            bytes += title->inputBytes;
        }
        std::string path = freeOutputPath(folder, outputFileName(*titles[0], set, options, (int)titles.size() - 1));
        NspOutput nsp(path, contents, sizeHintFor(estimate, bytes), false, (int)titles.size());
        TitleConverter converter(options, _keyset);
        converter.run(*titles[0], nsp);
        for (size_t i = 1; i < titles.size(); i++) {
            try {
                converter.run(*titles[i], nsp);
            } catch (const DamagedFileSystem&) {
                throw;
            } catch (const ToolError& e) {
                // The game's file fails with it, so the message names the DLC, and for game files the file it's in.
                std::string which = format("Its DLC %016llX", (unsigned long long)titles[i]->main->meta.titleId);
                if (leaveCompressed)
                    which += " in '" + fileNameOf(titles[i]->main->archive->path()) + "'";
                throw ToolError(which + ": " + e.what());
            }
        }
        result.after += nsp.outputBytes();
        logLine("Saved " + path);
        noteSaved(path);
    }
}

/// For the games with an update in the files a job installed, the newest version the console has installed, on the SD card or in its own
/// storage, read as the files are decided on. That's the update's, or the game's own where this app made one copy of the game with its
/// update. A game gone since, one played from its game card, or one with only its DLC installed has none there, and a part the console
/// won't answer about isn't counted, so the file stays.
std::map<u64, u32> App::updatesOnConsole(const std::vector<std::string>& installed) {
    if (!_console)
        return {};
    std::set<u64> games;
    {
        sys::Lock lock(_mutex);
        for (auto& row : _rows) {
            if (std::find(installed.begin(), installed.end(), row.key) == installed.end())
                continue;
            std::vector<std::string> files{row.mainFile, row.updateFile};
            files.insert(files.end(), row.dlcFiles.begin(), row.dlcFiles.end());
            for (auto& path : files) {
                auto known = _fileIndex.find(path);
                if (known == _fileIndex.end())
                    continue;
                for (auto& title : known->second.titles) {
                    if (title.type == Cnmt::MetaPatch)
                        games.insert(title.linked);
                }
            }
        }
    }
    // Read outside the lock, as the console can take its time.
    std::map<u64, u32> updates;
    for (u64 game : games) {
        try {
            for (auto& meta : _console->describe(game).metas) {
                // A base marked Compacted is cut down and won't start without its update, so it doesn't stand in for that update.
                bool gameOrUpdate = meta.key.type == Cnmt::MetaPatch || (meta.key.type == Cnmt::MetaApplication && !(meta.attributes & Cnmt::AttributeCompacted));
                if (gameOrUpdate && (meta.storage == Storage::Sd || meta.storage == Storage::Nand))
                    updates[game] = std::max(updates[game], meta.key.version);
            }
        } catch (const ToolError& e) {
            logLine(format("Files holding updates for %016llx stay, as the console didn't say what's installed: %s", (unsigned long long)game, e.what()));
        }
    }
    return updates;
}

/// The files a job installed everything in, which can go: one with anything in it not installed yet stays.
std::set<std::string> App::installedFilesLocked(const std::vector<std::string>& installed, bool say, const std::map<u64, u32>& updates) {
    std::set<std::string> paths;
    std::vector<const Row*> done;
    std::set<std::string> candidates;
    for (auto& row : _rows) {
        if (std::find(installed.begin(), installed.end(), row.key) == installed.end())
            continue;
        done.push_back(&row);
        candidates.insert(row.mainFile);
        if (!row.updateFile.empty())
            candidates.insert(row.updateFile);
        candidates.insert(row.dlcFiles.begin(), row.dlcFiles.end());
    }
    // A file can hold the updates of several games, and each is only installed with its own game.
    auto covers = [](const Row* row, const std::string& path, const IndexedTitle& title) {
        if (row->mainFile == path && row->titleId == title.id)
            return true;
        for (size_t i = 0; i < row->dlcFiles.size(); i++) {
            if (row->dlcFiles[i] == path && row->dlcIds[i] == title.id)
                return true;
        }
        return false;
    };
    // An update is in once the console has its game's update at its version or newer, whoever installed it.
    auto updateIn = [&](const IndexedTitle& title) {
        auto on = updates.find(title.linked);
        return on != updates.end() && on->second >= title.version;
    };
    for (auto& path : candidates) {
        auto known = _fileIndex.find(path);
        bool allDone = known != _fileIndex.end() && std::all_of(known->second.titles.begin(), known->second.titles.end(), [&](const IndexedTitle& title) {
            return title.type == Cnmt::MetaPatch ? updateIn(title) : std::any_of(done.begin(), done.end(), [&](const Row* row) { return covers(row, path, title); });
        });
        if (allDone)
            paths.insert(path);
        else if (say)
            logLine("Kept " + path + ": other titles in it haven't been installed");
    }
    return paths;
}

/// A file goes once everything in it has gone onto the console, and not before.
void App::deleteInstalledFiles(const std::vector<std::string>& installed, std::string& detail) {
    // A file that's still open can't be deleted.
    closeOpenJob();

    std::map<u64, u32> updates = updatesOnConsole(installed);
    std::set<std::string> paths;
    {
        sys::Lock lock(_mutex);
        paths = installedFilesLocked(installed, true, updates);
        for (auto& row : _rows) {
            if (row.tab == TabFiles && row.extracted.empty())
                row.ready = false;
        }
    }
    forgetFileScan();

    int deleted = 0;
    std::set<std::string> gone;
    for (auto& path : paths) {
        if (sys::removeFile(path)) {
            deleted++;
            gone.insert(path);
            logLine("Deleted " + path);
        } else {
            logLine("Couldn't delete " + path);
        }
    }
    sys::commit(nspFolder());
    // Deleted as the person asked, a game whose files are all gone is off Game files, as one they delete is (remove), rather than off it for now.
    {
        sys::Lock lock(_mutex);
        auto allGone = [&](const Row& row) {
            if (row.tab != TabFiles || !row.extracted.empty())
                return false;
            std::vector<std::string> files{row.mainFile, row.updateFile};
            files.insert(files.end(), row.dlcFiles.begin(), row.dlcFiles.end());
            bool any = false;
            for (auto& file : files) {
                if (file.empty())
                    continue;
                if (!gone.count(file))
                    return false;
                any = true;
            }
            return any;
        };
        // So is a game this job installed whose own file is gone, or that was only an update, though a file of it stays for another game's sake.
        auto installedHere = [&](const Row& row) {
            return row.tab == TabFiles && row.extracted.empty() && std::find(installed.begin(), installed.end(), row.key) != installed.end() &&
                   (row.mainFile.empty() || gone.count(row.mainFile) > 0);
        };
        _rows.erase(std::remove_if(_rows.begin(), _rows.end(), [&](const Row& row) { return allGone(row) || installedHere(row); }), _rows.end());
        for (auto& path : gone)
            _fileIndex.erase(path);
        _fileIndexChanged = _fileIndexChanged || !gone.empty();
        _listChanged = true;
        _dirty = true;
    }
    if (deleted > 0)
        detail += deleted == 1 ? " 1 file deleted." : format(" %d files deleted.", deleted);
}

/// Asked the once, over what came of the first job that installed files and kept them: deleting them frees what they take, and it can be
/// done by itself from then on. Files on a PC aren't this app's to delete.
void App::offerToDeleteInstalled() {
    std::vector<std::string> installed;
    std::set<std::string> paths;
    {
        sys::Lock lock(_mutex);
        installed.swap(_installedKept);
        if (installed.empty() || _settings.deleteInstalled || _settings.deleteAsked)
            return;
    }
    std::map<u64, u32> updates = updatesOnConsole(installed);
    // The original game's file of a game just made one with its update, which a later update may need, as the question before the job said.
    bool original = false;
    {
        sys::Lock lock(_mutex);
        for (auto& path : installedFilesLocked(installed, false, updates)) {
            if (!remote::isRemote(path))
                paths.insert(path);
        }
        for (auto& row : _rows)
            original = original || (row.hasUpdate && !row.overInstalled && !row.mainFile.empty() && paths.count(row.mainFile) > 0 &&
                                    std::find(installed.begin(), installed.end(), row.key) != installed.end());
    }
    _settings.deleteAsked = true;
    saveSettings();
    i64 bytes = 0;
    for (auto& path : paths)
        bytes += std::max<i64>(sys::fileSize(path), 0);
    if (paths.empty() || bytes <= 0)
        return;
    bool one = paths.size() == 1;
    auto dialog = std::make_unique<Dialog>();
    dialog->title = one ? uiText(TextId::m_delete_the_installed_file) : uiFormat(TextId::m_delete_the_d_installed_files, {{"arg1", uiArg((int)paths.size())}});
    dialog->paragraphs.push_back(uiFormat(TextId::m_dialog_delete_installed_source, {{"size", uiArg(formatSize(bytes))}}));
    if (original)
        dialog->paragraphs.push_back(uiText(TextId::m_keep_original_for_later_updates));
    dialog->paragraphs.push_back(uiText(TextId::m_once_a_file_is_installed_in_settings_can_do_this_by_itself));
    auto remove = [this, installed](bool always) {
        if (always) {
            _settings.deleteInstalled = true;
            saveSettings();
        }
        std::string detail;
        {
            sys::Lock lock(_mutex);
            detail = _resultsDetail;
        }
        deleteInstalledFiles(installed, detail);
        sys::Lock lock(_mutex);
        _resultsDetail = detail;
        _dirty = true;
    };
    dialog->choices.push_back({one ? uiText(TextId::m_delete_it) : uiText(TextId::m_delete_them), [remove] { remove(false); }});
    dialog->choices.push_back({uiText(TextId::m_always_delete), [remove] { remove(true); }});
    dialog->choices.push_back({one ? uiText(TextId::m_keep_it) : uiText(TextId::m_keep_them), nullptr});
    dialog->cancelChoice = 2;
    // It comes up over what came of it, where A goes back to the list, so A out of habit keeps them.
    dialog->focus = 2;
    _dialog = std::move(dialog);
    _dirty = true;
}

// -------------------------------------------------------------------------------------------------------------------
// Extracting, checking and removing

App::ResultLine App::resultFor(const Row& row) {
    ResultLine result;
    result.key = row.key;
    result.name = row.name;
    result.before = row.now;
    result.icon = row.icon;
    result.tile = row.tile;
    return result;
}

/// Each game in turn, for what doesn't need anything more than doing something to it and saying how that went.
void App::workThrough(const std::vector<std::string>& keys, const char* whenItFails, const std::function<void(const Row&, ResultLine&)>& work,
                      const std::function<std::string(int, double)>& summary, bool writesALot) {
    double started = sys::now();
    bool stopped = false, damaged = false, damagedData = false;
    int failed = 0;
    std::string lowBattery;
    for (auto& key : keys) {
        if (_stopAfterGame || damaged) {
            stopped = true;
            break;
        }
        lowBattery = writesALot ? batteryTooLow() : std::string();
        if (!lowBattery.empty()) {
            logLine(lowBattery);
            stopped = true;
            break;
        }
        Row copy;
        {
            sys::Lock lock(_mutex);
            _jobIndex++;
            Row* found = findLocked(key);
            if (!found)
                continue;
            copy = *found;
        }
        startGame(copy, {});
        ResultLine result = resultFor(copy);
        auto fail = [&](const std::string& why) {
            failed++;
            result.state = RowState::Failed;
            result.outcome = whenItFails;
            result.message = why;
            logLine(copy.name + ": " + why);
        };
        try {
            result.state = RowState::Done;
            work(copy, result);
        } catch (const Cancelled&) {
            stopped = true;
        } catch (const ToolError& e) {
            // A damaged file system stops it here, as going on would only write more to it.
            damaged = saysFileSystemDamaged(e);
            damagedData = dynamic_cast<const DamagedData*>(&e) != nullptr;
            fail(damaged ? std::string(e.what()) + ". " + damageAdvice(e) : std::string(e.what()));
        } catch (const std::bad_alloc&) {
            if (std::string note = memoryNote(); !note.empty())
                logLine(note);
            fail(notEnoughMemory());
        } catch (const std::exception& e) {
            fail(std::string(Unexpected) + e.what());
        }
        if (stopped)
            break;
        sys::Lock lock(_mutex);
        _results.push_back(result);
        endGameLocked();
    }
    std::string detail = summary(failed, sys::now() - started);
    finishJob(damaged ? damageTitle(damagedData) : stopped ? uiText(TextId::m_stopped) : failed > 0 ? uiText(TextId::m_finished_with_problems) : uiText(TextId::m_finished),
              lowBattery.empty() ? detail : lowBattery + " " + detail);
}

/// What a game's work is done on: the titles of an installed game, or of the files of a game file's row with its DLC.
void App::forEachTitle(const Row& row, const std::function<void(const TitleJob&, const TitleSet&)>& work) {
    if (row.tab == TabInstalled) {
        auto loaded = loadGame(row.application);
        for (auto& job : loaded->set->jobs) {
            // It's gone through as it will be once its update is made part of it, which takes the update fitting it, rather than
            // seeming damaged when it doesn't.
            if (loaded->game.updateOverCopy)
                checkUpdateFits(job, true);
            work(job, *loaded->set);
        }
    } else {
        OpenedJobs opened = openJobs(row);
        for (auto* job : opened.jobs)
            work(*job, *opened.set);
    }
}

void App::extract(const std::vector<std::string>& keys) {
    std::string output = extractFolder();
    workThrough(keys, uiText(TextId::m_not_extracted), [&](const Row& row, ResultLine& result) {
        sys::makeDirectories(output);
        if (!sys::isDirectory(output))
            throw ToolError("The folder " + output + " can't be reached. If it's on a USB drive, is the drive plugged in?");
        i64 free = sys::freeSpace(output);
        i64 total = cardSizeFor(output), keep = roomToKeepOn(total);
        if (free < row.now + keep)
            throw ToolError(format("It needs at least %s free in %s, and there's %s%s", formatSize(row.now + keep).c_str(), output.c_str(), formatSize(free).c_str(),
                                   keptSaid(keep, total).c_str()));
        i64 bytes = 0;
        forEachTitle(row, [&](const TitleJob& job, const TitleSet& set) {
            // There's no use in doing it again over what's there, and half a game left behind would look like a whole one on the list.
            std::string folder = extractedFolderOf(job, set, output);
            if (ExtractedGame::isOne(folder))
                throw ToolError("It's already in " + folder + uiText(TextId::m_to_extract_it_again_delete_it_from_game_files_first_if_it_s_do));
            // Whatever's left of a folder that isn't a whole game is no use to anyone.
            sys::removeTree(folder);
            try {
                bytes += extractTitle(job, set, output).bytes;
            } catch (...) {
                sys::removeTree(folder);
                throw;
            }
        });
        result.outcome = uiFormat(TextId::m_s_extracted, {{"arg1", uiArg(formatSize(bytes).c_str())}});
        result.after = bytes;
        // Done by the job, the folder it's made comes onto Game files unticked, and isn't ticked by itself.
        Row folder;
        folder.tab = TabFiles;
        folder.application = row.application;
        folder.extracted = output;
        sys::Lock lock(_mutex);
        _heldTicks[gameOf(folder)] = HeldTick{false, true, false, false, false};
    }, [&](int, double seconds) { return uiFormat(TextId::m_extracted_to_s_in_s, {{"arg1", uiArg(output.c_str())} , {"arg2", uiArg(formatElapsed(seconds).c_str())}}); }, true);
    closeOpenJob();
    forgetFileScan();
}

void App::check(const std::vector<std::string>& keys) {
    std::string temp = _platform.dataFolder() + "/temp";
    workThrough(keys, uiText(TextId::m_there_s_a_problem), [&](const Row& row, ResultLine& result) {
        sys::makeDirectories(temp);
        forEachTitle(row, [&](const TitleJob& job, const TitleSet&) { checkTitle(job, temp); });
        result.outcome = uiText(TextId::m_it_s_whole);
    }, [&](int failed, double seconds) {
        std::string what = failed == 0 ? uiText(TextId::m_every_game_read_back_as_it_should) : failed == 1 ? uiText(TextId::m_one_game_didn_t_read_back_as_it_should) : uiFormat(TextId::m_d_games_didn_t_read_back_as_they_should, {{"arg1", uiArg(failed)}});
        return format("%s, in %s.", what.c_str(), formatElapsed(seconds).c_str());
    });
    closeOpenJob();
}

std::vector<std::pair<std::string, std::string>> App::renamePlan(const std::vector<std::string>& keys) {
    sys::Lock lock(_mutex);
    return renamePlanLocked(keys);
}

std::string App::copyNameLocked(const Row& row) {
    // A PC's files are the PC's to rename, an extracted game is a folder, and a game card's game isn't a file.
    if (row.tab != TabFiles || !row.extracted.empty() || row.overInstalled || row.mainFile.empty() || remote::isRemote(row.mainFile) || isCardPath(row.mainFile))
        return {};
    // File names gives NSPs' names, and an XCI, NSZ or XCZ renamed to one would say it's something it isn't.
    if (!endsWithNoCase(row.mainFile, ".nsp"))
        return {};
    auto file = _fileIndex.find(row.mainFile);
    if (file == _fileIndex.end())
        return {};
    const IndexedTitle* game = nullptr;
    int dlc = 0;
    for (auto& title : file->second.titles) {
        if (title.type == Cnmt::MetaApplication && title.id == row.titleId)
            game = &title;
        dlc += title.type == Cnmt::MetaAddOnContent && title.linked == row.titleId ? 1 : 0;
    }
    // This app's copy, by its headers or its mark, whatever it's called. An original keeps its name, and so does a game with no name. Only a copy
    // made compressing has a mark, so it was named with [LZ4] whatever compressing is set to now.
    if (!game || game->name.empty() || !(game->madeHere || game->mark.originalBytes > 0))
        return {};
    std::string name = fileNameForGame(game->name, game->id, game->version, dlc, true,
                                       NameParts{_settings.nameId, _settings.nameVersion, _settings.nameDlc, _settings.nameLz4, _settings.nameReadable}, game->displayVersion);
    return name == ".nsp" ? std::string() : name;
}

std::vector<std::pair<std::string, std::string>> App::renamePlanLocked(const std::vector<std::string>& keys) {
    std::vector<std::pair<std::string, std::string>> plan;
    for (auto& key : keys) {
        const Row* row = findLocked(key);
        std::string name = row ? copyNameLocked(*row) : std::string();
        if (name.empty())
            continue;
        // A name another file in the folder has, in whatever letters, as the card goes by names whatever their letters, goes on to " (2)" and on,
        // as far as what's known of the files says. A copy called so already keeps its name. Renaming asks the card itself.
        std::string folder = row->mainFile.substr(0, row->mainFile.find_last_of('/')), inFolder = folder + "/", stem = withoutExtension(name), to;
        auto known = [&](const std::string& path) {
            for (auto it = _fileIndex.lower_bound(inFolder); it != _fileIndex.end() && it->first.compare(0, inFolder.size(), inFolder) == 0; ++it) {
                if (equalsNoCase(it->first, path))
                    return true;
            }
            return false;
        };
        for (int copy = 1; copy <= 999 && to.empty(); copy++) {
            std::string candidate = joinPath(folder, copy == 1 ? name : format("%s (%d).nsp", stem.c_str(), copy));
            if (equalsNoCase(candidate, row->mainFile))
                break;
            if (!known(candidate))
                to = candidate;
        }
        if (!to.empty())
            plan.emplace_back(row->mainFile, to);
    }
    return plan;
}

/// Gives this app's copies the names File names gives them, each in its own folder (renamePlan). A name the card has a file of goes on to
/// " (2)" and on, as a saved file does, and that file is left as it is. What the card turns down, or won't say about, keeps its old name. The
/// list follows the new names, with what's known of each.
void App::rename(const std::vector<std::string>& keys) {
    bool renamed = false;
    workThrough(keys, "Not renamed", [&](const Row& row, ResultLine& result) {
        std::string name;
        {
            sys::Lock lock(_mutex);
            name = copyNameLocked(row);
        }
        if (name.empty()) {
            result.outcome = uiText(TextId::m_rename_already_named);
            return;
        }
        sink().progress("Renaming it", 0, 1, 0);
        // A file that's open can't be renamed.
        closeOpenJob();
        // The name File names gives it when the card says no file has it, in whatever letters, or with " (2)" and on, as a saved file is, and a
        // copy called so already keeps its name. What the card turns down, or won't say about, keeps its old name: that's for a moment, and what
        // the card said goes in the log.
        const std::string& from = row.mainFile;
        std::string folder = from.substr(0, from.find_last_of('/')), stem = withoutExtension(name), to;
        for (int copy = 1; copy <= 999 && to.empty(); copy++) {
            std::string candidate = joinPath(folder, copy == 1 ? name : format("%s (%d).nsp", stem.c_str(), copy));
            if (equalsNoCase(candidate, from))
                break;
            sys::Presence there = sys::presence(candidate);
            if (there == sys::Presence::CantTell) {
                logLine(row.name + ": the card wouldn't say whether " + candidate + " is there already");
                throw ToolError(uiText(TextId::m_the_sd_card_was_busy_try_again));
            }
            if (there == sys::Presence::Missing)
                to = candidate;
        }
        if (to.empty()) {
            result.outcome = uiText(TextId::m_rename_already_named);
            return;
        }
        try {
            // For the tests, the system saying the card's file system is damaged, as it does on a failing card.
            if (const char* test = getenv("HBP_TEST_PROBLEM"); test && std::string(test) == "damaged rename")
                throw DamagedFileSystem("Couldn't rename '" + from + "' (2002-4690)");
            sys::renameFile(from, to);
        } catch (const ToolError& e) {
            // A damaged file system goes on as it is, as it stops the job with what to do about it (workThrough).
            if (saysFileSystemDamaged(e))
                throw;
            // What came of it says why in a few plain words, as "The SD card was busy. Try again." for a refusal, and the card's own words go in
            // the log. What has no plain words is said as it is.
            std::string why = e.what();
            logLine(row.name + ": " + why);
            throw ToolError(plainReasonOrRaw(why));
        }
        logLine("Renamed " + from + " to " + fileNameOf(to));
        result.outcome = uiText(TextId::m_rename_done);
        renamed = true;
        sys::Lock lock(_mutex);
        auto entry = _fileIndex.find(from);
        if (entry != _fileIndex.end()) {
            IndexedFile moved = std::move(entry->second);
            _fileIndex.erase(entry);
            _fileIndex[to] = std::move(moved);
            _fileIndexChanged = true;
        }
        std::replace(_listedPaths.begin(), _listedPaths.end(), from, to);
        for (auto& each : _rows) {
            if (each.tab != TabFiles)
                continue;
            if (each.mainFile == from) {
                // Its key is where its file is, and what's known of it goes with it, ticks and answers too.
                std::string before = cacheKey(each);
                each.key = to + each.key.substr(from.size());
                each.mainFile = to;
                // Its one file found damaged too, or it would be written and thrown away again.
                for (const char* what : {"", OneFileFailure}) {
                    auto answer = _cache.find(before + what);
                    if (answer != _cache.end()) {
                        std::string kept = answer->second;
                        _cache.erase(answer);
                        _cache[cacheKey(each) + what] = kept;
                        saveCacheSoonLocked();
                    }
                }
            }
            if (each.updateFile == from)
                each.updateFile = to;
            std::replace(each.dlcFiles.begin(), each.dlcFiles.end(), from, to);
        }
        _dirty = true;
    }, [&](int failed, double seconds) { return failed == 0 ? uiFormat(TextId::m_done_in_s, {{"arg1", uiArg(formatElapsed(seconds).c_str())}}) : failed == 1 ? uiFormat(TextId::m_rename_failed_one, {{"count", uiArg(failed)}}) : uiFormat(TextId::m_rename_failed_many, {{"count", uiArg(failed)}}); });
    forgetFileScan();
    if (renamed) {
        saveList();
        saveFileIndex();
    }
}

/// Takes a game off the console, or its files off wherever they are. What people have played stays: saves aren't part of a game.
void App::remove(const std::vector<std::string>& keys) {
    std::vector<std::string> paths, removed;
    workThrough(keys, uiText(TextId::m_not_removed), [&](const Row& row, ResultLine& result) {
        sink().progress(uiText(TextId::m_removing_it), 0, 1, 0);
        // A file that's open can't be deleted.
        closeOpenJob();
        if (row.tab == TabInstalled) {
            uninstall(row);
            result.outcome = uiText(TextId::m_uninstalled);
        } else if (!row.extracted.empty()) {
            deleteFolder(row.extracted);
            paths.push_back(row.extracted);
            result.outcome = uiText(TextId::m_deleted);
        } else {
            std::vector<std::string> files{row.mainFile, row.updateFile};
            files.insert(files.end(), row.dlcFiles.begin(), row.dlcFiles.end());
            for (auto& path : files) {
                if (path.empty() || std::find(paths.begin(), paths.end(), path) != paths.end())
                    continue;
                if (!sys::removeFile(path) && sys::exists(path))
                    throw ToolError("'" + fileNameOf(path) + uiText(TextId::m_couldn_t_be_deleted));
                paths.push_back(path);
            }
            result.outcome = uiText(TextId::m_deleted);
        }
        result.after = 0;
        removed.push_back(row.key);
        logLine(result.outcome + " " + row.name);
    }, [&](int failed, double seconds) { return failed == 0 ? uiFormat(TextId::m_done_in_s, {{"arg1", uiArg(formatElapsed(seconds).c_str())}}) : failed == 1 ? std::string(uiText(TextId::m_one_of_them_has_been_left_where_it_was)) : uiFormat(TextId::m_d_of_them_have_been_left_where_they_were, {{"arg1", uiArg(failed)}}); });

    updateFreeSpace();
    // However it went, what the lists say has to go by what's there now.
    {
        sys::Lock lock(_mutex);
        for (auto& key : keys) {
            Row* found = findLocked(key);
            if (found && !found->extracted.empty() && !sys::exists(found->extracted) && std::find(removed.begin(), removed.end(), key) == removed.end()) {
                removed.push_back(key);
                paths.push_back(found->extracted);
            }
        }
    }
    forgetFileScan();
    if (removed.empty())
        return;
    {
        sys::Lock lock(_mutex);
        std::set<u64> uninstalled;
        for (auto& r : _rows) {
            if (r.tab == TabInstalled && std::find(removed.begin(), removed.end(), r.key) != removed.end())
                uninstalled.insert(r.application);
        }
        _rows.erase(std::remove_if(_rows.begin(), _rows.end(), [&](const Row& r) { return std::find(removed.begin(), removed.end(), r.key) != removed.end(); }), _rows.end());
        if (!uninstalled.empty())
            installedGoneLocked(uninstalled);
        // Game files are looked through again, which says whether another copy of a game takes its place.
        handBackIfEmptyLocked(TabInstalled);
        for (auto& path : paths) {
            _fileIndex.erase(path);
            _fileIndexChanged = true;
        }
        _listChanged = true;
        _dirty = true;
    }
    saveList();
    if (!paths.empty())
        saveFileIndex();
}

void App::uninstall(const Row& row) {
    InstalledGame game = _console->describe(row.application);
    if (!game.blocked.empty())
        throw ToolError(uiText(TextId::m_it_s_in_use_it_s_open_at_the_moment_or_this_app_was_opened_thr));
    // In this order, so that a power cut part of the way through can't leave the home menu with a game that isn't there.
    _console->setRecords(row.application, {});
    std::set<std::string> gone;
    for (auto& meta : game.metas) {
        if (meta.storage == Storage::GameCard)
            continue;
        _console->removeMeta(meta.storage, meta.key);
        for (auto& content : meta.contents) {
            if (gone.insert(content.id.hex()).second && _console->hasContent(meta.storage, content.id))
                _console->deleteContent(meta.storage, content.id);
        }
    }
}

/// What the console goes by is its record of a game, not what the game's own files say, so that's all that changes. A power cut leaves the
/// record as it was or as it's meant to be, as the console writes it whole.
void App::fixMarks(const std::vector<std::string>& keys) {
    std::vector<std::string> looked;
    workThrough(keys, "Not fixed", [&](const Row& row, ResultLine& result) {
        sink().progress("Fixing it", 0, 1, 0);
        InstalledGame game = _console->describe(row.application);
        if (!game.blocked.empty())
            throw ToolError(game.blocked);
        looked.push_back(row.key);
        judgeMark(game);
        // Fixed already, or changed since: there's nothing it says that it shouldn't.
        if (!game.markedIncomplete) {
            result.outcome = uiText(TextId::m_nothing_to_fix);
            return;
        }
        const InstalledMeta* base = nullptr;
        for (auto& meta : game.metas)
            base = meta.key.type == Cnmt::MetaApplication ? &meta : base;
        Bytes record = _console->getMeta(base->storage, base->key);
        if (record.size() < 8)
            throw ToolError(uiText(TextId::m_its_record_isn_t_one_the_console_would_have_so_it_s_been_left));
        std::vector<std::string> fixed;
        if (record[6] & Cnmt::AttributeCompacted) {
            record[6] &= (u8)~Cnmt::AttributeCompacted;
            fixed.push_back(uiText(TextId::m_no_longer_says_it_needs_its_update));
        }
        // What the installer it came from had it ask for is gone with the old record, so it asks for this console's own version, which is all
        // it needs to start here, and never less than compressed games need.
        if (game.asksSystem) {
            if (record.size() < 8 + 0xC || rd16(record.data()) < 0xC)
                throw ToolError(uiText(TextId::m_its_record_doesn_t_say_what_it_asks_of_the_system_where_the_co));
            u32 system = std::max(_platform.systemVersion(), CompressionMinSystemVersion);
            wr32(record.data() + 8 + 8, system);
            fixed.push_back(uiFormat(TextId::m_asks_for_system_version_s_not_s, {{"arg1", uiArg(versionName(system).c_str())} , {"arg2", uiArg(versionName(game.asksSystem).c_str())}}));
        }
        _console->setMeta(base->storage, base->key, record);
        // The version installed is the one it has to be happy with, as after compressing. The game starts without it, so a no isn't a failure.
        try {
            _console->setLaunchVersion(row.application, base->key.version);
        } catch (const ToolError& e) {
            logLine(row.name + ": couldn't tell the console which version to start: " + e.what());
        }
        result.outcome = uiText(TextId::m_fixed);
        logLine("Fixed " + row.name + ": its record " + joined(fixed, ", and "));
    }, [&](int failed, double seconds) { return failed == 0 ? uiFormat(TextId::m_done_in_s, {{"arg1", uiArg(formatElapsed(seconds).c_str())}}) : failed == 1 ? std::string(uiText(TextId::m_one_of_them_couldn_t_be_fixed)) : uiFormat(TextId::m_d_of_them_couldn_t_be_fixed, {{"arg1", uiArg(failed)}}); });

    // What the list says goes by what's there now.
    for (auto& key : looked) {
        u64 application = 0;
        {
            sys::Lock lock(_mutex);
            Row* found = findLocked(key);
            if (!found)
                continue;
            application = found->application;
        }
        try {
            InstalledGame now = _console->describe(application);
            judgeUpdateOver(now);
            judgeMark(now);
            sys::Lock lock(_mutex);
            if (Row* found = findLocked(key)) {
                applyContents(*found, now);
                _listChanged = true;
                _dirty = true;
            }
        } catch (const ToolError& e) {
            logLine(format("%016llx can't be read: %s", (unsigned long long)application, e.what()));
        }
    }
}

/// The check's pieces. The tests make them small, as a pretend card's files are real ones on the PC.
CardCheckSizes app::cardCheckSizes() {
    CardCheckSizes sizes;
    if (const char* test = getenv("HBP_TEST_CARD_FILE"); test && *test) {
        sizes.file = atoll(test);
        sizes.block = std::max<i64>(sizes.file / 16, 4096);
        sizes.keep = sizes.file / 4;
    }
    return sizes;
}

std::string App::cardCheckFolder() { return _platform.dataFolder() + "/card check"; }

/// What's free on the SD card and how big it is, where this app keeps its things. The tests say what a pretend card has.
i64 App::cardCheckFree() {
    if (const char* test = getenv("HBP_TEST_CARD_FREE"); test && *test)
        return atoll(test);
    return sys::freeSpace(_platform.dataFolder());
}

i64 App::cardCheckTotal() {
    if (const char* test = getenv("HBP_TEST_CARD_TOTAL"); test && *test)
        return atoll(test);
    return sys::totalSpace(_platform.dataFolder());
}

void App::clearCardCheckLeftovers() {
    std::string folder = cardCheckFolder();
    // A turned-down answer never means it's missing: what can't be told about is left for next time.
    if (sys::folderPresence(folder) != sys::Presence::There)
        return;
    bool gone = sys::removeTree(folder);
    logLine(gone ? "Deleted the test files a card check left behind" : "Couldn't delete all the test files a card check left behind yet");
}

void App::startCardCheck(i64 free, i64 total) {
    if (_workerRunning && _jobKind != JobKind::Scanning) {
        showMessage(uiText(TextId::m_card_check_after_work), uiText(TextId::m_card_check_wait));
        return;
    }
    // Read again, as the question may have been open a while.
    free = cardCheckFree();
    total = cardCheckTotal();
    if (free < 0 || planCardCheck(free, cardCheckSizes()).files == 0) {
        showMessage(uiText(TextId::m_card_check_no_space), uiText(TextId::m_card_check_clear_space));
        return;
    }
    // A list being looked through gives way, and picks up again afterwards.
    quietenWorker();
    {
        sys::Lock lock(_mutex);
        _results.clear();
        _resultsEmptyTitle = uiText(TextId::m_card_check_nothing_left);
        _jobKeys.clear();
        _jobCount = 1;
        _jobIndex = 1;
        _jobFreed = 0;
        _jobSteps = {StepWriteTest, StepReadTest, StepDeleteTest};
        _jobStep = 0;
        _jobTitle = uiText(TextId::m_sd_card);
        _jobDetail = total > 0 ? format("%s, %s free", formatSize(total).c_str(), formatSize(free).c_str()) : format("%s free", formatSize(free).c_str());
        _jobIcon = nullptr;
        _jobTile = Color{};
    }
    _screen = Screen::Job;
    runInBackground(JobKind::CardCheck, [this, free, total] { checkTheCard(free, total); });
}

void App::checkTheCard(i64 free, i64 total) {
    std::string folder = cardCheckFolder();
    auto stopAsked = [this] { return _sink->stop.load(); };
    double started = sys::now();
    logLine(format("Checking the SD card: %s, %s free", formatSize(total).c_str(), formatSize(free).c_str()));
    CardCheckResult result;
    try {
        sys::removeTree(folder);
        sys::makeDirectories(folder);
        CardCheckOnCard files(folder, stopAsked);
        u64 seed = 0;
        sys::randomBytes(&seed, sizeof seed);
        auto progress = [this](int phase, i64 done, i64 all) {
            {
                sys::Lock lock(_mutex);
                _jobStep = phase - 1;
            }
            sink().progress(phase == 1 ? "Writing test files" : "Reading them back", done, all, 0);
        };
        result = checkCard(files, free, std::max<i64>(total - free, 0), seed, stopAsked, progress, [] { return sys::now(); }, cardCheckSizes());
    } catch (const ToolError& e) {
        result.kind = refusedBySystem(e.what()) ? CardCheckResult::Kind::Refused : CardCheckResult::Kind::StoppedTakingWrites;
        result.detail = e.what();
    }

    // Every test file goes, whatever happened. One the system won't say is gone is asked about again, and what's still there goes next time.
    {
        sys::Lock lock(_mutex);
        _jobStep = 2;
    }
    sink().progress("Deleting them", 0, 1, 0);
    bool left = true;
    for (int tries = 0; tries < 10 && left && !(tries > 0 && _closing); tries++) {
        if (tries > 0)
            sys::sleepMs(1000);
        try {
            sys::removeTree(folder);
        } catch (const ToolError&) {
        }
        left = sys::folderPresence(folder) != sys::Presence::Missing;
    }
    sink().progress("Deleting them", 1, 1, 0);

    auto speed = [](double rate) { return format("%.0f MB/s", rate / (1 << 20)); };
    logLine(format("Card check: %s; writes %s, reads %s, %s%s", result.detail.c_str(), speed(result.writeRate).c_str(), speed(result.readRate).c_str(),
                   formatElapsed(sys::now() - started).c_str(), left ? "; some test files couldn't be deleted yet" : ""));
    std::string title, detail, advice;
    std::string speeds = result.writeRate > 0 && result.readRate > 0 ? uiFormat(TextId::m_sd_result_speeds, {{"write", uiArg(speed(result.writeRate))}, {"read", uiArg(speed(result.readRate))}}) : "";
    i64 used = std::max<i64>(total - free, 0);
    switch (result.kind) {
        case CardCheckResult::Kind::Good:
            title = uiText(TextId::m_card_check_good);
            detail = std::string(uiText(TextId::m_job_it_holds_what_it_says)) + speeds;
            break;
        case CardCheckResult::Kind::Fake:
            title = uiText(TextId::m_card_check_fake);
            if (result.realBytes < (1 << 20))
                detail = total > 0 ? uiFormat(TextId::m_sd_capacity_near_zero, {{"claimed", uiArg(formatSize(total))}}) : std::string(uiText(TextId::m_job_it_holds_next_to_nothing));
            else
                detail = total > 0 ? uiFormat(TextId::m_sd_capacity_vs_claimed, {{"actual", uiArg(formatSize(result.realBytes))}, {"claimed", uiArg(formatSize(total))}})
                                   : uiFormat(TextId::m_sd_capacity_actual, {{"actual", uiArg(formatSize(result.realBytes))}});
            advice = uiText(TextId::m_card_check_backup);
            break;
        case CardCheckResult::Kind::Failing:
            title = uiText(TextId::m_card_check_failing);
            detail = result.badBytes > 0 ? uiFormat(TextId::m_sd_capacity_bad_read, {{"bad", uiArg(formatSize(result.badBytes))}, {"offset", uiArg(formatSize(used + result.at))}})
                                         : std::string(uiText(TextId::m_card_check_damage));
            advice = uiText(TextId::m_card_check_replace);
            break;
        case CardCheckResult::Kind::StoppedTakingWrites:
            title = uiText(TextId::m_card_check_write_stop);
            detail = uiFormat(TextId::m_sd_capacity_stopped, {{"offset", uiArg(formatSize(used + result.at))}});
            advice = uiText(TextId::m_card_check_fake_or_worn);
            break;
        case CardCheckResult::Kind::Refused:
            title = uiText(TextId::m_card_check_incomplete);
            detail = uiText(TextId::m_card_check_refused);
            advice = uiText(TextId::m_card_check_retry_after_restart);
            break;
        case CardCheckResult::Kind::TooFull:
            title = uiText(TextId::m_card_check_no_space);
            detail = uiText(TextId::m_card_check_clear_space);
            break;
        case CardCheckResult::Kind::Stopped:
            title = uiText(TextId::m_stopped);
            detail = left ? uiText(TextId::m_card_check_stopped_before_result) : uiText(TextId::m_card_check_nothing_left);
            break;
    }
    // For a card that's fake or failing, what to do comes first, in large, and the test files after it.
    bool bad = result.kind == CardCheckResult::Kind::Fake || result.kind == CardCheckResult::Kind::Failing ||
               result.kind == CardCheckResult::Kind::StoppedTakingWrites;
    const char* stillThere = uiText(TextId::m_job_some_test_files_are_still_there_they_re_deleted_the_nex);
    {
        sys::Lock lock(_mutex);
        if (bad) {
            _resultsEmptyTitle = advice;
            advice = left ? stillThere : uiText(TextId::m_job_its_test_files_were_deleted);
        } else if (left) {
            detail += std::string(" ") + stillThere;
            _resultsEmptyTitle = uiText(TextId::m_job_some_test_files_are_still_there);
        }
    }
    finishJob(title, detail, advice);
}

void App::bringBack(const std::vector<MissingGame>& games) {
    double started = sys::now();
    const char* label = "Putting them back on the home menu";
    int total = (int)games.size(), back = 0;
    std::set<u64> broughtBack;
    for (auto& game : games) {
        {
            sys::Lock lock(_mutex);
            _jobIndex = back + 1;
        }
        sink().progress(label, back, total, 0);
        // Each is one change to the console's list, so a power cut leaves the rest to be found missing next time.
        try {
            _console->setRecords(game.applicationId, game.records);
        } catch (const ToolError& e) {
            logLine(format("The console turned down putting %016llx back on the home menu: %s", (unsigned long long)game.applicationId, e.what()));
            break;
        }
        broughtBack.insert(game.applicationId);
        back++;
    }
    sink().progress(label, back, total, 0);
    logLine(format("%d of %d games put back on the home menu in %s", back, total, formatElapsed(sys::now() - started).c_str()));
    {
        sys::Lock lock(_mutex);
        _missing.erase(std::remove_if(_missing.begin(), _missing.end(), [&](const MissingGame& game) { return broughtBack.count(game.applicationId) > 0; }), _missing.end());
        _resultsEmptyTitle = uiText(TextId::m_job_only_the_home_menu_s_list_changed);
    }
    // The list of installed games is the home menu's, so it's looked through again to show them.
    _scanned[TabInstalled] = false;
    if (back == total)
        finishJob(uiText(TextId::m_finished), total == 1 ? std::string(uiText(TextId::m_job_the_game_is_back_on_the_home_menu)) : uiFormat(TextId::m_game_restore_counts, {{"count", uiArg(total)}}), "");
    else
        finishJob(back == 0 ? uiText(TextId::m_job_not_brought_back) : uiText(TextId::m_job_not_all_of_them_came_back),
                  format("%d of %d games %s back on the home menu. The console turned down the next one.", back, total, back == 1 ? "is" : "are"),
                  uiText(TextId::m_job_restart_the_console_then_open_the_app_again_to_bring_ba));
}

/// The folder of an extracted game, a file at a time, as with thousands of them, all at once would look like it had got stuck.
void App::deleteFolder(const std::string& path) {
    // Whatever the list says, this only ever goes for what's plainly a game: a question the system won't answer doesn't count as a yes.
    if (sys::presence(path + "/exefs/main.npdm") != sys::Presence::There || sys::presence(path + "/control/control.nacp") != sys::Presence::There)
        throw ToolError(uiText(TextId::m_this_folder_no_longer_looks_like_a_game_or_the_system_wouldn_t));
    std::vector<std::string> folders{path};
    std::vector<std::pair<std::string, i64>> files;
    i64 total = 0;
    for (size_t at = 0; at < folders.size(); at++) {
        sink().counting(uiText(TextId::m_finding_its_files), (i64)files.size());
        std::string folder = folders[at];
        for (auto& entry : sys::list(folder)) {
            std::string inside = folder + "/" + entry.name;
            if (entry.isDirectory) {
                folders.push_back(std::move(inside));
            } else {
                files.emplace_back(std::move(inside), entry.size);
                total += entry.size;
            }
        }
    }
    Progress progress(uiText(TextId::m_deleting_its_files), total);
    i64 done = 0;
    i64 gone = 0;
    for (auto& file : files) {
        sys::removeFile(file.first);
        done += file.second;
        progress.report(done);
        sink().files(++gone, (i64)files.size());
    }
    progress.done();
    for (size_t at = folders.size(); at-- > 0;)
        sys::removeDirectory(folders[at]);
    if (sys::exists(path))
        sys::removeTree(path);
    if (sys::exists(path))
        throw ToolError(uiText(TextId::m_part_of_this_folder_couldn_t_be_deleted));
}

}  // namespace hbp
