// Dedicated local service; receives only an explicit, live, application-scoped request.
#include <switch.h>
#include "meter_server.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include "policy.h"
#include "probe_note.h"
#include "port.h"
#include "arena.h"
#include "stacks.h"
#include "job_steps.h"
#include "journal_review.h"
#include "worker_trace.h"
extern "C" Result storeServiceMountSd();
extern "C" void storeServiceUnmountSd();
extern "C" int service_run(const char*,unsigned long long,int(*)(void*),void(*)(void*,const char*),void*,char*,unsigned long);
using namespace hbipc;
static Lease lease;
static std::atomic<bool> cancelled{false},done{false};
static std::atomic<unsigned> stage{Verify};
static Reply finalReply;
static TransferMemory transfer;
static Thread task;
static bool active=false;
static probe_note::Slot comparison;
static_assert(probe_note::noteSize<=sizeof(Reply::error));
// Keep the existing synthetic copy alive briefly for one read-only
// observation. No observation can change the original failure or rollback.
extern "C" void observeProbeDenial(const uint8_t* id){
    if(cancelled.load() || !comparison.publish(id))return;
    for(int i=0;i<150 && comparison.pending() && !cancelled.load();++i)
        svcSleepThread(10000000);
    comparison.close();
}
extern "C" bool storeServiceMatch(const void* data,size_t n){
    uint8_t hash[32]; sha256CalculateHash(hash,data,n);
    return !memcmp(hash,lease.expected.digest,32);
}
static void execute(void*){
    auto& m=lease.expected;
    char path[128];
    snprintf(path,sizeof path,"sdmc:/switch/tsnx-install-staging/%.32s",m.token);
    auto stop=+[](void*)->int{return cancelled.load();};
    auto update=+[](void*,const char* s){
        stage.store(!strcmp(s,"compress")?Compress:!strcmp(s,"install")?Install:!strcmp(s,"readback")?Readback:Verify);
        meter_server::enter(stage.load());
    };
    auto& r=finalReply;
    r.status=Failed;
    Result rc=storeServiceMountSd();
    if(R_FAILED(rc)) snprintf(r.error,sizeof r.error,"Cannot access SD/firmware (%08x)",rc);
    else {
        if(!service_run(path,m.app,stop,update,nullptr,r.error,sizeof r.error)) r.status=Success;
        worker_trace::flush();
        job_steps::record(r.status==Success ? job_steps::Step::Returned : job_steps::Step::Failed);
        storeServiceUnmountSd();
    }
    r.step=stage.load();
    done.store(true);
}
static void releaseArena(){
    // An unexpected persistent reference makes this worker unsafe to reuse.
    // Never hand a live mapping back to either allocator.
    stopStackPool();
    if(!arena_end()){
        auto* p=(volatile uint8_t*)tmemGetAddr(&transfer); for(size_t i=0;i<hbipc::bytes;++i)p[i]=0;
        svcExitProcess();
    }
    if(R_FAILED(tmemUnmap(&transfer))) svcExitProcess();
    tmemCloseHandle(&transfer);
}
static void join(){
    if(!active) return;
    waitServiceThread(&task);closeServiceThread(&task);
    active=false;
    releaseArena();
}
static Result checkReadOnlyCapabilities(Reply& reply){
    Result rc=storeServiceMountSd();
    if(R_FAILED(rc))return rc;
    FsFileSystem* card=fsdevGetDeviceFileSystem("sdmc");
    s64 freeBytes=0;
    char root[FS_MAX_PATH]="/";
    if(card)rc=fsFsGetFreeSpace(card,root,&freeBytes);
    else rc=MAKERESULT(Module_Libnx,LibnxError_NotInitialized);
    if(R_SUCCEEDED(rc)){
        rc=ncmInitialize();
        if(R_SUCCEEDED(rc)){
            const NcmStorageId media[]={NcmStorageId_SdCard,NcmStorageId_BuiltInUser};
            for(auto id:media){
                NcmContentStorage contents{};
                NcmContentMetaDatabase database{};
                rc=ncmOpenContentStorage(&contents,id);
                if(R_FAILED(rc))break;
                rc=ncmOpenContentMetaDatabase(&database,id);
                if(R_SUCCEEDED(rc) && id==NcmStorageId_SdCard){
                    if(const char* reason=prior_job::review(card,&contents,&database))
                        snprintf(reply.error,sizeof reply.error,"%s",reason);
                }
                ncmContentStorageClose(&contents);
                if(R_FAILED(rc))break;
                ncmContentMetaDatabaseClose(&database);
            }
            ncmExit();
        }
    }
    if(R_SUCCEEDED(rc)){
        rc=nsInitialize();
        if(R_SUCCEEDED(rc)){
            Service am{};
            rc=nsGetApplicationManagerInterface(&am);
            if(R_SUCCEEDED(rc))serviceClose(&am);
            nsExit();
        }
    }
    if(R_SUCCEEDED(rc)){
        rc=psmInitialize();
        if(R_SUCCEEDED(rc)){
            u32 battery=0;
            rc=psmGetBatteryChargePercentage(&battery);
            psmExit();
        }
    }
    storeServiceUnmountSd();
    return rc;
}
static Reply dispatch(const Message& m,Handle handle) {
    Reply r;
    if(m.cmd==Probe){r.status=Ready;return r;}
    if(m.cmd==Start || m.cmd==Diagnose){
        tmemLoadRemote(&transfer,handle,hbipc::bytes,Perm_None);
        Result rc=tmemMap(&transfer);
        if(R_FAILED(rc)){
            tmemCloseHandle(&transfer);
            snprintf(r.error,sizeof r.error,"Transfer memory mapping unavailable (%08x)",rc);return r;
        }
        if(!arena_begin(tmemGetAddr(&transfer),hbipc::bytes)){
            tmemUnmap(&transfer);tmemCloseHandle(&transfer);
            snprintf(r.error,sizeof r.error,"Service memory unavailable");return r;
        }
        rc=startStackPool();
        if(R_FAILED(rc)){
            releaseArena();
            snprintf(r.error,sizeof r.error,"System worker stack pool unavailable (%08x)",rc);
            return r;
        }
        if(m.cmd==Diagnose){
            rc=checkReadOnlyCapabilities(r);
            releaseArena();
            if(R_SUCCEEDED(rc))r.status=*r.error?Failed:Success;
            else snprintf(r.error,sizeof r.error,"Read-only SD/NCM/NS/battery check failed (%08x)",rc);
            return r;
        }
        comparison.reset();
        meter_server::reset();
        stage.store(Verify);done.store(false);cancelled.store(false);finalReply=Reply{};
        // parallelFor runs worker 0 on this caller. Use the same time-sliced
        // priority as helpers on cores 1 and 2. Keep IPC on its default core.
        rc=createServiceThread(&task,execute,nullptr,nullptr,0x200000,0x3b,0);
        if(R_SUCCEEDED(rc)){
            rc=threadStart(&task);
            if(R_FAILED(rc)) closeServiceThread(&task);
        }
        if(R_FAILED(rc)){
            releaseArena();
            snprintf(r.error,sizeof r.error,"Worker thread unavailable (%08x)",rc);return r;
        }
        active=true;
    }
    if(!active) return r;
    if(m.cmd==Cancel) cancelled.store(true);
    if(done.load()){join();return finalReply;}
    r.status=Running;r.step=stage.load();
    if(m.cmd==Poll && r.step==Verify)comparison.poll(r.error);
    if(m.cmd==Poll)meter_server::poll(r);
    return r;
}
static uint64_t application(){
    uint64_t pid=0;
    if(R_FAILED(smInitialize()))return 0;
    if(!hosversionGet() && R_SUCCEEDED(setsysInitialize())){
        SetSysFirmwareVersion v{};
        if(R_SUCCEEDED(setsysGetFirmwareVersion(&v)))hosversionSet(MAKEHOSVERSION(v.major,v.minor,v.micro));
        setsysExit();
    }
    if(hosversionAtLeast(12,0,0) && R_SUCCEEDED(pmdmntInitialize())){
        if(R_FAILED(pmdmntGetApplicationProcessId(&pid)))pid=0;
        pmdmntExit();
    }
    smExit();
    return pid;
}
static void session(Handle h){
    lease=Lease{};
    using job_steps::Step;
    Step reason=Step::RequestRejected;
    Result lost=0;
    bool terminalLost=false;
    for(;;){
        s32 idx;
        // A closed or abandoned client cannot leave new work running unattended.
        memset(armGetTls(),0,0x100);
        Result wait=svcReplyAndReceive(&idx,&h,1,INVALID_HANDLE,10000000000ULL);
        if(R_FAILED(wait)){
            reason=Step::WaitLost;
            lost=wait;
            break;
        }
        auto req=hipcParseRequest(armGetTls());
        auto& a=req.meta;
        Reply r;
        Message m;
        if(a.type==4 && a.send_pid && !a.num_send_statics && !a.num_send_buffers &&
           !a.num_recv_buffers && !a.num_exch_buffers && !a.num_recv_statics &&
           !a.num_move_handles && a.num_copy_handles<=1 && a.num_data_words==sizeof m/4) {
            memcpy(static_cast<void*>(&m),req.data.data_words,sizeof m);
            Handle copy=a.num_copy_handles?req.data.copy_handles[0]:INVALID_HANDLE;
            uint64_t pid=(m.cmd==Probe || m.cmd==Start || m.cmd==Diagnose)?application():lease.owner;
            if(lease.allow(m,req.pid,pid,a.num_copy_handles)){
                r=dispatch(m,copy);
            }else { if(copy)svcCloseHandle(copy); snprintf(r.error,sizeof r.error,"Application identity or request rejected. Use full application mode"); }
            a.num_copy_handles=0;
        }
        for(unsigned i=0;i<a.num_copy_handles;i++)svcCloseHandle(req.data.copy_handles[i]);
        for(unsigned i=0;i<a.num_move_handles;i++)svcCloseHandle(req.data.move_handles[i]);
        HipcMetadata meta{};
        meta.send_pid=1;
        meta.num_data_words=sizeof r/4;
        auto resp=hipcMakeRequest(armGetTls(),meta);
        memcpy(resp.data_words,&r,sizeof r);
        Result rc=svcReplyAndReceive(&idx,nullptr,0,h,0);
        if(R_FAILED(rc)&&rc!=KERNELRESULT(TimedOut)){
            reason=Step::ReplyLost;
            lost=rc;
            // dispatch() already joined on a terminal poll. Do not miss
            // this lost response, nor diagnose an ordinary Probe close.
            terminalLost=lease.expected.cmd==Start && (r.status==Success || r.status==Failed);
            break;
        }
        if(r.status!=Ready && r.status!=Running)break;
    }
    const bool interrupted=active || terminalLost;
    cancelled.store(true);
    join();
    svcCloseHandle(h);
    // Only after the worker has unmounted and relinquished its arena. No
    // filesystem or logging calls while an IPC message is in thread TLS.
    if(interrupted && R_SUCCEEDED(storeServiceMountSd())){
        job_steps::record(reason,lost);
        storeServiceUnmountSd();
    }
}
// At most one bounded diagnostic line per launch. No game paths, tokens or
// user data. Keep logging out of the authenticated command/diagnose path.
// The existing SD initialization path is optional; failures cannot veto bind.
static void bootLog(const PortLog& log, Result result){
    u64 pid=0;
    Result pidRc=svcGetProcessId(&pid,CUR_PROCESS_HANDLE);
    Result mount=storeServiceMountSd();
    if(R_FAILED(mount)) return;
    auto* fs=fsdevGetDeviceFileSystem("sdmc");
    if(fs) {
        char line[240]{};
        const int n=snprintf(line,sizeof line,
          "hbp-v6-smhold-es1-fs1-pair1-run4 transport=sm pid=%llu pidRc=%08x bind=%08x probe=%08x remove=%08x retry=%08x init=%08x final=%08x %s\n",
          (unsigned long long)pid,pidRc,log.bind,log.check,log.remove,log.retry,mount,result,
          R_SUCCEEDED(result)?"listening":"not-listening");
        const char path[FS_MAX_PATH]="/switch/hbp-service-boot.log";
        FsFile file{};
        if(n>0 && n<int(sizeof line)) {
            fsFsCreateFile(fs,path,0,0);
            if(R_SUCCEEDED(fsFsOpenFile(fs,path,FsOpenMode_Write|FsOpenMode_Append,&file))){
                s64 size=0;
                if(R_SUCCEEDED(fsFileGetSize(&file,&size)) && size>=0 && size<=65536-n)
                    fsFileWrite(&file,size,line,n,FsWriteOption_Flush);
                fsFileClose(&file);
            }
        }
    }
    storeServiceUnmountSd();
}
int main(){
    Handle listener=INVALID_HANDLE;
    PortLog log;
    // Keep exactly this SM name and the same one-session server policy.
    // The temporary SD mount resolves the firmware version; keep our own SM
    // reference separate from the mount/job's references.
    Result rc=smInitialize();
    if(R_SUCCEEDED(rc)){
        Result init=storeServiceMountSd();
        if(R_SUCCEEDED(init))storeServiceUnmountSd();
        rc=smRegisterService(&listener,smEncodeName(hbipc::port),false,1);
        // Atmosphere unregisters a host's services when its attached SM
        // session closes. Retain this reference for the process-lifetime
        // listener; mounts and IPC handlers only balance their own refs.
        if(R_FAILED(rc)) smExit();
    }
    log.bind=rc;
    bootLog(log,rc);
    if(R_FAILED(rc))return 1;
    for(;;){
        s32 idx;
        if(R_FAILED(svcWaitSynchronization(&idx,&listener,1,UINT64_MAX))) continue;
        Handle client;
        if(R_SUCCEEDED(svcAcceptSession(&client,listener))) session(client);
    }
}
