#include "app.h"

#include "../core/remote.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace hbp {

namespace {

const int MinSavingChoices[] = {0, 5, 10, 15, 20, 25, 30, 40, 50};
const int BlockSizeChoices[] = {0x1000, 0x2000, 0x4000, 0x8000, 0x10000};

/// Space on top of the data itself that's kept free while working.
constexpr i64 RoomToSpare = 64LL << 20;

/// A title that wouldn't shrink by even this much is already as small as it gets.
constexpr double NothingToGain = 0.005;

/// A game this small with nothing else to it isn't a game, but something like a forwarder.
constexpr i64 SmallGameBytes = 1 << 20;

constexpr int ListIconSize = 60;
constexpr int JobIconSize = 128;
constexpr u32 ListMagic = 0x4C504248;  // "HBPL"
constexpr u32 ListVersion = 3;
constexpr u32 IndexMagic = 0x46504248;  // "HBPF"
/// 2 has each title's display version, so what's known from before gets read again.
constexpr u32 IndexVersion = 2;

/// Whatever's saved ends with this, so anything that doesn't was cut off.
constexpr const char* LastLine = "end\n";

/// How a remembered answer says that there wasn't one, and why.
constexpr const char* RememberedFailure = "failed ";

/// What every remembered answer starts with. It changes when answers from before can't be gone by, because more games can be read than could be
/// then, or because they weren't right, and they all get worked out again.
constexpr const char* AnswerGeneration = "4|";
/// Answers from the one before are still good, except where it said a game wasn't compressed and had nothing to gain: some were
/// compressed all along, with a part too small to matter or nothing compressing touches, which it couldn't tell then.
constexpr const char* PreviousGeneration = "3|";

/// What the key of a game file starts with on the list of game folders, as it can be on the list of game files as well.
constexpr const char* FolderKeyPrefix = "folder|";
constexpr const char* PickedKeyPrefix = "picked|";

constexpr const char* ReleasesUrl = "https://gitlab.com/api/v4/projects/ismaellozanoperezserrano%2Fhacbrewpacklz/releases?per_page=1";
constexpr const char* DownloadsUrl = "https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/releases/";
constexpr const char* UpdateManifestName = "hacbrewpacklz-update.txt";
constexpr const char* UpdateSignatureName = "hacbrewpacklz-update.sig";
constexpr size_t LargestProgram = 64 << 20;

constexpr const char* StepCompress = "Compress";
/// Installing what's already compressed only copies it across, without compressing any of it again.
constexpr const char* StepCopy = "Copy it across";
constexpr const char* StepPrepare = "Get it ready";
constexpr const char* StepWrite = "Write it";
constexpr const char* StepCheck = "Check every byte";
constexpr const char* StepHash = "Work out its hash";
constexpr const char* StepCheckNsp = "Check what's written";
constexpr const char* StepFirmware = "Read it back";
constexpr const char* StepSwap = "Swap it in";

template <typename T, size_t N>
int choiceIndex(const T (&choices)[N], T value) {
    for (size_t i = 0; i < N; i++) {
        if (choices[i] == value)
            return (int)i;
    }
    return 0;
}

template <typename T, size_t N>
T nextChoice(const T (&choices)[N], T value, int direction) {
    int index = choiceIndex(choices, value) + direction;
    return choices[std::max(0, std::min(index, (int)N - 1))];
}

Color tileColor(const std::string& name) {
    static const Color palette[] = {{52, 118, 196}, {196, 72, 92}, {64, 158, 112}, {150, 96, 190}, {214, 132, 56}, {46, 150, 168}, {120, 128, 148}};
    u32 hash = 5381;
    for (char c : name)
        hash = hash * 33 + (u8)c;
    return palette[hash % (sizeof(palette) / sizeof(palette[0]))];
}

Bytes readBytesFile(const std::string& path) {
    sys::File file(path, sys::File::Mode::Read);
    Bytes data((size_t)file.size());
    if (!data.empty())
        file.read(0, data.data(), data.size());
    return data;
}

std::string readTextFile(const std::string& path) {
    Bytes data = readBytesFile(path);
    return std::string(data.begin(), data.end());
}

/// What was last saved under a name, which may be waiting beside it if the power went at just the wrong moment. Empty if there's nothing.
std::string savedPath(const std::string& path) {
    if (sys::exists(path))
        return path;
    std::string temp = path + ".new";
    return sys::exists(temp) ? temp : std::string();
}

void writeWholeFile(const std::string& path, const void* data, size_t size) {
    auto writeTo = [&](const std::string& target) {
        sys::File file(target, sys::File::Mode::Create);
        if (size > 0)
            file.write(0, data, size);
        file.flush();
    };
    // Written beside the old one, so a power cut can't leave half a file.
    std::string temp = path + ".new";
    writeTo(temp);
    sys::commit(temp);
    sys::removeFile(path);
    try {
        sys::renameFile(temp, path);
    } catch (const ToolError&) {
        // Whatever got in the way of the name, it's no reason to lose what's being saved.
        writeTo(path);
        sys::removeFile(temp);
    }
    sys::commit(path);

    // Better found out now than the next time this opens.
    sys::File written(path, sys::File::Mode::Read);
    if (written.size() != (i64)size)
        throw ToolError(format("%s came to %lld bytes rather than %lld", path.c_str(), (long long)written.size(), (long long)size));
}

/// Over whatever's there, for what's kept in two places, so that there's always a whole copy of it somewhere.
void writeInPlace(const std::string& path, const std::string& text) {
    {
        sys::File file(path, sys::File::Mode::Create);
        file.write(0, text.data(), text.size());
        file.flush();
    }
    sys::commit(path);
    sys::File written(path, sys::File::Mode::Read);
    if (written.size() != (i64)text.size())
        throw ToolError(format("%s came to %lld bytes rather than %lld", path.c_str(), (long long)written.size(), (long long)text.size()));
}

bool endsProperly(const std::string& text) {
    size_t size = strlen(LastLine);
    return text.size() >= size && text.compare(text.size() - size, size, LastLine) == 0;
}

template <typename Fn>
void forEachLine(const std::string& text, Fn fn) {
    size_t position = 0;
    while (position < text.size()) {
        size_t end = text.find('\n', position);
        if (end == std::string::npos)
            end = text.size();
        fn(text.substr(position, end - position));
        position = end + 1;
    }
}

std::string joined(const std::vector<std::string>& parts, const char* separator) {
    std::string text;
    for (auto& part : parts) {
        if (part.empty())
            continue;
        if (!text.empty())
            text += separator;
        text += part;
    }
    return text;
}

std::string fileNameOf(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string withoutExtension(const std::string& name) {
    size_t dot = name.find_last_of('.');
    return dot == std::string::npos ? name : name.substr(0, dot);
}

std::string joinPath(const std::string& folder, const std::string& name) { return folder + (!folder.empty() && folder.back() == '/' ? "" : "/") + name; }

/// The file a row's key is about, if it's a game file.
std::string withoutFolderPrefix(const std::string& key) {
    for (const char* prefix : {FolderKeyPrefix, PickedKeyPrefix}) {
        if (key.rfind(prefix, 0) == 0)
            return key.substr(strlen(prefix));
    }
    return key;
}

bool startsWithNoCase(const std::string& text, const std::string& start) { return text.size() >= start.size() && equalsNoCase(text.substr(0, start.size()), start); }

bool isWithin(const std::string& path, const std::string& folder) {
    if (folder.empty())
        return false;
    return equalsNoCase(path, folder) || startsWithNoCase(path, folder.back() == '/' ? folder : folder + "/");
}

bool isWithinAny(const std::string& path, const std::vector<std::string>& folders) {
    return std::any_of(folders.begin(), folders.end(), [&](const std::string& folder) { return isWithin(path, folder); });
}

/// Whether the first version comes after the second, going by up to three numbers.
bool isNewerVersion(const std::string& a, const std::string& b) {
    int x[3] = {0, 0, 0}, y[3] = {0, 0, 0};
    sscanf(a.c_str(), "%d.%d.%d", &x[0], &x[1], &x[2]);
    sscanf(b.c_str(), "%d.%d.%d", &y[0], &y[1], &y[2]);
    for (int i = 0; i < 3; i++) {
        if (x[i] != y[i])
            return x[i] > y[i];
    }
    return false;
}

class ListWriter {
public:
    void number(u32 value) {
        size_t at = data.size();
        data.resize(at + 4);
        wr32(&data[at], value);
    }
    void big(i64 value) {
        size_t at = data.size();
        data.resize(at + 8);
        wr64(&data[at], (u64)value);
    }
    void text(const std::string& value) {
        number((u32)value.size());
        data.insert(data.end(), value.begin(), value.end());
    }
    void raw(const void* bytes, size_t size) {
        const u8* b = (const u8*)bytes;
        data.insert(data.end(), b, b + size);
    }
    Bytes data;
};

class ListReader {
public:
    explicit ListReader(const Bytes& data) : _data(data) {}
    u32 number() {
        need(4);
        u32 value = rd32(&_data[_at]);
        _at += 4;
        return value;
    }
    i64 big() {
        need(8);
        i64 value = rdi64(&_data[_at]);
        _at += 8;
        return value;
    }
    std::string text() {
        size_t size = number();
        need(size);
        std::string value((const char*)_data.data() + _at, size);
        _at += size;
        return value;
    }
    void raw(void* out, size_t size) {
        need(size);
        memcpy(out, _data.data() + _at, size);
        _at += size;
    }

private:
    void need(size_t size) {
        if (size > _data.size() - _at)
            throw ToolError("The remembered list is cut short");
    }
    const Bytes& _data;
    size_t _at = 0;
};

}  // namespace

/// How the job on the worker thread tells the screen how it's getting on.
class App::Sink : public JobSink {
public:
    explicit Sink(App& app) : _app(app) {}

    void message(const std::string& text) override { _app.logLine(text); }
    void warning(const std::string& text) override { _app.logLine("Warning: " + text); }

    void counting(const char* label, i64 sofar) override {
        bool changed;
        {
            sys::Lock lock(_app._mutex);
            changed = _app._jobLabel != label;
            _app._jobLabel = label;
            _app._jobDone = _app._jobTotal = 0;
            _app._jobFilesDone = sofar;
            _app._jobFilesTotal = 0;
        }
        if (changed)
            _app.logLine(label);
    }

    void files(i64 done, i64 total) override {
        sys::Lock lock(_app._mutex);
        _app._jobFilesDone = done;
        _app._jobFilesTotal = total;
    }

