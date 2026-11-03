// A PC to read game files from, for the tests: whatever HBP_TEST_PC points at, as address:port, over the network.
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#endif

#include <cstdlib>

#include "../core/remote.h"

namespace hbp::remote {

namespace {

class TcpTransport : public Transport {
public:
    TcpTransport(const std::string& host, u16 port) {
        static bool started = [] {
            WSADATA data;
            return WSAStartup(MAKEWORD(2, 2), &data) == 0;
        }();
        if (!started)
            throw ToolError("The network isn't available");
        _socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        DWORD wait = 20000;
        setsockopt(_socket, SOL_SOCKET, SO_RCVTIMEO, (const char*)&wait, sizeof(wait));
        sockaddr_in to = {};
        to.sin_family = AF_INET;
        to.sin_port = htons(port);
        inet_pton(AF_INET, host.c_str(), &to.sin_addr);
        if (::connect(_socket, (sockaddr*)&to, sizeof(to)) != 0) {
            closesocket(_socket);
            throw ToolError("Couldn't reach the PC over the network");
        }
    }
    ~TcpTransport() override { closesocket(_socket); }

    void send(const void* data, size_t size) override {
        const char* in = (const char*)data;
        while (size > 0) {
            int sent = ::send(_socket, in, (int)size, 0);
            if (sent <= 0)
                throw ToolError("The PC stopped answering over the network");
            in += sent;
            size -= (size_t)sent;
        }
    }

    void receive(void* data, size_t size) override {
        char* out = (char*)data;
        while (size > 0) {
            int got = recv(_socket, out, (int)size, 0);
            if (got <= 0)
                throw ToolError("The PC stopped answering over the network");
            out += got;
            size -= (size_t)got;
        }
    }

private:
    SOCKET _socket = INVALID_SOCKET;
};

}  // namespace

std::vector<Peer> peers(bool cable) {
    const char* wanted = getenv("HBP_TEST_PC");
    if (!wanted || !*wanted)
        return {};
    std::string address = wanted;
    size_t colon = address.rfind(':');
    std::string host = address.substr(0, colon);
    u16 port = colon == std::string::npos ? TcpPort : (u16)atoi(address.c_str() + colon + 1);
    auto connect = [host, port] { return std::unique_ptr<Transport>(new TcpTransport(host, port)); };
    std::vector<Peer> list{Peer{"Test-PC", "PC: Test-PC (network)", connect, "Test-PC"}};
    // HBP_TEST_PC_CABLE has the same PC on a cable as well, which here is the network underneath.
    const char* both = getenv("HBP_TEST_PC_CABLE");
    if (cable && both && *both)
        list.push_back(Peer{"USB", "PC: Test-PC (USB cable)", connect, "Test-PC"});
    preferCable(list);
    return list;
}

bool peersChanged() { return false; }

}  // namespace hbp::remote
