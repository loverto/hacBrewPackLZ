// The work: analyzing what each game would gain, and compressing, installing, extracting, checking and removing games, with how far
// along it all is.
#include "app_internal.h"

#include <cmath>
#include <cstdio>

#include "../core/remote.h"

namespace hbp {

using namespace app;

namespace {

constexpr const char* StepCompress = "Compress";
/// Reading all of it, writing nothing, for a game a first look can't vouch for, before anything of it is written.
constexpr const char* StepMeasure = "Measure it";
/// Installing what's already compressed only copies it across, without compressing any of it again.
constexpr const char* StepCopy = "Copy it across";
constexpr const char* StepPrepare = "Get it ready";
constexpr const char* StepWrite = "Write it";
constexpr const char* StepCheck = "Check every byte";
constexpr const char* StepHash = "Work out its hash";
constexpr const char* StepCheckNsp = "Check what's written";
constexpr const char* StepFirmware = "Read it back";
constexpr const char* StepSwap = "Swap it in";

const char* const NotEnoughMemory = "There isn't enough memory for this one";
const char* const Unexpected = "Something unexpected went wrong: ";

}  // namespace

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
        throw ToolError(loaded->set->problems.empty() ? std::string("This game holds nothing that can be rebuilt") : loaded->set->problems[0].message);

    // DLC that can't be read can stay as it is, but there's no saying anything about a game without the game itself.
    bool hasBase = std::any_of(loaded->game.metas.begin(), loaded->game.metas.end(), [](const InstalledMeta& meta) { return meta.key.type == Cnmt::MetaApplication; });
    bool baseLoaded = std::any_of(loaded->set->jobs.begin(), loaded->set->jobs.end(), [](const TitleJob& job) { return job.isBaseGame(); });
    if (hasBase && !baseLoaded)
        throw ToolError(loaded->set->problems.empty() ? std::string("Its base game can't be read") : loaded->set->problems[0].message);
    return loaded;
}

// -------------------------------------------------------------------------------------------------------------------
// Analyzing

/// A copy an older version made is worked out like any other game, as made again it can come out smaller, and it says what compressing it freed.
static void noteOlderCopy(const TitleJob& job, const ConvertOptions& options, SizeEstimate& estimate) {
    if (!options.improveOlderCopies || job.update || !isMadeByThisTool(job))
        return;
    estimate.olderCopy = true;
    estimate.freedBytes = freedBy(job, options);
}

/// There's no working out what a game would gain if all of it is already stored the way this would store it. A copy this tool made still
/// says what compressing it freed.
SizeEstimate App::estimateJob(const TitleJob& job, const ConvertOptions& options) {
    if (isAlreadyCompressed(job, options))
        return alreadyCompressedEstimate(job, options);
    SizeEstimate estimate = estimateTitle(job, options);
    noteOlderCopy(job, options, estimate);
    return estimate;
}

