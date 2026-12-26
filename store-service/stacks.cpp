#include "stacks.h"
#include "job_steps.h"
#include <cstring>
namespace {
constexpr size_t MiB=1024*1024;
constexpr size_t stackBytes=MiB/4;
constexpr size_t poolBytes=2*MiB;
constexpr int slots=6;
static_assert(2*stackBytes + stackBytes*slots==poolBytes);
Mutex guard{};
Thread* owner[slots+1]{};
u8* base=nullptr;
struct Lock {
    Lock(){mutexLock(&guard);}
    ~Lock(){mutexUnlock(&guard);}
};
}
Result startStackPool(){
    Lock lock;
    if(base) return KERNELRESULT(InvalidState);
    void* addr=nullptr;
    auto rc=svcSetHeapSize(&addr,poolBytes);
    if(R_SUCCEEDED(rc)) base=static_cast<u8*>(addr);
    return rc;
}
void stopStackPool(){
    Lock lock;
    if(!base) return;
    for(auto* t:owner)if(t)svcExitProcess();
    std::memset(base,0,poolBytes);
    void* addr=nullptr;
    if(R_FAILED(svcSetHeapSize(&addr,0)))svcExitProcess();
    base=nullptr;
}
Result createServiceThread(Thread* t,ThreadFunc fn,void* arg,void*,size_t requested,int priority,int core){
    Lock lock;
    if(!base) return KERNELRESULT(InvalidState);
    // The main worker alone takes the first 512 KiB. At most six additional
    // 256 KiB stacks; pressure is an explicit error, never unbounded allocation.
    bool main=requested>MiB;
    int i=main?0:1;
    while(i<=slots && owner[i]) ++i;
    if(i>slots || (main && i))return KERNELRESULT(OutOfResource);
    auto rc=threadCreate(t,fn,arg,base+(main?0:(i+1)*stackBytes),
                         main?2*stackBytes:stackBytes,priority,core);
    if(R_SUCCEEDED(rc)) owner[i]=t;
    return rc;
}
[[noreturn]] static void threadFailure(Thread* t, Result rc, bool closing){
    using job_steps::Step;
    bool task;
    { Lock lock; task=owner[0]==t; }
    if(task){
        // Terminal IPC path: abandon the request. The worker may be mounting
        // or unmounting sdmc; take our own FS reference under the listener's SM.
        std::memset(armGetTls(),0,0x100);
        if(R_SUCCEEDED(fsInitialize())){
            FsFileSystem card{};
            if(R_SUCCEEDED(fsOpenSdCardFileSystem(&card))){
                job_steps::append(&card,closing?Step::TaskClose:Step::TaskWait,rc);
                fsFsClose(&card);
            }
            fsExit();
        }
    }else job_steps::record(closing?Step::WorkerClose:Step::WorkerWait,rc);
    svcExitProcess(); // No unwind, owner release, arena cleanup or retry.
}
void waitServiceThread(Thread* t){
    Result rc=threadWaitForExit(t);
    if(R_FAILED(rc))threadFailure(t,rc,false);
}
Result closeServiceThread(Thread* t){
    Result rc;
    {
        Lock lock;
        rc=threadClose(t);
        if(R_SUCCEEDED(rc)){
            for(auto& entry:owner)if(entry==t)entry=nullptr;
            return rc;
        }
    }
    threadFailure(t,rc,true);
}
