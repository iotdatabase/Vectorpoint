#include "netgame.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace us {

namespace {

constexpr uint16_t kMagic = 0x5355;
constexpr uint16_t kLanMagic = 0x564C;
enum Packet : uint8_t { PHello = 1, PChallenge, PJoin, PWelcome, PReject, PLobby, PInput, PPlayers, PWorld, PSlow, PBye, PKeepAlive, PChat };
enum RejectReason : uint8_t { RejectVersion = 1, RejectCode, RejectFull, RejectInMatch };

constexpr size_t kHelloPadding = 16;     // a Hello is bigger than its reply, so this can't be used to amplify an attack
constexpr double kLobbyTimeout = 45.0;   // (a PC baking a map's lighting for the first time goes quiet for a while)
constexpr double kMatchTimeout = 20.0;
constexpr double kJoinTimeout = 8.0;
constexpr double kLobbyInterval = 0.25;
constexpr double kLanBeaconInterval = 0.85;
constexpr double kLanEntryTimeout = 4.0;
constexpr int kMaxPacketsPerUpdate = 600;
constexpr int kMaxPeerPacketsPerSecond = 400;
constexpr double kInterpDelay = 0.10;    // others are shown this far in the past, between two snapshots
constexpr int kMaxLagTicks = 14;         // rewinding a shot goes back at most ~220 ms
constexpr size_t kInputsPerPacket = 4;
constexpr size_t kMaxQueuedInputs = 12;
constexpr size_t kMaxPendingInputs = 128;
constexpr size_t kEventLog = 1024;

const char* rejectText(uint8_t reason) {
    switch (reason) {
    case RejectVersion: return "The host is running a different version of the game";
    case RejectCode: return "Wrong room code";
    case RejectFull: return "The game is full";
    case RejectInMatch: return "That match has already started";
    default: return "The host refused the connection";
    }
}

void header(net::Writer& w, Packet type) {
    w.u16(kMagic);
    w.u8(type);
}

// Positions in two bytes: 2 cm steps from -64 m to 1301 m.
uint16_t packCoord(float v) { return static_cast<uint16_t>(std::clamp((v + 64.0f) * 48.0f + 0.5f, 0.0f, 65535.0f)); }
float unpackCoord(uint16_t v) { return static_cast<float>(v) / 48.0f - 64.0f; }
uint16_t packAngle(float a) {
    float t = std::fmod(a, kTwoPi);
    if (t < 0.0f) t += kTwoPi;
    return static_cast<uint16_t>(std::min(65535.0f, t / kTwoPi * 65536.0f));
}
float unpackAngle(uint16_t v) { return wrapAngle(static_cast<float>(v) / 65536.0f * kTwoPi); }
int16_t packPitch(float a) { return static_cast<int16_t>(std::clamp(a * 16000.0f, -32000.0f, 32000.0f)); }
int16_t packVel(float v) { return static_cast<int16_t>(std::clamp(v * 512.0f, -32000.0f, 32000.0f)); }
uint8_t packUnit(float v) { return static_cast<uint8_t>(std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f)); }

void writeVec(net::Writer& w, const Vec3& v) {
    w.f32(v.x);
    w.f32(v.y);
    w.f32(v.z);
}
Vec3 readVec(net::Reader& r) {
    Vec3 v;
    v.x = r.f32();
    v.y = r.f32();
    v.z = r.f32();
    return v;
}
void writeCoords(net::Writer& w, const Vec3& v) {
    w.u16(packCoord(v.x));
    w.u16(packCoord(v.y));
    w.u16(packCoord(v.z));
}
Vec3 readCoords(net::Reader& r) {
    Vec3 v;
    v.x = unpackCoord(r.u16());
    v.y = unpackCoord(r.u16());
    v.z = unpackCoord(r.u16());
    return v;
}

WeaponId readWeapon(net::Reader& r) {
    const uint8_t v = r.u8();
    return v < static_cast<uint8_t>(WeaponId::Count) ? static_cast<WeaponId>(v) : WeaponId::None;
}

void writeWeaponList(net::Writer& w, const std::vector<WeaponId>& list) {
    const size_t n = std::min<size_t>(list.size(), 16);
    w.u8(static_cast<uint8_t>(n));
    for (size_t i = 0; i < n; ++i) w.u8(static_cast<uint8_t>(list[i]));
}
void readWeaponList(net::Reader& r, std::vector<WeaponId>& list) {
    const size_t n = r.u8();
    list.clear();
    if (n > 16) {
        r.str(0); // (fails the packet)
        return;
    }
    for (size_t i = 0; i < n && r.ok(); ++i) {
        const WeaponId w = readWeapon(r);
        if (w != WeaponId::None) list.push_back(w);
    }
}

bool eventForPlayer(const SimEvent& e, int id) {
    if (e.kind == SimEventKind::HitConfirm) return e.sourceId == id;
    if (e.kind == SimEventKind::PlayerHurt) return e.targetId == id;
    if (e.kind == SimEventKind::BuyResult) return e.sourceId == id;
    if (e.kind == SimEventKind::LootPickup) return e.sourceId == id;
    return true;
}

// An input being skipped: what it switched or picked must still happen, so it moves onto the next one.
void carryOneShots(const PlayerInput& from, PlayerInput& to) {
    if (to.selectSlot < 0) to.selectSlot = from.selectSlot;
    if (to.selectGrenade == WeaponId::None) to.selectGrenade = from.selectGrenade;
    if (to.selectGun == WeaponId::None) to.selectGun = from.selectGun;
    if (to.buyItem == WeaponId::None) to.buyItem = from.buyItem;
    if (!to.ping && from.ping) to.ping = true;
    if (!to.tossFlare && from.tossFlare) to.tossFlare = true;
    if (!to.toggleSuppressor && from.toggleSuppressor) to.toggleSuppressor = true;
    if (!to.plantClaymore && from.plantClaymore) to.plantClaymore = true;
    if (!to.useStim && from.useStim) to.useStim = true;
    if (to.callStreak == 0 && from.callStreak != 0) to.callStreak = from.callStreak;
    if (to.squadOrder == 0 && from.squadOrder != 0) to.squadOrder = from.squadOrder;
}

void writeEvent(net::Writer& w, uint32_t seq, const SimEvent& e) {
    w.u32(seq);
    w.u8(static_cast<uint8_t>(e.kind));
    w.u8(static_cast<uint8_t>(e.sourceId + 1));
    w.u8(static_cast<uint8_t>(e.targetId + 1));
    w.u8(static_cast<uint8_t>(e.weapon));
    w.u8(static_cast<uint8_t>((e.flag ? 1 : 0) | (e.flag2 ? 2 : 0) | (e.team == Team::CT ? 4 : 0)));
    w.u8(e.mat);
    w.u8(e.group);
    w.u8(static_cast<uint8_t>(e.endReason));
    w.f32(e.scalar);
    writeCoords(w, e.pos);
    if (e.kind == SimEventKind::BulletImpact) { // endPos is the surface normal here, and dir the shot's direction
        for (float c : {e.endPos.x, e.endPos.y, e.endPos.z, e.dir.x, e.dir.y, e.dir.z})
            w.i16(static_cast<int16_t>(std::clamp(c * 32000.0f, -32000.0f, 32000.0f)));
    } else {
        writeCoords(w, e.endPos);
    }
}

bool readEvent(net::Reader& r, uint32_t& seq, SimEvent& e) {
    seq = r.u32();
    const uint8_t kind = r.u8();
    if (kind > static_cast<uint8_t>(SimEventKind::StimInject)) return false;
    e.kind = static_cast<SimEventKind>(kind);
    e.sourceId = static_cast<int>(r.u8()) - 1;
    e.targetId = static_cast<int>(r.u8()) - 1;
    e.weapon = readWeapon(r);
    const uint8_t bits = r.u8();
    e.flag = bits & 1;
    e.flag2 = bits & 2;
    e.team = bits & 4 ? Team::CT : Team::T;
    e.mat = r.u8();
    e.group = r.u8();
    const uint8_t reason = r.u8();
    e.endReason = reason <= static_cast<uint8_t>(RoundEndReason::ScoreReached) ? static_cast<RoundEndReason>(reason) : RoundEndReason::None;
    e.scalar = r.f32();
    e.pos = readCoords(r);
    if (e.kind == SimEventKind::BulletImpact) {
        float c[6];
        for (float& v : c) v = static_cast<float>(r.i16()) / 32000.0f;
        e.endPos = {c[0], c[1], c[2]};
        e.dir = {c[3], c[4], c[5]};
    } else {
        e.endPos = readCoords(r);
    }
    return r.ok();
}

// The place in state.players of the k-th roster entry: humans come first on their team, in roster order.
int rosterPlayerId(const GameState& s, const std::vector<NetPlayerInfo>& roster, int key) {
    for (size_t i = 0; i < roster.size(); ++i) {
        if (roster[i].key != key) continue;
        int nth = 0;
        for (size_t j = 0; j < i; ++j) nth += roster[j].team == roster[i].team;
        for (const Player& p : s.players) {
            if (p.team != roster[i].team) continue;
            if (nth-- == 0) return p.id;
        }
    }
    return -1;
}

} // namespace

// ---------------------------------------------------------------------------------------------------------------------
// Small public helpers
// ---------------------------------------------------------------------------------------------------------------------

void writeNetInput(net::Writer& w, const PlayerInput& in) {
    w.f32(in.yaw);
    w.f32(in.pitch);
    w.u8(static_cast<uint8_t>(std::clamp((in.forward + 1.0f) * 127.0f + 0.5f, 0.0f, 254.0f)));
    w.u8(static_cast<uint8_t>(std::clamp((in.strafe + 1.0f) * 127.0f + 0.5f, 0.0f, 254.0f)));
    uint16_t b = 0;
    const bool flags[] = {in.jump, in.crouch, in.sprint, in.fire, in.altFire, in.aimHold, in.reload, in.use, in.drop, in.quickSwitch, in.inspect,
                          in.lean < -0.5f, in.lean > 0.5f, in.prone};
    for (size_t i = 0; i < std::size(flags); ++i) b |= flags[i] ? static_cast<uint16_t>(1u << i) : 0;
    const uint8_t subQ = static_cast<uint8_t>(std::clamp(in.shotSubtick * 15.0f + 0.5f, 0.0f, 15.0f));
    b |= static_cast<uint16_t>((subQ & 0x03u) << 14);
    w.u16(b);
    w.u8(static_cast<uint8_t>(std::clamp(in.hipAimDrop * 1000.0f, 0.0f, 255.0f)));
    w.u8(static_cast<uint8_t>(in.selectSlot + 1));
    w.u8(static_cast<uint8_t>(in.selectGrenade));
    w.u8(static_cast<uint8_t>(in.selectGun));
    w.u8(static_cast<uint8_t>(in.buyItem));
    const uint8_t tacBits = static_cast<uint8_t>(
        (in.ping ? 1u : 0u) | (in.tossFlare ? 2u : 0u) | (in.toggleSuppressor ? 4u : 0u) |
        (in.plantClaymore ? 8u : 0u) | (in.useStim ? 16u : 0u) | (in.cornerSlice ? 32u : 0u) |
        (((subQ >> 2) & 0x03u) << 6));
    w.u8(tacBits);
    const uint8_t cmdByte = static_cast<uint8_t>((std::clamp(in.callStreak, 0, 3) & 0x0F) |
                                                 ((std::clamp(in.squadOrder, 0, 5) & 0x0F) << 4));
    w.u8(cmdByte);
}

