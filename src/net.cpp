#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>

#include "net.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace us::net {

namespace {

bool startWinsock() {
    static const bool ok = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return ok;
}

uint64_t rotl(uint64_t x, int b) { return (x << b) | (x >> (64 - b)); }

void sipRound(uint64_t& a, uint64_t& b, uint64_t& c, uint64_t& d) {
    a += b; b = rotl(b, 13); b ^= a; a = rotl(a, 32);
    c += d; d = rotl(d, 16); d ^= c;
    a += d; d = rotl(d, 21); d ^= a;
    c += b; b = rotl(b, 17); b ^= c; c = rotl(c, 32);
}

} // namespace

std::string Address::text() const {
    const auto* b = reinterpret_cast<const uint8_t*>(&ip);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u:%u", b[0], b[1], b[2], b[3], port);
    return buf;
}

bool parseAddress(const std::string& text, Address& out, std::string* err) {
    const auto fail = [&](const char* why) {
        if (err) *err = why;
        return false;
    };
    if (!startWinsock()) return fail("Networking is not available");
    std::string host = text;
    while (!host.empty() && host.front() == ' ') host.erase(host.begin());
    while (!host.empty() && host.back() == ' ') host.pop_back();
    if (host.empty()) return fail("Enter the host's address");
    uint16_t port = kDefaultPort;
    if (const size_t colon = host.rfind(':'); colon != std::string::npos) {
        const std::string digits = host.substr(colon + 1);
        if (digits.empty() || digits.size() > 5 || digits.find_first_not_of("0123456789") != std::string::npos)
            return fail("The port must be a number");
        const int value = std::atoi(digits.c_str());
        if (value < 1 || value > 65535) return fail("The port must be 1 to 65535");
        port = static_cast<uint16_t>(value);
        host.resize(colon);
    }
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* found = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &found) != 0 || !found) return fail("Could not find that address");
    out.ip = reinterpret_cast<sockaddr_in*>(found->ai_addr)->sin_addr.s_addr;
    out.port = port;
    freeaddrinfo(found);
    return true;
}

std::vector<std::string> localAddresses() {
    std::vector<std::string> list;
    if (!startWinsock()) return list;
    char name[256];
    if (gethostname(name, sizeof(name)) != 0) return list;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    addrinfo* found = nullptr;
    if (getaddrinfo(name, nullptr, &hints, &found) != 0) return list;
    for (addrinfo* a = found; a; a = a->ai_next) {
        Address addr;
        addr.ip = reinterpret_cast<sockaddr_in*>(a->ai_addr)->sin_addr.s_addr;
        std::string s = addr.text();
        s.resize(s.rfind(':'));
        if (s.rfind("127.", 0) != 0 && s.rfind("169.254.", 0) != 0) list.push_back(s);
    }
    freeaddrinfo(found);
    return list;
}

Address broadcastAddress(uint16_t port, bool loopbackOnly) {
    Address a;
    a.ip = htonl(loopbackOnly ? INADDR_LOOPBACK : INADDR_BROADCAST);
    a.port = port;
    return a;
}

UdpSocket::~UdpSocket() { close(); }

bool UdpSocket::isOpen() const { return sock_ != static_cast<uintptr_t>(INVALID_SOCKET); }

void UdpSocket::close() {
    if (isOpen()) closesocket(static_cast<SOCKET>(sock_));
    sock_ = static_cast<uintptr_t>(INVALID_SOCKET);
    port_ = 0;
}

bool UdpSocket::open(uint16_t port, bool loopbackOnly, std::string* err) {
    close();
    const auto fail = [&](const char* why) {
        if (err) *err = why;
        close();
        return false;
    };
    if (!startWinsock()) return fail("Networking is not available");
    const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return fail("Could not open a network socket");
    sock_ = static_cast<uintptr_t>(s);
    u_long nonBlocking = 1;
    if (ioctlsocket(s, FIONBIO, &nonBlocking) != 0) return fail("Could not set up the network socket");
    // A send to a closed port must not make the next receive fail (Windows reports it that way).
    constexpr DWORD kSioUdpConnReset = 0x9800000C;
    BOOL off = FALSE;
    DWORD unused = 0;
    WSAIoctl(s, kSioUdpConnReset, &off, sizeof(off), nullptr, 0, &unused, nullptr, nullptr);
    int buffer = 1 << 20;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&buffer), sizeof(buffer));
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&buffer), sizeof(buffer));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(loopbackOnly ? INADDR_LOOPBACK : INADDR_ANY);
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) return fail("That port is already in use");
    int len = sizeof(addr);
    if (getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) != 0) return fail("Could not read the network port");
    port_ = ntohs(addr.sin_port);
    return true;
}