    void progress(const char* label, i64 done, i64 total, i64) override {
        bool changed;
        {
            sys::Lock lock(_app._mutex);
            changed = _app._jobLabel != label;
            double now = sys::now();
            if (changed) {
                _app._jobLabel = label;
                _app._jobRate = 0;
                _app._jobRateDone = done;
                _app._jobRateAt = now;
            } else if (now - _app._jobRateAt >= 1) {
                double rate = (double)(done - _app._jobRateDone) / (now - _app._jobRateAt);
                _app._jobRate = _app._jobRate > 0 ? _app._jobRate * 0.7 + rate * 0.3 : rate;
                _app._jobRateDone = done;
                _app._jobRateAt = now;
            }
            _app._jobDone = done;
            _app._jobTotal = total;
            _app.noteStepLocked(label);
            _app.noteWorkLocked(label, done);
        }
        if (changed)
            _app.logLine(label);
    }

private:
    App& _app;
};

App::App(Platform& platform) : _platform(platform) {
    _sink.reset(new Sink(*this));
    setSink(_sink.get());
}

App::~App() {
    shutdown();
    setSink(nullptr);
}

void App::shutdown() {
    _sink->stop = true;
    stopBrowserReader();
    _worker.join();
    _analyst.join();
    _updateStop = true;
    _updateThread.join();
    {
        sys::Lock lock(_mutex);
        if (_cacheChanged)
            saveCacheLocked();
    }
    saveFileIndex();
    if (_working) {
        _working = false;
        _platform.setWorking(false, false);
    }
    if (!_closedDown && _log) {
        _closedDown = true;
        if (sys::outOfHandlesCount() > 0)
            logLine(format("Asked again %lld times after being told it was out of handles", (long long)sys::outOfHandlesCount()));
        logLine("Closing");
        logFolder(_platform.dataFolder());
    }
}

void App::logLine(const std::string& text) {
    sys::Lock lock(_logMutex);
    std::string line = format("[%7.1f] %s\n", sys::now(), text.c_str());
    if (!_logDecided) {
        _earlyLog.push_back(line);
        return;
    }
    if (!_log)
        return;
    try {
        _log->write(_logPosition, line.data(), line.size());
        _logPosition += (i64)line.size();
        _log->flush();
        // If the console goes down, what's in a file that's still open can go with it, and the file too. Going through the lists is where that's been seen.
        double now = sys::now();
        if (_jobKind == JobKind::Scanning || _jobKind == JobKind::Extracting || now - _logClosedAt >= 1) {
            _logClosedAt = now;
            _log.reset();
            sys::commit(_logPath);
            _log.reset(new sys::File(_logPath, sys::File::Mode::Update));
        }
    } catch (const ToolError&) {
        // A log that can't be written isn't worth stopping for.
    }
}

// -------------------------------------------------------------------------------------------------------------------
// Settings and remembered answers

/// The last two times this ran stay around, as what happened last time is often what's wanted when something's wrong this time.
/// There's only ever the one log, of this time, along with whatever earlier versions left behind, which goes.
void App::rotateLogs() {
    std::string folder = _platform.dataFolder();
    for (const char* old : {"/log.1.txt", "/log.2.txt", "/log-other.txt", "/failure.txt"})
        sys::removeFile(folder + old);
}

/// What's there, as it's the only way of telling afterwards what became of something that was saved.
void App::logFolder(const std::string& folder) {
    std::string files;
    for (auto& entry : sys::list(folder)) {
        if (!entry.isDirectory)
            files += format("%s%s %lld", files.empty() ? "" : ", ", entry.name.c_str(), (long long)entry.size);
    }
    logLine("In " + folder + ": " + (files.empty() ? std::string("nothing") : files));
}

/// Whichever copy is whole. A file from before there were two of them doesn't say whether it is, but it's all there is. The reason's kept for the log,
/// for when something that was saved isn't there.
std::string App::readSaved(const char* name) {
    const std::string paths[] = {_platform.dataFolder() + "/" + name, _platform.backupFolder() + "/" + name, _platform.dataFolder() + "/" + name + ".new"};
    std::string whyNot;
    std::string anything, anythingFrom;
    for (auto& path : paths) {
        std::string text;
        try {
            text = readTextFile(path);
        } catch (const ToolError& e) {
            if (whyNot.empty())
                whyNot = e.what();
            continue;
        }
        if (endsProperly(text)) {
            logLine(format("%s read from %s, %d bytes", name, path.c_str(), (int)text.size()));
            return text;
        }
        if (anythingFrom.empty() && !text.empty()) {
            anything = std::move(text);
            anythingFrom = path;
        }
    }
    if (!anythingFrom.empty()) {
        logLine(format("%s read from %s, %d bytes, with no end to it", name, anythingFrom.c_str(), (int)anything.size()));
        return anything;
    }
    logLine(format("No %s saved yet: %s", name, whyNot.c_str()));
    return "";
}

/// One copy and then the other, so that whenever the power goes, one of them is whole. It's only a problem if neither can be saved.
void App::saveTwice(const char* name, const char* what, const std::string& text) {
    std::string whole = text + LastLine;
    std::string problem;
    int saved = 0;
    for (const std::string& folder : {_platform.backupFolder(), _platform.dataFolder()}) {
        std::string path = folder + "/" + name;
        // The card can be busy for a moment, and the folder may have gone. Neither is worth troubling anyone with.
        constexpr int Tries = 3;
        for (int attempt = 1; attempt <= Tries; attempt++) {
            try {
                writeInPlace(path, whole);
                saved++;
                break;
            } catch (const ToolError& e) {
                problem = e.what();
                logLine(format("Try %d of %d: %s", attempt, Tries, e.what()));
                sys::makeDirectories(folder);
                sys::sleepMs(50 * attempt);
            }
        }
    }
    if (saved == 0)
        noteSaveProblem(what, problem);
    else
        logLine(format("%s saved, %d bytes", name, (int)whole.size()));
}

void App::loadSettings() {
    std::string text = readSaved("settings.txt");
    forEachLine(text, [this](const std::string& line) {
        size_t eq = line.find('=');
        if (eq == std::string::npos)
            return;
        std::string name = line.substr(0, eq);
        std::string word = line.substr(eq + 1);
        long long value = atoll(word.c_str());
        if (name == "minimumsaving")
            _settings.minSaving = MinSavingChoices[choiceIndex(MinSavingChoices, (int)value)];
        else if (name == "hidesmall")
            _settings.hideSmall = value != 0;
        else if (name == "writelog")
            _settings.writeLog = value != 0;
        else if (name == "moresettings")
            _settings.moreSettings = value != 0;
        else if (name == "fromsd")
            _settings.fromSd = value != 0;
        else if (name == "fromusb")
            _settings.fromUsb = value != 0;
        else if (name == "frompcnetwork")
            _settings.fromPcNetwork = value != 0;
        else if (name == "frompccable")
            _settings.fromPcCable = value != 0;
        else if (name == "hidecompressed")
            _settings.hideCompressed = value != 0;
        else if (name == "compress")
            _settings.compress = value != 0;
        else if (name == "level")
            _settings.level = std::max(1, std::min(12, (int)value));
        else if (name == "blocksize")
            _settings.blockSize = BlockSizeChoices[choiceIndex(BlockSizeChoices, (int)value)];
        else if (name == "replace")
            _settings.replaceInstalled = value != 0;
        else if (name == "installto")
            _settings.installToConsole = value != 0;
        // A new name, as the old one was saved off when off was all there was to begin with.
        else if (name == "installgamefiles")
            _settings.installFiles = value != 0;
        else if (name == "deleteinstalled")
            _settings.deleteInstalled = value != 0;
        else if (name == "boost")
            _settings.boost = value != 0;
        else if (name == "warned")
            _settings.warned = value != 0;
        else if (name == "sort")
            _settings.sort = std::max(0, std::min(2, (int)value));
        else if (name == "updates")
            _settings.autoUpdate = value != 0;
        else if (name == "checkwritten")
            _settings.checkResult = value != 0;
        else if (name == "welcomed")
            _settings.welcomed = value != 0;
        else if (name == "nspfolder")
            _settings.nspFolder = word;
        else if (name == "extractfolder")
            _settings.extractFolder = word;
        else if (name == "filesfolder")
            _settings.filesFolder = word;
        else if (name == "gamefolder")
            _settings.gameFolder = word;
    });
}

void App::saveSettings() {
    std::string text = format("moresettings=%d\nwritelog=%d\ninstallto=%d\n", _settings.moreSettings ? 1 : 0, _settings.writeLog ? 1 : 0, _settings.installToConsole ? 1 : 0);
    text += format("fromsd=%d\nfromusb=%d\nfrompcnetwork=%d\nfrompccable=%d\n", _settings.fromSd ? 1 : 0, _settings.fromUsb ? 1 : 0, _settings.fromPcNetwork ? 1 : 0, _settings.fromPcCable ? 1 : 0);
    text += format("minimumsaving=%d\nhidesmall=%d\nhidecompressed=%d\ncompress=%d\nlevel=%d\nblocksize=%d\nreplace=%d\ninstallgamefiles=%d\ndeleteinstalled=%d\nboost=%d\nwarned=%d\nsort=%d\nupdates=%d\ncheckwritten=%d\nwelcomed=%d\n", _settings.minSaving, _settings.hideSmall ? 1 : 0, _settings.hideCompressed ? 1 : 0, _settings.compress ? 1 : 0, _settings.level, _settings.blockSize, _settings.replaceInstalled ? 1 : 0, _settings.installFiles ? 1 : 0, _settings.deleteInstalled ? 1 : 0, _settings.boost ? 1 : 0, _settings.warned ? 1 : 0, _settings.sort, _settings.autoUpdate ? 1 : 0, _settings.checkResult ? 1 : 0, _settings.welcomed ? 1 : 0);
    text += "nspfolder=" + _settings.nspFolder + "\nextractfolder=" + _settings.extractFolder + "\nfilesfolder=" + _settings.filesFolder + "\ngamefolder=" + _settings.gameFolder + "\n";
    saveTwice("settings.txt", "the settings", text);
}

/// Said on the screen, once, as it's the sort of thing nobody would otherwise find out about until it's all been lost.
void App::noteSaveProblem(const std::string& what, const std::string& why) {
    logLine("Couldn't save " + what + ": " + why);
    sys::Lock lock(_logMutex);
    if (_saveProblem.empty() && !_saveProblemShown)
        _saveProblem = "Couldn't save " + what + ". " + why;
}

ConvertOptions App::convertOptions() const {
    ConvertOptions options;
    options.compress = _settings.compress;
    options.level = _settings.level;
    options.blockSize = _settings.blockSize;
    options.minSavingPercent = _settings.minSaving;
    options.threads = sys::workerCount();
    options.tempDir = _platform.dataFolder() + "/temp";
    options.holdInMemory = sys::spareMemory();
    options.keepSmallSections = std::min<i64>(options.holdInMemory, 256LL << 20);
    options.checkResult = _settings.checkResult;
    return options;
}

std::string App::nspFolder() const { return _settings.nspFolder.empty() ? _platform.outputFolder() : _settings.nspFolder; }

std::string App::extractFolder() const { return _settings.extractFolder.empty() ? joinPath(_platform.outputFolder(), "extracted") : _settings.extractFolder; }

std::string App::gameFolder() const { return _settings.gameFolder.empty() ? extractFolder() : _settings.gameFolder; }

/// The folder chosen for the list, or else everywhere it's been asked to look: the SD card, USB drives, and PCs sharing their games.
std::vector<std::string> App::fileRoots() {
    if (!_settings.filesFolder.empty())
        return {_settings.filesFolder};
    std::vector<std::string> roots;
    for (auto& drive : _platform.drives()) {
        if (drive.isUsb ? _settings.fromUsb : _settings.fromSd)
            roots.push_back(drive.root);
    }
    std::vector<std::string> pcs = pcRoots();
    roots.insert(roots.end(), pcs.begin(), pcs.end());
    // Where this puts extracted games is always looked in, wherever that is, as long as what it's on is.
    for (auto& own : {extractFolder()}) {
        bool onUsb = false;
        for (auto& drive : _platform.drives())
            onUsb = onUsb || (drive.isUsb && startsWithNoCase(own, drive.root));
        if ((onUsb ? _settings.fromUsb : _settings.fromSd) && !isWithinAny(own, roots))
            roots.push_back(own);
    }
    return roots;
}

std::vector<std::string> App::rootsOf(int) { return fileRoots(); }

/// The PCs sharing their games just now, that the settings say to look in.
std::vector<std::string> App::pcRoots() {
    std::vector<std::string> roots;
    if (_settings.fromPcNetwork || _settings.fromPcCable) {
        for (auto& peer : remote::peers(_settings.fromPcCable)) {
            if (peer.id == "USB" ? _settings.fromPcCable : _settings.fromPcNetwork)
                roots.push_back("pc:" + peer.id + "/");
        }
    }
    std::sort(roots.begin(), roots.end());
    return roots;
}

/// Where a game file is, to say so on the list when it looks in more than one place.
std::string App::whereIs(const std::string& path) {
    if (remote::isRemote(path)) {
        std::string id = path.substr(3, path.find('/') == std::string::npos ? std::string::npos : path.find('/') - 3);
        return id == "USB" ? "On the PC on the cable" : "On " + id;
    }
    for (auto& drive : _drives) {
        if (startsWithNoCase(path, drive.root))
            return drive.isUsb ? "On " + drive.name : "On the SD card";
    }
    return "";
}

ExtractedGame App::openExtracted(const std::string& path) {
    {
        sys::Lock lock(_mutex);
        if (_openExtracted && _openExtractedPath == path)
            return *_openExtracted;
    }
    auto game = std::make_shared<ExtractedGame>(ExtractedGame::open(path));
    sys::Lock lock(_mutex);
    _openExtracted = game;
    _openExtractedPath = path;
    return *game;
}

void App::forgetFileScan() {
    sys::Lock lock(_mutex);
    _found[0].walked = false;
    _scanned[TabFiles] = false;
}

void App::forgetFolderScan() {
    sys::Lock lock(_mutex);
    _found[0].walked = false;
    _scanned[TabFiles] = false;
    _openExtracted.reset();
    _openExtractedPath.clear();
}

/// Looking through a list or analyzing it can always be picked up again, and has to stop before what it's working from can change.
void App::quietenWorker() {
    if (_jobKind == JobKind::Scanning) {
        _sink->stop = true;
        _worker.join();
    }
    stopAnalyst();
}

void App::stopAnalyst() {
    if (_analystRunning)
        _sink->stop = true;
    _analyst.join();
}

std::string App::cacheKey(const Row& row) const {
    std::string key = withoutFolderPrefix(row.key);
    return AnswerGeneration + (_settings.compress ? format("%s|%s|%d|%d", key.c_str(), row.fingerprint.c_str(), _settings.level, _settings.blockSize) : format("%s|%s|0|0", key.c_str(), row.fingerprint.c_str()));
}

void App::loadCache() {
    forEachLine(readSaved("analysis.txt"), [this](const std::string& line) {
        size_t tab = line.find('\t');
        if (tab == std::string::npos)
            return;
        if (line.rfind(AnswerGeneration, 0) == 0) {
            _cache[line.substr(0, tab)] = line.substr(tab + 1);
            return;
        }
        if (line.rfind(PreviousGeneration, 0) != 0)
            return;
        long long in = 0, out = 0, margin = 0, romFs = 0, stored = 0;
        int compressed = 0;
        bool compressing = !endsWithNoCase(line.substr(0, tab), "|0|0");
        bool askAgain = compressing && sscanf(line.c_str() + tab + 1, "%lld %lld %lld %lld %lld %d", &in, &out, &margin, &romFs, &stored, &compressed) == 6 && !compressed && out >= in;
        if (!askAgain)
            _cache[AnswerGeneration + line.substr(strlen(PreviousGeneration), tab - strlen(PreviousGeneration))] = line.substr(tab + 1);
        _cacheChanged = true;
    });
}

void App::saveCacheLocked() {
    std::string text;
    for (auto& entry : _cache)
        text += entry.first + "\t" + entry.second + "\n";
    _cacheChanged = false;
    _cacheSavedAt = sys::now();
    saveTwice("analysis.txt", "what's been worked out", text);
}

/// With hundreds of games to get through, not after every one of them, and often enough that a power cut wouldn't lose much.
void App::saveCacheSoonLocked() {
    constexpr double SaveEverySeconds = 5;
    _cacheChanged = true;
    if (sys::now() - _cacheSavedAt >= SaveEverySeconds)
        saveCacheLocked();
}

void App::rememberEstimateLocked(const Row& row) {
    const SizeEstimate& e = row.estimate;
    _cache[cacheKey(row)] = format("%lld %lld %lld %lld %lld %d", (long long)e.inputBytes, (long long)e.outputBytes, (long long)e.marginBytes, (long long)e.romFsBytes, (long long)e.romFsStoredBytes, e.alreadyCompressed ? 1 : 0);
    saveCacheSoonLocked();
}

bool App::recallEstimateLocked(Row& row) {
    auto remembered = _cache.find(cacheKey(row));
    if (remembered == _cache.end())
        return false;
    // It would only go the same way again, every time this opened, until it's asked to.
    if (remembered->second.rfind(RememberedFailure, 0) == 0) {
        row.state = RowState::Failed;
        row.message = remembered->second.substr(strlen(RememberedFailure));
        return false;
    }
    long long input, output, margin, romfs, stored;
    int compressed;
    if (sscanf(remembered->second.c_str(), "%lld %lld %lld %lld %lld %d", &input, &output, &margin, &romfs, &stored, &compressed) != 6)
        return false;
    row.hasEstimate = true;
    row.estimate = SizeEstimate{input, output, margin, romfs, stored, compressed != 0};
    return true;
}

void App::loadHidden() {
    forEachLine(readSaved("hidden.txt"), [this](const std::string& line) {
        if (!line.empty() && line + "\n" != LastLine)
            _hidden.insert(line);
    });
}

void App::saveHiddenLocked() {
    std::string text;
    for (auto& key : _hidden)
        text += key + "\n";
    saveTwice("hidden.txt", "which games are hidden", text);
}

/// The lists as they were last time, up on the screen straight away. Each gets gone over afterwards, but finding what a game is called and
/// what it looks like is what takes the time, and that only changes when the game does.
void App::loadList() {
    std::string path = savedPath(_platform.dataFolder() + "/list.cache");
    if (path.empty())
        return;
    try {
        Bytes data = readBytesFile(path);
        ListReader reader(data);
        if (reader.number() != ListMagic || reader.number() != ListVersion)
            return;
        ConvertOptions options = convertOptions();
        u32 count = reader.number();
        sys::Lock lock(_mutex);
        for (u32 i = 0; i < count; i++) {
            Row row;
            row.tab = (int)reader.number();
            row.key = reader.text();
            row.application = (u64)reader.big();
            row.name = reader.text();
            row.version = reader.text();
            row.detail = reader.text();
            row.fingerprint = reader.text();
            row.now = reader.big();
            row.storage = (Storage)reader.number();
            row.extracted = reader.text();
            row.tiny = reader.number() != 0;
            row.hasUpdate = reader.number() != 0;
            if (reader.number() != 0) {
                auto icon = std::make_shared<Image>();
                icon->w = icon->h = ListIconSize;
                icon->pixels.resize((size_t)ListIconSize * ListIconSize);
                reader.raw(icon->pixels.data(), icon->pixels.size() * sizeof(u32));
                row.icon = icon;
            }
            row.tile = tileColor(row.name);
            // What's on the other lists comes from what's known about the files themselves.
            if (row.tab != TabInstalled || !_console || _hidden.count(row.key))
                continue;
            if (recallEstimateLocked(row)) {
                judgeLocked(row, options);
                _sortedByGain[row.tab] = true;
            } else if (row.state == RowState::Failed) {
                row.ticked = false;
            }
            _rows.push_back(std::move(row));
        }
        sortRowsLocked();
    } catch (const ToolError& e) {
        logLine(std::string("The remembered list couldn't be read: ") + e.what());
        sys::Lock lock(_mutex);
        _rows.clear();
    }
}

void App::saveList() {
    sys::Lock saving(_listSaving);
    ListWriter writer;
    {
        sys::Lock lock(_mutex);
        if (!_listChanged)
            return;
        _listChanged = false;
        writer.number(ListMagic);
        writer.number(ListVersion);
        u32 count = 0;
        for (auto& row : _rows)
            count += row.tab == TabInstalled ? 1 : 0;
        writer.number(count);
        for (auto& row : _rows) {
            if (row.tab != TabInstalled)
                continue;
            writer.number((u32)row.tab);
            writer.text(row.key);
            writer.big((i64)row.application);
            writer.text(row.name);
            writer.text(row.version);
            writer.text(row.detail);
            writer.text(row.fingerprint);
            writer.big(row.now);
            writer.number((u32)row.storage);
            writer.text(row.extracted);
            writer.number(row.tiny ? 1 : 0);
            writer.number(row.hasUpdate ? 1 : 0);
            bool hasIcon = row.icon && row.icon->w == ListIconSize && row.icon->h == ListIconSize;
            writer.number(hasIcon ? 1 : 0);
            if (hasIcon)
                writer.raw(row.icon->pixels.data(), row.icon->pixels.size() * sizeof(u32));
        }
    }
    try {
        writeWholeFile(_platform.dataFolder() + "/list.cache", writer.data.data(), writer.data.size());
    } catch (const ToolError& e) {
        noteSaveProblem("the list of games", e.what());
    }
}

/// What's known about the game files, so that those that haven't changed never have to be opened just to find out what they are. It's the same idea
/// as Everything on Windows, which answers from what it has already noted down instead of going to the disk. There's no reading the card's own tables
/// from here, but going through the folders only takes a moment, and it's opening every file that takes the time.
void App::loadFileIndex() {
    std::string path = savedPath(_platform.dataFolder() + "/files.cache");
    if (path.empty())
        return;
    try {
        Bytes data = readBytesFile(path);
        ListReader reader(data);
        if (reader.number() != IndexMagic || reader.number() != IndexVersion)
            return;
        u32 count = reader.number();
        sys::Lock lock(_mutex);
        for (u32 i = 0; i < count; i++) {
            std::string file = reader.text();
            IndexedFile entry;
            entry.size = reader.big();
            entry.extracted = reader.number() != 0;
            entry.problem = reader.text();
            u32 titles = reader.number();
            for (u32 t = 0; t < titles; t++) {
                IndexedTitle title;
                title.id = (u64)reader.big();
                title.type = (u8)reader.number();
                title.version = reader.number();
                title.linked = (u64)reader.big();
                title.bytes = reader.big();
                title.holdsOnlyPart = reader.number() != 0;
                title.name = reader.text();
                title.displayVersion = reader.text();
                if (reader.number() != 0) {
                    auto icon = std::make_shared<Image>();
                    icon->w = icon->h = ListIconSize;
                    icon->pixels.resize((size_t)ListIconSize * ListIconSize);
                    reader.raw(icon->pixels.data(), icon->pixels.size() * sizeof(u32));
                    title.icon = icon;
                }
                entry.titles.push_back(std::move(title));
            }
            _fileIndex.emplace(std::move(file), std::move(entry));
        }
    } catch (const ToolError& e) {
        logLine(std::string("What's known about the game files couldn't be read: ") + e.what());
        sys::Lock lock(_mutex);
        _fileIndex.clear();
    }
    sys::Lock lock(_mutex);
    showIndexRowsLocked(TabFiles, indexedPathsLocked(rootsOf(TabFiles), TabFiles), false);
    logLine(format("Known about %d game files and folders", (int)_fileIndex.size()));
}

void App::saveFileIndex() {
    sys::Lock saving(_indexSaving);
    ListWriter writer;
    {
        sys::Lock lock(_mutex);
        if (!_fileIndexChanged)
            return;
        _fileIndexChanged = false;
        writer.number(IndexMagic);
        writer.number(IndexVersion);
        writer.number((u32)_fileIndex.size());
        for (auto& item : _fileIndex) {
            writer.text(item.first);
            writer.big(item.second.size);
            writer.number(item.second.extracted ? 1 : 0);
            writer.text(item.second.problem);
            writer.number((u32)item.second.titles.size());
            for (auto& title : item.second.titles) {
                writer.big((i64)title.id);
                writer.number(title.type);
                writer.number(title.version);
                writer.big((i64)title.linked);
                writer.big(title.bytes);
                writer.number(title.holdsOnlyPart ? 1 : 0);
                writer.text(title.name);
                writer.text(title.displayVersion);
                bool hasIcon = title.icon && title.icon->w == ListIconSize && title.icon->h == ListIconSize;
                writer.number(hasIcon ? 1 : 0);
                if (hasIcon)
                    writer.raw(title.icon->pixels.data(), title.icon->pixels.size() * sizeof(u32));
            }
        }
    }
    try {
        writeWholeFile(_platform.dataFolder() + "/files.cache", writer.data.data(), writer.data.size());
    } catch (const ToolError& e) {
        noteSaveProblem("what's known about the game files", e.what());
    }
}

// -------------------------------------------------------------------------------------------------------------------
// Starting up

void App::loadKeys() {
    _keysPath.clear();
    _keysProblem.clear();
    for (auto& path : _platform.keyLocations()) {
        if (!sys::exists(path))
            continue;
        try {
            _keyset.load(path);
            _keyset.headerKey();
            if (!_keyset.keyAreaKey(0, 0))
                throw ToolError("key_area_key_application_00 isn't in it");
            _keysPath = path;
            logLine("Keys from " + path);
            return;
        } catch (const ToolError& e) {
            _keysProblem = path + ": " + e.what();
        }
    }
    logLine(_keysProblem.empty() ? "No keys found" : _keysProblem);
}

void App::openLog() {
    try {
        rotateLogs();
        _logPath = _platform.dataFolder() + "/log.txt";
        try {
            _log.reset(new sys::File(_logPath, sys::File::Mode::CreateOnce));
        } catch (const ToolError& e) {
            // There's been a card where this one name can't be created, which is no reason to go without.
            _logProblem = e.what();
            _logPath = _platform.dataFolder() + "/log-other.txt";
            _log.reset(new sys::File(_logPath, sys::File::Mode::Create));
            logLine(_logProblem);
            _logProblem.clear();
        }
    } catch (const ToolError& e) {
        _logProblem = e.what();
        _log.reset();
    }
}

void App::start() {
    try {
        sys::makeDirectories(_platform.dataFolder());
        sys::makeDirectories(_platform.backupFolder());
    } catch (const ToolError&) {
    }
    loadSettings();
    if (_settings.writeLog)
        openLog();
    {
        sys::Lock lock(_logMutex);
        _logDecided = true;
    }
    for (auto& line : std::vector<std::string>(std::move(_earlyLog)))
        logLine(line.substr(line.find(']') + 2, line.size() - line.find(']') - 3));
    logLine(format("hacBrewPackLZ for Switch %s, built %s %s", AppVersion, __DATE__, __TIME__));
    logLine(_platform.aboutSystem());
    logFolder(_platform.dataFolder());
    logFolder(_platform.backupFolder());

    _platform.loadFonts(_font);
    _dark = _platform.prefersDark();
    _memoryLimited = _platform.memoryIsLimited();
    loadCache();
    loadHidden();
    buildOptions();
    buildWelcome();
    loadKeys();
    _drives = _platform.drives();

    _console = _platform.console();
    if (!_console) {
        logLine("The console's services aren't available: " + _platform.consoleProblem());
        _tab = TabFiles;
        _tabShown = TabFiles;
        _scanned[TabInstalled] = true;
    }
    if (_keysPath.empty()) {
        _screen = Screen::NoKeys;
        return;
    }
    // With the app's own folder gone, it's being set up afresh, even if the settings can be had from their other place.
    if (!sys::exists(_platform.dataFolder() + "/settings.txt") && !sys::exists(_platform.dataFolder() + "/settings.txt.new"))
        _settings.welcomed = false;
    if (!_settings.welcomed)
        _screen = Screen::Welcome;
    loadList();
    loadFileIndex();
    logLine(format("Remembered from last time: %d answers, %d games on the lists", (int)_cache.size(), (int)_rows.size()));
    if (_settings.autoUpdate)
        startUpdateCheck(false);
    runInBackground(JobKind::Starting, [this] { startingUp(); });
}

void App::startingUp() {
    // Whatever a power cut left behind goes first, before anything else looks at the console.
    sys::removeTree(_platform.dataFolder() + "/temp");
    if (!_console)
        return;
    try {
        Replacer replacer(*_console, _platform.dataFolder() + "/journal");
        for (auto& line : replacer.recover()) {
            logLine(line);
            sys::Lock lock(_mutex);
            _notes.push_back(line + ".");
        }
    } catch (const ToolError& e) {
        logLine(std::string("Couldn't clear up after last time: ") + e.what());
        sys::Lock lock(_mutex);
        _notes.push_back(std::string("The last job was interrupted, and clearing up after it didn't work. It will be tried again next time. ") + e.what());
    }
}

void App::runInBackground(JobKind kind, std::function<void()> work) {
    _worker.join();
    // A list coming up can go on beside analyzing, unless everything's been asked to stop.
    if (kind != JobKind::Scanning || _sink->stop)
        stopAnalyst();
    {
        sys::Lock lock(_mutex);
        _jobLabel.clear();
        _jobDone = _jobTotal = 0;
        _jobStarted = sys::now();
    }
    {
        sys::Lock lock(_mutex);
        _unexpected.clear();
    }
    _sink->stop = false;
    _scanStop = false;
    _stopAfterGame = false;
    _jobKind = kind;
    _workerRunning = true;
    _dirty = true;
    _worker.start(
        [this, work = std::move(work)] {
            try {
                work();
            } catch (const Cancelled&) {
                logLine("Stopped");
                sys::Lock lock(_mutex);
                _unexpected = "It was stopped before it could say how it went";
            } catch (const std::exception& e) {
                noteUnexpected(e.what());
            } catch (...) {
                noteUnexpected("Something other than a usual error");
            }
            _scanningTab = -1;
            _jobKind = JobKind::None;
            _workerRunning = false;
            _dirty = true;
        },
        -1, 1 << 21);
}

void App::checkScanStop() {
    if (_scanStop)
        throw Cancelled();
    checkStop();
}

void App::noteUnexpected(const std::string& what) {
    logLine("Unexpected failure: " + what);
    sys::Lock lock(_mutex);
    _unexpected = what;
}

void App::startAnalyzing() {
    std::vector<std::string> keys;
    int tab = -1;
    {
        sys::Lock lock(_mutex);
        // The list on the screen first, and then the others that have come up, so that it's not left waiting for anyone to go and look at them.
        if (_autoAnalyze[_tab] || _pickedNow)
            keys = keysToAnalyzeLocked();
        if (!keys.empty())
            tab = listTab();
        for (int other = 0; other < TabSettings && keys.empty() && !_pickedNow; other++) {
            if (other != _tab && _scanned[other] && _autoAnalyze[other] && _scanningTab != other) {
                keys = keysToAnalyzeLocked(other);
                tab = other;
            }
        }
    }
    if (keys.empty())
        return;
    _analyst.join();
    if (!_workerRunning)
        _sink->stop = false;
    _analyzingTab = tab;
    _analystRunning = true;
    _dirty = true;
    _analyst.start(
        [this, keys = std::move(keys)] {
            try {
                analyze(keys);
            } catch (const Cancelled&) {
                logLine("Stopped analyzing");
            } catch (const std::exception& e) {
                logLine(std::string("Unexpected failure: ") + e.what());
            } catch (...) {
                logLine("Unexpected failure");
            }
            _analystRunning = false;
            _dirty = true;
        },
        -1, 1 << 21);
}

std::string App::fingerprintOf(const InstalledGame& game) const {
    std::vector<std::string> ids;
    for (auto& meta : game.metas) {
        for (auto& content : meta.contents)
            ids.push_back(content.id.hex());
    }
    std::sort(ids.begin(), ids.end());
    std::string all;
    for (auto& id : ids)
        all += id;
    u8 hash[32];
    sha256(all.data(), all.size(), hash);
    return toHex(hash, 8);
}

App::Row App::rowFor(const InstalledGame& game) {
    Row row;
    row.tab = TabInstalled;
    row.application = game.applicationId;
    row.key = format("%016llx", (unsigned long long)game.applicationId);
    row.name = game.name.empty() ? format("Title %016llX", (unsigned long long)game.applicationId) : game.name;
    row.version = game.displayVersion;
    row.tile = tileColor(row.name);
    applyContents(row, game);
    return row;
}

/// Everything about a row that comes from what's installed, rather than from what the game calls itself.
void App::applyContents(Row& row, const InstalledGame& game) {
    row.now = game.totalBytes();
    row.blocked = game.blocked;
    row.fingerprint = fingerprintOf(game);
    row.ready = true;

    int dlc = 0;
    bool hasBase = false, hasUpdate = false;
    row.gameVersion = 0;
    for (auto& meta : game.metas) {
        if (meta.key.type == Cnmt::MetaApplication) {
            hasBase = true;
            row.storage = meta.storage;
            row.gameVersion = std::max(row.gameVersion, meta.key.version);
        } else if (meta.key.type == Cnmt::MetaPatch) {
            hasUpdate = true;
            row.gameVersion = std::max(row.gameVersion, meta.key.version);
        } else if (meta.key.type == Cnmt::MetaAddOnContent) {
            dlc++;
        }
    }
    row.tiny = hasBase && !hasUpdate && dlc == 0 && row.now < SmallGameBytes;
    row.hasUpdate = hasUpdate;

    std::string version = row.version.empty() ? "" : "Version " + row.version;
    if (hasUpdate)
        version += version.empty() ? "With its update" : " with its update";
    row.detail = joined({version, dlc == 0 ? "" : format("%d DLC", dlc), row.storage == Storage::Nand ? "On the console" : row.storage == Storage::Sd ? "On the SD card" : ""}, "  \xC2\xB7  ");

    if (row.blocked.empty() && !hasBase)
        row.blocked = "Its base game isn't installed, so it can't be rebuilt";
    if (row.blocked.empty() && row.storage == Storage::GameCard)
        row.blocked = "It's on a game card";
}

std::shared_ptr<Image> App::listIconFrom(const Bytes& jpeg) {
    Image decoded;
    if (jpeg.empty() || !_platform.decodeIcon(jpeg, decoded))
        return nullptr;
    return std::make_shared<Image>(decoded.scaledTo(ListIconSize, ListIconSize));
}

void App::setRowIcon(Row& row, const Bytes& jpeg) {
    if (auto icon = listIconFrom(jpeg))
        row.icon = icon;
}

void App::updateFreeSpace() {
    i64 freeSd = -1, totalSd = 0, freeNand = -1, totalNand = 0, freeUsb = -1, totalUsb = 0;
    if (_console) {
        freeSd = _console->freeBytes(Storage::Sd);
        totalSd = _console->totalBytes(Storage::Sd);
        freeNand = _console->freeBytes(Storage::Nand);
        totalNand = _console->totalBytes(Storage::Nand);
    }
    auto drives = _platform.drives();
    std::string folder = nspFolder();
    const Drive* usb = nullptr;
    for (auto& drive : drives) {
        if (drive.isUsb && (!usb || startsWithNoCase(folder, drive.root)))
            usb = &drive;
    }
    if (usb) {
        freeUsb = sys::freeSpace(usb->root);
        totalUsb = sys::totalSpace(usb->root);
    }
    sys::Lock lock(_mutex);
    _freeSd = freeSd;
    _totalSd = totalSd;
    _freeNand = freeNand;
    _totalNand = totalNand;
    _freeUsb = freeUsb;
    _totalUsb = totalUsb;
    _dirty = true;
}

/// A row as it now is takes the place of the one before it, keeping what's been done to it. It's locked by whoever calls this.
void App::bringIn(Row row, std::map<std::string, Row>* previous) {
    if (previous) {
        auto before = previous->find(row.key);
        if (before != previous->end()) {
            if (!row.icon)
                row.icon = before->second.icon;
            row.bigIcon = before->second.bigIcon;
            row.ticked = before->second.ticked;
            row.byHand = before->second.byHand;
            row.state = before->second.state;
            row.message = before->second.message;
            row.freed = before->second.freed;
        }
    }
    if (_hidden.count(row.key))
        return;
    if (recallEstimateLocked(row)) {
        judgeLocked(row, convertOptions());
        _sortedByGain[row.tab] = true;
    } else if (!row.blocked.empty() || (row.state == RowState::Failed && !row.byHand)) {
        row.ticked = false;
    }
    _listChanged = _listChanged || row.tab == TabInstalled;
    _rows.push_back(std::move(row));
}

void App::scanInstalled() {
    double started = sys::now();
    struct SaveAtTheEnd {
        App& app;
        ~SaveAtTheEnd() { app.saveList(); }
    } save{*this};

    auto list = _console->listApplications();
    updateFreeSpace();
    std::set<std::string> present;
    for (u64 id : list)
        present.insert(format("%016llx", (unsigned long long)id));
    {
        sys::Lock lock(_mutex);
        _jobCount = (int)list.size();
        _jobIndex = 0;
        size_t before = _rows.size();
        _rows.erase(std::remove_if(_rows.begin(), _rows.end(), [&](const Row& r) { return r.tab == TabInstalled && !present.count(r.key); }), _rows.end());
        _listChanged = _listChanged || _rows.size() != before;
    }

    // What's installed only takes a moment to find out, and if a game's contents are what they were, so is what it's called.
    std::vector<InstalledGame> described(list.size());
    std::vector<char> readable(list.size(), 0);
    std::atomic<int> gone{0};
    parallelFor(sys::workerCount(), (int)list.size(), [&](int index, int) {
        checkScanStop();
        size_t i = (size_t)index;
        try {
            described[i] = _console->describe(list[i]);
            readable[i] = 1;
        } catch (const ToolError& e) {
            logLine(format("%016llx can't be read: %s", (unsigned long long)list[i], e.what()));
        }
        sys::Lock lock(_mutex);
        _jobIndex = ++gone;
    });

    std::vector<InstalledGame> toRead;
    for (size_t i = 0; i < list.size(); i++) {
        if (!readable[i])
            continue;
        InstalledGame& game = described[i];
        std::string key = format("%016llx", (unsigned long long)list[i]);
        sys::Lock lock(_mutex);
        Row* known = findLocked(key);
        // What's archived, or on a cartridge that may not even be in there, has nothing here to work with.
        if (game.totalBytes() == 0) {
            if (known) {
                _rows.erase(_rows.begin() + (known - _rows.data()));
                _listChanged = true;
            }
            continue;
        }
        if (_hidden.count(key))
            continue;
        if (known && known->fingerprint == fingerprintOf(game) && !known->name.empty()) {
            std::string before = known->detail;
            applyContents(*known, game);
            judgeLocked(*known, convertOptions());
            _listChanged = _listChanged || known->detail != before;
        } else {
            toRead.push_back(std::move(game));
        }
    }
    logLine(format("%d games installed, %d of them not seen before, gone over in %.1f s", (int)list.size(), (int)toRead.size(), sys::now() - started));

    {
        sys::Lock lock(_mutex);
        _jobCount = (int)toRead.size();
        _jobIndex = 0;
        sortRowsLocked();
        _dirty = true;
    }

    // Each of the rest goes on the list as soon as it's known, with as many being read at a time as there are cores to read them.
    double readingStarted = sys::now();
    std::atomic<int> read{0};
    parallelFor(sys::workerCount(), (int)toRead.size(), [&](int index, int) {
        checkScanStop();
        InstalledGame& game = toRead[(size_t)index];
        try {
            _console->readControl(game);
        } catch (const ToolError& e) {
            logLine(format("The name of %016llx can't be read: %s", (unsigned long long)game.applicationId, e.what()));
        }
        Row row = rowFor(game);
        setRowIcon(row, game.icon);

        int count;
        {
            sys::Lock lock(_mutex);
            std::map<std::string, Row> previous;
            if (Row* known = findLocked(row.key)) {
                previous.emplace(row.key, *known);
                previous[row.key].icon = nullptr;
                _rows.erase(_rows.begin() + (known - _rows.data()));
            }
            bringIn(std::move(row), &previous);
            count = ++read;
            if (count % 16 == 0 || count == (int)toRead.size())
                sortRowsLocked();
            _jobIndex = count;
            _dirty = true;
        }
        // Getting this far shouldn't have to be done again if the app gets closed part way through the list.
        if (count % 64 == 0)
            saveList();
    });
    if (read > 0)
        logLine(format("Read the names and icons of %d games in %.1f s", read.load(), sys::now() - readingStarted));
}


/// Going through the folders one level at a time, with every level shared out among the threads. It needn't ask about anything but names, except for
/// the size of what turns out to be a game.
App::FoundGames App::lookForGames(const std::vector<std::string>& roots) {
    FoundGames found;
    // Which PCs this looked in, to look again when that changes.
    {
        std::vector<std::string> pcs;
        for (auto& root : roots) {
            if (remote::isRemote(root))
                pcs.push_back(root);
        }
        std::sort(pcs.begin(), pcs.end());
        sys::Lock lock(_pcsMutex);
        _pcsLookedIn = std::move(pcs);
    }
    std::vector<std::string> skip = _platform.foldersToSkip();
    std::vector<std::string> level;
    for (auto& root : roots) {
        if (sys::isDirectory(root) && std::find(level.begin(), level.end(), root) == level.end())
            level.push_back(root);
    }

    int folders = 0;
    std::set<std::string> seen(level.begin(), level.end());
    sys::Mutex collecting;
    while (!level.empty()) {
        logLine(format("Looking through %d folders, starting with %s", (int)level.size(), level[0].c_str()));
        folders += (int)level.size();
        std::vector<std::string> next;
        // Going through folders as fast as it can has been seen to bring down custom firmware's fs.mitm module, and the console with it.
        constexpr int AtOnce = 2;
        parallelFor(AtOnce, (int)level.size(), [&](int index, int) {
            checkScanStop();
            const std::string& folder = level[(size_t)index];
            std::vector<sys::DirEntry> entries = sys::list(folder, false);
            auto has = [&](const char* name) { return std::any_of(entries.begin(), entries.end(), [&](const sys::DirEntry& e) { return e.isDirectory && equalsNoCase(e.name, name); }); };

            // What's in the folder of an extracted game is that game, whatever else it may look like.
            if (has("exefs") && has("control")) {
                i64 npdm = sys::fileSize(folder + "/exefs/main.npdm"), nacp = sys::fileSize(folder + "/control/control.nacp");
                if (npdm >= 0 && nacp >= 0) {
                    i64 romFs = (i64)sys::list(folder + "/romfs", false).size();
                    sys::Lock lock(collecting);
                    found.extracted.emplace_back(folder, npdm + nacp + (romFs << 32));
                }
                return;
            }

            std::vector<std::string> within;
            std::vector<std::pair<std::string, i64>> games;
            for (auto& entry : entries) {
                std::string inside = joinPath(folder, entry.name);
                if (entry.isDirectory) {
                    // A game's own files, even with the rest of it missing, can be thousands of folders of what isn't game files.
                    if (equalsNoCase(entry.name, "romfs") || equalsNoCase(entry.name, "exefs"))
                        continue;
                    if (std::none_of(skip.begin(), skip.end(), [&](const std::string& s) { return equalsNoCase(inside, s); }))
                        within.push_back(std::move(inside));
                } else if (FileArchive::isGameFile(inside)) {
                    games.emplace_back(inside, entry.size >= 0 ? entry.size : sys::fileSize(inside));
                }
            }
            sys::Lock lock(collecting);
            next.insert(next.end(), within.begin(), within.end());
            found.files.insert(found.files.end(), games.begin(), games.end());
        });
        level.clear();
        for (auto& folder : next) {
            if (seen.insert(folder).second)
                level.push_back(folder);
        }
    }

    auto byName = [](const std::pair<std::string, i64>& a, const std::pair<std::string, i64>& b) {
        return std::lexicographical_compare(a.first.begin(), a.first.end(), b.first.begin(), b.first.end(), [](char x, char y) { return tolower((u8)x) < tolower((u8)y); });
    };
    std::sort(found.files.begin(), found.files.end(), byName);
    std::sort(found.extracted.begin(), found.extracted.end(), byName);
    logLine(format("Went through %d folders, and found %d game files and %d extracted games", folders, (int)found.files.size(), (int)found.extracted.size()));
    return found;
}

/// What it takes to put a game file or an extracted game on a list, which is a few small reads and an icon to decode.
App::IndexedFile App::readIndexEntry(const std::string& path, i64 size, bool extracted, const std::function<void()>& waiting) {
    IndexedFile entry;
    entry.size = size;
    entry.extracted = extracted;
    // A PC that's sharing a file can say what's in it far faster than reading it from here, over the network, would.
    if (remote::isRemote(path) && fromPc(path, entry, waiting))
        return entry;
    logLine("Opening " + path);
    try {
        if (extracted) {
            ExtractedGame game = openExtracted(path);
            IndexedTitle title;
            title.id = game.titleId;
            title.type = Cnmt::MetaApplication;
            title.version = game.version;
            title.bytes = game.inputBytes;
            title.name = game.name;
            title.icon = listIconFrom(ExtractedGame::readIcon(path));
            entry.titles.push_back(std::move(title));
        } else {
            TitleSet set(_keyset);
            set.add(std::make_shared<FileArchive>(path));
            for (auto& summary : set.summarize()) {
                IndexedTitle title;
                title.id = summary.titleId;
                title.type = summary.type;
                title.version = summary.version;
                title.linked = summary.linkedId;
                title.bytes = summary.bytes;
                title.holdsOnlyPart = summary.holdsOnlyPart;
                title.name = summary.name;
                title.displayVersion = summary.displayVersion;
                title.icon = listIconFrom(summary.icon);
                entry.titles.push_back(std::move(title));
            }
            if (!set.problems.empty())
                entry.problem = set.problems[0].message;
        }
    } catch (const ToolError& e) {
        entry.problem = e.what();
    }
    if (!entry.problem.empty())
        logLine(path + ": " + entry.problem);
    return entry;
}

static std::vector<std::string> splitOn(const std::string& text, char separator) {
    std::vector<std::string> parts;
    size_t start = 0;
    for (;;) {
        size_t end = text.find(separator, start);
        parts.push_back(text.substr(start, end == std::string::npos ? std::string::npos : end - start));
        if (end == std::string::npos)
            return parts;
        start = end + 1;
    }
}

/// What the PC says is in a file it shares. False if it can't say, as an older version can't, and it's to be read from here.
bool App::fromPc(const std::string& path, IndexedFile& entry, const std::function<void()>& waiting) {
    Bytes answer;
    try {
        if (!remote::describe(path, answer, waiting ? waiting : [this] { checkScanStop(); }))
            return false;
    } catch (const ToolError&) {
        return false;
    }
    // Lines, a blank line, then the icons one after another.
    std::string text(answer.begin(), answer.end());
    size_t end = text.find("\n\n");
    if (end == std::string::npos)
        return false;
    size_t iconAt = end + 2;
    std::vector<IndexedTitle> titles;
    std::string problem;
    for (auto& line : splitOn(text.substr(0, end), '\n')) {
        auto fields = splitOn(line, '\t');
        if (fields.size() == 2 && fields[0] == "P") {
            problem = fields[1];
        } else if (fields.size() >= 9 && fields[0] == "T") {
            IndexedTitle title;
            title.id = strtoull(fields[1].c_str(), nullptr, 16);
            title.type = (u8)atoi(fields[2].c_str());
            title.version = (u32)strtoul(fields[3].c_str(), nullptr, 10);
            title.linked = strtoull(fields[4].c_str(), nullptr, 16);
            title.bytes = atoll(fields[5].c_str());
            title.holdsOnlyPart = fields[6] == "1";
            size_t iconSize = (size_t)atoll(fields[7].c_str());
            // An earlier PC version leaves out the display version.
            if (fields.size() >= 10) {
                title.displayVersion = fields[8];
                title.name = fields[9];
            } else {
                title.name = fields[8];
            }
            if (iconAt + iconSize > answer.size())
                return false;
            if (iconSize > 0)
                title.icon = listIconFrom(Bytes(answer.begin() + (std::ptrdiff_t)iconAt, answer.begin() + (std::ptrdiff_t)(iconAt + iconSize)));
            iconAt += iconSize;
            titles.push_back(std::move(title));
        }
    }
    entry.titles = std::move(titles);
    entry.problem = problem;
    if (!problem.empty())
        logLine(path + ": " + problem);
    return true;
}

/// Whatever's known of that's under those folders, and belongs on that list.
std::vector<std::string> App::indexedPathsLocked(const std::vector<std::string>& roots, int tab) {
    std::vector<std::string> paths;
    for (auto& item : _fileIndex) {
        if (isWithinAny(item.first, roots))
            paths.push_back(item.first);
    }
    return paths;
}

/// Which update goes with which base game comes out the same as TitleSet::group, with every file a row of its own. Nothing has to be opened to tell.
std::vector<App::Row> App::rowsFromIndexLocked(int tab, const std::vector<std::string>& paths) {
    struct Known {
        const std::string* path;
        const IndexedFile* file;
        const IndexedTitle* title;
    };
    std::vector<Known> bases, updates, others;
    std::vector<Row> rows;
    std::string prefix = tab == TabPicked ? PickedKeyPrefix : "";

    // An extracted game is the game, and what's been made from its folder is done. Other files of the same game are noted on it.
    std::set<u64> inFolders, madeFromFolders;
    std::map<u64, std::vector<std::string>> alsoAsFiles;
    if (tab == TabFiles) {
        for (auto& path : paths) {
            auto found = _fileIndex.find(path);
            if (found != _fileIndex.end() && found->second.extracted && !found->second.titles.empty())
                inFolders.insert(found->second.titles[0].id);
        }
        for (auto& path : paths) {
            auto found = _fileIndex.find(path);
            if (found == _fileIndex.end() || found->second.extracted || !containsNoCase(path, "[LZ4]"))
                continue;
            for (auto& title : found->second.titles) {
                if (inFolders.count(title.id))
                    madeFromFolders.insert(title.id);
            }
        }
    }

    for (auto& path : paths) {
        auto found = _fileIndex.find(path);
        if (found == _fileIndex.end())
            continue;
        const IndexedFile& file = found->second;
        if (file.extracted) {
            if (file.titles.empty())
                continue;
            const IndexedTitle& title = file.titles[0];
            Row row;
            row.tab = tab;
            row.key = (tab == TabPicked ? std::string(PickedKeyPrefix) : std::string()) + path;
            row.fingerprint = format("%lld", (long long)title.bytes);
            row.name = title.name;
            row.detail = joined({title.version ? format("v%u", title.version) : "", fileNameOf(path)}, "  \xC2\xB7  ");
            row.tile = tileColor(row.name);
            row.now = title.bytes;
            row.application = title.id;
            row.gameVersion = title.version;
            row.extracted = path;
            row.detail = joined({row.detail, whereIs(path)}, "  \xC2\xB7  ");
            row.tiny = tab != TabPicked && title.bytes < SmallGameBytes;
            row.icon = title.icon;
            if (madeFromFolders.count(title.id)) {
                row.state = RowState::Done;
                row.ticked = false;
            }
            rows.push_back(std::move(row));
            continue;
        }
        for (auto& title : file.titles) {
            if (inFolders.count(title.id) || inFolders.count(title.linked)) {
                if (!madeFromFolders.count(title.id))
                    alsoAsFiles[title.type == Cnmt::MetaApplication ? title.id : title.linked].push_back("It's also in '" + fileNameOf(path) + "'");
                continue;
            }
            Known known{&path, &file, &title};
            if (title.type == Cnmt::MetaApplication)
                bases.push_back(known);
            else if (title.type == Cnmt::MetaPatch)
                updates.push_back(known);
            else if (title.type == Cnmt::MetaAddOnContent)
                others.push_back(known);
        }
    }

    auto addRow = [&](const Known& main, const Known* update, const std::vector<Known>& dlcs = {}, std::vector<std::string> notes = {}, bool compressed = false) {
        const IndexedTitle& title = *main.title;
        Row row;
        row.tab = tab;
        row.key = prefix + *main.path + format("#%016llx", (unsigned long long)title.id);
        row.titleId = title.id;
        row.mainFile = *main.path;
        i64 bytes = title.bytes;
        if (update) {
            row.updateFile = *update->path;
            // Together in a file with nothing else in it, the whole file is theirs.
            bytes = update->path == main.path && main.file->titles.size() == 2 ? main.file->size : bytes + update->title->bytes;
        }
        for (auto& dlc : dlcs) {
            row.dlcFiles.push_back(*dlc.path);
            row.dlcIds.push_back(dlc.title->id);
            bytes += dlc.title->bytes;
        }
        row.notes = std::move(notes);
        bool isBase = title.type == Cnmt::MetaApplication;
        row.fingerprint = format("%lld", (long long)bytes);
        std::string fileName = withoutExtension(fileNameOf(*main.path));
        size_t bracket = fileName.find('[');
        std::string dlcName = bracket != std::string::npos && bracket > 0 ? fileName.substr(0, bracket) : fileName;
        while (!dlcName.empty() && dlcName.back() == ' ')
            dlcName.pop_back();
        dlcName += " (DLC)";
        row.name = update && !update->title->name.empty() ? update->title->name : !title.name.empty() ? title.name : isBase ? fileName : dlcName;
        std::string what = !isBase ? format("DLC v%u", title.version)
                         : compressed || containsNoCase(fileNameOf(*main.path), "[LZ4]") ? format("compressed, v%u", title.version)
                         : update ? format("base v%u + update v%u, repacked as one title", title.version, update->title->version)
                                  : format("base v%u", title.version);
        // A row of DLC alone already says it's DLC.
        int dlcCount = (int)dlcs.size() + (isBase ? 0 : 1);
        bool sayDlc = isBase ? dlcCount > 0 : dlcCount > 1;
        row.detail = joined({what, sayDlc ? format("%d DLC", dlcCount) : "", fileNameOf(*main.path), whereIs(*main.path)}, "  \xC2\xB7  ");
        row.tile = tileColor(row.name);
        row.now = bytes;
        row.application = isBase ? title.id : title.linked;
        row.tiny = isBase && !update && tab != TabPicked && bytes < SmallGameBytes;
        row.hasUpdate = update != nullptr;
        row.gameVersion = update ? std::max(title.version, update->title->version) : title.version;
        row.version = update && !update->title->displayVersion.empty() ? update->title->displayVersion : title.displayVersion;
        row.icon = update && update->title->icon ? update->title->icon : title.icon;
        if (title.holdsOnlyPart && !update)
            row.blocked = "This only holds part of the game, and the rest of it is in its update";
        // What this tool made, as new as what it was made from, is compressed, without having to read it to know. All that's left is
        // installing it, if game files get installed.
        if (compressed) {
            row.hasEstimate = true;
            row.estimate.inputBytes = row.estimate.outputBytes = bytes;
            row.estimate.alreadyCompressed = true;
            row.ticked = installsGameFiles();
        }
        rows.push_back(std::move(row));
    };

    // What's been picked out to install is each file as it is. The lists have one row for each game, with its update and its DLC, as the
    // installed games do, and of several copies of the same one, the newest. What this tool already compressed takes the place of what it
    // was made from when it's as new.
    if (tab != TabPicked) {
        auto isOwnOutput = [](const Known& k) { return containsNoCase(fileNameOf(*k.path), "[LZ4]"); };
        auto isNcz = [](const Known& k) { return endsWithNoCase(*k.path, ".nsz") || endsWithNoCase(*k.path, ".xcz"); };
        // The newest, and of copies just as new, one that isn't packed with NCZ, as that takes longer to read.
        auto newest = [&](std::vector<Known> copies, const char* kind, std::vector<std::string>& notes) {
            std::stable_sort(copies.begin(), copies.end(), [&](const Known& a, const Known& b) {
                if (a.title->version != b.title->version)
                    return a.title->version > b.title->version;
                return !isNcz(a) && isNcz(b);
            });
            for (size_t i = 1; i < copies.size(); i++) {
                std::string where = fileNameOf(*copies[i].path);
                notes.push_back(copies[i].title->version == copies[0].title->version ? format("Another copy of this %s is in '%s'", kind, where.c_str())
                                                                                     : format("An older %s, v%u, is in '%s'", kind, copies[i].title->version, where.c_str()));
            }
            return copies[0];
        };
        auto choose = [&](const std::vector<Known>& all, const std::vector<Known>& updatesFor, const char* kind, std::vector<std::string>& notes, Known& main, Known& update) {
            std::vector<Known> originals, compressed;
            for (auto& k : all)
                (isOwnOutput(k) ? compressed : originals).push_back(k);
            update = Known{nullptr, nullptr, nullptr};
            u32 madeFrom = 0;
            if (!originals.empty()) {
                main = newest(originals, kind, notes);
                if (!updatesFor.empty()) {
                    Known candidate = newest(updatesFor, "update", notes);
                    bool goesWith = candidate.title->version > main.title->version || (candidate.title->version == main.title->version && main.title->holdsOnlyPart);
                    if (goesWith)
                        update = candidate;
                    else
                        notes.push_back(format("Its update v%u in '%s' was left aside, as the base game is already v%u", candidate.title->version, fileNameOf(*candidate.path).c_str(), main.title->version));
                }
                madeFrom = std::max(main.title->version, update.title ? update.title->version : 0u);
            }
            std::stable_sort(compressed.begin(), compressed.end(), [](const Known& a, const Known& b) { return a.title->version > b.title->version; });
            if (!compressed.empty() && (originals.empty() || compressed[0].title->version >= madeFrom)) {
                for (size_t i = 1; i < compressed.size(); i++)
                    notes.push_back(format("Another compressed copy, v%u, is in '%s'", compressed[i].title->version, fileNameOf(*compressed[i].path).c_str()));
                if (!originals.empty()) {
                    std::string from = "'" + fileNameOf(*main.path) + "'" + (update.title ? " and '" + fileNameOf(*update.path) + "'" : std::string());
                    notes.insert(notes.begin(), "Compressed from " + from + ", which are here too");
                }
                main = compressed[0];
                update = Known{nullptr, nullptr, nullptr};
                return true;
            }
            for (auto& older : compressed)
                notes.push_back(format("An older compressed copy, v%u, is in '%s'. Compressing again makes one of v%u", older.title->version, fileNameOf(*older.path).c_str(), madeFrom));
            return false;
        };

        // Games in the order they're first come across, each with whatever there is of it.
        std::vector<u64> order;
        std::map<u64, std::vector<Known>> basesOf;
        std::map<u64, std::map<u64, std::vector<Known>>> dlcOf;
        auto note = [&](u64 application) {
            if (!basesOf.count(application) && !dlcOf.count(application))
                order.push_back(application);
        };
        for (auto& base : bases) {
            note(base.title->id);
            basesOf[base.title->id].push_back(base);
        }
        for (auto& other : others) {
            note(other.title->linked);
            dlcOf[other.title->linked][other.title->id].push_back(other);
        }
        for (u64 application : order) {
            std::vector<std::string> notes;
            Known main{nullptr, nullptr, nullptr}, update{nullptr, nullptr, nullptr};
            bool compressed = true;
            bool hasBase = basesOf.count(application) > 0;
            if (hasBase) {
                std::vector<Known> updatesFor;
                for (auto& candidate : updates) {
                    if (candidate.title->linked == application)
                        updatesFor.push_back(candidate);
                }
                compressed = choose(basesOf[application], updatesFor, "base game", notes, main, update);
            }
            std::vector<Known> dlcs;
            for (auto& dlc : dlcOf[application]) {
                std::vector<std::string> dlcNotes;
                Known chosen{nullptr, nullptr, nullptr}, none{nullptr, nullptr, nullptr};
                compressed = choose(dlc.second, {}, "DLC", dlcNotes, chosen, none) && compressed;
                for (auto& text : dlcNotes)
                    notes.push_back(format("DLC %016llX: ", (unsigned long long)dlc.first) + text);
                dlcs.push_back(chosen);
            }
            if (!hasBase) {
                main = dlcs[0];
                dlcs.erase(dlcs.begin());
            }
            addRow(main, update.title ? &update : nullptr, dlcs, std::move(notes), compressed);
        }
        for (auto& row : rows) {
            if (!row.extracted.empty() && alsoAsFiles.count(row.application))
                row.notes = alsoAsFiles[row.application];
        }
        return rows;
    }

    std::set<u64> done;
    for (auto& base : bases) {
        u64 id = base.title->id;
        if (!done.insert(id).second)
            continue;
        std::vector<Known> copies;
        for (auto& other : bases) {
            if (other.title->id == id)
                copies.push_back(other);
        }
        std::stable_sort(copies.begin(), copies.end(), [](const Known& a, const Known& b) { return a.title->version > b.title->version; });
        const Known* update = nullptr;
        for (auto& candidate : updates) {
            if (candidate.title->linked == id && (!update || candidate.title->version > update->title->version))
                update = &candidate;
        }
        bool taken = false;
        for (auto& copy : copies) {
            bool goesWith = update && !taken && (update->title->version > copy.title->version || (update->title->version == copy.title->version && copy.title->holdsOnlyPart));
            taken = taken || goesWith;
            addRow(copy, goesWith ? update : nullptr);
        }
    }
    for (auto& other : others)
        addRow(other, nullptr);
    return rows;
}

/// What's known by now goes on the list in place of what was there, keeping what's been done to each.
void App::showIndexRowsLocked(int tab, const std::vector<std::string>& paths, bool ready) {
    std::map<std::string, Row> previous;
    for (auto& row : _rows) {
        if (row.tab == tab)
            previous.emplace(row.key, row);
    }
    std::vector<Row> rows = rowsFromIndexLocked(tab, paths);
    _rows.erase(std::remove_if(_rows.begin(), _rows.end(), [&](const Row& r) { return r.tab == tab; }), _rows.end());
    for (auto& row : rows) {
        row.ready = ready;
        bringIn(std::move(row), &previous);
    }
    sortRowsLocked();
    _dirty = true;
}

/// A list of what's in some folders. Only what's new or has changed gets opened, so after the first time, all it takes is going through the folders.
void App::scanTab(int tab) {
    double started = sys::now();
    {
        sys::Lock lock(_mutex);
        _jobIndex = 0;
        _jobCount = 0;
    }
    updateFreeSpace();
    std::vector<std::string> roots = rootsOf(tab);

    FoundGames& found = _found[0];
    if (!found.walked) {
        // Going through a whole card can take a while, and there's no need to wait for it to get on with what was there last time, if it still is.
        std::vector<std::string> known;
        std::vector<i64> sizes;
        std::vector<char> extracted;
        {
            sys::Lock lock(_mutex);
            known = indexedPathsLocked(roots, tab);
            for (auto& path : known) {
                sizes.push_back(_fileIndex[path].size);
                extracted.push_back(_fileIndex[path].extracted ? 1 : 0);
            }
        }
        std::vector<std::string> stillThere;
        for (size_t i = 0; i < known.size(); i++) {
            checkScanStop();
            if (extracted[i] ? sys::isDirectory(known[i]) : sys::fileSize(known[i]) == sizes[i])
                stillThere.push_back(known[i]);
        }
        {
            sys::Lock lock(_mutex);
            showIndexRowsLocked(tab, stillThere, true);
        }

        FoundGames fresh = lookForGames(roots);
        fresh.walked = true;
        sys::Lock lock(_mutex);
        found = std::move(fresh);
    }

    struct ToRead {
        std::string path;
        i64 size;
        bool extracted;
    };
    std::vector<ToRead> toRead;
    std::vector<std::string> paths;
    {
        sys::Lock lock(_mutex);
        std::set<std::string> there;
        auto consider = [&](const std::pair<std::string, i64>& item, bool extracted) {
            there.insert(item.first);
            paths.push_back(item.first);
            auto known = _fileIndex.find(item.first);
            if (known == _fileIndex.end() || known->second.size != item.second || known->second.extracted != extracted)
                toRead.push_back(ToRead{item.first, item.second, extracted});
        };
        for (auto& file : found.files)
            consider(file, false);
        for (auto& game : found.extracted)
            consider(game, true);
        // What's gone from where it was isn't anything to know about any more.
        for (auto it = _fileIndex.begin(); it != _fileIndex.end();) {
            if (isWithinAny(it->first, roots) && !there.count(it->first)) {
                it = _fileIndex.erase(it);
                _fileIndexChanged = true;
            } else {
                ++it;
            }
        }
        _jobCount = (int)toRead.size();
    }

    struct SaveAtTheEnd {
        App& app;
        ~SaveAtTheEnd() { app.saveFileIndex(); }
    } save{*this};

    std::atomic<int> read{0};
    parallelFor(sys::workerCount(), (int)toRead.size(), [&](int index, int) {
        checkScanStop();
        const ToRead& item = toRead[(size_t)index];
        IndexedFile entry = readIndexEntry(item.path, item.size, item.extracted);
        int count;
        {
            sys::Lock lock(_mutex);
            _fileIndex[item.path] = std::move(entry);
            _fileIndexChanged = true;
            count = ++read;
            _jobIndex = count;
            if (count % 8 == 0)
                showIndexRowsLocked(tab, paths, false);
            _dirty = true;
        }
        // Getting this far shouldn't have to be done again if the app gets closed part way through the list.
        if (count % 64 == 0)
            saveFileIndex();
    });

    sys::Lock lock(_mutex);
    showIndexRowsLocked(tab, paths, true);
    logLine(format("%d game files and folders on this list, %d of them opened, gone over in %.2f s", (int)paths.size(), (int)toRead.size(), sys::now() - started));
    // What decides whether a game file is done, for each one whose game is installed.
    for (auto& row : _rows) {
        if (row.tab != TabFiles)
            continue;
        for (auto& installed : _rows) {
            if (installed.tab == TabInstalled && installed.application == row.application) {
                logLine(format("%s: the file is v%u (%s), the installed game v%u (%s), %s%s, so the file %s", row.name.c_str(), row.gameVersion, row.version.c_str(), installed.gameVersion, installed.version.c_str(),
                               isCompressed(installed) ? "compressed" : installed.hasEstimate ? "not compressed" : "not analyzed yet", installed.ready ? "" : ", not looked at yet",
                               isDoneLocked(row) ? "is done" : "is still to do"));
                break;
            }
        }
    }
}

/// Opened once there's something to do with it, and for only as long as that takes. A file that's open can't be deleted or written over.
App::OpenedJob App::openJob(const Row& row) {
    std::string files = row.mainFile + "|" + row.updateFile;
    for (auto& dlc : row.dlcFiles)
        files += "|" + dlc;
    if (!_openSet || _openSetFiles != files) {
        _openSet.reset();
        auto set = std::make_shared<TitleSet>(_keyset);
        std::set<std::string> added;
        for (auto* path : {&row.mainFile, &row.updateFile}) {
            if (!path->empty() && added.insert(*path).second)
                set->add(std::make_shared<FileArchive>(*path));
        }
        for (auto& dlc : row.dlcFiles) {
            if (added.insert(dlc).second)
                set->add(std::make_shared<FileArchive>(dlc));
        }
        set->group(true);
        _openSet = set;
        _openSetFiles = files;
    }
    for (auto& job : _openSet->jobs) {
        if (job.main->meta.titleId == row.titleId && job.main->archive->path() == row.mainFile)
            return OpenedJob{_openSet, &job};
    }
    std::string why = !_openSet->problems.empty() ? _openSet->problems[0].message : std::string("This file isn't what it was when it was last looked at. Refresh the list to see what's in it now");
    closeOpenJob();
    throw ToolError(why);
}

App::OpenedJobs App::openJobs(const Row& row) {
    OpenedJob main = openJob(row);
    OpenedJobs opened{main.set, {main.job}};
    for (size_t i = 0; i < row.dlcFiles.size(); i++) {
        const TitleJob* found = nullptr;
        for (auto& job : main.set->jobs) {
            if (job.main->meta.titleId == row.dlcIds[i] && job.main->archive->path() == row.dlcFiles[i])
                found = &job;
        }
        if (!found)
            throw ToolError("'" + fileNameOf(row.dlcFiles[i]) + "' isn't what it was when it was last looked at. Refresh the list to see what's in it now");
        opened.jobs.push_back(found);
    }
    return opened;
}

void App::closeOpenJob() {
    _openSet.reset();
    _openSetFiles.clear();
}

// -------------------------------------------------------------------------------------------------------------------
// The rule, and the order

void App::judgeLocked(Row& row, const ConvertOptions& options) {
    row.belowMinimum.clear();
    if (row.hasEstimate && options.compress) {
        // A compressed game file can still be installed, which is all that's left to do with it.
        if (row.estimate.alreadyCompressed) {
            if (!compressedToInstallLocked(row))
                row.belowMinimum = "Already compressed";
        }
        else if (row.estimate.savedFraction() < NothingToGain)
            row.belowMinimum = "Nothing to gain: it's already as small as it gets";
        else if (!SavingRule::worthCompressing(row.estimate, options))
            row.belowMinimum = "Left out: it " + SavingRule::reason(row.estimate, options);
    }
    if (!row.byHand)
        row.ticked = row.belowMinimum.empty() && row.blocked.empty() && row.state != RowState::Done && row.state != RowState::Failed;
}

void App::judgeAllLocked() {
    ConvertOptions options = convertOptions();
    for (auto& row : _rows)
        judgeLocked(row, options);
    _dirty = true;
}

void App::sortRowsLocked() {
    // Whatever has the focus stays under the eye, unless it was at the top, which is where the best one now is.
    std::string focused[TabCount];
    int seen[TabCount] = {0, 0, 0};
    for (auto& row : _rows) {
        if (leftOffListLocked(row) || row.tab >= TabCount)
            continue;
        if (seen[row.tab]++ == _focus[row.tab] && _focus[row.tab] > 0)
            focused[row.tab] = row.key;
    }

    int sort = _settings.sort;
    std::stable_sort(_rows.begin(), _rows.end(), [&](const Row& a, const Row& b) {
        if (a.tab != b.tab)
            return a.tab < b.tab;
        // What's been done is out of the way of what's still to do.
        bool aDone = isCompressed(a), bDone = isCompressed(b);
        if (aDone != bDone)
            return bDone;
        if (sort == 0 && _sortedByGain[a.tab]) {
            // What gains the most for the time it takes, as on the other versions.
            if (a.hasEstimate != b.hasEstimate)
                return a.hasEstimate;
            if (a.hasEstimate && a.estimate.savedFraction() != b.estimate.savedFraction())
                return a.estimate.savedFraction() > b.estimate.savedFraction();
        } else if (sort == 1 && a.now != b.now) {
            return a.now > b.now;
        }
        return std::lexicographical_compare(a.name.begin(), a.name.end(), b.name.begin(), b.name.end(), [](char x, char y) { return tolower((u8)x) < tolower((u8)y); });
    });

    seen[0] = seen[1] = seen[2] = 0;
    for (auto& row : _rows) {
        if (leftOffListLocked(row) || row.tab >= TabCount)
            continue;
        if (row.key == focused[row.tab])
            _focus[row.tab] = seen[row.tab];
        seen[row.tab]++;
    }
}

App::Row* App::findLocked(const std::string& key) {
    auto found = std::find_if(_rows.begin(), _rows.end(), [&](const Row& r) { return r.key == key; });
    return found == _rows.end() ? nullptr : &*found;
}

bool App::isCompressed(const Row& row) const {
    return row.state == RowState::Done || (row.state == RowState::Ready && row.hasEstimate && row.estimate.alreadyCompressed && _settings.compress);
}

/// A game file whose game is already installed compressed, as new or newer. What the console has recorded as the version can be changed,
/// as DBI's reset of the required version does, so the version the game itself gives, such as 1.0.2, being the same counts too.
bool App::installedCompressedLocked(const Row& row) const {
    if (row.tab != TabFiles || !_console || !_settings.compress)
        return false;
    // DLC on its own is for a game, not the game itself.
    if (row.extracted.empty() && row.titleId != row.application)
        return false;
    for (auto& installed : _rows) {
        if (installed.tab == TabInstalled && installed.application == row.application && installed.ready)
            return isCompressed(installed) && (installed.gameVersion >= row.gameVersion || (!row.version.empty() && row.version == installed.version));
    }
    return false;
}

/// Whether there's anything left to do with a game, which is what Hide games that are done goes by. An installed game is done once it's
/// compressed. A game file is done once its game is installed compressed, when game files are installed, as a compressed file that
/// isn't installed yet still has that to do. When they're saved as NSPs instead, it's done once it's compressed.
bool App::isDoneLocked(const Row& row) const {
    if (row.state == RowState::Done)
        return true;
    if (row.tab == TabFiles && installsGameFiles())
        return installedCompressedLocked(row);
    return isCompressed(row);
}

/// A compressed game file that's to be installed, and isn't yet, which only takes copying it across.
bool App::compressedToInstallLocked(const Row& row) const {
    return row.tab == TabFiles && installsGameFiles() && isCompressed(row) && !isDoneLocked(row);
}

bool App::hiddenAsDoneLocked(const Row& row) const {
    // What's been picked out to install is there because someone wants it, done or not.
    return _settings.hideCompressed && row.tab != TabPicked && isDoneLocked(row);
}

bool App::leftOffListLocked(const Row& row) const {
    return (_settings.hideSmall && row.tiny) || hiddenAsDoneLocked(row);
}

int App::compressedHiddenLocked(int tab) const {
    int hidden = 0;
    for (auto& row : _rows)
        hidden += row.tab == tab && hiddenAsDoneLocked(row) ? 1 : 0;
    return hidden;
}

std::vector<App::Row*> App::visibleRowsLocked() { return visibleRowsLocked(listTab()); }

std::vector<App::Row*> App::visibleRowsLocked(int tab) {
    std::vector<Row*> rows;
    for (auto& row : _rows) {
        if (row.tab == tab && !leftOffListLocked(row))
            rows.push_back(&row);
    }
    return rows;
}

std::vector<std::string> App::keysToAnalyzeLocked() { return keysToAnalyzeLocked(listTab()); }

std::vector<std::string> App::keysToAnalyzeLocked(int tab) {
    std::vector<std::string> keys;
    for (auto* row : visibleRowsLocked(tab)) {
        if (row->ready && row->ticked && !row->hasEstimate && row->blocked.empty() && row->state == RowState::Ready)
            keys.push_back(row->key);
    }
    return keys;
}

// -------------------------------------------------------------------------------------------------------------------
// The work

struct App::LoadedGame {
    InstalledGame game;
    std::shared_ptr<InstalledArchive> archive;
    std::unique_ptr<TitleSet> set;
};

std::unique_ptr<App::LoadedGame> App::loadGame(u64 application) {
    auto loaded = std::make_unique<LoadedGame>();
    loaded->game = _console->describe(application);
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

/// There's no working out what a game would gain if all of it is already stored the way this would store it.
SizeEstimate App::estimateJob(const TitleJob& job, const ConvertOptions& options) {
    if (isAlreadyCompressed(job, options)) {
        SizeEstimate same;
        same.inputBytes = same.outputBytes = job.inputBytes;
        same.alreadyCompressed = true;
        return same;
    }
    return estimateTitle(job, options);
}

/// What the PC sharing a game says it comes to, worked out the same way, with these settings. False if it can't say, as an older version
/// can't, and it's to be worked out here.
bool App::estimateOnPc(const Row& row, SizeEstimate& estimate) {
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
    std::string answer;
    try {
        if (!remote::estimate(paths, settings, answer, [] { checkStop(); }))
            return false;
    } catch (const ToolError&) {
        return false;
    }
    long long in = 0, out = 0, margin = 0, romFs = 0, stored = 0;
    int compressed = 0;
    if (sscanf(answer.c_str(), "%lld %lld %lld %lld %lld %d", &in, &out, &margin, &romFs, &stored, &compressed) != 6)
        return false;
    estimate = SizeEstimate();
    estimate.inputBytes = row.now;
    // Whatever the PC didn't go through stays just as big as it is, the same as here.
    estimate.outputBytes = out + std::max<i64>(row.now - in, 0);
    estimate.marginBytes = margin;
    estimate.romFsBytes = romFs;
    estimate.romFsStoredBytes = stored;
    estimate.alreadyCompressed = compressed != 0;
    logLine(format("Analyzed on the PC: %s", row.name.c_str()));
    return true;
}

SizeEstimate App::estimateRow(const Row& row) {
    ConvertOptions options = convertOptions();
    // Only a USB drive can be a hard drive. A large game on the SD card can be slow to read as well, but that's not from going looking.
    std::string where = !row.extracted.empty() ? row.extracted : row.mainFile;
    // A PC sharing the game works it out far faster than reading samples of it across the network would.
    SizeEstimate fromPc;
    if (row.tab != TabInstalled && remote::isRemote(where) && estimateOnPc(row, fromPc))
        return fromPc;
    auto drives = _platform.drives();
    options.noSeekTime = std::none_of(drives.begin(), drives.end(), [&](const Drive& drive) { return drive.isUsb && startsWithNoCase(where, drive.root); });
    if (!row.extracted.empty())
        return estimateBuild(openExtracted(row.extracted), options);
    if (row.tab != TabInstalled && row.dlcFiles.empty())
        return estimateJob(*openJob(row).job, options);

    // A base game with its update and each DLC come to one row.
    std::vector<const TitleJob*> jobs;
    std::shared_ptr<void> keep;
    if (row.tab != TabInstalled) {
        OpenedJobs opened = openJobs(row);
        jobs = opened.jobs;
        keep = opened.set;
    } else {
        auto loaded = loadGame(row.application);
        for (auto& job : loaded->set->jobs)
            jobs.push_back(&job);
        keep = std::shared_ptr<LoadedGame>(std::move(loaded));
    }
    SizeEstimate total;
    double margin = 0;
    i64 covered = 0;
    // DLC with no game data to it says nothing either way.
    bool anyCompressed = false, anyNot = false;
    for (auto* each : jobs) {
        const TitleJob& job = *each;
        SizeEstimate one = estimateJob(job, options);
        anyCompressed = anyCompressed || one.alreadyCompressed;
        // A part with nothing to gain, such as DLC with a few hundred bytes of game data, can't be told apart from compressed.
        anyNot = anyNot || (!one.alreadyCompressed && one.romFsBytes > 0 && one.savedFraction() >= NothingToGain);
        total.outputBytes += one.outputBytes;
        total.romFsBytes += one.romFsBytes;
        total.romFsStoredBytes += one.romFsStoredBytes;
        margin += (double)one.marginBytes * (double)one.marginBytes;
        covered += job.inputBytes;
    }
    total.marginBytes = (i64)sqrt(margin);
    total.alreadyCompressed = anyCompressed && !anyNot;
    total.inputBytes = row.now;
    // Whatever couldn't be gone through stays just as big as it is.
    total.outputBytes += std::max<i64>(row.now - covered, 0);
    return total;
}

void App::analyze(const std::vector<std::string>& keys) {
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
            logLine("Analyzing " + copy.name);
            estimate = estimateRow(copy);
            logLine(format("%s took %.2f s", copy.name.c_str(), sys::now() - analyzeStarted));
        } catch (const ToolError& e) {
            failure = e.what();
            // A drive that's been taken out can come back, where a game with no key for it will still have none.
            mayWorkNextTime = failure.find("Couldn't read") != std::string::npos || failure.find("being looked through") != std::string::npos;
            logLine(copy.name + ": " + failure);
        } catch (const std::bad_alloc&) {
            failure = "There isn't enough memory for this one";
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
            for (auto* row : visibleRowsLocked()) {
                if (row == found)
                    break;
                above++;
            }
            bool wasShown = !leftOffListLocked(*found);
            found->hasEstimate = true;
            found->estimate = estimate;
            // The options may have been changed by now.
            judgeLocked(*found, convertOptions());
            rememberEstimateLocked(*found);
            if (wasShown && leftOffListLocked(*found) && found->tab == _tab && _tab < TabCount && above < _focus[_tab])
                _focus[_tab]--;
        } else {
            if (!found->byHand)
                found->ticked = false;
            if (!mayWorkNextTime) {
                _cache[cacheKey(*found)] = RememberedFailure + failure;
                saveCacheSoonLocked();
            }
        }
        _dirty = true;
    }
}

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