bool readNetInput(net::Reader& r, PlayerInput& out) {
    PlayerInput in;
    in.yaw = wrapAngle(r.f32());
    in.pitch = clampf(r.f32(), -1.42f, 1.42f);
    in.forward = clampf(static_cast<float>(r.u8()) / 127.0f - 1.0f, -1.0f, 1.0f);
    in.strafe = clampf(static_cast<float>(r.u8()) / 127.0f - 1.0f, -1.0f, 1.0f);
    if (std::fabs(in.forward) < 0.01f) in.forward = 0.0f;
    if (std::fabs(in.strafe) < 0.01f) in.strafe = 0.0f;
    const uint16_t b = r.u16();
    in.jump = b & 1;
    in.crouch = b & 2;
    in.sprint = b & 4;
    in.fire = b & 8;
    in.altFire = b & 16;
    in.aimHold = b & 32;
    in.reload = b & 64;
    in.use = b & 128;
    in.drop = b & 256;
    in.quickSwitch = b & 512;
    in.inspect = b & 1024;
    in.lean = ((b & 4096) ? 1.0f : 0.0f) - ((b & 2048) ? 1.0f : 0.0f);
    in.prone = b & 8192;
    in.hipAimDrop = clampf(static_cast<float>(r.u8()) / 1000.0f, 0.0f, 0.2f);
    const int slot = static_cast<int>(r.u8()) - 1;
    in.selectSlot = slot >= 0 && slot <= 5 ? slot : -1;
    in.selectGrenade = readWeapon(r);
    in.selectGun = readWeapon(r);
    const WeaponId buy = readWeapon(r);
    in.buyItem = inArsenal(buy) ? buy : WeaponId::None; // only the free arsenal can be picked over the network
    const uint8_t tacBits = r.u8();
    in.ping = (tacBits & 1u) != 0;
    in.tossFlare = (tacBits & 2u) != 0;
    in.toggleSuppressor = (tacBits & 4u) != 0;
    in.plantClaymore = (tacBits & 8u) != 0;
    in.useStim = (tacBits & 16u) != 0;
    in.cornerSlice = (tacBits & 32u) != 0;
    const uint8_t subQ = static_cast<uint8_t>(((b >> 14) & 0x03u) | (((tacBits >> 6) & 0x03u) << 2));
    in.shotSubtick = static_cast<float>(subQ) / 15.0f;
    const uint8_t cmdByte = r.u8();
    in.callStreak = std::clamp(static_cast<int>(cmdByte & 0x0F), 0, 3);
    in.squadOrder = std::clamp(static_cast<int>((cmdByte >> 4) & 0x0F), 0, 5);
    if (!r.ok()) return false;
    out = in;
    return true;
}