void UdpSocket::enableBroadcast() {
    if (!isOpen()) return;
    BOOL on = TRUE;
    setsockopt(static_cast<SOCKET>(sock_), SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&on), sizeof(on));
}

bool UdpSocket::openBroadcast(uint16_t port, bool allowReuse, bool loopbackOnly, std::string* err) {
    close();
    const auto fail = [&](const char* why) {
        if (err) *err = why;
        close();
        return false;
    };
    if (!startWinsock()) return fail("Networking is not available");
    const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return fail("Could not open a discovery socket");
    sock_ = static_cast<uintptr_t>(s);
    u_long nonBlocking = 1;
    if (ioctlsocket(s, FIONBIO, &nonBlocking) != 0) return fail("Could not set up the discovery socket");
    if (allowReuse) {
        BOOL on = TRUE;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof(on));
    }
    enableBroadcast();
    constexpr DWORD kSioUdpConnReset = 0x9800000C;
    BOOL off = FALSE;
    DWORD unused = 0;
    WSAIoctl(s, kSioUdpConnReset, &off, sizeof(off), nullptr, 0, &unused, nullptr, nullptr);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(loopbackOnly ? INADDR_LOOPBACK : INADDR_ANY);
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) return fail("Discovery port is already in use");
    int len = sizeof(addr);
    if (getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) != 0) return fail("Could not read discovery port");
    port_ = ntohs(addr.sin_port);
    return true;
}

void UdpSocket::send(const Address& to, const void* data, size_t size) {
    if (!isOpen() || size > kMaxPacket) return;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(to.port);
    addr.sin_addr.s_addr = to.ip;
    sendto(static_cast<SOCKET>(sock_), static_cast<const char*>(data), static_cast<int>(size), 0,
           reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
}

int UdpSocket::receive(Address& from, void* buffer, size_t capacity) {
    if (!isOpen()) return 0;
    for (int tries = 0; tries < 64; ++tries) { // (skips the errors a stray packet can leave queued)
        sockaddr_in addr{};
        int len = sizeof(addr);
        const int n = recvfrom(static_cast<SOCKET>(sock_), static_cast<char*>(buffer), static_cast<int>(capacity), 0,
                               reinterpret_cast<sockaddr*>(&addr), &len);
        if (n > 0) {
            from.ip = addr.sin_addr.s_addr;
            from.port = ntohs(addr.sin_port);
            return n;
        }
        if (n == 0) continue;
        const int e = WSAGetLastError();
        if (e != WSAEMSGSIZE && e != WSAECONNRESET) return 0; // WSAEWOULDBLOCK: nothing waiting
    }
    return 0;
}

void secureRandom(void* out, size_t size) {
    if (BCryptGenRandom(nullptr, static_cast<PUCHAR>(out), static_cast<ULONG>(size), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        std::abort(); // never hand out predictable tokens
}

uint64_t secureRandom64() {
    uint64_t v = 0;
    secureRandom(&v, sizeof(v));
    return v;
}

uint64_t sipHash(const uint8_t key[16], const void* data, size_t size) {
    uint64_t k0, k1;
    std::memcpy(&k0, key, 8);
    std::memcpy(&k1, key + 8, 8);
    uint64_t a = k0 ^ 0x736f6d6570736575ull, b = k1 ^ 0x646f72616e646f6dull;
    uint64_t c = k0 ^ 0x6c7967656e657261ull, d = k1 ^ 0x7465646279746573ull;
    const auto* in = static_cast<const uint8_t*>(data);
    size_t left = size;
    while (left >= 8) {
        uint64_t m;
        std::memcpy(&m, in, 8);
        d ^= m;
        sipRound(a, b, c, d);
        sipRound(a, b, c, d);
        a ^= m;
        in += 8;
        left -= 8;
    }
    uint64_t last = static_cast<uint64_t>(size) << 56;
    for (size_t i = 0; i < left; ++i) last |= static_cast<uint64_t>(in[i]) << (8 * i);
    d ^= last;
    sipRound(a, b, c, d);
    sipRound(a, b, c, d);
    a ^= last;
    c ^= 0xff;
    for (int i = 0; i < 4; ++i) sipRound(a, b, c, d);
    return a ^ b ^ c ^ d;
}

uint64_t fileHash(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return 0;
    uint64_t h = 0xcbf29ce484222325ull;
    char buf[65536];
    while (f.read(buf, sizeof(buf)) || f.gcount() > 0) {
        const std::streamsize n = f.gcount();
        for (std::streamsize i = 0; i < n; ++i) {
            if (buf[i] == '\r') continue; // the same level whichever line endings git gave this PC
            h = (h ^ static_cast<uint8_t>(buf[i])) * 0x100000001b3ull;
        }
        if (f.eof()) break;
    }
    return h;
}

} // namespace us::net
