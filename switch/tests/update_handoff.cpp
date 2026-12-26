// No platform services, game files or keys are needed.
#include "../app/update_handoff.h"

#include <cassert>
#include <string>

int main() {
    using namespace hbp::handoff;
    const std::string token = "0123456789abcdef0123456789abcdef";
    assert(validToken(token));
    assert(!validToken(token + "/"));
    assert(!validToken("0123456789abcdef0123456789abcdeF"));
    assert(!validToken("../../../switch/hacbrewpacklz.nro"));
    const std::string id = std::string(15, '0') + "1";
    auto manifest = [](std::string id, std::string version = "65536", std::string size = "12345",
                       std::string name = "update.nsp", std::string sha = std::string(64, 'a')) {
        return "HBP-UPDATE-1\n" + id + "\n" + version + "\n" + size + "\n" + name + "\n" + sha + "\n";
    };
    auto valid = parse(manifest(id));
    assert(valid && valid->samePatch(1, 65536) && valid->size == 12345);
    assert(!valid->samePatch(2, 65536));
    assert(!valid->samePatch(1, 131072));
    assert(valid->basename == "update.nsp" && valid->sha256.front() == 0xaa && valid->sha256.back() == 0xaa);
    auto nsz = parse(manifest(id, "4294967295", "9223372036854775807", "update.nsz"));
    assert(nsz && nsz->version == UINT32_MAX && nsz->size == INT64_MAX && nsz->basename == "update.nsz");
    assert(!parse(manifest(id.substr(1))));
    assert(!parse(manifest(std::string(16, '0'))));
    assert(!parse(manifest(std::string(15, '0') + "A")));
    assert(!parse(manifest(id, "4294967296")));
    assert(!parse(manifest(id, "+65536")));
    assert(!parse(manifest(id, "65536 ")));
    assert(!parse(manifest(id, "0")));
    assert(!parse(manifest(id, "65536", "0")));
    assert(!parse(manifest(id, "65536", "9223372036854775808")));
    assert(!parse(manifest(id, "65536", "-1")));
    assert(!parse(manifest(id, "65536", "12345", "../update.nsp")));
    assert(!parse(manifest(id, "65536", "12345", "sdmc:/update.nsp")));
    assert(!parse(manifest(id, "65536", "12345", "update.nsp", std::string(63, 'a'))));
    assert(!parse(manifest(id, "65536", "12345", "update.nsp", std::string(64, 'g'))));
    assert(!parse(manifest(id) + "\n"));
    assert(!parse(manifest(id) + std::string(192, 'x')));
    auto missingLF = manifest(id);
    missingLF.pop_back();
    assert(!parse(missingLF));
    auto crlf = manifest(id);
    crlf.insert(crlf.find('\n'), 1, '\r');
    assert(!parse(crlf));
}
