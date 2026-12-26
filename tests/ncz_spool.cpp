// Run in a new empty directory with HBP_TEST_REWINDS_BEFORE_KEEPING=0.
// No games, keys, remote connections or Switch SDK needed.
#include "../switch/core/ncz.h"
#include "../switch/core/remote.h"
#include <cassert>
#include <filesystem>
#include <fstream>

namespace hbp::remote {
bool isRemote(const std::string&) { return false; }
std::shared_ptr<RemoteFile> open(const std::string&) { std::abort(); }
void RemoteFile::read(i64, void*, size_t) { std::abort(); }
}

int main() {
    using namespace hbp;
    namespace fs = std::filesystem;
    if (!fs::is_empty(".")) return 2;
    const char* first = ".hacbrewpacklz_1.tmp";
    const char* second = ".hacbrewpacklz_2.tmp";
    std::ofstream(first, std::ios::binary) << "preserve me";
    {
        // One solid section exceeding the decoder history. Repeated-byte
        // blocks let a tiny fixture force a real rewind and disk spool.
        constexpr size_t start = 0x4000, blocks = 144, size = blocks * 131072;
        Bytes input(start + 0x50);
        memcpy(input.data() + start, "NCZSECTN", 8);
        wr64(input.data() + start + 8, 1);
        wr64(input.data() + start + 16, start);
        wr64(input.data() + start + 24, size);
        input.insert(input.end(), {0x28, 0xb5, 0x2f, 0xfd, 0, 0x38});
        for (size_t i = 0; i < blocks; ++i)
            input.insert(input.end(), {u8(2 + (i + 1 == blocks)), 0, 0x10, u8(i)});
        NczSource stream(bytesSource(std::move(input)), "synthetic");
        u8 byte = 0;
        stream.read(start + size - 1, &byte, 1);
        assert(byte == blocks - 1);
        stream.read(start, &byte, 1);
        assert(byte == 0 && fs::exists(second));
        stream.read(start + 1, &byte, 1);
        assert(byte == 0);
    }
    assert(!fs::exists(second));
    std::ifstream old(first, std::ios::binary);
    assert(std::string(std::istreambuf_iterator<char>(old), {}) == "preserve me");
}
