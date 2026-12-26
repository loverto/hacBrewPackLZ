// Dedicated sysmodule engine adapter. No applet, updater or remote entry point.
#include "app/app_internal.h"
#include "core/remote.h"
#include "hbp_plan_record.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <switch.h>
#include "job_steps.h"
#include "pipe_trace.h"
#include "meter_server.h"
#include "journal_review.h"
#include "nx/nx_console.h"
extern "C" bool storeServiceMatch(const void*,size_t);
namespace hbp {
namespace remote {
std::vector<Peer> peers(bool) { return {}; }
void stopLooking() {}
bool peersChanged() { return false; }
}
namespace {
struct Events {
    int (*cancel)(void*);
    void (*progress)(void*, const char*);
    void* ctx;
    void notify(const char* step) { if(progress) progress(ctx, step); }
    bool stopped() const { return cancel && cancel(ctx); }
};
struct PlatformLocal final : Platform {
    std::string problem;
    std::unique_ptr<ConsoleApi> device;
    bool power = false;
    PlatformLocal() : device(openConsole(problem)), power(R_SUCCEEDED(psmInitialize())) {}
    ~PlatformLocal() override { if(power) psmExit(); }
    ConsoleApi* console() override { return device.get(); }
    std::string consoleProblem() override { return problem; }
    void loadFonts(Font&) override {}
    bool decodeIcon(const Bytes&, Image&) override { return false; }
    bool prefersDark() override { return false; }
    std::string dataFolder() override { return "sdmc:/switch/tsnx-install-work"; }
    std::string backupFolder() override { return dataFolder(); }
    std::string outputFolder() override { return dataFolder(); }
    std::vector<Drive> drives() override { return {}; }
    bool drivesChanged() override { return false; }
    std::vector<std::string> foldersToSkip() override { return {}; }
    std::vector<std::string> appFolders() override { return {}; }
    std::vector<std::string> keyLocations() override { return {"sdmc:/switch/prod.keys","sdmc:/prod.keys"}; }
    std::vector<std::string> crashReportFolders() override { return {}; }
    std::vector<GamePlayed> gamesPlayedSince(long long) override { return {}; }
    void setWorking(bool,bool) override {}
    int batteryPercent() override {
        u32 n=0;
        if(!power || R_FAILED(psmGetBatteryChargePercentage(&n))) throw ToolError("Battery unavailable; reconnect power and retry.");
        return int(n);
    }
    bool isCharging() override {
        PsmChargerType t=PsmChargerType_Unconnected;
        return power && R_SUCCEEDED(psmGetChargerType(&t)) && t!=PsmChargerType_Unconnected;
    }
    bool memoryIsLimited() override {
        return sys::workMemory() < (768LL << 20);
    }
    bool firmwareReadsCompression() override { return hosversionAtLeast(12,0,0); }
    u32 systemVersion() override { auto v=hosversionGet(); return HOSVER_MAJOR(v)<<26|HOSVER_MINOR(v)<<20|HOSVER_MICRO(v)<<16; }
    std::string aboutSystem() override { return "TorrentShopNX"; }
    bool isOnline() override { return false; }
    Bytes download(const std::string&,size_t,const std::function<bool()>&) override { throw ToolError("Offline"); }
    std::pair<long, Bytes> post(const std::string&,const std::string&,const std::function<bool()>&) override { throw ToolError("Offline"); }
    std::optional<std::string> typeText(const std::string&,size_t) override { return {}; }
    std::string programPath() override { return {}; }
    std::string releaseFileName() override { return {}; }
    bool restartAfterExit(const std::string&) override { return false; }
};
}
struct LocalStoreWorker {
    static void validate(const std::string& folder, u64 app, Events events) {
        constexpr std::string_view prefix="sdmc:/switch/tsnx-install-staging/";
        if(folder.compare(0,prefix.size(),prefix) || !handoff::validToken(folder.substr(prefix.size())))
            throw ToolError(uiText(TextId::m_handoff_invalid));
        if(events.stopped()) throw Cancelled();
        events.notify("verify");
        if(sys::presence(folder+"/request.done.txt")!=sys::Presence::Missing)
            throw ToolError(uiText(TextId::m_handoff_done));
        if(sys::presence(folder+"/committing")!=sys::Presence::Missing)
            throw ToolError(uiText(TextId::m_handoff_verify));
        sys::File manifest(folder+"/request.txt",sys::File::Mode::Read);
        auto n=manifest.size();
        if(n<=0 || n>(i64)hbp_bundle::maxBytes) throw ToolError(uiText(TextId::m_handoff_invalid));
        std::string raw(size_t(n),0);
        manifest.read(0,raw.data(),raw.size()); manifest.close();
        if(!storeServiceMatch(raw.data(),raw.size())) throw ToolError(uiText(TextId::m_handoff_changed));
        auto request=hbp_bundle::parse(raw);
        if(!request || request->app!=app) throw ToolError(uiText(TextId::m_handoff_changed));
        using job_steps::Step;
        job_steps::record(Step::Open);
        // Never let an unrelated Start run App::replacer() over an
        // outstanding journal. The active transaction's rollback is intact.
        if (!prior_job::vacant(fsdevGetDeviceFileSystem("sdmc"))) {
            job_steps::record(Step::OldJournal);
            throw ToolError(prior_job::blocked);
        }
        PlatformLocal platform;
        if(!platform.console()) throw ToolError(platform.consoleProblem());
        if(platform.memoryIsLimited()) throw ToolError(uiText(TextId::m_there_isn_t_enough_memory_for_this_one_here_hold_r_while_start));
        sys::makeDirectories(platform.dataFolder()+"/temp");
        auto engine=std::make_unique<App>(platform);
        auto& a=*engine;
        // No UI settings pass in the service. Don't duplicate the bounded
        // recent log in an unbounded waiting-for-settings queue.
        a._logDecided=true;
        struct Monitor {
            std::atomic<bool> finished{false};
            sys::Thread thread;
            ~Monitor(){ finished.store(true); thread.join(); }
        } monitor;
        monitor.thread.start([&]{
            while(!monitor.finished.load()) {
                if(events.stopped()){sink().stop.store(true);break;}
                sys::sleepMs(60);
            }
        },-1,128*1024);
        a._console=platform.console(); a._settings.compress=true;
        a._settings.installToConsole=false; a._installNow=true;
        a._settings.autoUpdate=false;
        a._jobKind=App::JobKind::Compressing;
        a.loadKeys();
        if(a._keysPath.empty()) throw ToolError(a._keysProblem.empty()?uiText(TextId::m_no_keys_found):a._keysProblem);
        if(auto problem=a.batteryTooLow();!problem.empty()) throw ToolError(problem);
        NczSource::setSpoolFolder(platform.dataFolder()+"/temp");
        NczSource::setSpoolMemory(a.solidMemory());
        // Recover the private engine journal only; never adopt the standalone application's work.
        auto replace=a.replacer();
        auto inspect=[&] {
            auto installed=a._console->describe(app);
            if(!installed.blocked.empty()) throw ToolError(installed.blocked);
            if(installed.applicationId!=app) throw ToolError(uiText(TextId::m_handoff_changed));
            for(auto& m:installed.metas)
                if(m.storage!=Storage::Sd) throw ToolError(uiText(TextId::m_handoff_moved));
            for(auto& m:installed.emptyRecords)
                if(m.second!=Storage::Sd) throw ToolError(uiText(TextId::m_handoff_moved));
            return installed;
        };
        hbplan::Key planKey;
        uint64_t inputBytes=0;
        for (const auto& entry:request->entries) {
            planKey.file(entry.basename,entry.size);
            if (entry.size<=0 || inputBytes>uint64_t(INT64_MAX-entry.size)) inputBytes=UINT64_MAX;
            else inputBytes+=entry.size;
        }
        job_steps::record(Step::Inspect);
        auto before=inspect();
        if(!before.metas.empty()) a._rows.push_back(a.rowFor(before));
        job_steps::record(Step::Packages);
        meter_server::beginPackages(inputBytes);
        auto row=a.readBundleHandoff(folder,std::move(*request));
        if(row.storage!=Storage::Sd || row.application!=app || !row.handoffBundle || !a.goesOnConsole(row))
            throw ToolError(uiText(TextId::m_handoff_changed));
        checkStop();
        job_steps::record(Step::Probe);
        replace.checkConsole(Storage::Sd,a.convertOptions(),a._keyset);
        events.notify("compress");
        job_steps::record(Step::Estimate);
        auto estimate=a.estimateRow(row);
        job_steps::record(Step::Rehash);
        meter_server::beginPackages(inputBytes);
        a.checkBundleHandoff(row,true);
        job_steps::record(Step::Recheck);
        auto now=inspect();
        if(a.fingerprintOf(before)!=a.fingerprintOf(now)) throw ToolError(uiText(TextId::m_handoff_changed));
        if(auto problem=a.batteryTooLow();!problem.empty()) throw ToolError(problem);
        checkStop();
        auto options=a.convertOptions(); options.keepCompressed=true;
        App::ResultLine result;
        auto mark=folder+"/committing";
        job_steps::record(Step::MarkCommit);
        sys::File f(mark,sys::File::Mode::Create);
        f.write(0,raw.data(),raw.size());f.flush();f.close();sys::commit(mark);
        try {
            events.notify("install");
            job_steps::record(Step::Install);
            pipe_trace::begin();
            a.compressFiles(row,estimate,options,result);
            pipe_trace::end();
        } catch (...) {
            pipe_trace::end();
            job_steps::record(Step::InstallException);
            // Permit retry only if the transaction journal rolled back and title set is unchanged.
            try {
                auto notes=replace.recover();
                job_steps::record(Step::RecoveryReturned);
                if(notes.empty() && a.fingerprintOf(inspect())==a.fingerprintOf(before)) {
                    if(sys::removeFile(mark)) sys::commit(mark);
                }
            } catch(...) {job_steps::record(Step::RecoveryException);}
            throw;
        }
        events.notify("readback");
        job_steps::record(Step::Readback);
        a.finishBundleHandoff(row);
        job_steps::record(Step::Receipt);
        // Successful readback + committed request.done.txt is authoritative. Do not retry a committed batch.
        try {sys::removeFile(mark);} catch(...) {}
        // Optional hint only after committed readback. Never affect job status.
        // Keep one fixed-size sample per application, no paths, keys or payload hashes.
        if (result.after>0 && row.solidBytes>=0) try {
            hbplan::Sample sample;
            sample.app=app; sample.key=planKey.value; sample.output=result.after;
            sample.scratch=row.solidBytes; sample.check=sample.checksum();
            char name[96];hbplan::path(name,app);
            sys::File record(name,sys::File::Mode::Create);
            record.write(0,&sample,sizeof sample);record.flush();record.close();sys::commit(name);
        } catch(...) {}
    }
};
static std::atomic_flag exclusive=ATOMIC_FLAG_INIT;
}
extern "C" int service_run(const char* folder,unsigned long long appid,int (*cancelled)(void*),
                                   void (*progress)(void*,const char*),void* ctx,char* error,unsigned long capacity) {
    using namespace hbp;
    auto fail=[&](const char* text) { if(error && capacity) std::snprintf(error,capacity,"%s",text); return 1; };
    if(!folder || !appid || !cancelled) return fail("Invalid parameters");
    if(exclusive.test_and_set()) return fail("Another install is in progress");
    struct Unlock { ~Unlock(){exclusive.clear();} } unlock;
    Events events{cancelled,progress,ctx};
    try {
        sink().stop.store(false);
        u64 code=0;
        if(R_SUCCEEDED(setInitialize())) {
            if(R_SUCCEEDED(setGetSystemLanguage(&code))) {
                auto p=reinterpret_cast<const char*>(&code);
                setUiSystemLanguage(std::string_view(p,strnlen(p,sizeof code)));
            }
            setExit();
        }
        LocalStoreWorker::validate(folder,appid,events);
        return 0;
    } catch(const Cancelled&) { return fail(uiText(TextId::m_handoff_stopped)); }
      catch(const std::exception& e) { return fail(e.what()); }
      catch(...) { return fail("Installation could not be verified"); }
}
