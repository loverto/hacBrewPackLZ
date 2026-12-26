// No IPC transport: exercise the service's wire format, lease and counters.
#include "meter_server.h"
#include "policy.h"
#include "probe_note.h"
#include "app/hbp_bundle.hpp"
#include <cassert>
#include <cstdio>
#include <thread>

namespace {
using namespace hbipc;
namespace meter = meter_server;
constexpr uint64_t app = (1ULL << 56) | (1ULL << 13);

void bundle() {
    char id[17];
    std::snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(app));
    const std::string head = std::string("HBP-BUNDLE-2\n") + id + "\n";
    const std::string hash(64, 'a');
    const auto first = "package-0.nsp 1 " + hash + "\n";
    auto result = hbp_bundle::parse(head + first + "package-1.nsz 2 " + hash + "\n");
    assert(result && result->app == app && result->entries.size() == 2);
    assert(result->entries[0].size == 1 && result->entries[1].size == 2);
    for (const auto& line : {"../package-0.nsp 1 ", "package-1.xci 1 ", "package-0.xcz 0 ",
                             "package-0.nsp 9223372036854775808 "})
        assert(!hbp_bundle::parse(head + line + hash + "\n"));
    assert(!hbp_bundle::parse(head + first + first));
    assert(!hbp_bundle::parse(head + "package-0.nsp 1 " + std::string(64, 'A') + "\n"));
    assert(!hbp_bundle::parse(head + first.substr(0, first.size()-1)));
    assert(!hbp_bundle::parse(head));
    puts("PASS bundle order, sizes, path and digest validation");
}

void policy() {
    static_assert(sizeof(Reply) == 208 && sizeof(Message) == 88 && bytes == (768u << 20));
    Lease l;
    Message m;
    assert(!l.allow(m, 0, 0, 0));
    assert(!l.allow(m, 2, 1, 0));
    assert(!l.allow(m, 1, 1, 1));
    ++m.ver;
    assert(!l.allow(m, 1, 1, 0));
    --m.ver;
    m.cmd = Start;
    assert(!l.allow(m, 1, 1, 1));
    m.cmd = Probe;
    assert(l.allow(m, 1, 1, 0));
    Lease diagnostic = l;
    m.cmd = Diagnose;
    assert(diagnostic.allow(m, 1, 1, 1));
    m.cmd = Start;
    m.app = app;
    std::memset(m.token, 'a', sizeof m.token);
    assert(!l.allow(m, 1, 1, 1));
    std::memset(m.digest, 1, sizeof m.digest);
    assert(!diagnostic.allow(m, 1, 1, 1));
    assert(!l.allow(m, 1, 2, 1));
    assert(!l.allow(m, 1, 1, 0));
    m.token[0] = '/';
    assert(!l.allow(m, 1, 1, 1));
    m.token[0] = 'a';
    m.app += 0x800;
    assert(!l.allow(m, 1, 1, 1));
    m.app = app;
    m.arena = 4096;
    assert(!l.allow(m, 1, 1, 1));
    m.arena = bytes;
    assert(l.allow(m, 1, 1, 1));
    assert(!l.allow(m, 1, 1, 1));
    m.cmd = Poll;
    assert(l.allow(m, 1, 1, 0));
    m.cmd = Cancel;
    assert(!l.allow(m, 2, 2, 0));
    m.token[31] = 'b';
    assert(!l.allow(m, 1, 1, 0));
    m.token[31] = 'a';
    m.digest[0] = 2;
    assert(!l.allow(m, 1, 1, 0));
    m.digest[0] = 1;
    assert(l.allow(m, 1, 1, 0));
    puts("PASS one eligible caller, one start, separate diagnosis and bound cancellation");
}

Reply poll(Stage stage) {
    Reply r;
    r.status = Running;
    r.step = stage;
    meter::poll(r);
    return r;
}

hbp_meter::Reading current(Stage stage = Install) {
    hbp_meter::Reading v;
    assert(hbp_meter::decode(poll(stage), v));
    return v;
}