std::vector<const char*> App::stepsFor(const Row& row) const {
    bool check = _settings.checkResult;
    if (goesOnConsole(row)) {
        if (_settings.compress) {
            // What this tool made says so in its name, before anything's been read of it.
            bool allMade = row.updateFile.empty() && containsNoCase(fileNameOf(row.mainFile), "[LZ4]") &&
                           std::all_of(row.dlcFiles.begin(), row.dlcFiles.end(), [](const std::string& dlc) { return containsNoCase(fileNameOf(dlc), "[LZ4]"); });
            const char* first = row.tab != TabInstalled && (isCompressed(row) || allMade) ? StepCopy : StepCompress;
            return check ? std::vector<const char*>{first, StepCheck, StepFirmware, StepSwap} : std::vector<const char*>{first, StepHash, StepSwap};
        }
        return check ? std::vector<const char*>{StepPrepare, StepWrite, StepCheck, StepFirmware, StepSwap} : std::vector<const char*>{StepPrepare, StepWrite, StepSwap};
    }
    if (_settings.compress)
        return {StepCompress, check ? StepCheckNsp : StepHash};
    return {StepPrepare, StepWrite};
}

/// What's there already of a game about to be installed, which it takes the place of. That isn't what anyone wants if what's there is newer.
InstalledGame App::whatsInstalled(u64 application, u32 versionComing, bool wholeGame, u64 titleId) {
    InstalledGame game;
    try {
        game = _console->describe(application);
    } catch (const ToolError&) {
        // Not installed yet.
    }
    game.applicationId = application;
    for (auto& meta : game.metas) {
        bool sameTitle = wholeGame ? meta.key.type != Cnmt::MetaAddOnContent : meta.key.id == titleId;
        if (sameTitle && meta.key.version > versionComing)
            throw ToolError(format("A newer version of this is already installed (v%u, and this file is v%u)", meta.key.version, versionComing));
    }
    return game;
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
        for (auto* row : visibleRowsLocked()) {
            if (!row->ticked || !row->blocked.empty() || !row->ready)
                continue;
            Item item;
            item.key = row->key;
            item.name = row->name;
            // Compressed, what's made can't come to much more than what it's made from, and not compressed, it's already been worked out.
            i64 output = row->hasEstimate ? row->estimate.outputBytes + row->estimate.marginBytes : row->now + row->now / 8;
            item.peak = output + RoomToSpare;
            if (goesOnConsole(*row)) {
                bool toConsole = row->tab == TabInstalled ? row->storage == Storage::Nand : _settings.installToConsole;
                item.pool = toConsole ? "Console" : "SD";
                item.change = (row->tab == TabInstalled ? row->now : 0) - output;
                if (row->tab != TabInstalled && row->extracted.empty() && _settings.deleteInstalled && !toConsole && poolOf(withoutFolderPrefix(row->key)) == "SD")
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
}

void App::prepareJob(const std::vector<std::string>& keys, JobKind kind) {
    sys::Lock lock(_mutex);
    _results.clear();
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
    static const char* const secondPass[] = {"Checking every byte", "Checking what was written", "Working out its hash"};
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

void App::compressOne(const Row& row, ResultLine& result, bool& leftOut, std::vector<std::string>& installed) {
    ConvertOptions options = convertOptions();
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
    // Asking for it to be installed is asking for it to be installed, whatever it would gain.
    if (!row.byHand && !_installNow) {
        Row judged = row;
        judged.hasEstimate = true;
        judged.estimate = estimate;
        {
            sys::Lock lock(_mutex);
            judgeLocked(judged, options);
        }
        if (!judged.belowMinimum.empty()) {
            leftOut = true;
            result.message = judged.belowMinimum;
            return;
        }
    }

    i64 expected = estimate.outputBytes + estimate.marginBytes;
    // A little over what it's expected to come to, which decides what kind of file it gets, and how much room is set aside for it.
    i64 sizeHint = expected + expected / 16;
    std::string folder = nspFolder();

    if (row.tab == TabInstalled) {
        if (replacesInstalled()) {
            needRoom(row.storage, estimate.outputBytes);
            // A title at a time, reading the console afresh each time, as the last one will have changed what's there.
            Replacer replacer(*_console, _platform.dataFolder() + "/journal");
            std::set<u64> done;
            while (true) {
                auto loaded = loadGame(row.application);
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
                replacer.run(loaded->game, *job, options, _keyset);
            }
            InstalledGame now = _console->describe(row.application);
            result.after = now.totalBytes();

            // It's now what it is, and there's no need to go looking on the next start to find that out.
            sys::Lock lock(_mutex);
            if (Row* found = findLocked(row.key)) {
                applyContents(*found, now);
                found->estimate = SizeEstimate{result.after, result.after, 0, 0, 0, options.compress};
                found->hasEstimate = true;
                rememberEstimateLocked(*found);
                _listChanged = true;
            }
        } else {
            needRoomIn(folder, expected);
            auto loaded = loadGame(row.application);
            for (auto& job : loaded->set->jobs) {
                std::string path = joinPath(folder, outputFileName(job, *loaded->set, options));
                NspOutput nsp(path, (int)job.contents.size(), sizeHint);
                TitleConverter converter(options, _keyset);
                converter.run(job, nsp);
                result.after += nsp.outputBytes();
                logLine("Saved " + path);
            }
        }
        return;
    }

    if (!row.extracted.empty()) {
        ExtractedGame game = openExtracted(row.extracted);
        if (goesOnConsole(row)) {
            needRoom(installTarget(), estimate.outputBytes);
            InstalledGame there = whatsInstalled(row.application, game.version, true, game.titleId);
            result.after = Replacer(*_console, _platform.dataFolder() + "/journal").run(there, game, options, _keyset, installTarget()).after;
            _rescanInstalled = true;
            return;
        }
        needRoomIn(folder, expected);
        std::string path = joinPath(folder, game.outputFileName(options));
        NspOutput nsp(path, game.contentCount(), sizeHint);
        TitleConverter(options, _keyset).build(game, nsp);
        result.after = nsp.outputBytes();
        logLine("Saved " + path);
        return;
    }

    // The game first and then each of its DLC.
    OpenedJobs opened = openJobs(row);
    if (goesOnConsole(row))
        needRoom(installTarget(), estimate.outputBytes);
    else
        needRoomIn(folder, expected);
    for (const TitleJob* each : opened.jobs) {
        const TitleJob& job = *each;
        checkStop();
        if (goesOnConsole(row)) {
            u32 version = job.update ? job.update->meta.version : job.main->meta.version;
            InstalledGame game = whatsInstalled(row.application, version, job.isBaseGame(), job.main->meta.titleId);
            ReplaceResult replaced = Replacer(*_console, _platform.dataFolder() + "/journal").run(game, job, options, _keyset, installTarget());
            result.after += replaced.after;
            _rescanInstalled = true;
            continue;
        }
        // What's already compressed stays where it is, as it is.
        if (isAlreadyCompressed(job, options)) {
            result.after += job.inputBytes;
            continue;
        }
        std::string name = joinPath(folder, outputFileName(job, *opened.set, options));
        // What's there already is somebody's, and may well be what this is being made from.
        std::string path = name;
        for (int copy = 1; sys::exists(path); copy++)
            path = name.substr(0, name.size() - 4) + (copy == 1 ? std::string(" (repacked).nsp") : format(" (repacked %d).nsp", copy));
        NspOutput nsp(path, (int)job.contents.size(), sizeHint);
        TitleConverter converter(options, _keyset);
        converter.run(job, nsp);
        result.after += nsp.outputBytes();
        logLine("Saved " + path);
    }
    if (goesOnConsole(row))
        installed.push_back(row.key);
}

/// A file goes once everything in it has gone onto the console, and not before.
void App::deleteInstalledFiles(const std::vector<std::string>& installed, std::string& detail) {
    // A file that's still open can't be deleted.
    closeOpenJob();

    std::set<std::string> paths;
    {
        sys::Lock lock(_mutex);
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
            else
                logLine("Kept " + path + ": other titles in it haven't been installed");
        }
        for (auto& row : _rows) {
            if (row.tab == TabFiles && row.extracted.empty())
                row.ready = false;
        }
    }
    forgetFileScan();
    forgetFolderScan();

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

void App::compress(const std::vector<std::string>& keys) {
    double started = sys::now();
    bool stopped = false;

    // Whether this console can read what's made of a game only takes finding out the once, and before any time has gone on one. It takes
    // sigpatches compressed or not, and the only thing the test copy can't say anything about is a firmware too old for compression.
    if (_console && (_settings.compress || _platform.firmwareReadsCompression())) {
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
                Replacer(*_console, _platform.dataFolder() + "/journal").checkConsole(storage, convertOptions(), _keyset);
                _consoleChecked.insert(storage);
                logLine(format("This console reads compressed games from %s", storageName(storage)));
            } catch (const Cancelled&) {
                finishJob("Stopped", "Nothing was changed.");
                return;
            } catch (const ToolError& e) {
                logLine(e.what());
                finishJob("Nothing was changed", e.what());
                return;
            }
        }
    }

    std::vector<std::string> installed;
    bool savedFile = false;
    for (auto& key : keys) {
        if (_stopAfterGame) {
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

        ResultLine result;
        result.name = copy.name;
        result.before = copy.now;
        result.icon = copy.icon;
        result.tile = copy.tile;
        bool leftOut = false;
        RowState state = RowState::Done;
        try {
            compressOne(copy, result, leftOut, installed);
        } catch (const Cancelled&) {
            stopped = true;
            state = RowState::Ready;
        } catch (const ToolError& e) {
            state = RowState::Failed;
            result.message = e.what();
            logLine(copy.name + ": " + result.message);
        } catch (const std::bad_alloc&) {
            state = RowState::Failed;
            result.message = _memoryLimited ? "There isn't enough memory for this one here. Hold R while starting a game to open this app with all the memory there is" : "There isn't enough memory for this one";
            logLine(copy.name + ": " + result.message);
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
            } else if (state == RowState::Done) {
                found->ticked = false;
                found->byHand = false;
                found->belowMinimum.clear();
                found->freed = frees ? result.before - result.after : 0;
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
        if (stopped)
            break;
    }

    if (_rescanInstalled.exchange(false))
        _scanned[TabInstalled] = false;

    // What's been saved belongs on the lists of what's in the folders.
    if (savedFile) {
        forgetFileScan();
        forgetFolderScan();
    }
    closeOpenJob();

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
    detail += format(" in %s.", formatElapsed(sys::now() - started).c_str());
    if (_settings.deleteInstalled && !installed.empty())
        deleteInstalledFiles(installed, detail);
    saveList();
    {
        sys::Lock lock(_mutex);
        if (_cacheChanged)
            saveCacheLocked();
        // What's been done goes out of the way, and the next thing worth doing is what's in front of whoever comes back to the list.
        sortRowsLocked();
        if (finished > 0 && !_pickedNow) {
            _focus[_tab] = 0;
            _scroll[_tab] = 0;
        }
    }
    try {
        updateFreeSpace();
    } catch (const ToolError&) {
    }
    finishJob(stopped ? "Stopped" : failed > 0 ? "Finished, with problems" : "Finished", detail);
}

void App::workThrough(const std::vector<std::string>& keys, const char* whenItFails, const std::function<void(const Row&, ResultLine&)>& work, const std::function<std::string(int, double)>& summary) {
    double started = sys::now();
    bool stopped = false;
    int failed = 0;
    for (auto& key : keys) {
        if (_stopAfterGame) {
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
        ResultLine result;
        result.name = copy.name;
        result.before = copy.now;
        result.icon = copy.icon;
        result.tile = copy.tile;
        try {
            result.state = RowState::Done;
            work(copy, result);
        } catch (const Cancelled&) {
            stopped = true;
        } catch (const ToolError& e) {
            failed++;
            result.state = RowState::Failed;
            result.outcome = whenItFails;
            result.message = e.what();
            logLine(copy.name + ": " + result.message);
        } catch (const std::bad_alloc&) {
            failed++;
            result.state = RowState::Failed;
            result.outcome = whenItFails;
            result.message = "There isn't enough memory for this one";
            logLine(copy.name + ": " + result.message);
        }
        if (stopped)
            break;
        sys::Lock lock(_mutex);
        _results.push_back(result);
        endGameLocked();
    }
    finishJob(stopped ? "Stopped" : failed > 0 ? "Finished, with problems" : "Finished", summary(failed, sys::now() - started));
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
        // There's no use in doing it again over what's there, and half a game left behind would look like a whole one on the list.
        auto extractOne = [&](const TitleJob& job, const TitleSet& set) {
            std::string folder = extractedFolderOf(job, set, output);
            if (ExtractedGame::isOne(folder))
                throw ToolError("It's already in " + folder + ". To extract it again, delete it from the list of game folders first, showing the compressed games from the + menu if it's hidden");
            // Whatever's left of a folder that isn't a whole game is no use to anyone.
            sys::removeTree(folder);
            try {
                return extractTitle(job, set, output).bytes;
            } catch (...) {
                sys::removeTree(folder);
                throw;
            }
        };
        if (row.tab == TabInstalled) {
            auto loaded = loadGame(row.application);
            for (auto& job : loaded->set->jobs)
                bytes += extractOne(job, *loaded->set);
        } else {
            OpenedJobs opened = openJobs(row);
            for (auto* job : opened.jobs)
                bytes += extractOne(*job, *opened.set);
        }
        result.outcome = format("%s extracted", formatSize(bytes).c_str());
        result.after = bytes;
    }, [&](int, double seconds) { return format("Extracted to %s, in %s.", output.c_str(), formatElapsed(seconds).c_str()); });
    closeOpenJob();
    forgetFolderScan();
}

/// Takes a game off the console, or its files off wherever they are. What people have played stays: saves aren't part of a game.
void App::remove(const std::vector<std::string>& keys) {
    std::vector<std::string> paths, removed;
    workThrough(keys, "Not removed", [&](const Row& row, ResultLine& result) {
        sink().progress("Removing it", 0, 1, 0);
        // A file that's open can't be deleted.
        closeOpenJob();
        if (row.tab == TabInstalled) {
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
            result.outcome = "Uninstalled";
        } else if (!row.extracted.empty()) {
            // Whatever the list says, this only ever goes for what's plainly a game.
            if (!ExtractedGame::isOne(row.extracted))
                throw ToolError("This folder no longer looks like a game, so it's been left alone");
            // A file at a time, as with thousands of them, all at once would look like it had got stuck.
            std::vector<std::string> folders{row.extracted};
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
            if (sys::exists(row.extracted))
                sys::removeTree(row.extracted);
            if (sys::exists(row.extracted))
                throw ToolError("Part of this folder couldn't be deleted");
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
    forgetFolderScan();
    if (removed.empty())
        return;
    {
        sys::Lock lock(_mutex);
        _rows.erase(std::remove_if(_rows.begin(), _rows.end(), [&](const Row& r) { return std::find(removed.begin(), removed.end(), r.key) != removed.end(); }), _rows.end());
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

void App::check(const std::vector<std::string>& keys) {
    std::string temp = _platform.dataFolder() + "/temp";
    workThrough(keys, "There's a problem", [&](const Row& row, ResultLine& result) {
        sys::makeDirectories(temp);
        if (row.tab == TabInstalled) {
            auto loaded = loadGame(row.application);
            for (auto& job : loaded->set->jobs)
                checkTitle(job, temp);
        } else {
            OpenedJobs opened = openJobs(row);
            for (auto* job : opened.jobs)
                checkTitle(*job, temp);
        }
        result.outcome = "It's whole";
    }, [&](int failed, double seconds) {
        std::string what = failed == 0 ? "Every game read back as it should" : failed == 1 ? "One game didn't read back as it should" : format("%d games didn't read back as they should", failed);
        return format("%s, in %s.", what.c_str(), formatElapsed(seconds).c_str());
    });
    closeOpenJob();
}

void App::finishJob(const std::string& title, const std::string& detail) {
    logLine(title + ": " + detail);
    sys::Lock lock(_mutex);
    _resultsTitle = title;
    _resultsDetail = detail;
    _resultsReady = true;
    _dirty = true;
}

// -------------------------------------------------------------------------------------------------------------------
// Updating

void App::startUpdateCheck(bool byHand) {
    if (_updating.exchange(true))
        return;
    _updateThread.join();
    {
        sys::Lock lock(_mutex);
        _updateState = "Looking";
        _dirty = true;
    }
    _updateThread.start(
        [this, byHand] {
            std::string title, text;
            try {
                checkForUpdate(byHand);
            } catch (const ToolError& e) {
                logLine(std::string("Updating: ") + e.what());
                sys::Lock lock(_mutex);
                _updateState = "Couldn't be done";
                if (byHand) {
                    _updateNoticeTitle = "That didn't work";
                    _updateNoticeText = e.what();
                }
            } catch (const std::exception& e) {
                logLine(std::string("Updating: ") + e.what());
                sys::Lock lock(_mutex);
                _updateState = "Couldn't be done";
            }
            _updating = false;
            _dirty = true;
        },
        -1, 1 << 20);
}

/// Everything from the release is checked against a signature that only whoever holds the private key can have made, so it doesn't matter
/// what happens to it on its way here. The program is only replaced once all of it has been checked, and the old one stays until the new
/// one is in place.
void App::checkForUpdate(bool byHand) {
    auto keepGoing = [this] { return !_updateStop.load(); };
    std::string path = _platform.programPath();
    if (path.empty())
        throw ToolError("This copy can't tell where it's stored, so it can't update itself");
    if (!_platform.isOnline()) {
        sys::Lock lock(_mutex);
        _updateState = "Not online";
        if (byHand) {
            _updateNoticeTitle = "Not connected";
            _updateNoticeText = "This console isn't connected to the internet.";
        }
        return;
    }

    Bytes listing = _platform.download(ReleasesUrl, 1 << 20, keepGoing);
    std::string text(listing.begin(), listing.end());
    constexpr const char* TagField = "\"tag_name\":\"";
    size_t at = text.find(TagField);
    if (at == std::string::npos)
        throw ToolError("The list of releases wasn't what was expected");
    at += strlen(TagField);
    std::string tag = text.substr(at, text.find('"', at) - at);
    std::string version = !tag.empty() && tag[0] == 'v' ? tag.substr(1) : tag;
    if (!isNewerVersion(version, AppVersion)) {
        logLine(format("Version %s is the latest there is, and this is %s", version.c_str(), AppVersion));
        sys::Lock lock(_mutex);
        _updateState = "This is the latest";
        return;
    }
    logLine("Version " + version + " is out");
    {
        sys::Lock lock(_mutex);
        _updateState = "Getting version " + version;
        _dirty = true;
    }

    std::string base = DownloadsUrl + tag + "/downloads/";
    Bytes manifest = _platform.download(base + UpdateManifestName, 1 << 16, keepGoing);
    Bytes signature = _platform.download(base + UpdateSignatureName, 1 << 12, keepGoing);
    if (signature.size() != 0x100 || !verifyUpdateSignature(manifest.data(), manifest.size(), signature.data()))
        throw ToolError("The signature on that release doesn't check out, so it wasn't installed");

    std::string name = _platform.releaseFileName();
    std::string expected, signedVersion;
    forEachLine(std::string(manifest.begin(), manifest.end()), [&](const std::string& line) {
        if (line.rfind("version ", 0) == 0)
            signedVersion = line.substr(8);
        else if (line.size() > 66 && line.compare(64, 2, "  ") == 0 && line.substr(66) == name)
            expected = line.substr(0, 64);
    });
    if (signedVersion != version)
        throw ToolError("That release says it's a different version from what it was listed as, so it wasn't installed");
    if (expected.empty())
        throw ToolError("That release has nothing for this version of the program");

    Bytes program = _platform.download(base + name, LargestProgram, keepGoing);
    u8 hash[32];
    sha256(program.data(), program.size(), hash);
    if (toHex(hash, 32) != expected)
        throw ToolError("What was downloaded isn't what the release says it should be, so it wasn't installed");

    std::string fresh = path + ".new", old = path + ".old";
    {
        sys::File file(fresh, sys::File::Mode::Create);
        file.write(0, program.data(), program.size());
        file.flush();
    }
    sys::commit(fresh);
    Bytes back = readBytesFile(fresh);
    if (back != program) {
        sys::removeFile(fresh);
        throw ToolError("The new version doesn't read back the same, so it wasn't installed. The card may be failing");
    }
    sys::removeFile(old);
    sys::renameFile(path, old);
    try {
        sys::renameFile(fresh, path);
    } catch (const ToolError&) {
        sys::renameFile(old, path);
        throw;
    }
    sys::removeFile(old);
    sys::commit(path);
    logLine("Updated to version " + version);

    sys::Lock lock(_mutex);
    _updateState = "Updated to " + version;
    _updateNoticeTitle = "Updated to version " + version;
    _updateNoticeText = "It'll be what opens from now on.";
    _updatedProgram = path;
}

// -------------------------------------------------------------------------------------------------------------------
// What people can do

void App::showMessage(const std::string& title, const std::string& text) {
    auto dialog = std::make_unique<Dialog>();
    dialog->title = title;
    dialog->paragraphs = {text};
    dialog->choices = {{"OK", nullptr}};
    dialog->cancelChoice = 0;
    _dialog = std::move(dialog);
    _dirty = true;
}

void App::showToast(const std::string& text) {
    constexpr double ToastSeconds = 2.2;
    _toast = text;
    _toastUntil = _time + ToastSeconds;
    _dirty = true;
}

void App::toggleRow(int index) {
    sys::Lock lock(_mutex);
    auto rows = visibleRowsLocked();
    if (index < 0 || index >= (int)rows.size())
        return;
    Row& row = *rows[(size_t)index];
    if (!row.blocked.empty())
        return;
    row.ticked = !row.ticked;
    row.byHand = true;
    _dirty = true;
}

void App::tickAll(bool ticked) {
    sys::Lock lock(_mutex);
    for (auto* row : visibleRowsLocked()) {
        if (row->blocked.empty()) {
            row->ticked = ticked;
            row->byHand = true;
        }
    }
    _dirty = true;
}

void App::tickWorthIt() {
    sys::Lock lock(_mutex);
    for (auto* row : visibleRowsLocked())
        row->byHand = false;
    judgeAllLocked();
}

bool App::tickActionChangesLocked(TickAction action) {
    for (auto* row : visibleRowsLocked()) {
        if (!row->blocked.empty())
            continue;
        bool wanted = action == TickAction::All || (action == TickAction::WorthIt && row->belowMinimum.empty() && row->state != RowState::Done);
        if (row->ticked != wanted)
            return true;
    }
    return false;
}

/// What pressing the button would do next, leaving out whatever wouldn't change anything.
App::TickAction App::nextTickActionLocked() {
    static const TickAction order[] = {TickAction::All, TickAction::None, TickAction::WorthIt};
    for (int i = 0; i < 3; i++) {
        TickAction action = order[(_tickStep[_tab] + i) % 3];
        if (tickActionChangesLocked(action))
            return action;
    }
    return order[_tickStep[_tab] % 3];
}

void App::cycleTicks() {
    TickAction action;
    {
        sys::Lock lock(_mutex);
        action = nextTickActionLocked();
        _tickStep[_tab] = ((int)action + 1) % 3;
    }
    switch (action) {
        case TickAction::All:
            tickAll(true);
            showToast("Everything ticked");
            break;
        case TickAction::None:
            tickAll(false);
            showToast("Nothing ticked");
            break;
        case TickAction::WorthIt:
            tickWorthIt();
            showToast("Only what's worth it ticked");
            break;
    }
}

void App::askToRemove(bool allTicked) {
    std::vector<std::string> keys, names;
    bool installed = false, anyFolder = false, anyFile = false;
    i64 bytes = 0;
    {
        sys::Lock lock(_mutex);
        auto rows = visibleRowsLocked();
        int index = _focus[_tab];
        for (int i = 0; i < (int)rows.size(); i++) {
            const Row& row = *rows[(size_t)i];
            if (allTicked ? !(row.ticked && row.blocked.empty()) : i != index)
                continue;
            keys.push_back(row.key);
            names.push_back(row.name);
            bytes += row.now;
            installed = installed || row.tab == TabInstalled;
            anyFolder = anyFolder || !row.extracted.empty();
            anyFile = anyFile || (row.tab != TabInstalled && row.extracted.empty());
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
    if (!one) {
        constexpr size_t MostNames = 6;
        std::string list;
        for (size_t i = 0; i < names.size() && i < MostNames; i++)
            list += (i == 0 ? "" : ", ") + names[i];
        if (names.size() > MostNames)
            list += format(" and %d more", (int)(names.size() - MostNames));
        dialog->paragraphs.push_back(list + ".");
    }
    dialog->paragraphs.push_back(installed ? format("This takes %s off the console, with updates and DLC. Save data stays.", formatSize(bytes).c_str()) : format("This deletes %s. It can't be undone.", formatSize(bytes).c_str()));
    dialog->choices.push_back({one ? "Keep it" : "Keep them", nullptr});
    dialog->choices.push_back({what, [this, keys] {
        doWhenFree([this, keys] {
            prepareJob(keys, JobKind::Removing);
            _screen = Screen::Job;
            runInBackground(JobKind::Removing, [this, keys] { remove(keys); });
            _autoAnalyze[_tab] = true;
        });
    }});
    dialog->cancelChoice = 0;
    dialog->focus = 0;
    _dialog = std::move(dialog);
    _dirty = true;
}

/// What's done to ticked games, done to the one selected, leaving the rest ticked as they were afterwards.
void App::onlyTheSelected(std::function<void()> action) {
    {
        sys::Lock lock(_mutex);
        auto rows = visibleRowsLocked();
        int index = _focus[_tab];
        if (index < 0 || index >= (int)rows.size())
            return;
        _savedTicks.clear();
        for (int i = 0; i < (int)rows.size(); i++) {
            _savedTicks.emplace_back(rows[(size_t)i]->key, std::make_pair(rows[(size_t)i]->ticked, rows[(size_t)i]->byHand));
            rows[(size_t)i]->ticked = i == index;
            rows[(size_t)i]->byHand = true;
        }
        _dirty = true;
    }
    action();
}

void App::restoreTicks() {
    sys::Lock lock(_mutex);
    for (auto& saved : _savedTicks) {
        Row* row = findLocked(saved.first);
        if (row && row->state != RowState::Done) {
            row->ticked = saved.second.first;
            row->byHand = saved.second.second;
        }
    }
    _savedTicks.clear();
    judgeAllLocked();
}

void App::hideFocused() {
    sys::Lock lock(_mutex);
    auto rows = visibleRowsLocked();
    int index = _focus[_tab];
    if (index < 0 || index >= (int)rows.size())
        return;
    std::string key = rows[(size_t)index]->key;
    _hidden.insert(key);
    saveHiddenLocked();
    _rows.erase(std::remove_if(_rows.begin(), _rows.end(), [&](const Row& r) { return r.key == key; }), _rows.end());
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
    forgetFolderScan();
}

void App::setTab(int tab) {
    if (tab == _tab || tab < 0 || tab >= TabCount)
        return;
    _tab = tab;
    _focusShown = _focus[tab];
    _scrollShown = _scroll[tab];
    _dirty = true;
    // A list that hasn't come up yet goes first, as it's what's being looked at. What it took the place of picks up again by itself afterwards.
    if (tab != TabSettings && !_scanned[tab] && _jobKind == JobKind::Scanning && _scanningTab != tab)
        _scanStop = true;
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

void App::chooseFolderForTab() {
    if (_tab == TabFiles) {
        browse("Where to look for game files", _settings.filesFolder, "Look everywhere", [this](const std::string& path) {
            quietenWorker();
            _settings.filesFolder = path;
            saveSettings();
            forgetFileScan();
            std::vector<std::string> roots = rootsOf(TabFiles);
            sys::Lock lock(_mutex);
            showIndexRowsLocked(TabFiles, indexedPathsLocked(roots, TabFiles), false);
        });
    }
}

/// Turns one of the places the list looks on or off, and looks again.
void App::toggleSource(bool& source) {
    quietenWorker();
    source = !source;
    saveSettings();
    forgetFileScan();
    std::vector<std::string> roots = rootsOf(TabFiles);
    sys::Lock lock(_mutex);
    showIndexRowsLocked(TabFiles, indexedPathsLocked(roots, TabFiles), false);
}

/// What goes on by itself whenever nothing else is: finding out what's in each list as it comes up, and what each game would gain.
void App::startWhatsDue() {
    if ((_screen != Screen::Main && _screen != Screen::Welcome) || _dialog || _menu)
        return;
    // Asked to stop, it first has to have stopped.
    if (_workerRunning) {
        if (_jobKind == JobKind::Scanning && !_analystRunning && !_sink->stop && !_afterWork)
            startAnalyzing();
        return;
    }
    // The list on the screen first, and then any other that didn't get to finish.
    int toScan = !_scanned[_tab] && _tab != TabSettings ? _tab : -1;
    for (int other = 0; other < TabSettings && toScan < 0; other++) {
        if (_scanWanted[other] && !_scanned[other])
            toScan = other;
    }
    if (toScan >= 0) {
        int tab = toScan;
        _scanWanted[tab] = true;
        _scanningTab = tab;
        runInBackground(JobKind::Scanning, [this, tab] {
            try {
                if (tab == TabInstalled)
                    scanInstalled();
                else
                    scanTab(tab);
            } catch (const std::exception& e) {
                // Trying again straight away wouldn't change anything, so it counts as done.
                logLine(std::string("Couldn't go through the list: ") + e.what());
            }
            _scanned[tab] = true;
            _scanWanted[tab] = false;
        });
        return;
    }
    if (_afterWork) {
        if (_analystRunning)
            return;
        auto action = std::move(_afterWork);
        _afterWork = nullptr;
        action();
        return;
    }
    if (!_analystRunning)
        startAnalyzing();
}

void App::stopAnalyzing() {
    _autoAnalyze[_tab] = false;
    _sink->stop = true;
}

void App::resumeAnalyzing() { _autoAnalyze[_tab] = true; }

bool App::stopAsked() const { return _sink->stop; }

void App::beginCompress(const std::vector<std::string>& keys) {
    if (keys.empty())
        return;
    prepareJob(keys, JobKind::Compressing);
    if (_pickedNow)
        _browser.reset();
    _screen = Screen::Job;
    runInBackground(JobKind::Compressing, [this, keys] { compress(keys); });
}

std::vector<std::string> App::tickedGames() {
    std::vector<std::string> keys;
    sys::Lock lock(_mutex);
    for (auto* row : visibleRowsLocked()) {
        if (row->ready && row->ticked && row->blocked.empty() && row->extracted.empty())
            keys.push_back(row->key);
    }
    return keys;
}

void App::beginCheck() {
    if (_workerRunning)
        return;
    std::vector<std::string> keys = tickedGames();
    if (keys.empty()) {
        showMessage("Nothing is ticked", "Press A on the games you want to check, then try again.");
        return;
    }
    prepareJob(keys, JobKind::Checking);
    _screen = Screen::Job;
    runInBackground(JobKind::Checking, [this, keys] { check(keys); });
}

void App::beginExtract() {
    if (_workerRunning)
        return;
    std::vector<std::string> keys = tickedGames();
    if (keys.empty()) {
        showMessage("Nothing is ticked", "Press A on the games you want to extract, then try again.");
        return;
    }
    prepareJob(keys, JobKind::Extracting);
    _screen = Screen::Job;
    runInBackground(JobKind::Extracting, [this, keys] { extract(keys); });
}

/// Whoever wants to get on with it needn't wait: what's still unknown gets worked out as each game's turn comes, and if the list isn't there
/// yet, the question comes as soon as it is.
void App::doWhenFree(std::function<void()> action) {
    bool toAnalyze;
    {
        sys::Lock lock(_mutex);
        toAnalyze = !keysToAnalyzeLocked().empty();
    }
    if (_analystRunning)
        stopAnalyzing();
    else if (toAnalyze || !_scanned[_tab])
        _autoAnalyze[_tab] = false;
    if (!busy() && _scanned[_tab])
        action();
    else
        _afterWork = std::move(action);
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

/// With compression off, a game only comes out any smaller by having an update made part of it, so there's nothing in it for the others. They
/// may well be ticked for something else, so nothing happens to them without asking. True if it has asked.
bool App::askAboutGamesWithoutUpdates() {
    if (_settings.compress || _keepGamesWithoutUpdates)
        return false;
    std::vector<std::string> names;
    {
        sys::Lock lock(_mutex);
        for (auto* row : visibleRowsLocked()) {
            bool beingInstalled = row->tab != TabInstalled && goesOnConsole(*row);
            if (row->ticked && row->blocked.empty() && !row->hasUpdate && row->extracted.empty() && !beingInstalled)
                names.push_back(row->name);
        }
    }
    if (names.empty())
        return false;

    constexpr size_t NamesShown = 3;
    std::string shown = joined(std::vector<std::string>(names.begin(), names.begin() + (long)std::min(names.size(), NamesShown)), ", ");
    if (names.size() > NamesShown)
        shown += format(" and %d more", (int)(names.size() - NamesShown));

    auto dialog = std::make_unique<Dialog>();
    bool one = names.size() == 1;
    dialog->title = one ? "This game has no update" : format("%d games have no update", (int)names.size());
    dialog->paragraphs.push_back(std::string("With compression off, repacking only makes a game smaller by making its update part of it. ") + (one ? "This one would come out the same size, and it would take time for nothing, so it can be unticked." : "These would come out the same size, and it would take time for nothing, so they can be unticked."));
    dialog->paragraphs.push_back(shown + ".");
    dialog->choices.push_back({one ? "Untick it" : "Untick them", [this] {
        bool anyLeft = false;
        {
            sys::Lock lock(_mutex);
            for (auto* row : visibleRowsLocked()) {
                if (row->ticked && row->blocked.empty() && !row->hasUpdate && row->extracted.empty()) {
                    row->ticked = false;
                    row->byHand = true;
                }
                anyLeft = anyLeft || (row->ticked && row->blocked.empty());
            }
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

void App::askToCompress() {
    if (_workerRunning)
        return;
    if (askAboutGamesWithoutUpdates())
        return;

    int count = 0, unknown = 0, extracted = 0, onConsole = 0, toFile = 0;
    i64 saved = 0, largestNeeded = 0;
    {
        sys::Lock lock(_mutex);
        for (auto* row : visibleRowsLocked()) {
            if (!row->ticked || !row->blocked.empty())
                continue;
            count++;
            extracted += row->extracted.empty() ? 0 : 1;
            if (goesOnConsole(*row))
                onConsole++;
            else
                toFile++;
            if (row->hasEstimate) {
                saved += row->estimate.savedBytes();
                largestNeeded = std::max(largestNeeded, Replacer::spaceNeeded(row->estimate.outputBytes));
            } else {
                unknown++;
            }
        }
    }
    bool replacing = listTab() == TabInstalled && replacesInstalled();
    bool installing = listTab() != TabInstalled && onConsole > 0;
    std::string word = installing ? "Install" : verb();
    std::string lower = word;
    lower[0] = (char)tolower((u8)lower[0]);
    if (count == 0) {
        showMessage("Nothing is ticked", "Press A on the games you want to " + lower + ", then try again.");
        return;
    }

    if (onConsole > 0 && _settings.compress && !_platform.firmwareReadsCompression()) {
        showMessage("This firmware is too old", "Games stored this way need firmware 12.0.0 or newer. Saving an NSP still works: you can choose that in the settings.");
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
    RoomPlan plan = planRoom();
    std::string notFitting;
    if (!plan.wontFit.empty()) {
        constexpr size_t NamesShown = 3;
        std::vector<std::string> names(plan.wontFit.begin(), plan.wontFit.begin() + (long)std::min(plan.wontFit.size(), NamesShown));
        notFitting = joined(names, ", ");
        if (plan.wontFit.size() > NamesShown)
            notFitting += format(" and %d more", (int)(plan.wontFit.size() - NamesShown));
    }
    if (plan.order.empty()) {
        if (plan.reason.find("can't hold") != std::string::npos)
            showMessage("That won't fit", notFitting + ": " + plan.reason + ". FAT32 stops at 4 GB, so exFAT or NTFS is what it takes.");
        else
            showMessage("There isn't enough room", format("%s: %s more needs to be free on %s.", notFitting.c_str(), formatSize(plan.mostNeeded).c_str(), plan.reason.c_str()));
        return;
    }

    int going = (int)plan.order.size();
    auto dialog = std::make_unique<Dialog>();
    dialog->title = going == 1 ? word + " this game?" : format("%s these %d games?", word.c_str(), going);
    if (saved > 0 && replacing)
        dialog->paragraphs.push_back(unknown > 0 ? format("This frees about %s, and whatever the ones not analyzed yet gain.", formatSize(saved).c_str()) : format("This frees about %s.", formatSize(saved).c_str()));
    if (replacing) {
        dialog->paragraphs.push_back(std::string(_settings.compress ? "Each game is replaced by a compressed copy of itself." : "Each game is replaced by a repacked copy of itself, with any update made part of it.") + (_settings.checkResult ? " The copy is written and checked first, and only then does the original go." : " The copy is written first, and only then does the original go.") + " Save data isn't touched.");
        dialog->paragraphs.push_back("Games stored this way need sigpatches to start, and official updates won't install over them.");
        if (!_settings.warned)
            dialog->paragraphs.push_back("First time on this console? Try a small game first and make sure it starts, before doing more.");
    } else if (listTab() == TabInstalled) {
        dialog->paragraphs.push_back("The installed games stay as they are, and no space is freed. An NSP of each is saved in " + folder + ".");
    } else if (installing) {
        std::string then = _settings.deleteInstalled ? "Once it's in, the file is deleted." : "The file itself isn't changed.";
        dialog->paragraphs.push_back(std::string(_settings.compress ? "Each one is compressed, unless it already is, and installed on the SD card" : "Each one is installed on the SD card as it is") + ", taking the place of any older copy of the game. " + then + " Games stored this way need sigpatches to start.");
    } else if (extracted < count) {
        dialog->paragraphs.push_back(std::string(_settings.compress ? "A compressed NSP" : "An NSP") + " of each is saved in " + folder + ". The file itself isn't changed.");
    }
    if (extracted > 0 && !installing)
        dialog->paragraphs.push_back(std::string(extracted == 1 ? "An NSP of the extracted game" : "An NSP of each extracted game") + " is saved in " + folder + ", and the folders aren't changed.");
    if (!notFitting.empty())
        dialog->paragraphs.push_back(notFitting + (plan.reason.find("can't hold") != std::string::npos ? ": " + plan.reason + ", so left out." : format(": left out, as %s more would have to be free on %s.", formatSize(plan.mostNeeded).c_str(), plan.reason.c_str())));
    if (_memoryLimited)
        dialog->paragraphs.push_back("This was opened from the album, which leaves little memory to work with. For big games, hold R while starting a game to open it instead.");
    int battery = _platform.batteryPercent();
    if (battery >= 0 && battery < 30 && !_platform.isCharging())
        dialog->paragraphs.push_back(format("The battery is at %d%%. It's best to plug the console in: this can take a while.", battery));

    std::vector<std::string> keys = plan.order;
    dialog->choices.push_back({word, [this, keys] {
        if (!_settings.warned) {
            _settings.warned = true;
            saveSettings();
        }
        beginCompress(keys);
    }});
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

void App::openMenu(int page) {
    auto menu = std::make_unique<Menu>();
    size_t hidden, toAnalyze;
    int rows = 0, ticked = 0, compressedHidden, compressedShown = 0;
    bool anyFile = false;
    std::string thisOne, theTicked, aboutName;
    std::vector<std::string> about;
    {
        sys::Lock lock(_mutex);
        hidden = _hidden.size();
        toAnalyze = keysToAnalyzeLocked().size();
        compressedHidden = compressedHiddenLocked(_tab);
        bool tickedFolder = false, tickedFile = false;
        auto shown = visibleRowsLocked();
        for (auto* row : shown) {
            rows++;
            bool isTicked = row->ticked && row->blocked.empty();
            ticked += isTicked ? 1 : 0;
            anyFile = anyFile || row->extracted.empty();
            compressedShown += isDoneLocked(*row) ? 1 : 0;
            tickedFolder = tickedFolder || (isTicked && !row->extracted.empty());
            tickedFile = tickedFile || (isTicked && row->extracted.empty());
        }
        int index = _focus[_tab];
        if (index >= 0 && index < (int)shown.size()) {
            about = shown[(size_t)index]->notes;
            aboutName = shown[(size_t)index]->name;
        }
        if (index >= 0 && index < (int)shown.size() && shown[(size_t)index]->state != RowState::Working)
            thisOne = shown[(size_t)index]->tab == TabInstalled ? (_console ? "Uninstall this game" : "") : !shown[(size_t)index]->extracted.empty() ? "Delete this folder" : "Delete this file";
        if (_tab == TabInstalled)
            theTicked = _console ? "Uninstall the ticked games" : "";
        else
            theTicked = tickedFolder && tickedFile ? "Delete the ticked files and folders" : tickedFolder ? "Delete the ticked folders" : "Delete the ticked files";
    }
    auto add = [&](const std::string& label, std::function<void()> action) {
        Menu::Item item;
        item.label = label;
        item.action = std::move(action);
        menu->items.push_back(std::move(item));
    };
    auto addPage = [&](const std::string& label, int to) { add(label + " ...", [this, to] { openMenu(to); }); };

    if (page == MenuSources) {
        auto source = [&](const std::string& label, bool App::Settings::*flag) {
            Menu::Item item;
            item.label = label;
            item.value = [this, flag]() -> std::string { return _settings.*flag ? "Shown" : "Not shown"; };
            item.change = [this, flag](int) { toggleSource(_settings.*flag); };
            menu->items.push_back(std::move(item));
        };
        source("The SD card", &Settings::fromSd);
        source("USB drives", &Settings::fromUsb);
        source("PCs on the network", &Settings::fromPcNetwork);
        source("A PC on the USB cable", &Settings::fromPcCable);
        add(_settings.filesFolder.empty() ? "Only look in one folder" : "Look in one folder: " + _settings.filesFolder, [this] { chooseFolderForTab(); });
    } else if (page == MenuThisGame) {
        if (!about.empty()) {
            add(format("About this game (%d)", (int)about.size()), [this, about, aboutName] {
                _menu.reset();
                showMessage(aboutName, joined(about, "\n\n"));
            });
        }
        if (_tab != TabInstalled && _console)
            add("Install this game", [this] { onlyTheSelected([this] { pressInstall(); }); });
        if (anyFile) {
            add("Extract this game", [this] { onlyTheSelected([this] { doWhenFree([this] { beginExtract(); }); }); });
            add("Check this game for damage", [this] { onlyTheSelected([this] { doWhenFree([this] { beginCheck(); }); }); });
        }
        add("Analyze this game again", [this] { onlyTheSelected([this] { analyzeAgain(); }); });
        add("Hide this game from the list", [this] { hideFocused(); });
        if (!thisOne.empty())
            add(thisOne, [this] { askToRemove(false); });
    } else if (page == MenuTicked) {
        if (anyFile) {
            add("Extract the ticked games", [this] { doWhenFree([this] { beginExtract(); }); });
            add("Check the ticked games for damage", [this] { doWhenFree([this] { beginCheck(); }); });
        }
        add("Analyze the ticked games again", [this] { analyzeAgain(); });
        if (!theTicked.empty())
            add(format("%s (%d)", theTicked.c_str(), ticked), [this] { askToRemove(true); });
    } else if (page == MenuList) {
        add("Refresh the list", [this] { refreshList(); });
        if (rows > 0 && ticked == 0)
            add("Analyze every game again", [this] { analyzeAgain(); });
        if (compressedHidden > 0)
            add(format("Show the games that are done (%d)", compressedHidden), [this] { setHideCompressed(false); });
        else if (compressedShown > 0)
            add("Hide the games that are done", [this] { setHideCompressed(true); });
        if (hidden > 0)
            add(format("Show the hidden games again (%d)", (int)hidden), [this] { showHidden(); });
    } else {
        Menu::Item sort;
        sort.label = "Sort by";
        sort.value = [this]() -> std::string {
            static const char* const names[] = {"Best saving", "Size", "Name"};
            return names[_settings.sort];
        };
        sort.change = [this](int direction) { changeSort(direction); };
        menu->items.push_back(std::move(sort));

        if (ticked > 0 && _tab != TabInstalled && _console)
            add("Install the ticked games", [this] { pressInstall(); });
        if (_analystRunning && _analyzingTab == _tab)
            add("Stop analyzing", [this] { stopAnalyzing(); });
        else if (!_autoAnalyze[_tab] && toAnalyze > 0)
            add(format("Go on analyzing (%d left)", (int)toAnalyze), [this] { resumeAnalyzing(); });
        if (_tab != TabInstalled)
            addPage("Where to look", MenuSources);
        if (rows > 0)
            addPage("This game", MenuThisGame);
        if (ticked > 0)
            addPage(format("Ticked games (%d)", ticked), MenuTicked);
        addPage("The list", MenuList);
    }
    menu->page = page;
    // It opens where it is, rather than coming from wherever it was last time.
    _glideList = -1;
    _menu = std::move(menu);
    _dirty = true;
}

void App::setHideCompressed(bool hide) {
    _settings.hideCompressed = hide;
    saveSettings();
    sys::Lock lock(_mutex);
    _dirty = true;
}

/// Forgets what was worked out for what's ticked, or for everything if nothing is, so that it gets worked out again.
void App::analyzeAgain() {
    quietenWorker();
    int count = 0;
    {
        sys::Lock lock(_mutex);
        auto rows = visibleRowsLocked();
        bool anyTicked = std::any_of(rows.begin(), rows.end(), [](const Row* row) { return row->ticked && row->blocked.empty(); });
        for (auto* row : rows) {
            if (!row->blocked.empty() || (anyTicked && !row->ticked))
                continue;
            _cache.erase(cacheKey(*row));
            row->hasEstimate = false;
            row->belowMinimum.clear();
            row->byHand = false;
            if (row->state == RowState::Failed)
                row->state = RowState::Ready;
            row->message.clear();
            if (!anyTicked)
                row->ticked = row->state != RowState::Done;
            count++;
        }
        _cacheChanged = true;
        _sortedByGain[_tab] = false;
        sortRowsLocked();
        _dirty = true;
    }
    _autoAnalyze[_tab] = true;
    showToast(count == 1 ? "Analyzing it again" : format("Analyzing %d games again", count));
}

void App::refreshList() {
    quietenWorker();
    if (_tab == TabInstalled) {
        _scanned[_tab] = !_console;
    } else {
        // Asking for it is asking for all of it to be looked at again, even what doesn't look like it's changed.
        std::vector<std::string> roots = rootsOf(_tab);
        {
            sys::Lock lock(_mutex);
            for (auto& item : _fileIndex) {
                if (isWithinAny(item.first, roots))
                    item.second.size = -1;
            }
        }
        forgetFileScan();
        forgetFolderScan();
    }
    showToast("Looking through the list again");
}

void App::chooseWhatToInstall() {
    browse("What to install", _pickFolder, "", [](const std::string&) {});
    _browser->picking = true;
    browseTo(_browser->path);
}

/// Everything about what's been picked out is worked out the same way as for the lists, on the worker, as a USB drive can take its time.
void App::installPicked() {
    Browser& browser = *_browser;
    std::vector<std::pair<std::string, bool>> picked;
    for (auto& entry : browser.entries) {
        if (entry.kind != Browser::Kind::Game || entry.members.size() == 1) {
            if (browser.picked.count(entry.path))
                picked.emplace_back(entry.path, entry.kind == Browser::Kind::Plain && !entry.note.empty() && !entry.looking && entry.note != "Can't be read");
        }
    }
    // What was ticked in other folders isn't among what's listed now.
    for (auto& path : browser.picked) {
        if (std::none_of(picked.begin(), picked.end(), [&](const std::pair<std::string, bool>& item) { return item.first == path; }))
            picked.emplace_back(path, sys::isDirectory(path));
    }
    if (picked.empty() && browser.focus < (int)browser.entries.size() && browser.entries[(size_t)browser.focus].pickable) {
        const Browser::Entry& entry = browser.entries[(size_t)browser.focus];
        if (!entry.members.empty()) {
            for (auto& path : entry.members)
                picked.emplace_back(path, false);
        } else {
            picked.emplace_back(entry.path, entry.kind == Browser::Kind::Plain && !entry.note.empty() && !entry.looking && entry.note != "Can't be read");
        }
    }
    if (picked.empty()) {
        showToast("Tick a game with A first");
        return;
    }

    _pickFolder = browser.path;
    quietenWorker();
    showToast("Having a look at it");
    _installNow = true;
    _keepGamesWithoutUpdates = false;
    _scanningTab = TabPicked;
    runInBackground(JobKind::Scanning, [this, picked] {
        std::vector<std::string> paths;
        std::string problem;
        for (auto& item : picked) {
            checkStop();
            i64 size = item.second ? 0 : sys::fileSize(item.first);
            // What the folder's already been gone through for needn't be read again, which over a network takes its time.
            IndexedFile entry;
            {
                sys::Lock lock(_mutex);
                auto known = _fileIndex.find(item.first);
                if (known != _fileIndex.end() && !item.second && !known->second.extracted && known->second.size == size && known->second.problem.empty())
                    entry = known->second;
            }
            if (entry.titles.empty())
                entry = readIndexEntry(item.first, size, item.second);
            if (problem.empty())
                problem = entry.problem;
            paths.push_back(item.first);
            sys::Lock lock(_mutex);
            _fileIndex[item.first] = std::move(entry);
            _fileIndexChanged = true;
        }
        {
            sys::Lock lock(_mutex);
            showIndexRowsLocked(TabPicked, paths, true);
            for (auto& row : _rows) {
                if (row.tab == TabPicked) {
                    logLine("Picked: " + row.name + " (" + row.detail + ")" + (row.blocked.empty() ? "" : ", " + row.blocked));
                    row.ticked = row.blocked.empty();
                    row.byHand = true;
                    if (!row.blocked.empty() && problem.empty())
                        problem = row.blocked;
                }
            }
            _pickedProblem = problem;
        }
        _pickedLoaded = true;
    });
}

void App::showPicked() {
    bool any;
    {
        sys::Lock lock(_mutex);
        any = std::any_of(_rows.begin(), _rows.end(), [](const Row& row) { return row.tab == TabPicked && row.ticked; });
    }
    if (!any) {
        showMessage("That can't be installed", _pickedProblem.empty() ? std::string("There's nothing in it that can be.") : _pickedProblem);
        return;
    }
    _pickedNow = true;
    askToCompress();
}

void App::endPicked() {
    _pickedNow = false;
    _installNow = false;
    sys::Lock lock(_mutex);
    _rows.erase(std::remove_if(_rows.begin(), _rows.end(), [](const Row& r) { return r.tab == TabPicked; }), _rows.end());
    _dirty = true;
}

void App::showAbout() {
    auto dialog = std::make_unique<Dialog>();
    dialog->title = format("hacBrewPackLZ %s", AppVersion);
    dialog->paragraphs.push_back("Stores games compressed, in the form the firmware itself reads, so they take up less room and play the same.");
    dialog->paragraphs.push_back("Keys: " + (_keysPath.empty() ? std::string("not found") : _keysPath));
    if (_log)
        dialog->paragraphs.push_back("What it does is written to " + _logPath);
    dialog->paragraphs.push_back("Free software under the GNU General Public License, version 2. USB drives are read with libusbhsfs, NTFS-3G and lwext4, under the same licence.");
    dialog->choices = {{"OK", nullptr}};
    dialog->cancelChoice = 0;
    _dialog = std::move(dialog);
    _dirty = true;
}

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
    stopBrowserReader();
    Browser& browser = *_browser;
    browser.path = path;
    browser.entries.clear();
    browser.folders.clear();
    browser.files.clear();
    browser.problem.clear();
    browser.focus = 0;
    browser.scroll = 0;
    _dirty = true;

    if (path.empty()) {
        for (auto& drive : _platform.drives())
            browser.entries.push_back(Browser::Entry{drive.name, drive.root, ""});
        // A PC running hacbrewpacklz send, over the network or a cable, for installing what's on it.
        for (auto& peer : remote::peers())
            browser.entries.push_back(Browser::Entry{peer.name, "pc:" + peer.id + "/", ""});
        return;
    }

    auto skip = _platform.foldersToSkip();
    auto byName = [](const std::string& a, const std::string& b) {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return tolower((u8)x) < tolower((u8)y); });
    };
    std::vector<std::string> names, files;
    std::map<std::string, i64> sizes;
    std::vector<sys::DirEntry> listed;
    try {
        listed = sys::list(path);
    } catch (const ToolError& e) {
        // Most likely a PC that isn't there, or isn't answering.
        browser.problem = e.what();
        logLine(path + ": " + e.what());
        return;
    }
    for (auto& entry : listed) {
        if (entry.isDirectory) {
            names.push_back(entry.name);
        } else if (browser.picking && FileArchive::isGameFile(entry.name)) {
            files.push_back(entry.name);
            sizes[entry.name] = entry.size;
        }
    }
    std::sort(names.begin(), names.end(), byName);
    std::sort(files.begin(), files.end(), byName);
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
        browser.folders.push_back(Browser::Entry{name, full, note, browser.picking && !note.empty()});
    }
    for (auto& name : files)
        browser.files.push_back(Browser::File{name, joinPath(path, name), sizes[name]});
    groupBrowserFiles();

    // What isn't known yet is looked into on a thread of its own, and the list is grouped again as it comes in.
    std::vector<Browser::File> unknown;
    {
        sys::Lock lock(_mutex);
        for (auto& file : browser.files) {
            auto known = _fileIndex.find(file.path);
            if (known == _fileIndex.end() || known->second.size != file.size || known->second.extracted)
                unknown.push_back(file);
        }
    }
    if (unknown.empty())
        return;
    _browserReaderStop = false;
    _browserReader.start([this, unknown] {
        for (auto& file : unknown) {
            if (_browserReaderStop)
                return;
            IndexedFile entry;
            try {
                entry = readIndexEntry(file.path, file.size, false, [this] {
                    if (_browserReaderStop)
                        throw Cancelled();
                });
            } catch (const Cancelled&) {
                return;
            }
            {
                sys::Lock lock(_mutex);
                _fileIndex[file.path] = std::move(entry);
                _fileIndexChanged = true;
            }
            _browserRegroup = true;
            _dirty = true;
        }
    }, -1, 1 << 18, true);
}

void App::stopBrowserReader() {
    _browserReaderStop = true;
    _browserReader.join();
    _browserRegroup = false;
}

/// The game files in the folder, each game with its files under it, the way a torrent lists what's in it: the game ticks them all, or each
/// can be ticked on its own. A game in one file is just that file. What can't be read, or hasn't been yet, is listed as it is.
void App::groupBrowserFiles() {
    Browser& browser = *_browser;
    // Left at the top, the focus stays there. Moved down to something, it stays on that.
    std::string focused = browser.focus > 0 && browser.focus < (int)browser.entries.size() ? browser.entries[(size_t)browser.focus].path : std::string();
    browser.entries = browser.folders;

    struct Member {
        const Browser::File* file;
        std::string what;
        int order;
        std::string name;
        std::shared_ptr<Image> icon;
    };
    std::map<u64, std::vector<Member>> games;
    std::vector<u64> order;
    std::vector<Browser::Entry> loose;
    {
        sys::Lock lock(_mutex);
        for (auto& file : browser.files) {
            auto known = _fileIndex.find(file.path);
            bool read = known != _fileIndex.end() && known->second.size == file.size && !known->second.extracted;
            if (!read || known->second.titles.empty()) {
                Browser::Entry entry{file.name, file.path, read ? "Can't be read" : "", true, file.size};
                entry.looking = !read;
                loose.push_back(std::move(entry));
                continue;
            }
            const auto& titles = known->second.titles;
            const IndexedTitle& first = titles[0];
            u64 application = first.type == Cnmt::MetaApplication ? first.id : first.linked;
            std::vector<std::string> parts;
            int rank = 3;
            Member member{&file, "", 3, "", nullptr};
            for (auto& title : titles) {
                bool compressed = containsNoCase(file.name, "[LZ4]");
                if (title.type == Cnmt::MetaApplication)
                    parts.push_back(format(compressed ? "Compressed v%u" : "Base v%u", title.version));
                else if (title.type == Cnmt::MetaPatch)
                    parts.push_back(format("Update v%u", title.version));
                else
                    parts.push_back(format("DLC v%u", title.version));
                rank = std::min(rank, title.type == Cnmt::MetaApplication ? 0 : title.type == Cnmt::MetaPatch ? 1 : 2);
                if (member.name.empty() && title.type != Cnmt::MetaAddOnContent && !title.name.empty())
                    member.name = title.name;
                if (!member.icon && title.icon)
                    member.icon = title.icon;
            }
            member.what = joined(parts, ", ");
            member.order = rank;
            if (!games.count(application))
                order.push_back(application);
            games[application].push_back(std::move(member));
        }
    }

    struct Game {
        std::string name;
        std::shared_ptr<Image> icon;
        std::vector<Member> members;
    };
    std::vector<Game> list;
    for (u64 application : order) {
        Game game;
        game.members = std::move(games[application]);
        std::stable_sort(game.members.begin(), game.members.end(), [](const Member& a, const Member& b) { return a.order < b.order; });
        for (auto& member : game.members) {
            if (game.name.empty())
                game.name = member.name;
            if (!game.icon)
                game.icon = member.icon;
        }
        if (game.name.empty()) {
            // DLC alone says nothing of what it's for, beyond its file's name.
            std::string name = withoutExtension(game.members[0].file->name);
            size_t bracket = name.find('[');
            game.name = bracket != std::string::npos && bracket > 0 ? name.substr(0, bracket) : name;
            while (!game.name.empty() && game.name.back() == ' ')
                game.name.pop_back();
        }
        list.push_back(std::move(game));
    }
    std::stable_sort(list.begin(), list.end(), [](const Game& a, const Game& b) {
        return std::lexicographical_compare(a.name.begin(), a.name.end(), b.name.begin(), b.name.end(), [](char x, char y) { return tolower((u8)x) < tolower((u8)y); });
    });

    for (auto& game : list) {
        if (game.members.size() == 1) {
            const Member& only = game.members[0];
            Browser::Entry entry{game.name, only.file->path, only.what, true, only.file->size};
            entry.kind = Browser::Kind::Game;
            entry.members = {only.file->path};
            entry.icon = game.icon;
            entry.tile = tileColor(game.name);
            browser.entries.push_back(std::move(entry));
            continue;
        }
        Browser::Entry header{game.name, "game:" + game.members[0].file->path, format("%d files", (int)game.members.size()), true, 0};
        header.kind = Browser::Kind::Game;
        header.icon = game.icon;
        header.tile = tileColor(game.name);
        for (auto& member : game.members) {
            header.members.push_back(member.file->path);
            header.size += member.file->size;
        }
        browser.entries.push_back(std::move(header));
        for (auto& member : game.members) {
            Browser::Entry entry{member.file->name, member.file->path, member.what, true, member.file->size};
            entry.kind = Browser::Kind::InGame;
            browser.entries.push_back(std::move(entry));
        }
    }
    for (auto& entry : loose)
        browser.entries.push_back(std::move(entry));

    // The focus stays on what it was on, as the list comes together around it.
    browser.focus = 0;
    for (size_t i = 0; i < browser.entries.size(); i++) {
        if (!focused.empty() && (browser.entries[i].path == focused || std::count(browser.entries[i].members.begin(), browser.entries[i].members.end(), focused)))
            browser.focus = (int)i;
    }
    browser.lastFocus = -1;
    _dirty = true;
}

/// A folder gets gone into, and what can be installed gets ticked.
void App::browseChoose(int index) {
    Browser& browser = *_browser;
    if (index < 0 || index >= (int)browser.entries.size())
        return;
    const Browser::Entry& entry = browser.entries[(size_t)index];
    if (!entry.pickable) {
        browseTo(entry.path);
        return;
    }
    // A game ticks all of its files, or unticks them all once they all are.
    if (!entry.members.empty()) {
        bool all = std::all_of(entry.members.begin(), entry.members.end(), [&](const std::string& path) { return browser.picked.count(path) > 0; });
        for (auto& path : entry.members) {
            if (all)
                browser.picked.erase(path);
            else
                browser.picked.insert(path);
        }
        _dirty = true;
        return;
    }
    if (!browser.picked.insert(entry.path).second)
        browser.picked.erase(entry.path);
    _dirty = true;
}

void App::closeBrowser() {
    _browser.reset();
    _screen = _browseFrom;
    _dirty = true;
}

void App::browseUp() {
    Browser& browser = *_browser;
    if (browser.path.empty()) {
        _browser.reset();
        _screen = _browseFrom;
        _dirty = true;
        return;
    }
    std::string from = browser.path;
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

void App::browseUse() {
    Browser& browser = *_browser;
    if (browser.picking) {
        installPicked();
        return;
    }
    if (browser.path.empty())
        return;
    auto choose = browser.choose;
    std::string path = browser.path;
    _browser.reset();
    _screen = _browseFrom;
    _dirty = true;
    choose(path);
}

void App::buildOptions() {
    _options.clear();
    // What most people will never need to change is out of the way until it's asked for.
    static const char* const Rarely[] = {"Keep a log", "Hide games under 1 MB", "Compression", "Compression level", "Block size", "Once a file is installed", "Check what's written", "Run the processor faster", "Automatic updates","Check for updates now", "Welcome screen", "About"};
    struct Trim {
        App& app;
        ~Trim() {
            auto& options = app._options;
            if (!app._settings.moreSettings) {
                options.erase(std::remove_if(options.begin(), options.end(), [](const OptionItem& item) {
                    return std::any_of(std::begin(Rarely), std::end(Rarely), [&](const char* label) { return item.label == label; });
                }), options.end());
            }
            OptionItem more{"", app._settings.moreSettings ? "Fewer settings" : "More settings", "Compression level, checking what's written, updates and the rest of what rarely needs changing.", [] { return std::string(); }, [&a = app](int) {
                a._settings.moreSettings = !a._settings.moreSettings;
                a.saveSettings();
                a._rebuildOptions = true;
            }, true};
            auto quit = std::find_if(options.begin(), options.end(), [](const OptionItem& item) { return item.label == "Quit"; });
            options.insert(quit, std::move(more));
        }
    } trim{*this};
    auto add = [this](const char* section, const char* label, const char* help, std::function<std::string()> value, std::function<void(int)> change) {
        _options.push_back(OptionItem{section, label, help, std::move(value), std::move(change), false});
    };
    auto addAction = [this](const char* section, const char* label, const char* help, std::function<std::string()> value, std::function<void(int)> change) {
        _options.push_back(OptionItem{section, label, help, std::move(value), std::move(change), true});
    };
    auto ruleChanged = [this] {
        saveSettings();
        sys::Lock lock(_mutex);
        judgeAllLocked();
    };
    auto compressionChanged = [this] {
        // What's being worked out at the moment is for the settings as they were.
        quietenWorker();
        saveSettings();
        sys::Lock lock(_mutex);
        for (auto& row : _rows) {
            row.hasEstimate = false;
            row.belowMinimum.clear();
            if (row.state == RowState::Failed) {
                row.state = RowState::Ready;
                row.message.clear();
            }
            recallEstimateLocked(row);
        }
        judgeAllLocked();
        _autoAnalyze[TabInstalled] = _autoAnalyze[TabFiles] = true;
    };
    auto yesNo = [](const bool& setting) { return [&setting] { return setting ? std::string("On") : std::string("Off"); }; };
    auto shown = [this](const std::string& path, const char* otherwise) { return shownFolder(path, otherwise); };

    add("Which games are worth it", "Minimum saving", "Games that would save less than this are left unticked, so the time goes where it gains the most. You can still tick them yourself.",
        [this] { return _settings.minSaving == 0 ? std::string("Off") : format("%d%%", _settings.minSaving); },
        [this, ruleChanged](int d) {
            _settings.minSaving = nextChoice(MinSavingChoices, _settings.minSaving, d);
            ruleChanged();
        });
    _options.back().repeats = true;
    add("Which games are worth it", "Hide games under 1 MB", "Leaves out games that small with no update or DLC, which is what forwarders are.", yesNo(_settings.hideSmall),
        [this](int) {
            _settings.hideSmall = !_settings.hideSmall;
            saveSettings();
            sys::Lock lock(_mutex);
            _dirty = true;
        });

    add("Which games are worth it", "Hide games that are done", "Leaves off what there's nothing left to do with: installed games once they're compressed, and game files once their game is installed compressed, or once they're compressed if they're saved as NSPs. The + menu brings them back.", yesNo(_settings.hideCompressed),
        [this](int) { setHideCompressed(!_settings.hideCompressed); });

    add("Compression", "Compression", "Off, games are repacked just as they are, with an update made part of the game and no ticket needed. That's quicker, and a game only comes out smaller if it had an update.", yesNo(_settings.compress),
        [this, compressionChanged](int) {
            _settings.compress = !_settings.compress;
            compressionChanged();
        });
    add("Compression", "Compression level", "1 is the fastest and 12 the smallest. 9 is a good balance. Each level has to be analyzed on its own.",
        [this] { return format("%d", _settings.level); },
        [this, compressionChanged](int d) {
            _settings.level = std::max(1, std::min(12, _settings.level + d));
            compressionChanged();
        });
    _options.back().repeats = true;
    add("Compression", "Block size", "Larger blocks compress better. 64 KB is what retail games use. Each size has to be analyzed on its own.",
        [this] { return format("%d KB", _settings.blockSize / 1024); },
        [this, compressionChanged](int d) {
            _settings.blockSize = nextChoice(BlockSizeChoices, _settings.blockSize, d);
            compressionChanged();
        });
    _options.back().repeats = true;

    add("What to do with them", "Installed games", "Replacing frees the space, once the new copy has been written. Saving an NSP leaves the game as it is and frees nothing.",
        [this] { return replacesInstalled() ? std::string("Replace them") : std::string("Save an NSP"); },
        [this](int) {
            _settings.replaceInstalled = !_settings.replaceInstalled;
            saveSettings();
        });
    add("What to do with them", "Game files and folders", "Saving leaves an NSP in the NSP folder. Installing puts the game where Install games to says, ready to play. The + menu can also install what's ticked, whatever this says.",
        [this] { return _settings.installFiles ? std::string("Install them") : std::string("Save an NSP"); },
        [this](int) {
            _settings.installFiles = !_settings.installFiles;
            saveSettings();
            // What's ticked, and what's done, depends on whether game files get installed.
            sys::Lock lock(_mutex);
            judgeAllLocked();
        });
    add("What to do with them", "Install games to", "Where a game from a file or folder goes. A game that's already installed stays where it is when it's replaced.",
        [this] { return _settings.installToConsole ? std::string("Console") : std::string("SD card"); },
        [this](int) {
            _settings.installToConsole = !_settings.installToConsole;
            saveSettings();
        });
    add("What to do with them", "Once a file is installed", "Deleting frees the room the file took up, and only happens once the game has been installed and checked. Nothing else ever touches a file.",
        [this] { return _settings.deleteInstalled ? std::string("Delete it") : std::string("Keep it"); },
        [this](int) {
            _settings.deleteInstalled = !_settings.deleteInstalled;
            saveSettings();
        });
    add("What to do with them", "Check what's written", "Compares what's written with what it should be, and reads some of the game back through the new copy before the original goes. Off is quicker, as whatever fits in memory then doesn't have to be read back at all, but a failing card wouldn't get caught.", yesNo(_settings.checkResult),
        [this](int) {
            _settings.checkResult = !_settings.checkResult;
            saveSettings();
        });
    add("What to do with them", "Run the processor faster", "Takes less time and uses more battery while it works, the way the console does while loading a game.", yesNo(_settings.boost),
        [this](int) {
            _settings.boost = !_settings.boost;
            saveSettings();
        });

    addAction("Folders", "NSP files go in", "Press A to choose a folder, on the SD card or a USB drive.",
        [this, shown] { return shown(nspFolder(), ""); },
        [this](int) {
            browse("Where NSP files go", nspFolder(), "Use the usual folder", [this](const std::string& path) {
                _settings.nspFolder = path;
                saveSettings();
            });
        });
    addAction("Folders", "Extracted games go in", "Press A to choose a folder, on the SD card or a USB drive. They're on the list of game files from there.",
        [this, shown] { return shown(extractFolder(), ""); },
        [this](int) {
            browse("Where extracted games go", extractFolder(), "Use the usual folder", [this](const std::string& path) {
                quietenWorker();
                _settings.extractFolder = path;
                saveSettings();
                forgetFolderScan();
            });
        });

    add("This app", "Automatic updates","Each time it opens, it looks for a newer version and installs it, if the console is online. Whatever it gets has to carry the right signature.", yesNo(_settings.autoUpdate),
        [this](int) {
            _settings.autoUpdate = !_settings.autoUpdate;
            saveSettings();
        });
    add("This app", "Keep a log", "Writes what the app does to a file on the SD card, which is what to look at or send if something goes wrong. It takes a little more writing to the card.", yesNo(_settings.writeLog),
        [this](int) {
            _settings.writeLog = !_settings.writeLog;
            saveSettings();
            {
                sys::Lock lock(_logMutex);
                _log.reset();
            }
            if (_settings.writeLog) {
                _logPosition = 0;
                openLog();
            }
        });
    addAction("This app", "Check for updates now", "Looks for a newer version on GitLab, and installs it if there is one.",
        [this] {
            sys::Lock lock(_mutex);
            return _updateState;
        },
        [this](int) { startUpdateCheck(true); });
    addAction("This app", "Welcome screen", "Shows what came up the first time this was opened, with the most important settings all in one place.", [] { return std::string(); }, [this](int) {
        _welcomeFocus = 0;
        _screen = Screen::Welcome;
        _dirty = true;
    });
    addAction("This app", "About", "The version, where the keys came from, and where the log is.", [] { return std::string(); }, [this](int) { showAbout(); });
}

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

/// What most people will want a say in, all in one place, the first time this opens. All of it can be changed later on the settings tab.
void App::buildWelcome() {
    _welcome.clear();
    std::string section;
    auto add = [this, &section](const char* label, const char* help, std::function<std::string()> value, std::function<void(int)> change, bool action = false, bool repeats = false) {
        OptionItem item;
        item.section = section;
        item.label = label;
        item.help = help;
        item.value = std::move(value);
        item.change = std::move(change);
        item.action = action;
        item.repeats = repeats;
        _welcome.push_back(std::move(item));
    };
    section = "When compressing";
    add("Installed games", "Replacing frees the space, once the new copy has been written. Saving an NSP leaves the game as it is and frees nothing.",
        [this] { return replacesInstalled() ? std::string("Replace them") : std::string("Save an NSP"); },
        [this](int) {
            _settings.replaceInstalled = !_settings.replaceInstalled;
            saveSettings();
        });
    add("Game files and folders", "Installing puts the game on the console, ready to play, compressed as it goes in. Saving leaves an NSP in the NSP folder.",
        [this] { return _settings.installFiles ? std::string("Install them") : std::string("Save an NSP"); },
        [this](int) {
            _settings.installFiles = !_settings.installFiles;
            saveSettings();
            // What's ticked, and what's done, depends on whether game files get installed.
            sys::Lock lock(_mutex);
            judgeAllLocked();
        });
    add("NSP files go in", "Press A to choose a folder, on the SD card or a USB drive.",
        [this] { return shownFolder(nspFolder(), ""); },
        [this](int) {
            browse("Where NSP files go", nspFolder(), "Use the usual folder", [this](const std::string& path) {
                _settings.nspFolder = path;
                saveSettings();
            });
        }, true);
    add("Check what's written", "Not checking is what most people want. Checking reads every byte back from the card and compares it before the original goes, which catches a failing card and takes a good deal longer.",
        [this] { return _settings.checkResult ? std::string("Yes, safer") : std::string("No, faster"); },
        [this](int) {
            _settings.checkResult = !_settings.checkResult;
            saveSettings();
        });
    section = "Which games are worth it";
    add("Minimum saving", "Games that would save less than this are left unticked, so the time goes where it gains the most. You can still tick them yourself.",
        [this] { return _settings.minSaving == 0 ? std::string("Off") : format("%d%%", _settings.minSaving); },
        [this](int d) {
            _settings.minSaving = nextChoice(MinSavingChoices, _settings.minSaving, d);
            saveSettings();
            sys::Lock lock(_mutex);
            judgeAllLocked();
        }, false, true);
    section = "This app";
    add("Automatic updates", "Each time it opens, it looks for a newer version and installs it, if the console is online. Whatever it gets has to carry the right signature.",
        [this] { return _settings.autoUpdate ? std::string("On") : std::string("Off"); },
        [this](int) {
            _settings.autoUpdate = !_settings.autoUpdate;
            saveSettings();
        });
    section.clear();
    add("Start", "All of this can be changed later, on the settings tab.", [] { return std::string(); }, [this](int) { finishWelcome(); }, true);
}

void App::finishWelcome() {
    _settings.welcomed = true;
    saveSettings();
    _screen = Screen::Main;
    _dirty = true;
}

}  // namespace hbp
