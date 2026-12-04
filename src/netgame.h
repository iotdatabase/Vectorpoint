#pragma once
// Multiplayer over UDP. One player hosts: their PC runs the only real match, and everyone else sends it what they press and
// is sent back what happens. The host checks every input, so a modified client can't move faster or shoot through walls;
// AI soldiers fill the empty places, and take over for anyone who drops out.
//
//   Joining: Hello -> Challenge (a cookie proving the sender's address is real) -> Join (cookie + room code) -> Welcome.
//   Lobby:   the host repeats the whole lobby four times a second; a lost packet is simply replaced by the next.
//   Match:   clients send inputs (each repeated in the next packets); the host sends player and world snapshots, with a
//            numbered event list that is repeated until acknowledged. A client predicts its own movement and shows
//            everyone else a tenth of a second in the past, and the host rewinds targets by the shooter's lag.
#include "net.h"
#include "sim.h"
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace us {

enum class NetRole : uint8_t { None, Host, Client };
enum class NetStatus : uint8_t { Off, Connecting, Lobby, Match, Failed };

constexpr uint32_t kNetProtocol = 0x55530003;
constexpr int kNetMaxPlayers = VersusConfig::kMaxTeam * 2;
constexpr int kNetCodeLength = 6;

struct NetPlayerInfo {
    uint8_t key = 0;     // stays the same while they are connected
    std::string name;
    Team team = Team::T;
    uint16_t pingMs = 0;
    bool host = false;
};

struct NetLobby {
    Objective objective = Objective::Flag;
    int teamSize = 5;
    std::string level;        // file name without .lvl
    uint64_t levelHash = 0;
    std::vector<NetPlayerInfo> players;
    uint32_t matchId = 0;     // goes up with each match the host starts (0: none yet)
    uint32_t seed = 0;
    std::vector<NetPlayerInfo> roster; // who is in the running match, in the order that gives them their player ids
};

// Dev and tests: pretend the connection is worse than it is.
struct NetConditions {
    float lossPercent = 0.0f;
    float latencyMs = 0.0f;
    float jitterMs = 0.0f;
};

struct NetStats {
    int rttMs = 0;
    float jitterMs = 0.0f;
    float lossPct = 0.0f;
    float interpDelayMs = 100.0f;
    int tickRateHz = 64;
    int snapRateHz = 32;
    size_t pendingInputs = 0;
    bool dedicated = false;
};

// Input <-> bytes (exposed for the tests). readNetInput clamps everything to what a real player could send.
void writeNetInput(net::Writer& w, const PlayerInput& in);
bool readNetInput(net::Reader& r, PlayerInput& out);
// Keeps letters, digits and a little punctuation, at most 16 characters ("Player" if nothing is left).
std::string netCleanName(const std::string& name);
// A level name safe to look up on disk: lower-case letters, digits, - and _ only ("" if it is anything else).
std::string netCleanLevel(const std::string& level);
// "ABC123" style: no characters that are easy to confuse.
std::string netMakeCode();

struct NetChatItem {
    std::string sender;
    Team team = Team::T;
    bool teamOnly = false;
    std::string text;
};

struct LanServerEntry {
    std::string hostName;
    std::string address; // "ip:port"
    std::string code;
    std::string level;
    Objective objective = Objective::Flag;
    int players = 1;
    int maxPlayers = 10;
    bool inMatch = false;
    double lastSeen = 0.0;
};

// LAN beacon codec (exposed for tests).
void writeLanBeacon(net::Writer& w, const std::string& hostName, const std::string& code, const std::string& level,
                    Objective objective, int players, int maxPlayers, uint16_t gamePort, bool inMatch);
bool readLanBeacon(net::Reader& r, LanServerEntry& out, uint16_t& outGamePort);

// Listens for UDP LAN discovery beacons from hosted rooms on the local network.
class LanBrowser {
public:
    LanBrowser();
    ~LanBrowser();
    LanBrowser(const LanBrowser&) = delete;
    LanBrowser& operator=(const LanBrowser&) = delete;

    bool start(bool loopbackOnly = false, uint16_t discoveryPort = net::kLanDiscoveryPort);
    void stop();
    bool active() const;
    uint16_t port() const;
    void update(double now);
    const std::vector<LanServerEntry>& servers() const { return servers_; }
    void clear() { servers_.clear(); }

private:
    std::unique_ptr<net::UdpSocket> socket_;
    std::vector<LanServerEntry> servers_;
};

class NetSession {
public:
    NetSession();
    ~NetSession();
    NetSession(const NetSession&) = delete;
    NetSession& operator=(const NetSession&) = delete;

    bool host(uint16_t port, const std::string& name, bool loopbackOnly, std::string* err);
    // Headless / dedicated server mode: no local player slot, remote clients fill all human slots.
    bool hostDedicated(uint16_t port, bool loopbackOnly, std::string* err);
    bool join(const std::string& address, const std::string& code, const std::string& name, bool loopbackOnly, std::string* err);
    void leave(); // tells the others and closes

    NetRole role() const { return role_; }
    NetStatus status() const { return status_; }
    const std::string& error() const { return error_; }
    const NetLobby& lobby() const { return lobby_; }
    const std::string& code() const { return code_; }
    uint16_t port() const;
    int localKey() const { return localKey_; }
    int pingMs() const { return pingMs_; }
    bool isDedicated() const { return dedicated_; }
    NetStats stats() const;
    uint64_t bytesSent() const { return bytesSent_; }
    void setConditions(const NetConditions& c) { conditions_ = c; }

    // Every frame, in or out of a match: reads the network, runs the handshake, keeps the lobby in step.
    void update(double now);

    // Lobby.
    void setMatchOptions(Objective objective, int teamSize, const std::string& level, uint64_t levelHash); // host only
    void requestTeam(Team team);
    Team localTeam() const;
    bool canStart() const;
    bool startMatch(uint32_t seed); // host only
    // A match the host just started: true once, then build it with buildMatch().
    bool takeMatchStart();
    GameState buildMatch() const;
    void returnToLobby(); // host: the match is finished or abandoned
    void detachMatch();   // the GameState handed to the ticks is going away
    void setCode(const std::string& code) { code_ = code; } // dev: a fixed room code for scripted runs
    void setLanDiscoveryPort(uint16_t port) { lanDiscoveryPort_ = port; } // tests: isolated LAN beacon port

    // In-game text chat (sanitized, team-filtered on host when teamOnly = true).
    void sendChat(const std::string& text, bool teamOnly, double now);
    std::vector<NetChatItem> takeChat();

    // A simulation tick of the match. The host runs the game; a client sends its input and shows what it is told.
    void hostTick(GameState& state, const PlayerInput& localInput, float dt, double now);
    void clientTick(GameState& state, const PlayerInput& localInput, float dt, double now);

private:
    struct Peer;
    struct Timed;
    struct Sample;
    void sendRaw(const net::Address& to, const net::Writer& w, double now);
    void flushDelayed(double now);
    void fail(const std::string& why);
    void handleHost(const net::Address& from, const uint8_t* data, size_t size, double now);
    void handleClient(const net::Address& from, const uint8_t* data, size_t size, double now);
    void sendLobby(double now);
    void writeLobby(net::Writer& w) const;
    bool readLobby(net::Reader& r, NetLobby& out) const;
    void removePeer(size_t index);
    void sendSnapshots(GameState& state, double now);
    void applyPlayers(net::Reader& r, double now);
    void applyWorld(net::Reader& r);
    void applySlow(net::Reader& r);
    void reconcile();
    void interpolate(GameState& state, float dt);

    NetRole role_ = NetRole::None;
    NetStatus status_ = NetStatus::Off;
    std::string error_;
    std::unique_ptr<net::UdpSocket> socket_;
    NetConditions conditions_;
    uint64_t bytesSent_ = 0;
    std::vector<Timed> delayed_;
    Rng lossRng_{0x4E455431u};
    NetLobby lobby_;
    std::string code_;
    std::string localName_;
    int localKey_ = 0;
    int pingMs_ = 0;
    bool dedicated_ = false;
    double lastLobbySend_ = -100.0;
    double lastLanBeacon_ = -100.0;
    uint16_t lanDiscoveryPort_ = net::kLanDiscoveryPort;
    bool lanLoopback_ = false;
    std::vector<NetChatItem> chatInbox_;

    // Host.
    double timeBase_ = -1.0; // the clock sent in packets counts from here (a float can't hold seconds since boot exactly)
    uint8_t secret_[16]{};
    std::vector<Peer> peers_;
    int nextKey_ = 1;
    uint32_t hostMatchCounter_ = 0;
    std::deque<std::pair<uint32_t, double>> badJoins_; // recent wrong room codes: address, when
    std::deque<std::pair<uint32_t, SimEvent>> eventLog_;
    uint32_t nextEvent_ = 1;
    uint32_t hostTickCount_ = 0;
    int slowCounter_ = 0;
    GameState* hostState_ = nullptr;

    // Client.
    net::Address server_;
    uint64_t nonce_ = 0, cookie_ = 0, token_ = 0;
    double lastHello_ = -100.0, lastHeard_ = 0.0, lastKeepAlive_ = -100.0, joinStarted_ = 0.0;
    int wantTeam_ = -1;
    uint32_t seenMatch_ = 0;
    bool matchPending_ = false;
    GameState* clientState_ = nullptr;
    uint32_t inputSeq_ = 0, ackInput_ = 0, lastEvent_ = 0, lastSnapTick_ = 0, lastWorldTick_ = 0, lastSlowTick_ = 0;
    float hostTimeEcho_ = 0.0f;
    double hostTimeHeardAt_ = 0.0;
    double serverClock_ = 0.0;
    std::deque<std::pair<uint32_t, PlayerInput>> pendingInputs_;
    std::vector<std::deque<Sample>> samples_;
    std::vector<SimEvent> incoming_;
    bool haveOwn_ = false;
    uint8_t lastSpawnSerial_ = 0;
    bool spawnSerialKnown_ = false;
    // Adaptive interpolation, jitter/loss telemetry, and smooth reconciliation error correction.
    double interpDelay_ = 0.095;
    double lastSnapArrive_ = -1.0;
    float jitterMs_ = 0.0f;
    uint32_t snapsSeen_ = 0;
    uint32_t snapsExpected_ = 0;
    uint32_t firstSnapTick_ = 0;
    Vec3 predOffset_{};
};

} // namespace us
