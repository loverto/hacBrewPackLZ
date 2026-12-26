#pragma once
// No caller-supplied text or content identifiers.
#include <switch.h>
#include <cstdio>
#include "heap_reserve.h"
namespace job_steps {
enum class Step { Open, Inspect, Packages, Probe, Estimate, Rehash, Recheck,
                  MarkCommit, Install, Readback, Receipt, Returned, Failed,
                  Pipeline, PipelineStarted, FirstBatch, PipelineJoined,
                  InstallException, RecoveryReturned, RecoveryException,
                  WaitLost, ReplyLost, RequestRejected, WorkerCreate, WorkerStart, OldJournal,
                  WriteBegin, WriteReturn, WorkerWait, WorkerClose, TaskWait, TaskClose,
                  WriterTake, ReportBegin, ReportReturn, ChunkReady, ChunkReturn };
inline Mutex logMutex{};
struct LogLock {
    LogLock(){mutexLock(&logMutex);}
    ~LogLock(){mutexUnlock(&logMutex);}
};
inline void append(FsFileSystem* fs,Step step,Result reason,u64 offset=0,u64 bytes=0) noexcept {
    static constexpr const char* labels[] = {
        "open", "inspect", "packages", "probe", "estimate", "rehash", "recheck",
        "mark-commit", "install", "readback", "receipt", "returned", "failed",
        "pipeline", "pipeline-started", "first-batch", "pipeline-joined",
        "install-exception", "recovery-returned", "recovery-exception",
        "wait-lost", "reply-lost", "request-rejected", "worker-create", "worker-start", "old-journal",
        "write-begin", "write-return", "worker-wait", "worker-close", "task-wait", "task-close",
        "writer-take", "report-begin", "report-return", "chunk-ready", "chunk-return"
    };
    static_assert(sizeof(labels)/sizeof(*labels) == unsigned(Step::ChunkReturn)+1);
    if (unsigned(step) >= sizeof(labels)/sizeof(*labels)) return;
    if (!fs) return;
    u64 pid = 0;
    if (R_FAILED(svcGetProcessId(&pid, CUR_PROCESS_HANDLE))) return;
    char line[208]{}, range[96]{};
    if (step==Step::WriteBegin)
        std::snprintf(range,sizeof range," offset=%llu bytes=%llu",(unsigned long long)offset,(unsigned long long)bytes);
    else if (step>=Step::WriterTake || step==Step::Pipeline || step==Step::FirstBatch) {
        const auto heap=local_heap::sample();
        std::snprintf(range,sizeof range," pos=%llu used=%zu tail=%zu",(unsigned long long)offset,heap.used,heap.tail);
    }
    LogLock lock; // No allocator sampling under the SD log lock.
    const int n = std::snprintf(line, sizeof line, "run4 pid=%llu ms=%llu cpu=%d step=%s rc=%08x%s\n",
        (unsigned long long)pid, (unsigned long long)(armTicksToNs(armGetSystemTick())/1000000),
        (int)svcGetCurrentProcessorNumber(), labels[unsigned(step)],unsigned(reason),range);
    if (n <= 0 || n >= int(sizeof line)) return;
    constexpr char path[FS_MAX_PATH] = "/switch/hbp-service-steps.log";
    constexpr u32 mode = FsOpenMode_Write | FsOpenMode_Append;
    FsFile f{};
    Result rc = fsFsOpenFile(fs, path, mode, &f);
    if (rc == MAKERESULT(2, 1)) {
        if (R_FAILED(fsFsCreateFile(fs, path, 0, 0))) return;
        rc = fsFsOpenFile(fs, path, mode, &f);
    }
    if (R_FAILED(rc)) return;
    s64 end = 0;
    if (R_SUCCEEDED(fsFileGetSize(&f, &end)) && end >= 0 && end <= 32768 - n)
        (void)fsFileWrite(&f, end, line, n, FsWriteOption_Flush);
    fsFileClose(&f);
}
inline void record(Step step,Result reason=0) noexcept {
    append(fsdevGetDeviceFileSystem("sdmc"),step,reason);
}
}
