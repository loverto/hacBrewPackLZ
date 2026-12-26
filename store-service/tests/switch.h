// Minimal host stand-ins for meter locking and the bounded in-memory trace.
#pragma once
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
using u8=uint8_t; using u32=uint32_t; using u64=uint64_t;
using i64=int64_t; using s64=int64_t; using Result=u32;
using Mutex=std::mutex;
inline thread_local Mutex* held=nullptr;
inline void mutexLock(Mutex* m){assert(!held);m->lock();held=m;}
inline void mutexUnlock(Mutex* m){assert(held==m);held=nullptr;m->unlock();}
inline bool R_FAILED(Result r){return r!=0;}
inline bool R_SUCCEEDED(Result r){return !r;}
#define MAKERESULT(x,y) ((x)|((y)<<9))
constexpr int FS_MAX_PATH=769, CUR_PROCESS_HANDLE=3, FsOpenMode_Write=1, FsOpenMode_Append=2, FsWriteOption_Flush=1;
inline Result svcGetProcessId(u64* pid,int){*pid=1;return 0;}
inline int svcGetCurrentProcessorNumber(){return 2;}
inline u64 armTicksToNs(u64 x){return x;}
inline u64 armGetSystemTick(){return 0;}
struct FsFileSystem{};
struct FsFile{};
inline FsFileSystem mounted;
inline bool sd=true,exists=false,failOpen=false;
inline std::string logText;
inline std::atomic<int> opened{};
inline FsFileSystem* fsdevGetDeviceFileSystem(const char*){assert(!held);return sd?&mounted:nullptr;}
inline Result fsFsOpenFile(FsFileSystem*,const char* path,int,FsFile*){
    assert(held && !strcmp(path,"/switch/hbp-service-steps.log"));
    if(failOpen)return 9;
    if(!exists)return MAKERESULT(2,1);
    assert(++opened==1);
    return 0;
}
inline Result fsFsCreateFile(FsFileSystem*,const char*,int,int){assert(!exists);exists=true;return 0;}
inline Result fsFileGetSize(FsFile*,s64* end){*end=logText.size();std::this_thread::yield();return 0;}
inline Result fsFileWrite(FsFile*,s64 off,const char* data,int n,int mode){
    assert(held && mode==FsWriteOption_Flush && size_t(off)==logText.size() && off+n<=32768);
    logText.append(data,n);
    return 0;
}
inline void fsFileClose(FsFile*){assert(--opened==0);}