SizeEstimate App::measureJob(const TitleJob& job, const ConvertOptions& options) {
    if (isAlreadyCompressed(job, options)) {
        SizeEstimate same = alreadyCompressedEstimate(job, options);
        same.measured = true;
        return same;
    }
    SizeEstimate estimate = measureTitle(job, options);
    noteOlderCopy(job, options, estimate);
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
    long long in = 0, out = 0, margin = 0, romFs = 0, stored = 0, freed = 0;
    int compressed = 0, measured = 0, byMakers = 0;
    if (sscanf(answer.c_str(), "%lld %lld %lld %lld %lld %d %d %lld %d", &in, &out, &margin, &romFs, &stored, &compressed, &measured, &freed, &byMakers) < 6)
        return false;
    estimate = SizeEstimate();
    estimate.measured = measured != 0;
    estimate.freedBytes = freed;
    estimate.byMakers = byMakers != 0;
    // What a packed file takes installed as it is, which an older PC doesn't say.
    long long skip = 0, installed = 0;
    int flag = 0;
    if (sscanf(answer.c_str(), "%lld %lld %lld %lld %lld %d %d %lld %d %lld", &skip, &skip, &skip, &skip, &skip, &flag, &flag, &skip, &flag, &installed) == 10 &&
        installed > 0) {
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

SizeEstimate App::estimateRow(const Row& row) { return workOutRow(row, false); }

SizeEstimate App::measureRow(const Row& row) { return workOutRow(row, true); }

SizeEstimate App::workOutRow(const Row& row, bool measure) {
    ConvertOptions options = convertOptions();
    // On the console, a copy an older version made can come out smaller made again.
    options.improveOlderCopies = row.tab == TabInstalled;
    std::string where = !row.extracted.empty() ? row.extracted : row.mainFile;
    // A PC sharing the game works it out far faster than reading samples of it across the network would, and reading all of it far faster still.
    SizeEstimate fromPc;
    if (row.tab != TabInstalled && remote::isRemote(where) && estimateOnPc(row, fromPc, measure) && fromPc.measured == measure)
        return fromPc;
    // Only a USB drive can be a hard drive. A large game on the SD card can be slow to read as well, but that's not from going looking.
    auto drives = _platform.drives();
    options.noSeekTime = std::none_of(drives.begin(), drives.end(), [&](const Drive& drive) { return drive.isUsb && startsWithNoCase(where, drive.root); });
    if (!row.extracted.empty())
        return estimateBuild(openExtracted(row.extracted), options, measure);
    if (row.tab != TabInstalled && row.dlcFiles.empty()) {
        const TitleJob& job = *openJob(row).job;
        // What's installed may be a copy this compressed, which an update doesn't always fit.
        if (row.overInstalled)
            checkUpdateFits(job, false);
        return measure ? measureJob(job, options) : estimateJob(job, options);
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
    SizeEstimate total;
    double margin = 0;
    i64 covered = 0;
    // DLC with no game data to it says nothing either way.
    bool anyCompressed = false, anyNot = false, anyByMakers = false, anyPacked = false;
    for (const TitleJob* job : jobs) {
        SizeEstimate one = measure ? measureJob(*job, options) : estimateJob(*job, options);
        anyCompressed = anyCompressed || one.alreadyCompressed;
        // A part with nothing to gain, such as DLC with a few hundred bytes of game data, can't be told apart from compressed. A copy an older
        // version made is to be looked at, whatever a first look says it gains.
        anyNot = anyNot || one.olderCopy || (!one.alreadyCompressed && one.romFsBytes > 0 && one.savedFraction() >= NothingToGain);
        anyByMakers = anyByMakers || one.byMakers;
        // What's installed as it is, for a row with a packed file in it: each packed part unpacked, and the rest as it is.
        total.installedBytes += one.packedBytes > 0 ? one.installedBytes : one.inputBytes;
        anyPacked = anyPacked || one.packedBytes > 0;
        total.freedBytes += one.freedBytes;
        total.olderCopy = total.olderCopy || one.olderCopy;
        total.outputBytes += one.outputBytes;
        total.romFsBytes += one.romFsBytes;
        total.romFsStoredBytes += one.romFsStoredBytes;
        margin += (double)one.marginBytes * (double)one.marginBytes;
        covered += job->inputBytes;
    }
    total.marginBytes = (i64)sqrt(margin);
    total.alreadyCompressed = anyCompressed && !anyNot;
    total.byMakers = anyByMakers && total.freedBytes == 0;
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
    {
        sys::Lock lock(_mutex);
        _analysisCount = (int)keys.size();
        _analysisIndex = 0;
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

    for (auto& key : keys) {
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
        Row copy;
        {
            sys::Lock lock(_mutex);
            _analysisIndex++;
            Row* found = findLocked(key);
            if (!found)
                continue;
            found->state = RowState::Working;
            copy = *found;
            tab = copy.tab;
            _analysisTitle = copy.name;
            _dirty = true;
        }

        std::string failure;
        bool mayWorkNextTime = false;
        SizeEstimate estimate;
        double analyzeStarted = sys::now();
        try {
            logLine((measuring ? "Measuring " : "Analyzing ") + copy.name);
            // For the tests, measuring slowly enough to be seen going on, giving way as it would.
            if (const char* slow = getenv("HBP_TEST_SLOW_MEASURE"); measuring && slow && *slow) {
                for (int waited = 0; waited < atoi(slow); waited += 10) {
                    checkStop();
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
            failure = NotEnoughMemory;
            mayWorkNextTime = true;
            logLine(copy.name + ": " + failure);
        } catch (const Cancelled&) {
            sys::Lock lock(_mutex);
            if (Row* found = findLocked(key))
                found->state = RowState::Ready;
            throw;
        }

        sys::Lock lock(_mutex);
        Row* found = findLocked(key);
        if (!found)
            continue;
        found->state = failure.empty() ? RowState::Ready : RowState::Failed;
        found->message = failure;
        if (failure.empty()) {
            // If this one's about to go from the list, the focus stays on whatever it was on.
            int above = 0;
            for (auto* row : visibleRowsLocked(_tab)) {
                if (row == found)
                    break;
                above++;
            }
            bool wasShown = !leftOffListLocked(*found);
            found->hasEstimate = true;
            found->estimate = estimate;
            // The options may have been changed by now.
            judgeLocked(*found, convertOptions());
            if (found->tab == TabInstalled)
                judgeFilesOfLocked(found->application);
            rememberEstimateLocked(*found);
            _resortWanted = true;
            if (wasShown && leftOffListLocked(*found) && found->tab == _tab && _tab < TabCount && above < _focus[_tab])
                _focus[_tab]--;
        } else if (!measuring) {
            if (!found->byHand)
                found->ticked = false;
            if (!mayWorkNextTime)
                rememberFailureLocked(*found, failure);
        }
        _dirty = true;
    }
}

// -------------------------------------------------------------------------------------------------------------------
// Making room

/// Refuses early rather than run out of room halfway. The new copy goes beside the old one, wherever that is.
void App::needRoom(Storage storage, i64 output) {
    i64 needed = output + RoomToSpare;
    i64 free = _console ? _console->freeBytes(storage) : sys::freeSpace(_platform.dataFolder());
    if (free < needed)
        throw ToolError(format("It needs %s free on %s while it works, and there's %s. Compressing smaller games first can make room", formatSize(needed).c_str(), storageName(storage), formatSize(free).c_str()));
}

void App::needRoomIn(const std::string& folder, i64 output) {
    sys::makeDirectories(folder);
    if (!sys::isDirectory(folder))
        throw ToolError("The folder " + folder + " can't be reached. If it's on a USB drive, is the drive plugged in?");
    if (output >= sys::largestFile(folder))
        throw ToolError(format("It comes to %s, and %s can't hold a file that large. FAT32 stops at 4 GB, so exFAT or NTFS is what it takes", formatSize(output).c_str(), folder.c_str()));
    i64 needed = output + RoomToSpare;
    i64 free = sys::freeSpace(folder);
    if (free < needed)
        throw ToolError(format("It needs %s free in %s, and there's %s", formatSize(needed).c_str(), folder.c_str(), formatSize(free).c_str()));
}

bool App::goesOnConsole(const Row& row) const {
    if (row.tab == TabInstalled)
        return replacesInstalled();
    return _console && (_installNow || _settings.installFiles);
}

/// Goes through what's ticked to see what fits, in the order given unless what one game frees is what makes room for another.
App::RoomPlan App::planRoom() {
    struct Item {
        std::string key;
        std::string name;
        std::string pool;
        i64 peak = 0;
        i64 change = 0;
        std::string tooLarge;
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
            if (!row->ticked || !row->blocked.empty() || !row->ready)
                continue;
            Item item;
            item.key = row->key;
            item.name = row->name;
            // Compressed, what's made can't come to much more than what it's made from, and not compressed, it's already been worked out.
            i64 output = row->hasEstimate ? row->estimate.outputBytes + row->estimate.marginBytes : row->now + row->now / 8;
            item.peak = output + RoomToSpare;
            if (goesOnConsole(*row)) {
                bool toConsole = row->tab == TabInstalled ? row->storage == Storage::Nand : _settings.installToConsole || _consoleOnce;
                item.pool = toConsole ? "Console" : "SD";
                item.change = (row->tab == TabInstalled ? row->now : 0) - output;
                if (row->tab != TabInstalled && row->extracted.empty() && _settings.deleteInstalled && !toConsole && poolOf(row->mainFile) == "SD")
                    item.change += row->now;
            } else {
                item.pool = poolOf(folder);
                item.change = -output;
                if (output >= sys::largestFile(folder))
                    item.tooLarge = format("%s can't hold a file of %s", folder.c_str(), formatSize(output).c_str());
            }
            items.push_back(std::move(item));
        }
    }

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

    RoomPlan plan;
    std::vector<bool> done(items.size(), false);
    for (bool progress = true; progress;) {
        progress = false;
        for (size_t i = 0; i < items.size(); i++) {
            if (done[i] || !items[i].tooLarge.empty())
                continue;
            i64& room = freeIn(items[i].pool);
            if (items[i].peak <= room) {
                room += items[i].change;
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
        plan.mostNeeded = std::max(plan.mostNeeded, items[i].peak - freeIn(items[i].pool));
        if (!items[i].tooLarge.empty())
            plan.reason = items[i].tooLarge;
        else if (plan.reason.empty())
            plan.reason = items[i].pool == "Console" ? "the console" : items[i].pool == "SD" ? "the SD card" : "the USB drive";
    }
    return plan;
}

// -------------------------------------------------------------------------------------------------------------------
// How far along it is

std::vector<const char*> App::stepsFor(const Row& row) const {
    std::vector<const char*> steps = stepsOfWorkFor(row);
    // One a first look can't vouch for is read in full first, to know whether it's worth it.
    if (_settings.compress && row.hasEstimate && row.notSure && !row.byHand)
        steps.insert(steps.begin(), StepMeasure);
    return steps;
}

std::vector<const char*> App::stepsOfWorkFor(const Row& row) const {
    bool check = _settings.checkResult;
    if (goesOnConsole(row)) {
        if (_settings.compress) {
            // What this tool made said so when it was first come across, by what's in it.
            bool allMade = row.updateFile.empty() && row.compressedFile;
            const char* first = row.tab != TabInstalled && (isCompressed(row) || allMade) ? StepCopy : StepCompress;
            return check ? std::vector<const char*>{first, StepCheck, StepFirmware, StepSwap} : std::vector<const char*>{first, StepHash, StepSwap};
        }
        return check ? std::vector<const char*>{StepPrepare, StepWrite, StepCheck, StepFirmware, StepSwap} : std::vector<const char*>{StepPrepare, StepWrite, StepSwap};
    }
    if (_settings.compress)
        return {StepCompress, check ? StepCheckNsp : StepHash};
    return {StepPrepare, StepWrite};
}

/// What a game comes to in what has to be got through. The sizes of what's on the disk don't say much about that: a game with an update takes up
/// a good deal more than what gets compressed in the end, and what's kept in memory never has to be read back.
void App::workPlannedFor(const Row& row, JobKind kind, i64 (&planned)[2]) const {
    planned[0] = row.now;
    planned[1] = 0;
    if (kind != JobKind::Compressing)
        return;
    if (!_settings.compress) {
        // Once to check it and work out its hash tree, and once to write it.
        planned[0] = row.now * 2;
    } else if (row.hasEstimate && row.estimate.romFsBytes > 0) {
        planned[0] = row.estimate.romFsBytes;
    }
    // A new copy of a game on the console gets all of it read back if it's being checked, and otherwise, whatever fits in memory doesn't.
    i64 output = row.hasEstimate ? row.estimate.outputBytes : row.now;
    planned[1] = _settings.checkResult && goesOnConsole(row) ? output : std::max<i64>(output - sys::spareMemory(), 0);
    // One a first look can't vouch for is read in full first, as reading a copy back does.
    if (_settings.compress && row.hasEstimate && row.notSure && !row.byHand)
        planned[1] += row.estimate.romFsBytes > 0 ? row.estimate.romFsBytes : row.now;
}

void App::prepareJob(const std::vector<std::string>& keys, JobKind kind) {
    sys::Lock lock(_mutex);
    _results.clear();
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
        _jobLabel = "Getting ready";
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
    static const char* const secondPass[] = {"Checking every byte", "Checking what was written", "Working out its hash", "Measuring the game data"};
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
/// back takes less time than compressing one, so it counts for less. Each game counts for a little on top, for all that isn't either of those.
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
        {"Working out its hash", StepHash},
        {"Checking every byte", StepCheck},
        {"Having the firmware", StepFirmware},
        {"Reading the new copy", StepFirmware},
        {"Swapping", StepSwap},
    };
    static const Stage repacking[] = {
        {"Checking the game data", StepPrepare},
        {"Checking its other parts", StepPrepare},
        {"Writing", StepWrite},
        {"Checking every byte", StepCheck},
        {"Having the firmware", StepFirmware},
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
    "The system says the file system it was writing to is damaged, so nothing more was written. Back up the SD card on a PC, check it there, "
    "and test it with H2testw or F3 before using it again.";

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
            throw ToolError(format("A newer version of this is already installed (v%u, and this file is v%u)", meta.key.version, versionComing));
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
                needed.insert(found->tab == TabInstalled ? found->storage : installTarget());
        }
    }
    for (Storage storage : needed) {
        if (_consoleChecked.count(storage))
            continue;
        try {
            if (const char* test = getenv("HBP_TEST_PROBLEM"); test && std::string(test) == "damaged check")
                throw DamagedFileSystem("Couldn't finish writing the new copy (2002-4690)");
            replacer().checkConsole(storage, convertOptions(), _keyset);
            _consoleChecked.insert(storage);
            logLine(format("This console reads compressed games from %s", storageName(storage)));
        } catch (const Cancelled&) {
            finishJob("Stopped", "Nothing was changed.");
            return false;
        } catch (const ToolError& e) {
            logLine(e.what());
            finishJob("Nothing was changed", e.what(), saysFileSystemDamaged(e) ? DamagedAdvice : "");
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
    return format("The battery got down to %d%%, so it stopped before the next game. Plug the console in to carry on.", battery);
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

    bool stopped = false, damaged = false;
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
                throw ToolError("Couldn't finish writing the new copy (2002-4690)");
            compressOne(copy, result, leftOut);
            if (!leftOut && copy.tab != TabInstalled && copy.extracted.empty() && goesOnConsole(copy))
                installed.push_back(copy.key);
        } catch (const Cancelled&) {
            stopped = true;
            state = RowState::Ready;
        } catch (const ToolError& e) {
            state = RowState::Failed;
            // A damaged file system stops the job here: going on to the next game would only write more to it.
            damaged = saysFileSystemDamaged(e);
            result.message = damaged ? std::string(e.what()) + ". " + DamagedAdvice : withNextStep(e.what());
            logLine(copy.name + ": " + result.message);
        } catch (const std::bad_alloc&) {
            state = RowState::Failed;
            result.message = _memoryLimited ? "There isn't enough memory for this one here. Hold R while starting a game to open this app with all the memory there is" : NotEnoughMemory;
            logLine(copy.name + ": " + result.message);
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
            if (partly) {
                found->now = nowBytes;
                _listChanged = true;
            }
            if (leftOut) {
                judgeLocked(*found, convertOptions());
            } else if (state == RowState::Failed) {
                found->message = result.message;
            } else if (state == RowState::Done && copy.tab == TabInstalled && !frees) {
                // An NSP saved of an installed game leaves the game as it was: it isn't compressed, and isn't done. The NSP is then on
                // Game files, compressed and ready to install, which it wouldn't be if this game counted as compressed.
                found->state = RowState::Ready;
                found->ticked = false;
                found->byHand = true;
                found->notes.push_back("An NSP of it, compressed, has been saved in " + nspFolder() + ". It's on Game files to install");
            } else if (state == RowState::Done) {
                found->ticked = false;
                found->byHand = false;
                found->belowMinimum.clear();
                // Back to what the game came to before it was ever compressed, for a copy an older version made.
                found->freed = frees ? result.before - result.after + (copy.hasEstimate && copy.estimate.olderCopy ? copy.estimate.freedBytes : 0) : 0;
            }
        }
        if (frees && (state == RowState::Done || partly))
            _jobFreed += result.before - (partly ? nowBytes : result.after);
        if (!stopped) {
            result.state = leftOut ? RowState::Ready : state;
            if (leftOut)
                result.outcome = "Left out";
            else if (state == RowState::Done)
                result.outcome = frees || goesOnConsole(copy) ? format("Now %s", formatSize(result.after).c_str()) : format("Saved as %s", formatSize(result.after).c_str());
            else
                result.outcome = partly ? "Partly done" : "Not changed";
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
    finishJob(damaged ? "Stopped: a damaged file system" : stopped ? "Stopped" : anyFailed ? "Finished, with problems" : "Finished", detail);
}

/// How it went, in a sentence.
std::string App::compressSummary(double seconds) {
    int finished = 0, failed = 0, left = 0;
    i64 freed;
    {
        sys::Lock lock(_mutex);
        for (auto& r : _results) {
            if (r.state == RowState::Done)
                finished++;
            else if (r.state == RowState::Failed)
                failed++;
            else
                left++;
        }
        freed = _jobFreed;
    }
    std::string detail = finished == 1 ? format("1 game %s", verbed()) : format("%d games %s", finished, verbed());
    if (left > 0)
        detail += format(", %d left out as not worth it", left);
    if (failed > 0)
        detail += format(", %d couldn't be done", failed);
    if (freed > 0)
        detail += format(". %s freed", formatSize(freed).c_str());
    detail += format(" in %s.", formatElapsed(seconds).c_str());
    return detail;
}

/// Reads all of a game a first look can't vouch for, writing nothing, and keeps what it comes to, judged again by it. True if that leaves it
/// out, with the reason.
bool App::measureBeforeAnything(const Row& row, ResultLine& result) {
    ConvertOptions options = convertOptions();
    SizeEstimate estimate = measureRow(row);
    logLine(format("Measured %s: %s now, %s after, give or take %s", row.name.c_str(), formatSize(estimate.inputBytes).c_str(), formatSize(estimate.outputBytes).c_str(),
                   formatSize(estimate.marginBytes).c_str()));
    Row judged = row;
    judged.state = RowState::Ready;
    judged.hasEstimate = true;
    judged.estimate = estimate;
    sys::Lock lock(_mutex);
    if (Row* found = findLocked(row.key)) {
        found->hasEstimate = true;
        found->estimate = estimate;
        rememberEstimateLocked(*found);
        judgeLocked(*found, options);
    }
    judgeLocked(judged, options);
    if (judged.belowMinimum.empty())
        return false;
    result.message = judged.belowMinimum;
    return true;
}

void App::compressOne(const Row& row, ResultLine& result, bool& leftOut) {
    ConvertOptions options = convertOptions();
    checkStop();

    // Installing something that's already compressed only takes copying it across. What's installed already, made by an older version, can
    // come out smaller made again.
    if (row.tab != TabInstalled && goesOnConsole(row))
        options.keepCompressed = true;
    if (row.tab == TabInstalled)
        options.improveOlderCopies = true;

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
    // An installed game that's compressed already, by its developer or by this version, has nothing to gain, whoever ticked it, as on the
    // other versions. Read to be made again, one its developer compressed was turned down as damaged, which it isn't.
    if (row.tab == TabInstalled && options.compress && estimate.alreadyCompressed) {
        leftOut = true;
        result.message = estimate.byMakers ? "Compressed by its developer: nothing to gain" : "Already compressed: nothing to gain";
        return;
    }
    // Asking for it to be installed is asking for it to be installed, whatever it would gain. One a first look can't vouch for is read in full
    // first, and one ticked by hand is done whatever it saves.
    if (!row.byHand && !_installNow) {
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
        // One a first look can't vouch for is read in full first, writing nothing, and done if that finds it's worth it.
        if (judged.notSure) {
            if (measureBeforeAnything(row, result)) {
                leftOut = true;
                return;
            }
            sys::Lock lock(_mutex);
            if (Row* found = findLocked(row.key))
                estimate = found->estimate;
        } else if (!judged.belowMinimum.empty()) {
            leftOut = true;
            result.message = judged.belowMinimum;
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

/// A little over what one title's file is expected to come to, which decides what kind of file it gets: on a FAT32 card, one of 4 GB or more
/// has to be split. The estimate is for the whole row, a game with its update and DLC, so each file gets its own share of it, and never less
/// than what goes into it, as a DLC can compress less than the game does.
static i64 sizeHintFor(const SizeEstimate& estimate, i64 titleBytes) {
    i64 expected = estimate.outputBytes + estimate.marginBytes;
    if (estimate.inputBytes > 0 && titleBytes > 0)
        expected = std::max(titleBytes, (i64)((double)titleBytes * (double)expected / (double)estimate.inputBytes));
    return expected + expected / 16;
}

void App::compressInstalled(const Row& row, const SizeEstimate& estimate, const ConvertOptions& options, ResultLine& result) {
    if (!replacesInstalled()) {
        std::string folder = nspFolder();
        needRoomIn(folder, estimate.outputBytes + estimate.marginBytes);
        auto loaded = loadGame(row.application);
        for (auto& job : loaded->set->jobs) {
            std::string path = joinPath(folder, outputFileName(job, *loaded->set, options));
            NspOutput nsp(path, (int)job.contents.size(), sizeHintFor(estimate, job.inputBytes));
            TitleConverter(options, _keyset).run(job, nsp);
            result.after += nsp.outputBytes();
            logLine("Saved " + path);
            noteSaved(path);
        }
        return;
    }

    needRoom(row.storage, estimate.outputBytes);
    // A title at a time, reading the console afresh each time, as the last one will have changed what's there.
    Replacer replacing = replacer();
    std::set<u64> done;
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
        done.insert(job->main->meta.titleId);
        // A DLC compressing wouldn't change, as it's only a few bytes or compressed already, stays as it is rather than be swapped for the same.
        if (!job->isBaseGame() && isAlreadyCompressed(*job, options))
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
        // What compressing it has freed, which the copy goes on saying for as long as it's installed: what this freed, and for a copy an older
        // version made, what that had freed already, so it goes back to what the game came to before it was ever compressed.
        i64 before = estimate.olderCopy ? estimate.freedBytes : 0;
        found->estimate.freedBytes = options.compress ? std::max<i64>(result.before - result.after + before, 0) : 0;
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
    std::string path = joinPath(folder, game.outputFileName(options));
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
    std::string folder = nspFolder();
    if (installing)
        needRoom(installTarget(), estimate.outputBytes);
    else
        needRoomIn(folder, estimate.outputBytes + estimate.marginBytes);
    for (const TitleJob* job : opened.jobs) {
        checkStop();
        if (installing) {
            u32 version = job->update ? job->update->meta.version : job->main->meta.version;
            InstalledGame game = whatsInstalled(row.application, version, job->isBaseGame(), job->main->meta.titleId);
            result.after += replacer().run(game, *job, options, _keyset, installTarget()).after;
            _rescanInstalled = true;
            continue;
        }
        // What's already compressed stays where it is, as it is.
        if (isAlreadyCompressed(*job, options)) {
            result.after += job->inputBytes;
            continue;
        }
        std::string name = joinPath(folder, outputFileName(*job, *opened.set, options));
        // What's there already is somebody's, and may well be what this is being made from.
        std::string path = name;
        for (int copy = 1; sys::exists(path); copy++)
            path = name.substr(0, name.size() - 4) + (copy == 1 ? std::string(" (repacked).nsp") : format(" (repacked %d).nsp", copy));
        NspOutput nsp(path, (int)job->contents.size(), sizeHintFor(estimate, job->inputBytes));
        TitleConverter(options, _keyset).run(*job, nsp);
        result.after += nsp.outputBytes();
        logLine("Saved " + path);
        noteSaved(path);
    }
}

/// The files a job installed everything in, which can go: one with anything in it not installed yet stays.
std::set<std::string> App::installedFilesLocked(const std::vector<std::string>& installed, bool say) {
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
    auto covers = [](const Row* row, const std::string& path, const IndexedTitle& title) {
        if ((row->mainFile == path && row->titleId == title.id) || (row->updateFile == path && title.type == Cnmt::MetaPatch))
            return true;
        for (size_t i = 0; i < row->dlcFiles.size(); i++) {
            if (row->dlcFiles[i] == path && row->dlcIds[i] == title.id)
                return true;
        }
        return false;
    };
    for (auto& path : candidates) {
        auto known = _fileIndex.find(path);
        bool allDone = known != _fileIndex.end() && std::all_of(known->second.titles.begin(), known->second.titles.end(), [&](const IndexedTitle& title) {
            return std::any_of(done.begin(), done.end(), [&](const Row* row) { return covers(row, path, title); });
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

    std::set<std::string> paths;
    {
        sys::Lock lock(_mutex);
        paths = installedFilesLocked(installed, true);
        for (auto& row : _rows) {
            if (row.tab == TabFiles && row.extracted.empty())
                row.ready = false;
        }
    }
    forgetFileScan();

    int deleted = 0;
    for (auto& path : paths) {
        if (sys::removeFile(path)) {
            deleted++;
            logLine("Deleted " + path);
        } else {
            logLine("Couldn't delete " + path);
        }
    }
    sys::commit(nspFolder());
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
        for (auto& path : installedFilesLocked(installed, false)) {
            if (!remote::isRemote(path))
                paths.insert(path);
        }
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
    dialog->title = one ? "Delete the installed file?" : format("Delete the %d installed files?", (int)paths.size());
    dialog->paragraphs.push_back(format("%s %s, and %s installed now, so deleting %s frees that room.", one ? "It takes" : "They take", formatSize(bytes).c_str(),
                                        one ? "its game is" : "their games are", one ? "it" : "them"));
    dialog->paragraphs.push_back("Once a file is installed, in Settings, can do this by itself.");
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
    dialog->choices.push_back({one ? "Delete it" : "Delete them", [remove] { remove(false); }});
    dialog->choices.push_back({"Always delete", [remove] { remove(true); }});
    dialog->choices.push_back({one ? "Keep it" : "Keep them", nullptr});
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
void App::workThrough(const std::vector<std::string>& keys, const char* whenItFails, const std::function<void(const Row&, ResultLine&)>& work, const std::function<std::string(int, double)>& summary) {
    double started = sys::now();
    bool stopped = false, damaged = false;
    int failed = 0;
    std::string lowBattery;
    for (auto& key : keys) {
        if (_stopAfterGame || damaged) {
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
            fail(damaged ? std::string(e.what()) + ". " + DamagedAdvice : std::string(e.what()));
        } catch (const std::bad_alloc&) {
            fail(NotEnoughMemory);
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
    finishJob(damaged ? "Stopped: a damaged file system" : stopped ? "Stopped" : failed > 0 ? "Finished, with problems" : "Finished",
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
    workThrough(keys, "Not extracted", [&](const Row& row, ResultLine& result) {
        sys::makeDirectories(output);
        if (!sys::isDirectory(output))
            throw ToolError("The folder " + output + " can't be reached. If it's on a USB drive, is the drive plugged in?");
        i64 free = sys::freeSpace(output);
        if (free < row.now + RoomToSpare)
            throw ToolError(format("It needs at least %s free in %s, and there's %s", formatSize(row.now + RoomToSpare).c_str(), output.c_str(), formatSize(free).c_str()));
        i64 bytes = 0;
        forEachTitle(row, [&](const TitleJob& job, const TitleSet& set) {
            // There's no use in doing it again over what's there, and half a game left behind would look like a whole one on the list.
            std::string folder = extractedFolderOf(job, set, output);
            if (ExtractedGame::isOne(folder))
                throw ToolError("It's already in " + folder + ". To extract it again, delete it from Game files first: if it's done, it's under Done on that list");
            // Whatever's left of a folder that isn't a whole game is no use to anyone.
            sys::removeTree(folder);
            try {
                bytes += extractTitle(job, set, output).bytes;
            } catch (...) {
                sys::removeTree(folder);
                throw;
            }
        });
        result.outcome = format("%s extracted", formatSize(bytes).c_str());
        result.after = bytes;
    }, [&](int, double seconds) { return format("Extracted to %s, in %s.", output.c_str(), formatElapsed(seconds).c_str()); });
    closeOpenJob();
    forgetFileScan();
}

void App::check(const std::vector<std::string>& keys) {
    std::string temp = _platform.dataFolder() + "/temp";
    workThrough(keys, "There's a problem", [&](const Row& row, ResultLine& result) {
        sys::makeDirectories(temp);
        forEachTitle(row, [&](const TitleJob& job, const TitleSet&) { checkTitle(job, temp); });
        result.outcome = "It's whole";
    }, [&](int failed, double seconds) {
        std::string what = failed == 0 ? "Every game read back as it should" : failed == 1 ? "One game didn't read back as it should" : format("%d games didn't read back as they should", failed);
        return format("%s, in %s.", what.c_str(), formatElapsed(seconds).c_str());
    });
    closeOpenJob();
}

/// Takes a game off the console, or its files off wherever they are. What people have played stays: saves aren't part of a game.
void App::remove(const std::vector<std::string>& keys) {
    std::vector<std::string> paths, removed;
    workThrough(keys, "Not removed", [&](const Row& row, ResultLine& result) {
        sink().progress("Removing it", 0, 1, 0);
        // A file that's open can't be deleted.
        closeOpenJob();
        if (row.tab == TabInstalled) {
            uninstall(row);
            result.outcome = "Uninstalled";
        } else if (!row.extracted.empty()) {
            deleteFolder(row.extracted);
            paths.push_back(row.extracted);
            result.outcome = "Deleted";
        } else {
            std::vector<std::string> files{row.mainFile, row.updateFile};
            files.insert(files.end(), row.dlcFiles.begin(), row.dlcFiles.end());
            for (auto& path : files) {
                if (path.empty() || std::find(paths.begin(), paths.end(), path) != paths.end())
                    continue;
                if (!sys::removeFile(path) && sys::exists(path))
                    throw ToolError("'" + fileNameOf(path) + "' couldn't be deleted");
                paths.push_back(path);
            }
            result.outcome = "Deleted";
        }
        result.after = 0;
        removed.push_back(row.key);
        logLine(result.outcome + " " + row.name);
    }, [&](int failed, double seconds) { return failed == 0 ? format("Done in %s.", formatElapsed(seconds).c_str()) : failed == 1 ? std::string("One of them has been left where it was.") : format("%d of them have been left where they were.", failed); });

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
        throw ToolError("It's in use: it's open at the moment, or this app was opened through it. Close it and try again");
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

/// The folder of an extracted game, a file at a time, as with thousands of them, all at once would look like it had got stuck.
void App::deleteFolder(const std::string& path) {
    // Whatever the list says, this only ever goes for what's plainly a game.
    if (!ExtractedGame::isOne(path))
        throw ToolError("This folder no longer looks like a game, so it's been left alone");
    std::vector<std::string> folders{path};
    std::vector<std::pair<std::string, i64>> files;
    i64 total = 0;
    for (size_t at = 0; at < folders.size(); at++) {
        sink().counting("Finding its files", (i64)files.size());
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
    Progress progress("Deleting its files", total);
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
        throw ToolError("Part of this folder couldn't be deleted");
}

}  // namespace hbp