void protocol() {
    using namespace hbp_meter;
    meter::reset();
    meter::beginPackages(700);
    meter::hashed(300);
    meter::hashed(500);
    meter::wrote(4096); // capability probe
    auto v = current(Verify);
    assert(v.kind == Packages && v.done == 300 && v.total == 700 && !v.written);
    meter::hashed(400);
    assert(current(Verify).done == 700);
    meter::enter(Compress);
    meter::progress("Taking a sample of the game data", 1, 3);
    assert(current(Compress).kind == None);
    meter::progress("Measuring the game data", 7, 22);
    assert(current(Compress).kind == Sample);
    meter::beginPackages(700);
    meter::hashed(41);
    assert(current(Compress).done == 41);
    meter::enter(Install);
    meter::progress("Compressing the game data", 4, 16);
    assert(current().kind == CompressData && !current().written);
    meter::wrote(4096);
    meter::wrote(8192);
    meter::progress("Writing the game", 11, 400);
    assert(current().kind == Build && current().written == 12288);
    meter::progress("Having the console read it back", 7, 24);
    assert(current().kind == None && !current().total && current().written == 12288);
    meter::progress("Checking every byte of the new copy", 3, 1024);
    assert(current().kind == Check && current().done == 3);
    meter::progress("Checking every byte of the new copy", -1, 1024);
    assert(!current().total);
    meter::progress("Swapping in the new copy", 0, 1);
    assert(current().kind == Register && !current().total);
    meter::enter(Readback);
    meter::wrote(16);
    assert(current(Readback).written == 12288);
    assert(!decode(poll(Install), v)); // stage raced reply
    meter::reset();
    assert(!current(Verify).written);

    auto r = poll(Verify);
    for (auto status : {Ready, Failed, Success, Busy, Invalid}) {
        r.status = status;
        assert(!decode(r, v));
        std::strcpy(r.error, "original");
        meter::poll(r);
        assert(!std::strcmp(r.error, "original"));
    }
    r.status = Running;
    r.error[0] = 0;
    probe_note::Slot note;
    uint8_t id[16] = {7}, got[16]{};
    assert(note.publish(id));
    note.poll(r.error);
    meter::poll(r);
    assert(!decode(r, v) && probe_note::decode(r.error, got) && !std::memcmp(id, got, 16));
    r = {};
    r.status = Running;
    r.step = Install;
    assert(!decode(r, v)); // older peer
    std::memcpy(r.error, tag, sizeof tag);
    for (const Reading& bad : std::vector<Reading>{
            {99, Install}, {Packages, Install, 1, 2}, {Build, Compress, 3, 4}, {Check, Install, 5, 4},
            {Check, Install, 0, 0}, {None, Install, 0, 8}, {Register, Install, 1, 2},
            {Build, Install, 0, UINT64_MAX}, {Build, Install, 1, 2, UINT64_MAX}}) {
        std::memcpy(r.error + sizeof tag, &bad, sizeof bad);
        assert(!decode(r, v) && !v.done && !v.written);
    }
    puts("PASS two passes, stage resets, counter bounds, probe precedence and terminal replies");
}

void concurrent() {
    meter::reset();
    meter::enter(Install);
    std::thread writer([] { for (int i = 1; i <= 20000; ++i) meter::wrote(16384); });
    std::thread callback([] {
        for (int i = 1; i <= 20000; ++i)
            meter::progress("Compressing the game data", i, i * 4);
    });
    uint64_t last = 0;
    for (int i = 1; i <= 20000; ++i) {
        auto v = current();
        assert(v.total == v.done * 4 && v.written >= last && v.written % 16384 == 0);
        last = v.written;
    }
    callback.join();
    writer.join();
    assert(current().written == 20000 * 16384 && current().done == 20000);
    puts("PASS 20000 concurrent writes, callbacks and coherent snapshots");
}
}

int main() {
    bundle();
    policy();
    protocol();
    concurrent();
}