std::string netCleanName(const std::string& name) {
    std::string out;
    for (char c : name) {
        const bool good = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '_' || c == '-' || c == '.';
        if (good && out.size() < 16) out.push_back(c);
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    return out.empty() ? "Player" : out;
}

std::string netCleanLevel(const std::string& level) {
    if (level.empty() || level.size() > 40) return {};
    for (char c : level)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return {};
    return level;
}

std::string netMakeCode() {
    static const char kChars[] = "ABCDEFGHJKMNPQRSTUVWXYZ23456789"; // no 0/O, 1/I/L
    uint8_t bytes[kNetCodeLength * 2];
    net::secureRandom(bytes, sizeof(bytes));
    std::string code;
    for (int i = 0; i < kNetCodeLength; ++i) {
        const unsigned v = bytes[i * 2] | (static_cast<unsigned>(bytes[i * 2 + 1]) << 8);
        code.push_back(kChars[v % (sizeof(kChars) - 1)]);
    }
    return code;
}

static std::string cleanChatText(const std::string& text) {
    std::string out;
    out.reserve(std::min<size_t>(text.size(), 96));
    for (unsigned char c : text) {
        if (c >= 32 && c <= 126 && out.size() < 96) out.push_back(static_cast<char>(c));
    }
    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

void writeLanBeacon(net::Writer& w, const std::string& hostName, const std::string& code, const std::string& level,
                    Objective objective, int players, int maxPlayers, uint16_t gamePort, bool inMatch) {
    w.u16(kLanMagic);
    w.u32(kNetProtocol);
    w.str(netCleanName(hostName), 16);
    w.str(code, kNetCodeLength);
    w.str(level, 40);
    w.u8(static_cast<uint8_t>(objective));
    w.u8(static_cast<uint8_t>(std::clamp(players, 0, kNetMaxPlayers)));
    w.u8(static_cast<uint8_t>(std::clamp(maxPlayers, 1, kNetMaxPlayers)));
    w.u16(gamePort);
    w.u8(inMatch ? 1 : 0);
}

bool readLanBeacon(net::Reader& r, LanServerEntry& out, uint16_t& outGamePort) {
    if (r.u16() != kLanMagic) return false;
    if (r.u32() != kNetProtocol) return false;
    LanServerEntry e;
    e.hostName = netCleanName(r.str(16));
    e.code = r.str(kNetCodeLength);
    e.level = netCleanLevel(r.str(40));
    const uint8_t obj = r.u8();
    if (obj > static_cast<uint8_t>(Objective::GunGame)) return false;
    e.objective = static_cast<Objective>(obj);
    e.players = std::clamp<int>(r.u8(), 0, kNetMaxPlayers);
    e.maxPlayers = std::clamp<int>(r.u8(), 1, kNetMaxPlayers);
    const uint16_t port = r.u16();
    e.inMatch = r.u8() != 0;
    if (!r.ok() || port == 0 || e.code.size() != static_cast<size_t>(kNetCodeLength)) return false;
    out = std::move(e);
    outGamePort = port;
    return true;
}

LanBrowser::LanBrowser() = default;
LanBrowser::~LanBrowser() { stop(); }

bool LanBrowser::start(bool loopbackOnly, uint16_t discoveryPort) {
    stop();
    socket_ = std::make_unique<net::UdpSocket>();
    std::string err;
    if (!socket_->openBroadcast(discoveryPort, true, loopbackOnly, &err)) {
        socket_.reset();
        return false;
    }
    return true;
}

void LanBrowser::stop() {
    if (socket_) socket_->close();
    socket_.reset();
    servers_.clear();
}

bool LanBrowser::active() const { return socket_ && socket_->isOpen(); }
uint16_t LanBrowser::port() const { return socket_ ? socket_->port() : 0; }

void LanBrowser::update(double now) {
    if (!socket_) return;
    uint8_t buf[256];
    net::Address from;
    for (int i = 0; i < 64; ++i) {
        const int n = socket_->receive(from, buf, sizeof(buf));
        if (n <= 0) break;
        net::Reader r(buf, static_cast<size_t>(n));
        LanServerEntry entry;
        uint16_t gamePort = 0;
        if (!readLanBeacon(r, entry, gamePort)) continue;
        from.port = gamePort;
        entry.address = from.text();
        entry.lastSeen = now;
        bool updated = false;
        for (LanServerEntry& cur : servers_) {
            if (cur.address == entry.address) {
                cur = entry;
                updated = true;
                break;
            }
        }
        if (!updated && servers_.size() < 16) servers_.push_back(std::move(entry));
    }
    servers_.erase(std::remove_if(servers_.begin(), servers_.end(),
                                  [now](const LanServerEntry& s) { return now - s.lastSeen > kLanEntryTimeout; }),
                   servers_.end());
}

// ---------------------------------------------------------------------------------------------------------------------
// The session
// ---------------------------------------------------------------------------------------------------------------------

struct NetSession::Peer {
    net::Address addr;
    uint64_t token = 0;
    uint64_t nonce = 0;
    int key = 0;
    std::string name;
    Team team = Team::T;
    double lastHeard = 0.0;
    int pingMs = 0;
    float jitterMs = 0.0f;
    double lastRttMs = -1.0;
    double rateWindow = 0.0;
    int rateCount = 0;
    int playerId = -1;
    int starved = 0;          // ticks since an input last arrived
    uint32_t mappedMatch = 0;
    uint32_t lastInput = 0;   // newest input seq received
    uint32_t appliedInput = 0;
    uint32_t ackEvent = 0;
    std::deque<std::pair<uint32_t, PlayerInput>> queue;
    PlayerInput held;
};

struct NetSession::Timed {
    double at = 0.0;
    net::Address to;
    std::vector<uint8_t> bytes;
};

struct NetSession::Sample {
    double t = 0.0;
    Vec3 pos{}, vel{};
    float yaw = 0.0f, pitch = 0.0f;
};

NetSession::NetSession() = default;
NetSession::~NetSession() { leave(); }

uint16_t NetSession::port() const { return socket_ ? socket_->port() : 0; }

NetStats NetSession::stats() const {
    NetStats st;
    st.rttMs = pingMs_;
    st.jitterMs = jitterMs_;
    st.lossPct = snapsExpected_ > 0
                     ? clampf(100.0f * (1.0f - static_cast<float>(snapsSeen_) / static_cast<float>(snapsExpected_)), 0.0f, 100.0f)
                     : 0.0f;
    st.interpDelayMs = static_cast<float>(interpDelay_ * 1000.0);
    st.tickRateHz = 64;
    st.snapRateHz = peers_.size() > 8 ? 21 : 32;
    st.pendingInputs = pendingInputs_.size();
    st.dedicated = dedicated_;
    if (role_ == NetRole::Host && !peers_.empty()) {
        float avgRtt = 0.0f, avgJit = 0.0f;
        for (const Peer& p : peers_) {
            avgRtt += static_cast<float>(p.pingMs);
            avgJit += p.jitterMs;
        }
        st.rttMs = static_cast<int>(avgRtt / static_cast<float>(peers_.size()));
        st.jitterMs = avgJit / static_cast<float>(peers_.size());
    }
    return st;
}

void NetSession::fail(const std::string& why) {
    error_ = why;
    status_ = NetStatus::Failed;
    if (socket_) socket_->close();
    socket_.reset();
    peers_.clear();
    delayed_.clear();
    hostState_ = clientState_ = nullptr;
}

void NetSession::sendRaw(const net::Address& to, const net::Writer& w, double now) {
    if (!socket_) return;
    bytesSent_ += w.size() + 28; // (with the IP and UDP headers)
    if (conditions_.lossPercent <= 0.0f && conditions_.latencyMs <= 0.0f && conditions_.jitterMs <= 0.0f) {
        socket_->send(to, w.data(), w.size());
        return;
    }
    if (lossRng_.nextFloat() * 100.0f < conditions_.lossPercent) return;
    Timed t;
    t.at = now + (conditions_.latencyMs + lossRng_.nextFloat() * conditions_.jitterMs) / 1000.0;
    t.to = to;
    t.bytes.assign(w.data(), w.data() + w.size());
    delayed_.push_back(std::move(t));
}

void NetSession::flushDelayed(double now) {
    for (size_t i = 0; i < delayed_.size();) {
        if (delayed_[i].at <= now) {
            if (socket_) socket_->send(delayed_[i].to, delayed_[i].bytes.data(), delayed_[i].bytes.size());
            delayed_.erase(delayed_.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

bool NetSession::host(uint16_t port, const std::string& name, bool loopbackOnly, std::string* err) {
    leave();
    timeBase_ = -1.0;
    socket_ = std::make_unique<net::UdpSocket>();
    if (!socket_->open(port, loopbackOnly, err)) {
        socket_.reset();
        return false;
    }
    socket_->enableBroadcast();
    lanLoopback_ = loopbackOnly;
    lastLanBeacon_ = -100.0;
    chatInbox_.clear();
    net::secureRandom(secret_, sizeof(secret_));
    role_ = NetRole::Host;
    status_ = NetStatus::Lobby;
    dedicated_ = false;
    error_.clear();
    localName_ = netCleanName(name);
    code_ = netMakeCode();
    localKey_ = 0;
    nextKey_ = 1;
    lobby_ = NetLobby{};
    NetPlayerInfo me;
    me.key = 0;
    me.name = localName_;
    me.host = true;
    lobby_.players.push_back(me);
    eventLog_.clear();
    nextEvent_ = 1;
    return true;
}

bool NetSession::hostDedicated(uint16_t port, bool loopbackOnly, std::string* err) {
    leave();
    timeBase_ = -1.0;
    socket_ = std::make_unique<net::UdpSocket>();
    if (!socket_->open(port, loopbackOnly, err)) {
        socket_.reset();
        return false;
    }
    socket_->enableBroadcast();
    lanLoopback_ = loopbackOnly;
    lastLanBeacon_ = -100.0;
    chatInbox_.clear();
    net::secureRandom(secret_, sizeof(secret_));
    role_ = NetRole::Host;
    status_ = NetStatus::Lobby;
    dedicated_ = true;
    error_.clear();
    localName_ = "Server";
    code_ = netMakeCode();
    localKey_ = -1;
    nextKey_ = 1;
    lobby_ = NetLobby{};
    eventLog_.clear();
    nextEvent_ = 1;
    return true;
}

bool NetSession::join(const std::string& address, const std::string& code, const std::string& name, bool loopbackOnly, std::string* err) {
    leave();
    net::Address to;
    if (!net::parseAddress(address, to, err)) return false;
    socket_ = std::make_unique<net::UdpSocket>();
    if (!socket_->open(0, loopbackOnly, err)) {
        socket_.reset();
        return false;
    }
    role_ = NetRole::Client;
    status_ = NetStatus::Connecting;
    error_.clear();
    server_ = to;
    code_ = code;
    for (char& c : code_)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    localName_ = netCleanName(name);
    nonce_ = net::secureRandom64();
    cookie_ = 0;
    token_ = 0;
    lastHello_ = -100.0;
    joinStarted_ = -1.0;
    lastHeard_ = 0.0;
    lobby_ = NetLobby{};
    seenMatch_ = 0;
    matchPending_ = false;
    return true;
}

void NetSession::leave() {
    if (socket_) {
        net::Writer w(16);
        header(w, PBye);
        if (role_ == NetRole::Host) {
            for (const Peer& p : peers_) {
                net::Writer b(16);
                header(b, PBye);
                b.u64(p.token);
                for (int i = 0; i < 3; ++i) socket_->send(p.addr, b.data(), b.size());
            }
        } else if (role_ == NetRole::Client && token_ != 0) {
            w.u64(token_);
            for (int i = 0; i < 3; ++i) socket_->send(server_, w.data(), w.size());
        }
        socket_->close();
    }
    socket_.reset();
    peers_.clear();
    delayed_.clear();
    role_ = NetRole::None;
    status_ = NetStatus::Off;
    dedicated_ = false;
    hostState_ = clientState_ = nullptr;
    pendingInputs_.clear();
    samples_.clear();
    incoming_.clear();
    chatInbox_.clear();
    lastLanBeacon_ = -100.0;
    token_ = 0;
    matchPending_ = false;
    wantTeam_ = -1;
    interpDelay_ = kInterpDelay;
    lastSnapArrive_ = -1.0;
    jitterMs_ = 0.0f;
    snapsSeen_ = snapsExpected_ = firstSnapTick_ = 0;
    predOffset_ = {};
}

// ---------------------------------------------------------------------------------------------------------------------
// Every frame
// ---------------------------------------------------------------------------------------------------------------------

void NetSession::update(double now) {
    if (!socket_) return;
    if (timeBase_ < 0.0) timeBase_ = now;
    flushDelayed(now);
    uint8_t buffer[net::kMaxPacket + 1];
    net::Address from;
    for (int i = 0; i < kMaxPacketsPerUpdate; ++i) {
        const int n = socket_ ? socket_->receive(from, buffer, sizeof(buffer)) : 0;
        if (n <= 0) break;
        if (n < 3 || n > static_cast<int>(net::kMaxPacket)) continue;
        if (role_ == NetRole::Host) handleHost(from, buffer, static_cast<size_t>(n), now);
        else handleClient(from, buffer, static_cast<size_t>(n), now);
        if (!socket_) return; // (a failure closed it)
    }

    if (role_ == NetRole::Host) {
        for (size_t i = peers_.size(); i-- > 0;)
            if (now - peers_[i].lastHeard > (status_ == NetStatus::Match ? kMatchTimeout : kLobbyTimeout)) removePeer(i);
        if (now - lastLobbySend_ >= kLobbyInterval) sendLobby(now);
        if (now - lastLanBeacon_ >= kLanBeaconInterval && lanDiscoveryPort_ != 0) {
            lastLanBeacon_ = now;
            net::Writer bw(128);
            const std::string lvl = lobby_.level.empty() ? "vp_downtown" : lobby_.level;
            writeLanBeacon(bw, localName_, code_, lvl, lobby_.objective,
                           static_cast<int>(lobby_.players.size()), lobby_.teamSize * 2,
                           socket_->port(), status_ == NetStatus::Match);
            socket_->send(net::broadcastAddress(lanDiscoveryPort_, lanLoopback_), bw.data(), bw.size());
        }
        return;
    }

    // Client.
    if (status_ == NetStatus::Connecting) {
        if (joinStarted_ < 0.0) joinStarted_ = now;
        if (now - joinStarted_ > kJoinTimeout) {
            fail("No answer from the host. Check the address, and that the host's port is open");
            return;
        }
        if (now - lastHello_ >= 0.25) {
            lastHello_ = now;
            net::Writer w(64);
            if (cookie_ == 0) {
                header(w, PHello);
                w.u32(kNetProtocol);
                w.u64(nonce_);
                const uint8_t pad[kHelloPadding] = {};
                w.raw(pad, sizeof(pad));
            } else {
                header(w, PJoin);
                w.u32(kNetProtocol);
                w.u64(nonce_);
                w.u64(cookie_);
                w.str(code_, kNetCodeLength);
                w.str(localName_, 16);
            }
            sendRaw(server_, w, now);
        }
        return;
    }
    if (now - lastHeard_ > (status_ == NetStatus::Match ? kMatchTimeout : kLobbyTimeout)) {
        fail("Lost the connection to the host");
        return;
    }
    if (now - lastKeepAlive_ >= kLobbyInterval) {
        lastKeepAlive_ = now;
        net::Writer w(32);
        header(w, PKeepAlive);
        w.u64(token_);
        w.u8(static_cast<uint8_t>(wantTeam_ + 1));
        w.f32(hostTimeEcho_ + static_cast<float>(now - hostTimeHeardAt_));
        sendRaw(server_, w, now);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Host: packets in
// ---------------------------------------------------------------------------------------------------------------------

void NetSession::handleHost(const net::Address& from, const uint8_t* data, size_t size, double now) {
    net::Reader r(data, size);
    if (r.u16() != kMagic) return;
    const uint8_t type = r.u8();

    const auto cookieFor = [&](uint64_t nonce) {
        uint8_t in[14];
        std::memcpy(in, &from.ip, 4);
        std::memcpy(in + 4, &from.port, 2);
        std::memcpy(in + 6, &nonce, 8);
        return net::sipHash(secret_, in, sizeof(in));
    };
    const auto reject = [&](uint64_t nonce, uint8_t why) {
        net::Writer w(16);
        header(w, PReject);
        w.u64(nonce);
        w.u8(why);
        sendRaw(from, w, now);
    };

    if (type == PHello) {
        if (size < 3 + 4 + 8 + kHelloPadding) return;
        const uint32_t protocol = r.u32();
        const uint64_t nonce = r.u64();
        if (!r.ok()) return;
        if (protocol != kNetProtocol) {
            reject(nonce, RejectVersion);
            return;
        }
        net::Writer w(32);
        header(w, PChallenge);
        w.u64(nonce);
        w.u64(cookieFor(nonce));
        sendRaw(from, w, now);
        return;
    }

    if (type == PJoin) {
        const uint32_t protocol = r.u32();
        const uint64_t nonce = r.u64();
        const uint64_t cookie = r.u64();
        const std::string code = r.str(kNetCodeLength);
        const std::string name = r.str(16);
        if (!r.ok() || protocol != kNetProtocol || cookie != cookieFor(nonce)) return; // (address not proven: no reply)

        Peer* peer = nullptr;
        for (Peer& p : peers_)
            if (p.addr == from && p.nonce == nonce) peer = &p;
        if (!peer) {
            // Guessing the room code: a few tries per address, then silence for a while.
            while (!badJoins_.empty() && now - badJoins_.front().second > 30.0) badJoins_.pop_front();
            int tries = 0;
            for (const auto& b : badJoins_) tries += b.first == from.ip;
            if (tries >= 5) return;
            if (code != code_) {
                if (badJoins_.size() < 256) badJoins_.push_back({from.ip, now});
                reject(nonce, RejectCode);
                return;
            }
            if (status_ == NetStatus::Match) {
                reject(nonce, RejectInMatch);
                return;
            }
            if (static_cast<int>(lobby_.players.size()) >= kNetMaxPlayers) {
                reject(nonce, RejectFull);
                return;
            }
            Peer p;
            p.addr = from;
            p.nonce = nonce;
            p.token = net::secureRandom64() | 1u;
            p.key = nextKey_++;
            if (nextKey_ > 250) nextKey_ = 1;
            p.name = netCleanName(name);
            int onSide[2] = {0, 0};
            for (const NetPlayerInfo& i : lobby_.players) ++onSide[i.team == Team::T ? 0 : 1];
            p.team = onSide[0] <= onSide[1] ? Team::T : Team::CT;
            p.lastHeard = now;
            p.rateWindow = now;
            peers_.push_back(std::move(p));
            peer = &peers_.back();
            NetPlayerInfo info;
            info.key = static_cast<uint8_t>(peer->key);
            info.name = peer->name;
            info.team = peer->team;
            lobby_.players.push_back(info);
        }
        peer->lastHeard = now;
        net::Writer w(1200);
        header(w, PWelcome);
        w.u64(nonce);
        w.u64(peer->token);
        w.u8(static_cast<uint8_t>(peer->key));
        w.f32(static_cast<float>(now - timeBase_));
        writeLobby(w);
        sendRaw(from, w, now);
        return;
    }

    // From here on: only a connected player, from their own address, with their token.
    const uint64_t token = r.u64();
    if (!r.ok()) return;
    Peer* peer = nullptr;
    size_t peerIndex = 0;
    for (size_t i = 0; i < peers_.size(); ++i)
        if (peers_[i].token == token && peers_[i].addr == from) {
            peer = &peers_[i];
            peerIndex = i;
        }
    if (!peer) return;
    if (now - peer->rateWindow >= 1.0) {
        peer->rateWindow = now;
        peer->rateCount = 0;
    }
    if (++peer->rateCount > kMaxPeerPacketsPerSecond) return;
    peer->lastHeard = now;

    if (type == PBye) {
        removePeer(peerIndex);
        return;
    }

    const auto measurePing = [&](float echoed) {
        const double rtt = (now - timeBase_) - static_cast<double>(echoed);
        if (rtt >= 0.0 && rtt < 5.0) {
            const double rttMs = rtt * 1000.0;
            if (peer->lastRttMs >= 0.0) {
                const float diff = static_cast<float>(std::fabs(rttMs - peer->lastRttMs));
                peer->jitterMs += (diff - peer->jitterMs) * 0.125f;
            }
            peer->lastRttMs = rttMs;
            peer->pingMs = (peer->pingMs * 3 + static_cast<int>(rttMs)) / 4;
            for (NetPlayerInfo& i : lobby_.players)
                if (i.key == peer->key) i.pingMs = static_cast<uint16_t>(std::min(peer->pingMs, 9999));
        }
    };

    if (type == PKeepAlive) {
        const int want = static_cast<int>(r.u8()) - 1;
        const float echo = r.f32();
        if (!r.ok()) return;
        measurePing(echo);
        if (status_ == NetStatus::Lobby && (want == 0 || want == 1)) {
            const Team team = want == 0 ? Team::T : Team::CT;
            int onTeam = 0;
            for (const NetPlayerInfo& i : lobby_.players) onTeam += i.team == team;
            if (peer->team != team && onTeam < VersusConfig::kMaxTeam) {
                peer->team = team;
                for (NetPlayerInfo& i : lobby_.players)
                    if (i.key == peer->key) i.team = team;
            }
        }
        return;
    }

    if (type == PChat) {
        const bool teamOnly = r.u8() != 0;
        const std::string text = cleanChatText(r.str(96));
        if (!r.ok() || text.empty()) return;
        const NetChatItem item{peer->name, peer->team, teamOnly, text};
        if (!dedicated_ && (!teamOnly || localTeam() == peer->team)) {
            chatInbox_.push_back(item);
            if (chatInbox_.size() > 16) chatInbox_.erase(chatInbox_.begin());
        }
        for (const Peer& dst : peers_) {
            if (teamOnly && dst.team != peer->team) continue;
            net::Writer cw(160);
            header(cw, PChat);
            cw.u64(dst.token);
            cw.str(item.sender, 16);
            cw.u8(static_cast<uint8_t>((item.team == Team::CT ? 1u : 0u) | (item.teamOnly ? 2u : 0u)));
            cw.str(item.text, 96);
            sendRaw(dst.addr, cw, now);
        }
        return;
    }

    if (type == PInput) {
        const uint32_t ackEvent = r.u32();
        const float echo = r.f32();
        const uint32_t newest = r.u32();
        const size_t count = r.u8();
        if (!r.ok() || count == 0 || count > kInputsPerPacket) return;
        if (ackEvent < nextEvent_ && ackEvent > peer->ackEvent) peer->ackEvent = ackEvent;
        measurePing(echo);
        std::vector<PlayerInput> list(count);
        for (PlayerInput& in : list)
            if (!readNetInput(r, in)) return;
        if (newest < count) return;
        for (size_t i = 0; i < count; ++i) { // oldest first
            const uint32_t seq = newest - static_cast<uint32_t>(count - 1 - i);
            if (seq <= peer->lastInput) continue;
            peer->lastInput = seq;
            peer->queue.push_back({seq, list[i]});
        }
        while (peer->queue.size() > kMaxQueuedInputs) {
            const PlayerInput dropped = peer->queue.front().second;
            peer->queue.pop_front();
            carryOneShots(dropped, peer->queue.front().second);
        }
    }
}

void NetSession::removePeer(size_t index) {
    const Peer& p = peers_[index];
    if (hostState_ && p.playerId > 0)
        if (Player* pl = findPlayer(*hostState_, p.playerId)) {
            pl->human = false; // an AI soldier takes over
            pl->lagTicks = 0;
            pl->bot.path.clear();
        }
    const int key = p.key;
    lobby_.players.erase(std::remove_if(lobby_.players.begin(), lobby_.players.end(), [key](const NetPlayerInfo& i) { return i.key == key; }),
                         lobby_.players.end());
    peers_.erase(peers_.begin() + static_cast<std::ptrdiff_t>(index));
}

void NetSession::writeLobby(net::Writer& w) const {
    w.u8(static_cast<uint8_t>(lobby_.objective));
    w.u8(static_cast<uint8_t>(lobby_.teamSize));
    w.str(lobby_.level, 40);
    w.u64(lobby_.levelHash);
    w.u32(lobby_.matchId);
    w.u32(lobby_.seed);
    w.u8(static_cast<uint8_t>(lobby_.players.size()));
    for (const NetPlayerInfo& i : lobby_.players) {
        w.u8(i.key);
        w.str(i.name, 16);
        w.u8(static_cast<uint8_t>((i.team == Team::CT ? 1 : 0) | (i.host ? 2 : 0)));
        w.u16(i.pingMs);
    }
    w.u8(static_cast<uint8_t>(lobby_.roster.size()));
    for (const NetPlayerInfo& i : lobby_.roster) {
        w.u8(i.key);
        w.str(i.name, 16);
        w.u8(i.team == Team::CT ? 1 : 0);
    }
}

bool NetSession::readLobby(net::Reader& r, NetLobby& out) const {
    NetLobby l;
    const uint8_t objective = r.u8();
    if (objective > static_cast<uint8_t>(Objective::GunGame)) return false;
    l.objective = static_cast<Objective>(objective);
    l.teamSize = std::clamp<int>(r.u8(), 1, VersusConfig::kMaxTeam);
    l.level = netCleanLevel(r.str(40));
    l.levelHash = r.u64();
    l.matchId = r.u32();
    l.seed = r.u32();
    const size_t players = r.u8();
    if (players > kNetMaxPlayers) return false;
    for (size_t i = 0; i < players && r.ok(); ++i) {
        NetPlayerInfo p;
        p.key = r.u8();
        p.name = netCleanName(r.str(16));
        const uint8_t bits = r.u8();
        p.team = bits & 1 ? Team::CT : Team::T;
        p.host = bits & 2;
        p.pingMs = r.u16();
        l.players.push_back(std::move(p));
    }
    const size_t roster = r.u8();
    if (roster > kNetMaxPlayers) return false;
    for (size_t i = 0; i < roster && r.ok(); ++i) {
        NetPlayerInfo p;
        p.key = r.u8();
        p.name = netCleanName(r.str(16));
        p.team = r.u8() & 1 ? Team::CT : Team::T;
        l.roster.push_back(std::move(p));
    }
    if (!r.ok()) return false;
    out = std::move(l);
    return true;
}

void NetSession::sendLobby(double now) {
    lastLobbySend_ = now;
    for (const Peer& p : peers_) {
        net::Writer w(1200);
        header(w, PLobby);
        w.u64(p.token);
        w.f32(static_cast<float>(now - timeBase_));
        writeLobby(w);
        sendRaw(p.addr, w, now);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Client: packets in
// ---------------------------------------------------------------------------------------------------------------------

void NetSession::handleClient(const net::Address& from, const uint8_t* data, size_t size, double now) {
    if (!(from == server_)) return;
    net::Reader r(data, size);
    if (r.u16() != kMagic) return;
    const uint8_t type = r.u8();

    if (type == PChallenge) {
        const uint64_t nonce = r.u64();
        const uint64_t cookie = r.u64();
        if (r.ok() && nonce == nonce_ && status_ == NetStatus::Connecting) {
            cookie_ = cookie;
            lastHello_ = -100.0; // answer straight away
        }
        return;
    }
    if (type == PReject) {
        const uint64_t nonce = r.u64();
        const uint8_t why = r.u8();
        if (r.ok() && nonce == nonce_ && status_ == NetStatus::Connecting) fail(rejectText(why));
        return;
    }
    if (type == PWelcome) {
        const uint64_t nonce = r.u64();
        const uint64_t token = r.u64();
        const int key = r.u8();
        const float hostTime = r.f32();
        NetLobby lobby;
        if (!r.ok() || nonce != nonce_ || !readLobby(r, lobby)) return;
        if (status_ == NetStatus::Connecting) {
            token_ = token;
            localKey_ = key;
            lobby_ = std::move(lobby);
            seenMatch_ = lobby_.matchId; // (a match already running is not ours to join)
            status_ = NetStatus::Lobby;
            lastHeard_ = now;
            hostTimeEcho_ = hostTime;
            hostTimeHeardAt_ = now;
        }
        return;
    }

    const uint64_t token = r.u64();
    if (!r.ok() || token != token_ || token_ == 0) return;
    lastHeard_ = now;

    switch (type) {
    case PBye:
        fail("The host closed the game");
        return;
    case PLobby: {
        const float hostTime = r.f32();
        NetLobby lobby;
        if (!r.ok() || !readLobby(r, lobby)) return;
        hostTimeEcho_ = hostTime;
        hostTimeHeardAt_ = now;
        for (const NetPlayerInfo& i : lobby.players)
            if (i.key == localKey_) pingMs_ = i.pingMs;
        const bool started = lobby.matchId != 0 && lobby.matchId != seenMatch_;
        const bool ended = lobby.matchId == 0 && status_ == NetStatus::Match;
        lobby_ = std::move(lobby);
        if (started) {
            bool inRoster = false;
            for (const NetPlayerInfo& i : lobby_.roster) inRoster = inRoster || i.key == localKey_;
            seenMatch_ = lobby_.matchId;
            if (inRoster) {
                matchPending_ = true;
                status_ = NetStatus::Match;
            }
        }
        if (ended) {
            status_ = NetStatus::Lobby;
            clientState_ = nullptr;
            seenMatch_ = 0;
        }
        return;
    }
    case PPlayers:
        if (clientState_) applyPlayers(r, now);
        return;
    case PWorld:
        if (clientState_) applyWorld(r);
        return;
    case PSlow:
        if (clientState_) applySlow(r);
        return;
    case PChat: {
        const std::string sender = netCleanName(r.str(16));
        const uint8_t flags = r.u8();
        const std::string text = cleanChatText(r.str(96));
        if (!r.ok() || text.empty()) return;
        chatInbox_.push_back({sender, (flags & 1u) ? Team::CT : Team::T, (flags & 2u) != 0, text});
        if (chatInbox_.size() > 16) chatInbox_.erase(chatInbox_.begin());
        return;
    }
    default:
        return;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Lobby actions
// ---------------------------------------------------------------------------------------------------------------------

void NetSession::setMatchOptions(Objective objective, int teamSize, const std::string& level, uint64_t levelHash) {
    if (role_ != NetRole::Host || status_ != NetStatus::Lobby) return;
    lobby_.objective = objective;
    lobby_.teamSize = std::clamp(teamSize, 1, VersusConfig::kMaxTeam);
    lobby_.level = netCleanLevel(level);
    lobby_.levelHash = levelHash;
}

Team NetSession::localTeam() const {
    for (const NetPlayerInfo& i : lobby_.players)
        if (i.key == localKey_) return i.team;
    return Team::T;
}

void NetSession::requestTeam(Team team) {
    if (status_ != NetStatus::Lobby) return;
    if (role_ == NetRole::Client) {
        wantTeam_ = team == Team::T ? 0 : 1;
        lastKeepAlive_ = -100.0;
        return;
    }
    int onTeam = 0;
    for (const NetPlayerInfo& i : lobby_.players) onTeam += i.team == team;
    if (onTeam >= VersusConfig::kMaxTeam) return;
    for (NetPlayerInfo& i : lobby_.players)
        if (i.key == localKey_) i.team = team;
}

bool NetSession::canStart() const {
    return role_ == NetRole::Host && status_ == NetStatus::Lobby && !lobby_.level.empty() && lobby_.levelHash != 0;
}

bool NetSession::startMatch(uint32_t seed) {
    if (!canStart()) return false;
    lobby_.matchId = ++hostMatchCounter_;
    lobby_.seed = seed;
    lobby_.roster = lobby_.players;
    status_ = NetStatus::Match;
    matchPending_ = true;
    eventLog_.clear();
    nextEvent_ = 1;
    hostTickCount_ = 0;
    slowCounter_ = 0;
    for (Peer& p : peers_) {
        p.playerId = -1;
        p.mappedMatch = 0;
        p.lastInput = p.appliedInput = 0;
        p.ackEvent = 0;
        p.queue.clear();
        p.held = PlayerInput{};
    }
    lastLobbySend_ = -100.0; // tell everyone now
    return true;
}

bool NetSession::takeMatchStart() {
    if (!matchPending_) return false;
    matchPending_ = false;
    hostState_ = clientState_ = nullptr; // (the state of any earlier match is about to be replaced)
    inputSeq_ = ackInput_ = 0;
    lastEvent_ = lastSnapTick_ = lastWorldTick_ = lastSlowTick_ = 0;
    pendingInputs_.clear();
    samples_.clear();
    incoming_.clear();
    serverClock_ = 0.0;
    haveOwn_ = false;
    spawnSerialKnown_ = false;
    interpDelay_ = kInterpDelay;
    lastSnapArrive_ = -1.0;
    jitterMs_ = 0.0f;
    snapsSeen_ = snapsExpected_ = firstSnapTick_ = 0;
    predOffset_ = {};
    return true;
}

GameState NetSession::buildMatch() const {
    std::vector<VersusSlot> slots;
    for (const NetPlayerInfo& i : lobby_.roster) slots.push_back({i.name, i.team});
    GameState s = createVersusMatch(lobby_.objective, lobby_.teamSize, lobby_.seed, slots);
    s.localId = dedicated_ ? -1 : rosterPlayerId(s, lobby_.roster, localKey_);
    s.lagCompensation = role_ == NetRole::Host;
    return s;
}

void NetSession::detachMatch() { hostState_ = clientState_ = nullptr; }

void NetSession::returnToLobby() {
    if (role_ != NetRole::Host) return;
    status_ = NetStatus::Lobby;
    lobby_.matchId = 0;
    lobby_.roster.clear();
    hostState_ = nullptr;
    for (Peer& p : peers_) p.playerId = -1;
    lastLobbySend_ = -100.0;
}

void NetSession::sendChat(const std::string& text, bool teamOnly, double now) {
    const std::string clean = cleanChatText(text);
    if (clean.empty() || !socket_) return;
    if (role_ == NetRole::Host) {
        const Team myTeam = localTeam();
        const NetChatItem item{localName_, myTeam, teamOnly, clean};
        if (!dedicated_) {
            chatInbox_.push_back(item);
            if (chatInbox_.size() > 16) chatInbox_.erase(chatInbox_.begin());
        }
        for (const Peer& dst : peers_) {
            if (teamOnly && dst.team != myTeam) continue;
            net::Writer cw(160);
            header(cw, PChat);
            cw.u64(dst.token);
            cw.str(item.sender, 16);
            cw.u8(static_cast<uint8_t>((item.team == Team::CT ? 1u : 0u) | (item.teamOnly ? 2u : 0u)));
            cw.str(item.text, 96);
            sendRaw(dst.addr, cw, now);
        }
    } else if (role_ == NetRole::Client && token_ != 0) {
        net::Writer cw(140);
        header(cw, PChat);
        cw.u64(token_);
        cw.u8(teamOnly ? 1 : 0);
        cw.str(clean, 96);
        sendRaw(server_, cw, now);
    }
}

std::vector<NetChatItem> NetSession::takeChat() {
    std::vector<NetChatItem> out = std::move(chatInbox_);
    chatInbox_.clear();
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------
// Host: a match tick
// ---------------------------------------------------------------------------------------------------------------------

void NetSession::hostTick(GameState& s, const PlayerInput& localInput, float dt, double now) {
    hostState_ = &s;
    update(now);
    if (status_ != NetStatus::Match) return;

    std::vector<PlayerInput> inputs(s.players.size());
    for (size_t i = 0; i < s.players.size(); ++i)
        if (s.players[i].id == s.localId) inputs[i] = localInput;

    for (Peer& peer : peers_) {
        if (peer.mappedMatch != lobby_.matchId) {
            peer.mappedMatch = lobby_.matchId;
            peer.playerId = rosterPlayerId(s, lobby_.roster, peer.key);
        }
        if (peer.playerId <= 0) continue;
        size_t index = s.players.size();
        for (size_t i = 0; i < s.players.size(); ++i)
            if (s.players[i].id == peer.playerId) index = i;
        if (index == s.players.size()) continue;
        Player& pl = s.players[index];
        // Sub-tick lag compensation: half-RTT + adaptive client interpolation delay split into whole ticks + fraction.
        const double adaptiveInterp = std::clamp(kInterpDelay + peer.jitterMs * 0.0015, 0.075, 0.16);
        const double lagExact = std::clamp((peer.pingMs / 2000.0 + adaptiveInterp) * 64.0, 0.0, static_cast<double>(kMaxLagTicks));
        pl.lagTicks = static_cast<int>(std::floor(lagExact));
        pl.lagFrac = static_cast<float>(lagExact - std::floor(lagExact));

        // Adaptive jitter buffer queue ceiling: absorbs extra jitter without building excess latency.
        const size_t maxQ = std::clamp<size_t>(4 + static_cast<size_t>(peer.jitterMs / 12.0f), 4, 10);
        while (peer.queue.size() > maxQ) {
            const PlayerInput dropped = peer.queue.front().second;
            peer.queue.pop_front();
            carryOneShots(dropped, peer.queue.front().second);
        }
        if (!peer.queue.empty()) {
            peer.held = peer.queue.front().second;
            peer.appliedInput = peer.queue.front().first;
            peer.queue.pop_front();
            peer.starved = 0;
            inputs[index] = peer.held;
        } else {
            PlayerInput again = peer.held;
            again.selectSlot = -1;
            again.selectGrenade = WeaponId::None;
            again.selectGun = WeaponId::None;
            again.buyItem = WeaponId::None;
            again.ping = false;
            again.tossFlare = false;
            again.toggleSuppressor = false;
            again.plantClaymore = false;
            again.useStim = false;
            again.callStreak = 0;
            again.squadOrder = 0;
            if (++peer.starved > 32) { // nothing for half a second: they stop, rather than run on holding the trigger
                PlayerInput still;
                still.yaw = again.yaw;
                still.pitch = again.pitch;
                again = still;
            }
            inputs[index] = again;
            peer.held = again;
        }
    }

    tickMatch(s, dt, localInput, &inputs);
    ++hostTickCount_;

    for (const SimEvent& e : s.events) {
        if (e.kind == SimEventKind::Footstep) continue;
        eventLog_.push_back({nextEvent_++, e});
    }
    while (eventLog_.size() > kEventLog) eventLog_.pop_front();
    // The host's own screen shows only its own hit markers and hurt flashes.
    s.events.erase(std::remove_if(s.events.begin(), s.events.end(), [&](const SimEvent& e) { return !eventForPlayer(e, s.localId); }),
                   s.events.end());
    sendSnapshots(s, now);
}

void NetSession::sendSnapshots(GameState& s, double now) {
    // Every second tick (32 a second), every third (21) with more than eight people to send to.
    if (hostTickCount_ % (peers_.size() > 8 ? 3u : 2u) != 0) return;
    const bool slow = ++slowCounter_ % 8 == 0;

    for (Peer& peer : peers_) {
        // ---- every player, and this client's own full state
        net::Writer w(1200);
        header(w, PPlayers);
        w.u64(peer.token);
        w.u32(hostTickCount_);
        w.f32(static_cast<float>(now - timeBase_));
        w.u32(peer.appliedInput);
        const Player* own = findPlayer(s, peer.playerId);
        w.u8(own ? 1 : 0);
        if (own) {
            writeVec(w, own->pos);
            writeVec(w, own->vel);
            w.f32(own->duck);
            w.f32(own->duckSpeed);
            w.f32(own->prone);
            w.f32(own->stamina);
            w.f32(own->sprintRecover);
            w.f32(own->tagTimer);
            w.f32(own->tagStrength);
            w.f32(own->fireInaccuracy);
            w.f32(own->landInaccuracy);
            w.u8(static_cast<uint8_t>((own->grounded ? 1 : 0) | (own->airDucked ? 2 : 0) | (own->jumpLatch ? 4 : 0) |
                                      (own->wantProne ? 8 : 0) | (own->proneLatch ? 16 : 0)));
            w.u8(static_cast<uint8_t>(own->primary));
            w.u8(static_cast<uint8_t>(own->secondary));
            w.u8(static_cast<uint8_t>(own->activeSlot));
            w.i16(static_cast<int16_t>(own->primaryMag));
            w.i16(static_cast<int16_t>(own->primaryReserve));
            w.i16(static_cast<int16_t>(own->secondaryMag));
            w.i16(static_cast<int16_t>(own->secondaryReserve));
            writeWeaponList(w, own->grenades);
            w.u8(static_cast<uint8_t>(own->activeGrenadeIdx));
            writeWeaponList(w, own->ownedPrimaries);
            writeWeaponList(w, own->ownedSecondaries);
            w.u8(static_cast<uint8_t>(own->scopeLevel));
            w.f32(own->reloadLeft);
            w.f32(own->shootCooldown);
            w.f32(own->aimPunchPitch);
            w.f32(own->aimPunchYaw);
            w.u8(static_cast<uint8_t>(std::min(own->recoilShots, 255)));
            w.f32(own->blindTimer);
            w.f32(own->blindDuration);
            w.f32(own->health);
            w.f32(own->armor);
            w.f32(own->spawnYaw);
            w.u8(own->spawnSerial);
            w.u8(static_cast<uint8_t>(std::clamp(own->killStreak, 0, 255)));
            w.u8(static_cast<uint8_t>((own->uavReady ? 1u : 0u) | (own->supplyReady ? 2u : 0u) | (own->artilleryReady ? 4u : 0u)));
            w.u8(static_cast<uint8_t>(std::clamp(own->gunGameTier, 0, 255)));
            w.u8(static_cast<uint8_t>(std::clamp(own->flares, 0, 15) | (std::clamp(own->claymores, 0, 3) << 4) |
                                      (std::clamp(own->medStims, 0, 3) << 6)));
            w.u8(static_cast<uint8_t>(std::clamp(own->adrenalineTimer * 40.0f, 0.0f, 255.0f)));
            w.u8(static_cast<uint8_t>(own->suppressorOverride + 1)); // 0=auto, 1=off, 2=on
        }
        w.u8(static_cast<uint8_t>(s.players.size()));
        for (const Player& p : s.players) {
            w.u8(static_cast<uint8_t>(p.id));
            writeCoords(w, p.pos);
            w.u16(packAngle(p.yaw));
            w.i16(packPitch(p.pitch));
            w.i16(packVel(p.vel.x));
            w.i16(packVel(p.vel.z));
            uint16_t bits = 0;
            const bool flags[] = {p.alive, p.crouch, p.walking, p.sprinting, p.grounded, p.reloadLeft > 0.0f, p.hasC4, p.helmet, p.defuseKit,
                                  p.spottedTimer > 0.0f, p.tagTimer > 0.0f, p.blindTimer > 0.0f, p.outOfLives, p.scopeLevel > 0,
                                  p.lean < -0.35f, p.lean > 0.35f};
            for (size_t i = 0; i < std::size(flags); ++i) bits |= flags[i] ? static_cast<uint16_t>(1u << i) : 0;
            w.u16(bits);
            const uint8_t moveBits = static_cast<uint8_t>(
                (p.tacSprint ? 1u : 0u) | (p.sliding ? 2u : 0u) | (p.mantling ? 4u : 0u) |
                (p.isSuppressed() ? 8u : 0u) | (p.flashlightOn ? 16u : 0u) | (p.adrenalineTimer > 0.0f ? 32u : 0u));
            w.u8(moveBits);
            w.u8(static_cast<uint8_t>(p.activeSlot));
            w.u8(static_cast<uint8_t>(p.activeWeapon()));
            w.u8(packUnit(p.duck));
            w.u8(packUnit(p.prone));
            w.u8(static_cast<uint8_t>(std::clamp(p.health, 0.0f, 255.0f)));
        }
        sendRaw(peer.addr, w, now);

        // ---- the world, and the events this client has not acknowledged
        net::Writer b(1200);
        header(b, PWorld);
        b.u64(peer.token);
        b.u32(hostTickCount_);
        b.u8(static_cast<uint8_t>(s.phase));
        b.f32(s.phaseTime);
        b.f32(s.roundElapsed);
        b.f32(s.time);
        b.u16(static_cast<uint16_t>(s.round));
        b.i16(static_cast<int16_t>(s.scoreT));
        b.i16(static_cast<int16_t>(s.scoreCT));
        b.u8(static_cast<uint8_t>((s.matchWinner == Team::CT ? 1 : 0) | (s.matchDraw ? 2 : 0) | (s.versus.finished ? 4 : 0)));
        b.f32(s.bannerTtl);
        b.str(s.banner, 80);
        b.u8(static_cast<uint8_t>(s.bomb.state));
        b.u8(static_cast<uint8_t>(s.bomb.carrierId + 1));
        writeVec(b, s.bomb.pos);
        b.u8(static_cast<uint8_t>(s.bomb.siteLabel));
        b.f32(s.bomb.fuse);
        b.f32(s.bomb.plantProgress);
        b.f32(s.bomb.defuseProgress);
        b.u8(static_cast<uint8_t>(s.bomb.defuserId + 1));
        for (const TeamFlag& f : s.versus.flags) {
            writeCoords(b, f.pos);
            b.u8(static_cast<uint8_t>(f.carrier + 1));
            b.u8(f.dropped ? 1 : 0);
            b.f32(f.returnIn);
        }
        const size_t nGrenades = std::min<size_t>(s.grenades.size(), 16);
        b.u8(static_cast<uint8_t>(nGrenades));
        for (size_t i = 0; i < nGrenades; ++i) {
            const ActiveGrenade& g = s.grenades[i];
            b.u16(static_cast<uint16_t>(g.id));
            b.u8(static_cast<uint8_t>(g.type));
            writeCoords(b, g.pos);
            b.i16(packVel(g.vel.x));
            b.i16(packVel(g.vel.y));
            b.i16(packVel(g.vel.z));
        }
        const size_t nSmokes = std::min<size_t>(s.smokes.size(), 8);
        b.u8(static_cast<uint8_t>(nSmokes));
        for (size_t i = 0; i < nSmokes; ++i) {
            writeCoords(b, s.smokes[i].center);
            b.f32(s.smokes[i].radius);
            b.f32(s.smokes[i].ttl);
            b.f32(s.smokes[i].maxTtl);
        }
        const size_t nFires = std::min<size_t>(s.fires.size(), 8);
        b.u8(static_cast<uint8_t>(nFires));
        for (size_t i = 0; i < nFires; ++i) {
            writeCoords(b, s.fires[i].center);
            b.f32(s.fires[i].radius);
            b.f32(s.fires[i].ttl);
        }
        const size_t nDrops = std::min<size_t>(s.drops.size(), 12);
        b.u8(static_cast<uint8_t>(nDrops));
        for (size_t i = 0; i < nDrops; ++i) {
            b.u16(static_cast<uint16_t>(s.drops[i].id));
            b.u8(static_cast<uint8_t>(s.drops[i].weapon));
            b.u8(s.drops[i].isDefuseKit ? 1 : 0);
            writeCoords(b, s.drops[i].pos);
        }
        // AAA World Parity: UAV timers, mood/weather, Domination A/B/C zones, Flares, Claymores, Supply Crates & Artillery!
        b.u8(static_cast<uint8_t>(std::clamp(s.uavTimer[0] * 10.0f, 0.0f, 255.0f)));
        b.u8(static_cast<uint8_t>(std::clamp(s.uavTimer[1] * 10.0f, 0.0f, 255.0f)));
        b.u8(static_cast<uint8_t>((std::clamp(s.lightingMood, 0, 3) & 0x0F) | ((std::clamp(s.weatherMode, 0, 3) & 0x0F) << 4)));
        const bool sendDom = (s.mode == GameMode::Versus && s.versus.objective == Objective::Domination);
        b.u8(sendDom ? 1 : 0);
        if (sendDom) {
            for (int zi = 0; zi < 3; ++zi) {
                const DomZone& z = s.versus.domZones[zi];
                b.u8(static_cast<uint8_t>(z.owner + 1)); // 0=neutral, 1=T, 2=CT
                b.i16(static_cast<int16_t>(std::clamp(z.progress, -1.0f, 1.0f) * 1000.0f));
                b.u8(z.contested ? 1 : 0);
            }
        }
        const size_t nFlares = std::min<size_t>(s.flares.size(), 6);
        b.u8(static_cast<uint8_t>(nFlares));
        for (size_t i = 0; i < nFlares; ++i) {
            b.u16(static_cast<uint16_t>(s.flares[i].id));
            b.u8(s.flares[i].team == Team::CT ? 1 : 0);
            writeCoords(b, s.flares[i].pos);
            b.u8(static_cast<uint8_t>(std::clamp(s.flares[i].ttl * 10.0f, 0.0f, 255.0f)));
        }
        const size_t nMines = std::min<size_t>(s.claymores.size(), 8);
        b.u8(static_cast<uint8_t>(nMines));
        for (size_t i = 0; i < nMines; ++i) {
            b.u16(static_cast<uint16_t>(s.claymores[i].id));
            b.u8(static_cast<uint8_t>((s.claymores[i].team == Team::CT ? 1u : 0u) | (s.claymores[i].armed ? 2u : 0u)));
            writeCoords(b, s.claymores[i].pos);
            b.u16(packAngle(s.claymores[i].yaw));
        }
        const size_t nCrates = std::min<size_t>(s.supplyCrates.size(), 4);
        b.u8(static_cast<uint8_t>(nCrates));
        for (size_t i = 0; i < nCrates; ++i) {
            b.u16(static_cast<uint16_t>(s.supplyCrates[i].id));
            b.u8(static_cast<uint8_t>((s.supplyCrates[i].team == Team::CT ? 1u : 0u) | (s.supplyCrates[i].landed ? 2u : 0u)));
            writeCoords(b, s.supplyCrates[i].pos);
        }
        const size_t nArty = std::min<size_t>(s.artilleryStrikes.size(), 2);
        b.u8(static_cast<uint8_t>(nArty));
        for (size_t i = 0; i < nArty; ++i) {
            b.u16(static_cast<uint16_t>(s.artilleryStrikes[i].id));
            b.u8(s.artilleryStrikes[i].team == Team::CT ? 1 : 0);
            writeCoords(b, s.artilleryStrikes[i].target);
            b.u8(static_cast<uint8_t>(std::clamp(s.artilleryStrikes[i].shellsFired, 0, 15)));
        }
        // As many waiting events as fit; the rest go in the next packet.
        constexpr size_t kEventBytes = 34;
        size_t room = b.size() + 1 < net::kMaxPacket ? (net::kMaxPacket - b.size() - 1) / kEventBytes : 0;
        std::vector<const std::pair<uint32_t, SimEvent>*> send;
        for (const auto& item : eventLog_) {
            if (send.size() >= room || send.size() >= 255) break;
            if (item.first > peer.ackEvent && eventForPlayer(item.second, peer.playerId)) send.push_back(&item);
        }
        b.u8(static_cast<uint8_t>(send.size()));
        for (const auto* item : send) writeEvent(b, item->first, item->second);
        sendRaw(peer.addr, b, now);

        // ---- the scoreboard, a few times a second
        if (slow) {
            net::Writer c(1200);
            header(c, PSlow);
            c.u64(peer.token);
            c.u32(hostTickCount_);
            c.u8(static_cast<uint8_t>(s.players.size()));
            for (const Player& p : s.players) {
                c.u8(static_cast<uint8_t>(p.id));
                c.u16(static_cast<uint16_t>(std::clamp(p.kills, 0, 65535)));
                c.u16(static_cast<uint16_t>(std::clamp(p.assists, 0, 65535)));
                c.u16(static_cast<uint16_t>(std::clamp(p.deaths, 0, 65535)));
                c.i16(static_cast<int16_t>(std::clamp(p.score, -32000, 32000)));
                c.u8(static_cast<uint8_t>(p.respawnsLeft));
                c.f32(p.respawnTimer);
                c.u8(p.human ? 1 : 0);
            }
            const size_t history = std::min<size_t>(s.roundHistory.size(), 16);
            c.u8(static_cast<uint8_t>(history));
            for (size_t i = s.roundHistory.size() - history; i < s.roundHistory.size(); ++i) {
                c.u16(static_cast<uint16_t>(s.roundHistory[i].roundNum));
                c.u8(s.roundHistory[i].winner == Team::CT ? 1 : 0);
                c.u8(static_cast<uint8_t>(s.roundHistory[i].reason));
            }
            sendRaw(peer.addr, c, now);
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Client: applying what the host sent
// ---------------------------------------------------------------------------------------------------------------------

void NetSession::applyPlayers(net::Reader& r, double now) {
    GameState& s = *clientState_;
    const uint32_t tick = r.u32();
    const float hostTime = r.f32();
    const uint32_t ack = r.u32();
    if (!r.ok() || tick <= lastSnapTick_) return; // late or repeated
    const uint32_t prevSnap = lastSnapTick_;
    lastSnapTick_ = tick;
    // Track snapshot inter-arrival jitter & packet loss for adaptive interpolation delay.
    if (lastSnapArrive_ >= 0.0 && prevSnap > 0) {
        const double expectedDt = static_cast<double>(tick - prevSnap) / 64.0;
        const double actualDt = now - lastSnapArrive_;
        const float jit = static_cast<float>(std::fabs(actualDt - expectedDt) * 1000.0);
        jitterMs_ += (jit - jitterMs_) * 0.125f;
        const double targetInterp = std::clamp(0.075 + jitterMs_ * 0.0022, 0.075, 0.155);
        interpDelay_ += (targetInterp - interpDelay_) * 0.08;
    }
    lastSnapArrive_ = now;
    if (firstSnapTick_ == 0) firstSnapTick_ = tick;
    ++snapsSeen_;
    const uint32_t snapStep = lobby_.players.size() > 9 ? 3u : 2u;
    snapsExpected_ = std::max(snapsSeen_, 1u + (tick - firstSnapTick_) / snapStep);
    hostTimeEcho_ = hostTime;
    hostTimeHeardAt_ = now;
    ackInput_ = ack;
    while (!pendingInputs_.empty() && pendingInputs_.front().first <= ack) pendingInputs_.pop_front();

    Player* me = findPlayer(s, s.localId);
    const Vec3 preReconcilePos = me ? me->pos : Vec3{};
    const bool hadOwnBefore = haveOwn_;
    bool ownSeen = false;
    bool didRespawn = false;
    if (r.u8()) {
        Player own = me ? *me : Player{};
        own.pos = readVec(r);
        own.vel = readVec(r);
        own.duck = r.f32();
        own.duckSpeed = clampf(r.f32(), 0.4f, 1.0f);
        own.prone = r.f32();
        own.isProne = own.prone > 0.5f;
        own.stamina = r.f32();
        own.sprintRecover = r.f32();
        own.tagTimer = r.f32();
        own.tagStrength = clampf(r.f32(), 0.0f, 1.0f);
        own.fireInaccuracy = clampf(r.f32(), 0.0f, 0.1f);
        own.landInaccuracy = clampf(r.f32(), 0.0f, 0.1f);
        const uint8_t bits = r.u8();
        own.grounded = bits & 1;
        own.airDucked = bits & 2;
        own.jumpLatch = bits & 4;
        own.wantProne = bits & 8;
        own.proneLatch = bits & 16;
        own.primary = readWeapon(r);
        own.secondary = readWeapon(r);
        const uint8_t slot = r.u8();
        own.activeSlot = slot <= static_cast<uint8_t>(WeaponSlot::Bomb) ? static_cast<WeaponSlot>(slot) : WeaponSlot::Knife;
        own.primaryMag = r.i16();
        own.primaryReserve = r.i16();
        own.secondaryMag = r.i16();
        own.secondaryReserve = r.i16();
        readWeaponList(r, own.grenades);
        own.activeGrenadeIdx = r.u8();
        readWeaponList(r, own.ownedPrimaries);
        readWeaponList(r, own.ownedSecondaries);
        own.scopeLevel = std::min<int>(r.u8(), 2);
        own.reloadLeft = r.f32();
        own.shootCooldown = r.f32();
        own.aimPunchPitch = r.f32();
        own.aimPunchYaw = r.f32();
        own.recoilShots = r.u8();
        own.blindTimer = r.f32();
        own.blindDuration = r.f32();
        own.health = r.f32();
        own.armor = r.f32();
        const float spawnYaw = r.f32();
        const uint8_t spawnSerial = r.u8();
        own.killStreak = r.u8();
        const uint8_t srBits = r.u8();
        own.uavReady = (srBits & 1u) != 0;
        own.supplyReady = (srBits & 2u) != 0;
        own.artilleryReady = (srBits & 4u) != 0;
        own.gunGameTier = r.u8();
        const uint8_t gearPack = r.u8();
        own.flares = gearPack & 0x0F;
        own.claymores = (gearPack >> 4) & 0x03;
        own.medStims = (gearPack >> 6) & 0x03;
        own.adrenalineTimer = static_cast<float>(r.u8()) / 40.0f;
        const int supOv = static_cast<int>(r.u8()) - 1;
        own.suppressorOverride = static_cast<int8_t>(std::clamp(supOv, -1, 1));
        if (!r.ok()) return;
        if (own.activeGrenadeIdx >= static_cast<int>(own.grenades.size())) own.activeGrenadeIdx = 0;
        if (me) {
            const float yaw = me->yaw, pitch = me->pitch;
            const Vec3 prev = me->prevPos;
            *me = std::move(own);
            me->yaw = yaw;
            me->pitch = pitch;
            me->prevPos = prev;
            me->spawnYaw = spawnYaw;
            if (!spawnSerialKnown_ || spawnSerial != lastSpawnSerial_) {
                spawnSerialKnown_ = true;
                lastSpawnSerial_ = spawnSerial;
                me->prevPos = me->pos;
                me->yaw = me->prevYaw = spawnYaw;
                me->pitch = me->prevPitch = 0.0f;
                s.hasLookReset = true;
                s.lookResetYaw = spawnYaw;
                s.lookResetPitch = 0.0f;
                pendingInputs_.clear(); // those moves belonged to the last life
                predOffset_ = {};
                didRespawn = true;
            }
            haveOwn_ = true;
            ownSeen = true;
        }
    }

    const size_t count = r.u8();
    if (!r.ok() || count > static_cast<size_t>(kNetMaxPlayers)) return;
    if (samples_.size() < static_cast<size_t>(kMaxPlayerSlots)) samples_.resize(kMaxPlayerSlots);
    const double t = static_cast<double>(tick) / 64.0;
    serverClock_ = std::max(serverClock_, t);
    for (size_t i = 0; i < count; ++i) {
        const int id = r.u8();
        Sample sample;
        sample.t = t;
        sample.pos = readCoords(r);
        sample.yaw = unpackAngle(r.u16());
        sample.pitch = static_cast<float>(r.i16()) / 16000.0f;
        sample.vel.x = static_cast<float>(r.i16()) / 512.0f;
        sample.vel.z = static_cast<float>(r.i16()) / 512.0f;
        const uint16_t bits = r.u16();
        const uint8_t moveBits = r.u8();
        const uint8_t slot = r.u8();
        const WeaponId held = readWeapon(r);
        const float duck = static_cast<float>(r.u8()) / 255.0f;
        const float prone = static_cast<float>(r.u8()) / 255.0f;
        const float health = static_cast<float>(r.u8());
        if (!r.ok()) return;
        Player* p = findPlayer(s, id);
        if (!p || id >= kMaxPlayerSlots) continue;
        const bool alive = bits & 1;
        if (p->id != s.localId) {
            if (alive && !p->alive) { // back in play: no sliding across the map from where they fell
                samples_[id].clear();
                p->pos = p->prevPos = sample.pos;
            }
            samples_[id].push_back(sample);
            while (samples_[id].size() > 12) samples_[id].pop_front();
            p->crouch = bits & 2;
            p->walking = bits & 4;
            p->sprinting = bits & 8;
            p->tacSprint = moveBits & 1;
            p->sliding = moveBits & 2;
            p->mantling = moveBits & 4;
            p->suppressorOverride = (moveBits & 8) ? 1 : 0;
            p->flashlightOn = (moveBits & 16) != 0;
            p->adrenalineTimer = (moveBits & 32) ? 0.5f : 0.0f;
            p->grounded = bits & 16;
            p->reloadLeft = bits & 32 ? std::max(p->reloadLeft, 0.1f) : 0.0f;
            p->helmet = bits & 128;
            p->defuseKit = bits & 256;
            p->tagTimer = bits & 1024 ? 0.2f : 0.0f;
            p->blindTimer = bits & 2048 ? std::max(p->blindTimer, 0.2f) : 0.0f;
            p->scopeLevel = bits & 8192 ? 1 : 0;
            p->prevLean = p->lean;
            p->lean = ((bits & 32768) ? 1.0f : 0.0f) - ((bits & 16384) ? 1.0f : 0.0f);
            p->duck = duck;
            p->prone = prone;
            p->isProne = prone > 0.5f;
            p->health = health;
            p->activeSlot = slot <= static_cast<uint8_t>(WeaponSlot::Bomb) ? static_cast<WeaponSlot>(slot) : WeaponSlot::Knife;
            switch (p->activeSlot) { // so activeWeapon() names what they hold
            case WeaponSlot::Primary: p->primary = held; break;
            case WeaponSlot::Secondary: p->secondary = held; break;
            case WeaponSlot::Grenade:
                p->grenades = {held};
                p->activeGrenadeIdx = 0;
                break;
            default: break;
            }
        }
        p->alive = alive;
        p->hasC4 = bits & 64;
        p->spottedTimer = bits & 512 ? 0.3f : 0.0f;
        p->outOfLives = bits & 4096;
    }
    if (ownSeen) {
        reconcile();
        if (hadOwnBefore && !didRespawn && me && me->alive && s.phase == Phase::Live) {
            const Vec3 err = preReconcilePos - me->pos;
            const float errLen = length(err);
            if (errLen > 0.005f && errLen < 1.8f) {
                predOffset_ = err;
            } else {
                predOffset_ = {};
            }
        }
    }
}

// The host's answer is a little in the past: replay what we have pressed since.
void NetSession::reconcile() {
    GameState& s = *clientState_;
    Player* me = findPlayer(s, s.localId);
    if (!me || !me->alive || s.phase != Phase::Live) return;
    const size_t eventsBefore = s.events.size();
    const float yaw = me->yaw, pitch = me->pitch;
    for (const auto& item : pendingInputs_) predictPlayerMove(s, *me, item.second, 1.0f / 64.0f);
    me->yaw = yaw;
    me->pitch = pitch;
    if (s.events.size() > eventsBefore) s.events.resize(eventsBefore);
}

void NetSession::applyWorld(net::Reader& r) {
    GameState& s = *clientState_;
    const uint32_t tick = r.u32();
    GameState w; // parsed into a scratch copy, so a damaged packet changes nothing
    const uint8_t phase = r.u8();
    if (phase > static_cast<uint8_t>(Phase::MatchOver)) return;
    w.phase = static_cast<Phase>(phase);
    w.phaseTime = r.f32();
    w.roundElapsed = r.f32();
    w.time = r.f32();
    w.round = r.u16();
    w.scoreT = r.i16();
    w.scoreCT = r.i16();
    const uint8_t bits = r.u8();
    w.matchWinner = bits & 1 ? Team::CT : Team::T;
    w.matchDraw = bits & 2;
    const bool finished = bits & 4;
    w.bannerTtl = r.f32();
    w.banner = r.str(80);
    const uint8_t bomb = r.u8();
    if (bomb > static_cast<uint8_t>(BombState::Planted)) return;
    w.bomb.state = static_cast<BombState>(bomb);
    w.bomb.carrierId = static_cast<int>(r.u8()) - 1;
    w.bomb.pos = readVec(r);
    w.bomb.siteLabel = static_cast<char>(r.u8());
    w.bomb.fuse = r.f32();
    w.bomb.plantProgress = r.f32();
    w.bomb.defuseProgress = r.f32();
    w.bomb.defuserId = static_cast<int>(r.u8()) - 1;
    TeamFlag flags[2];
    for (TeamFlag& f : flags) {
        f.pos = readCoords(r);
        f.carrier = static_cast<int>(r.u8()) - 1;
        f.dropped = r.u8() != 0;
        f.returnIn = r.f32();
    }
    const size_t nGrenades = r.u8();
    if (!r.ok() || nGrenades > 16) return;
    for (size_t i = 0; i < nGrenades; ++i) {
        ActiveGrenade g;
        g.id = r.u16();
        g.type = readWeapon(r);
        g.pos = readCoords(r);
        g.vel.x = static_cast<float>(r.i16()) / 512.0f;
        g.vel.y = static_cast<float>(r.i16()) / 512.0f;
        g.vel.z = static_cast<float>(r.i16()) / 512.0f;
        w.grenades.push_back(g);
    }
    const size_t nSmokes = r.u8();
    if (!r.ok() || nSmokes > 8) return;
    for (size_t i = 0; i < nSmokes; ++i) {
        SmokeCloud c{};
        c.center = readCoords(r);
        c.radius = r.f32();
        c.ttl = r.f32();
        c.maxTtl = r.f32();
        w.smokes.push_back(c);
    }
    const size_t nFires = r.u8();
    if (!r.ok() || nFires > 8) return;
    for (size_t i = 0; i < nFires; ++i) {
        FireZone f;
        f.center = readCoords(r);
        f.radius = r.f32();
        f.ttl = r.f32();
        w.fires.push_back(f);
    }
    const size_t nDrops = r.u8();
    if (!r.ok() || nDrops > 12) return;
    for (size_t i = 0; i < nDrops; ++i) {
        DroppedItem d;
        d.id = r.u16();
        d.weapon = readWeapon(r);
        d.isDefuseKit = r.u8() != 0;
        d.pos = readCoords(r);
        w.drops.push_back(d);
    }
    w.uavTimer[0] = static_cast<float>(r.u8()) * 0.1f;
    w.uavTimer[1] = static_cast<float>(r.u8()) * 0.1f;
    const uint8_t mwByte = r.u8();
    w.lightingMood = std::clamp(static_cast<int>(mwByte & 0x0F), 0, 3);
    w.weatherMode = std::clamp(static_cast<int>((mwByte >> 4) & 0x0F), 0, 3);
    const bool hasDom = r.u8() != 0;
    DomZone domSnap[3]{};
    if (hasDom) {
        for (int zi = 0; zi < 3; ++zi) {
            domSnap[zi].owner = std::clamp(static_cast<int>(r.u8()) - 1, -1, 1);
            domSnap[zi].progress = clampf(static_cast<float>(r.i16()) / 1000.0f, -1.0f, 1.0f);
            domSnap[zi].contested = r.u8() != 0;
        }
    }
    const size_t nFlares = r.u8();
    if (!r.ok() || nFlares > 6) return;
    for (size_t i = 0; i < nFlares; ++i) {
        TacticalFlare fl;
        fl.id = r.u16();
        fl.team = r.u8() ? Team::CT : Team::T;
        fl.pos = readCoords(r);
        fl.ttl = static_cast<float>(r.u8()) * 0.1f;
        fl.maxTtl = 20.0f;
        fl.settled = true;
        w.flares.push_back(fl);
    }
    const size_t nMines = r.u8();
    if (!r.ok() || nMines > 8) return;
    for (size_t i = 0; i < nMines; ++i) {
        GameState::ClaymoreMine cm;
        cm.id = r.u16();
        const uint8_t mb = r.u8();
        cm.team = (mb & 1u) ? Team::CT : Team::T;
        cm.armed = (mb & 2u) != 0;
        cm.pos = readCoords(r);
        cm.yaw = unpackAngle(r.u16());
        w.claymores.push_back(cm);
    }
    const size_t nCrates = r.u8();
    if (!r.ok() || nCrates > 4) return;
    for (size_t i = 0; i < nCrates; ++i) {
        GameState::SupplyCrate cr;
        cr.id = r.u16();
        const uint8_t cb = r.u8();
        cr.team = (cb & 1u) ? Team::CT : Team::T;
        cr.landed = (cb & 2u) != 0;
        cr.pos = readCoords(r);
        cr.landY = cr.pos.y;
        w.supplyCrates.push_back(cr);
    }
    const size_t nArty = r.u8();
    if (!r.ok() || nArty > 2) return;
    for (size_t i = 0; i < nArty; ++i) {
        GameState::ArtilleryStrike as;
        as.id = r.u16();
        as.team = r.u8() ? Team::CT : Team::T;
        as.target = readCoords(r);
        as.shellsFired = r.u8();
        as.totalShells = 5;
        w.artilleryStrikes.push_back(as);
    }
    const size_t nEvents = r.u8();
    if (!r.ok()) return;
    std::vector<std::pair<uint32_t, SimEvent>> events;
    for (size_t i = 0; i < nEvents; ++i) {
        uint32_t seq = 0;
        SimEvent e{};
        if (!readEvent(r, seq, e)) return;
        events.push_back({seq, e});
    }

    if (tick > lastWorldTick_) { // (a late packet's events still count; its state does not)
        lastWorldTick_ = tick;
        s.phase = w.phase;
        s.phaseTime = w.phaseTime;
        s.roundElapsed = w.roundElapsed;
        s.time = w.time;
        s.round = w.round;
        s.scoreT = w.scoreT;
        s.scoreCT = w.scoreCT;
        s.matchWinner = w.matchWinner;
        s.matchDraw = w.matchDraw;
        s.versus.finished = finished;
        s.bannerTtl = w.bannerTtl;
        s.banner = std::move(w.banner);
        s.bomb = w.bomb;
        for (int i = 0; i < 2; ++i) {
            s.versus.flags[i].pos = flags[i].pos;
            s.versus.flags[i].carrier = flags[i].carrier;
            s.versus.flags[i].dropped = flags[i].dropped;
            s.versus.flags[i].returnIn = flags[i].returnIn;
        }
        s.grenades = std::move(w.grenades);
        // Preserve already flood-filled volumetric smoke voxels on the client; build volumes for newly popped smokes.
        for (SmokeCloud& incoming : w.smokes) {
            bool matched = false;
            for (SmokeCloud& existing : s.smokes) {
                if (existing.built && lengthSq(existing.center - incoming.center) < 0.09f) {
                    incoming.voxels = std::move(existing.voxels);
                    incoming.built = true;
                    matched = true;
                    break;
                }
            }
            if (!matched) buildSmokeVolume(getGameMap(), incoming);
        }
        s.smokes = std::move(w.smokes);
        s.fires = std::move(w.fires);
        s.drops = std::move(w.drops);
        s.uavTimer[0] = w.uavTimer[0];
        s.uavTimer[1] = w.uavTimer[1];
        s.lightingMood = w.lightingMood;
        s.weatherMode = w.weatherMode;
        if (hasDom) {
            for (int zi = 0; zi < 3; ++zi) {
                s.versus.domZones[zi].owner = domSnap[zi].owner;
                s.versus.domZones[zi].progress = domSnap[zi].progress;
                s.versus.domZones[zi].contested = domSnap[zi].contested;
            }
        }
        s.flares = std::move(w.flares);
        s.claymores = std::move(w.claymores);
        s.supplyCrates = std::move(w.supplyCrates);
        s.artilleryStrikes = std::move(w.artilleryStrikes);
    }

    for (auto& [seq, e] : events) {
        if (seq <= lastEvent_) continue;
        lastEvent_ = seq;
        if (e.kind == SimEventKind::PlayerKill) { // the kill feed is rebuilt here
            const Player* attacker = findPlayer(s, e.sourceId);
            const Player* victim = findPlayer(s, e.targetId);
            if (victim) {
                KillFeedItem kf;
                kf.attacker = attacker ? attacker->name : "C4";
                kf.attackerTeam = attacker ? attacker->team : Team::T;
                kf.victim = victim->name;
                kf.victimTeam = victim->team;
                kf.weapon = e.weapon;
                kf.headshot = e.flag;
                s.killFeed.push_back(kf);
                if (s.killFeed.size() > 6) s.killFeed.erase(s.killFeed.begin());
            }
        }
        if (e.kind == SimEventKind::Shot && !s.smokes.empty()) {
            carveSmokeRay(s.smokes, e.pos, e.endPos, 0.72f);
        } else if (e.kind == SimEventKind::HeExplode && !s.smokes.empty()) {
            disperseSmokeBlast(s.smokes, e.pos, 4.4f);
        }
        incoming_.push_back(e);
    }
}

void NetSession::applySlow(net::Reader& r) {
    GameState& s = *clientState_;
    const uint32_t tick = r.u32();
    if (!r.ok() || tick <= lastSlowTick_) return;
    lastSlowTick_ = tick;
    const size_t count = r.u8();
    if (count > static_cast<size_t>(kNetMaxPlayers)) return;
    for (size_t i = 0; i < count; ++i) {
        const int id = r.u8();
        const int kills = r.u16(), assists = r.u16(), deaths = r.u16(), score = r.i16(), respawns = r.u8();
        const float timer = r.f32();
        const bool human = r.u8() != 0;
        if (!r.ok()) return;
        if (Player* p = findPlayer(s, id)) {
            p->kills = kills;
            p->assists = assists;
            p->deaths = deaths;
            p->score = score;
            p->respawnsLeft = std::min(respawns, VersusConfig::kRespawns);
            p->respawnTimer = timer;
            p->human = human;
        }
    }
    const size_t history = r.u8();
    if (!r.ok() || history > 16) return;
    std::vector<RoundRecord> list;
    for (size_t i = 0; i < history; ++i) {
        RoundRecord rec;
        rec.roundNum = r.u16();
        rec.winner = r.u8() & 1 ? Team::CT : Team::T;
        const uint8_t reason = r.u8();
        rec.reason = reason <= static_cast<uint8_t>(RoundEndReason::ScoreReached) ? static_cast<RoundEndReason>(reason) : RoundEndReason::None;
        list.push_back(rec);
    }
    if (r.ok()) s.roundHistory = std::move(list);
}

// Everyone else, a tenth of a second in the past, between the two snapshots either side of that moment.
void NetSession::interpolate(GameState& s, float dt) {
    serverClock_ += dt;
    const double at = serverClock_ - interpDelay_;
    // Smoothly decay any small client prediction error offset over ~100 ms.
    predOffset_ = predOffset_ * std::exp(-dt * 18.0f);
    if (lengthSq(predOffset_) < 1e-6f) predOffset_ = {};
    for (Player& p : s.players) {
        if (p.id == s.localId || p.id >= static_cast<int>(samples_.size())) continue;
        p.prevPos = p.pos;
        p.prevYaw = p.yaw;
        p.prevPitch = p.pitch;
        p.prevBodyYaw = p.bodyYaw;
        const std::deque<Sample>& list = samples_[p.id];
        if (list.empty()) continue;
        const Sample* a = &list.front();
        const Sample* b = &list.back();
        for (size_t i = 0; i + 1 < list.size(); ++i)
            if (list[i].t <= at && list[i + 1].t >= at) {
                a = &list[i];
                b = &list[i + 1];
                break;
            }
        if (at >= list.back().t) a = b = &list.back();
        const float span = static_cast<float>(b->t - a->t);
        const float f = span > 1e-4f ? clampf(static_cast<float>((at - a->t) / (b->t - a->t)), 0.0f, 1.0f) : 1.0f;
        p.pos = a->pos + (b->pos - a->pos) * f;
        p.yaw = wrapAngle(a->yaw + wrapAngle(b->yaw - a->yaw) * f);
        p.pitch = a->pitch + (b->pitch - a->pitch) * f;
        p.bodyYaw = p.yaw;
        p.vel = b->vel;
        p.speed = std::hypot(p.vel.x, p.vel.z);
    }
}

void NetSession::clientTick(GameState& s, const PlayerInput& localInput, float dt, double now) {
    clientState_ = &s;
    update(now);
    syncTeamNames(s);
    if (status_ != NetStatus::Match) return;

    Player* me = findPlayer(s, s.localId);
    ++inputSeq_;
    pendingInputs_.push_back({inputSeq_, localInput});
    while (pendingInputs_.size() > kMaxPendingInputs) pendingInputs_.pop_front();

    if (me) {
        me->prevPos = me->pos;
        me->prevYaw = me->yaw;
        me->prevPitch = me->pitch;
        me->yaw = wrapAngle(localInput.yaw);
        me->pitch = clampf(localInput.pitch, -1.42f, 1.42f);
        if (me->alive && s.phase == Phase::Live && haveOwn_) {
            const size_t before = s.events.size();
            predictPlayerMove(s, *me, localInput, dt);
            me->yaw = wrapAngle(localInput.yaw);
            me->pitch = clampf(localInput.pitch, -1.42f, 1.42f);
            if (s.events.size() > before) s.events.resize(before);
        }
    }
    interpolate(s, dt);

    // Thrown grenades coast between snapshots; volumetric smoke refills carved holes; the kill feed ages here.
    for (ActiveGrenade& g : s.grenades) g.pos += g.vel * dt;
    for (SmokeCloud& sm : s.smokes) {
        if (sm.ttl > 2.2f) {
            for (SmokeVoxel& v : sm.voxels)
                if (v.density < v.maxDensity) v.density = std::min(v.maxDensity, v.density + dt * 0.48f);
        }
    }
    for (int i = static_cast<int>(s.killFeed.size()) - 1; i >= 0; --i) {
        s.killFeed[i].age += dt;
        if (s.killFeed[i].age > 7.0f) s.killFeed.erase(s.killFeed.begin() + i);
    }
    s.screenShake = std::max(0.0f, s.screenShake - dt * 1.4f);
    for (Player& p : s.players) p.inspectTimer = std::max(0.0f, p.inspectTimer - dt);

    for (SimEvent& e : incoming_) {
        if (e.kind == SimEventKind::RoundStart) {
            resetActiveMapBroken();
        } else if (e.kind == SimEventKind::BulletImpact && !e.flag && e.mat == static_cast<uint8_t>(SurfaceMat::Glass)) {
            const GameMap& m = getGameMap();
            for (size_t bi = 0; bi < m.boxes.size(); ++bi) {
                const MapBox& bx = m.boxes[bi];
                if (bx.broken || bx.mat != SurfaceMat::Glass) continue;
                if (e.pos.x >= bx.minX - 0.25f && e.pos.x <= bx.maxX + 0.25f &&
                    e.pos.y >= bx.minY - 0.25f && e.pos.y <= bx.maxY + 0.25f &&
                    e.pos.z >= bx.minZ - 0.25f && e.pos.z <= bx.maxZ + 0.25f) {
                    setActiveMapBoxBroken(bi, true);
                }
            }
        }
        s.events.push_back(std::move(e));
    }
    incoming_.clear();

    // Send on every other tick, each packet repeating the last few inputs so one lost packet loses nothing.
    if (inputSeq_ % 2 == 0) {
        net::Writer w(128);
        header(w, PInput);
        w.u64(token_);
        w.u32(lastEvent_);
        w.f32(hostTimeEcho_ + static_cast<float>(now - hostTimeHeardAt_));
        w.u32(inputSeq_);
        const size_t count = std::min<size_t>({kInputsPerPacket, pendingInputs_.size(), static_cast<size_t>(inputSeq_)});
        w.u8(static_cast<uint8_t>(count));
        for (size_t i = pendingInputs_.size() - count; i < pendingInputs_.size(); ++i) writeNetInput(w, pendingInputs_[i].second);
        sendRaw(server_, w, now);
    }
}

} // namespace us
