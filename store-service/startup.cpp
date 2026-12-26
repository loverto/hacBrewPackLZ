// Startup for the optional standalone Switch store service.
// Manual launch only. No automatic service acquisition in __appInit.
#include <switch.h>

namespace {
constexpr unsigned kBootstrapHeap = 512 * 1024;
alignas(0x1000) u8 s_bootstrapHeap[kBootstrapHeap];
bool s_mounted = false;
}

extern "C" {
u32 __nx_applet_type = AppletType_None;
u32 __nx_fs_num_sessions = 1;
extern void* fake_heap_start;
extern void* fake_heap_end;

void __libnx_initheap() {
    // Compression buffers belong to the caller's transfer arena, not this heap.
    fake_heap_start = s_bootstrapHeap;
    fake_heap_end = s_bootstrapHeap + sizeof s_bootstrapHeap;
}

void __appInit() {}

// Mount briefly for the boot diagnostic or one authenticated request, never concurrently.
Result storeServiceMountSd() {
    if (s_mounted) return 0;
    Result rc = smInitialize();
    if (R_FAILED(rc)) return rc;
    SetSysFirmwareVersion firmware{};
    rc = setsysInitialize();
    if (R_SUCCEEDED(rc)) {
        rc = setsysGetFirmwareVersion(&firmware);
        setsysExit();
    }
    if (R_SUCCEEDED(rc)) {
        hosversionSet(MAKEHOSVERSION(firmware.major, firmware.minor, firmware.micro));
        rc = fsInitialize();
        if (R_SUCCEEDED(rc)) {
            rc = fsdevMountSdmc();
            if (R_SUCCEEDED(rc)) {
                s_mounted = true;
            } else {
                // Propagate the original FS error and release the unmounted session.
                fsExit();
            }
        }
    }
    if (R_FAILED(rc)) smExit();
    return rc;
}

// Call only after the job and all its file and service objects are destroyed.
void storeServiceUnmountSd() {
    if (!s_mounted) return;
    fsdevUnmountDevice("sdmc");
    fsExit();
    smExit();
    s_mounted = false;
}

void __appExit() { storeServiceUnmountSd(); }
}
