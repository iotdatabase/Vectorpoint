#pragma once
// Plain UDP for multiplayer: addresses, a non-blocking socket, and byte readers / writers that can't run off the end of a
// packet. Everything received from the network goes through Reader, which turns a short or malformed packet into ok() ==
// false instead of reading past it.
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace us::net {

constexpr uint16_t kDefaultPort = 27960;
constexpr uint16_t kLanDiscoveryPort = 27961;
constexpr size_t kMaxPacket = 1200; // stays under the usual internet path size, so packets are not fragmented

struct Address {
    uint32_t ip = 0;   // network byte order
    uint16_t port = 0; // host byte order
    bool operator==(const Address& o) const { return ip == o.ip && port == o.port; }
    std::string text() const;
};

// "1.2.3.4", "1.2.3.4:27960" or "name.example:27960" (IPv4).
bool parseAddress(const std::string& text, Address& out, std::string* err);
// This PC's IPv4 addresses on its local networks (what another PC at home would join).
std::vector<std::string> localAddresses();
// Local network broadcast destination (255.255.255.255:port, or 127.0.0.1:port when loopbackOnly).
Address broadcastAddress(uint16_t port, bool loopbackOnly);

class UdpSocket {
public:
    UdpSocket() = default;
    ~UdpSocket();
    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;
    // port 0 picks a free one. loopbackOnly binds to 127.0.0.1 (tests, and no firewall prompt).
    bool open(uint16_t port, bool loopbackOnly, std::string* err);
    // Opens a UDP socket with SO_BROADCAST (and optional SO_REUSEADDR) for LAN discovery beacons.
    bool openBroadcast(uint16_t port, bool allowReuse, bool loopbackOnly, std::string* err);
    void enableBroadcast();
    void close();
    bool isOpen() const;
    uint16_t port() const { return port_; }
    void send(const Address& to, const void* data, size_t size);
    // Bytes received (0: nothing waiting).
    int receive(Address& from, void* buffer, size_t capacity);

private:
    uintptr_t sock_ = ~static_cast<uintptr_t>(0);
    uint16_t port_ = 0;
};

// Cryptographically random bytes from the operating system.
void secureRandom(void* out, size_t size);
uint64_t secureRandom64();
// SipHash-2-4: the keyed hash behind the join cookie.
uint64_t sipHash(const uint8_t key[16], const void* data, size_t size);
// FNV-1a over a file's bytes (0 if it can't be read): do two PCs have the same level?
uint64_t fileHash(const std::string& path);

class Writer {
public:
    explicit Writer(size_t reserve = kMaxPacket) { data_.reserve(reserve); }
    void u8(uint8_t v) { data_.push_back(v); }
    void u16(uint16_t v) { raw(&v, 2); }
    void i16(int16_t v) { raw(&v, 2); }
    void u32(uint32_t v) { raw(&v, 4); }
    void u64(uint64_t v) { raw(&v, 8); }
    void f32(float v) { raw(&v, 4); }
    void str(const std::string& s, size_t maxLen) {
        const size_t n = s.size() < maxLen ? s.size() : maxLen;
        u8(static_cast<uint8_t>(n < 255 ? n : 255));
        raw(s.data(), n < 255 ? n : 255);
    }
    void raw(const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        data_.insert(data_.end(), b, b + n);
    }
    size_t size() const { return data_.size(); }
    const uint8_t* data() const { return data_.data(); }

private:
    std::vector<uint8_t> data_;
};

class Reader {
public:
    Reader(const void* data, size_t size) : p_(static_cast<const uint8_t*>(data)), n_(size) {}
    bool ok() const { return ok_; }
    size_t left() const { return ok_ ? n_ - at_ : 0; }
    uint8_t u8() { uint8_t v = 0; raw(&v, 1); return v; }
    uint16_t u16() { uint16_t v = 0; raw(&v, 2); return v; }
    int16_t i16() { int16_t v = 0; raw(&v, 2); return v; }
    uint32_t u32() { uint32_t v = 0; raw(&v, 4); return v; }
    uint64_t u64() { uint64_t v = 0; raw(&v, 8); return v; }
    // A float that is not NaN or infinite (anything else fails the packet).
    float f32() {
        float v = 0.0f;
        raw(&v, 4);
        if (v != v || v > 1e9f || v < -1e9f) {
            ok_ = false;
            return 0.0f;
        }
        return v;
    }
    std::string str(size_t maxLen) {
        const size_t len = u8();
        if (!ok_ || len > maxLen || len > n_ - at_) {
            ok_ = false;
            return {};
        }
        std::string s(reinterpret_cast<const char*>(p_ + at_), len);
        at_ += len;
        return s;
    }

private:
    void raw(void* out, size_t size) {
        if (!ok_ || size > n_ - at_) {
            ok_ = false;
            return;
        }
        std::memcpy(out, p_ + at_, size);
        at_ += size;
    }
    const uint8_t* p_;
    size_t n_;
    size_t at_ = 0;
    bool ok_ = true;
};

} // namespace us::net
