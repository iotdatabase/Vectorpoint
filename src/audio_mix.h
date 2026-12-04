#pragma once
// Device-independent audio: sound files, synthesized voices, 3D positioning (time and level differences
// between the ears, head shadow, rear dulling), wall muffling, room reverb, buses and a peak limiter.
// The game's audio thread calls AudioMixer::render(); tests call it directly without a sound device.
#include "vecmath.h"
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace us {

constexpr int kAudioRate = 44100;

// RBJ biquad (direct form I).
struct Biquad {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f;
    float process(float x) {
        float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        return y;
    }
    static Biquad bandpass(float fc, float q, float fs = static_cast<float>(kAudioRate));
    static Biquad lowpass(float fc, float q, float fs = static_cast<float>(kAudioRate));
    static Biquad highpass(float fc, float q, float fs = static_cast<float>(kAudioRate));
};

// Synthesized sound, used whenever no sound file is installed for an event.
// kind: 0 noise burst, 1 tone, 2 gunshot, 3 explosion, 4 flashbang ring, 5 footstep, 6 bullet crack (passing
// supersonic round), 7 mechanical click (reloads, draws), 8 bullet impact, 9 body fall, 10 whoosh,
// 11 distant gunshot boom with echoes.
struct AudioVoice {
    int kind = 0;
    float t = 0.0f;
    float dur = 0.1f;
    float freq0 = 440.0f;
    float freq1 = 440.0f;
    float gainL = 0.2f;
    float gainR = 0.2f;
    float filterAlpha = 0.4f;
    float lpState = 0.0f;
    uint32_t rng = 12345u;
    // Footstep (kind 5): a heel-then-ball weight envelope drives a low noise thud, granular grit crunch and a
    // soft scuff. freq0 = thud level, freq1 = crunch level, filterAlpha = grain density.
    float aux = 0.0f;   // weight on the ball of the foot (second contact); second click level (kind 7)
    float aux2 = 0.0f;  // kit noise (running)
    float delay = 0.0f; // heel-to-ball gap in seconds; gap to the second click / second thud
    float heelDecay = 0.030f, ballDecay = 0.055f;
    float grain = 0.0f, grainDecay = 0.97f; // current grit grain energy and its per-sample decay
    float kit = 0.0f;
    int variant = 0;    // surface / material for footsteps and impacts (see SoundSurface)
    float ringF = 0.0f, ringDecay = 0.05f, ringGain = 0.0f; // modal ring: metal floors, crates, ricochets
    // Electric motor (kind 12): variant 0 a whir (rises and falls), 1 a hum (steady), 2 a power-down (dies away);
    // freq0 -> freq1 glide, aux = crackle density. Metal clank (kind 13): variant = number of hits, delay = gap
    // between them, ringF / ringDecay the ring, aux = low thump, aux2 = how far the ring pitch spreads hit to hit.
    float phase = 0.0f;
    float lp1 = 0.0f, lp2 = 0.0f; // sweep filter states (crack, whoosh, boom)
    Biquad body, tap, crunch, scuff, kitBand;
};

// Robot sounds (Vectorpoint vs Humanoids), synthesized: an electric motor (variant 0 a whir, 1 a steady hum, 2 a
// power-down gliding from f0 to f1 with `crackle` arcing) and metal clanking down (`hits` strikes `gap` apart ringing at
// `ring` Hz over a low `thump`).
AudioVoice servoVoice(int variant, float dur, float f0, float f1, float crackle, uint32_t seed, float g);
AudioVoice clankVoice(int hits, float gap, float ring, float decay, float thump, float spread, uint32_t seed, float g);
// Spatial weather synthesis (kind 14): variant 0 rain shower bed, 1 sandstorm wind howl, 2 rolling thunder, 3 puddle footstep splash.
AudioVoice weatherVoice(int variant, float dur, float muffle, uint32_t seed, float g);
// Tactical combat foley synthesis (kind 15):
//   0 Kevlar armor absorb thud, 1 ceramic armor shatter, 2 kill-confirm bass punch + chime,
//   3 outdoor urban gunfire slapback echo tail, 4 suppressor thread-on/detach metallic ratchet,
//   5 military VHF tactical radio squelch chirp, 6 road flare striker scratch & magnesium ignite hiss,
//   7 physical shell-casing surface clink (concrete/metal/wood/dirt/tile + plastic shotgun hull).
AudioVoice tacticalVoice(int variant, uint32_t seed, float g);
AudioVoice shellClinkVoice(int surface, bool shotgun, uint32_t seed, float g);
// Realistic 3-phase glass shatter synthesis (kind 16):
//   phase 0: explosive plate-glass crack + 7 inharmonic crystal modes,
//   phase 1: mid-air cascading shard collisions,
//   phase 2: delayed floor-landing glass shard tinkles & skitter.
AudioVoice glassShatterVoice(int phase, uint32_t seed, float g);

// Sound classes for surfaces, shared by footsteps and bullet impacts.
enum SoundSurface : int { SurfConcrete = 0, SurfMetal = 1, SurfWood = 2, SurfDirt = 3, SurfTile = 4, SurfFlesh = 5 };

// A decoded sound file: float samples, interleaved, 1 or 2 channels, at the file's own sample rate.
struct SoundClip {
    std::string name;
    int channels = 1;
    int rate = kAudioRate;
    std::vector<float> data;
    int frames() const { return channels > 0 ? static_cast<int>(data.size()) / channels : 0; }
};

// RIFF WAVE: PCM 8/16/24/32-bit, 32-bit float, WAVE_FORMAT_EXTENSIBLE; mono or stereo (more channels are
// folded to stereo).
bool decodeWav(const std::vector<uint8_t>& bytes, SoundClip& out, std::string* err = nullptr);
bool loadWavFile(const std::string& path, SoundClip& out, std::string* err = nullptr);

// Sound files grouped by name: "shot_ak47_01.wav" and "shot_ak47_02.wav" are two variations of "shot_ak47".
// Loaded once before playback starts; picking a variation is done on the game thread only.
class SoundBank {
public:
    int loadDirectory(const std::string& dir); // returns the number of files loaded
    void add(const std::string& name, SoundClip clip);
    bool has(const std::string& name) const;
    int variations(const std::string& name) const;
    // A variation of the first name that exists (not the same one twice in a row), or null.
    const SoundClip* pick(std::initializer_list<std::string> names, uint32_t& rng);
    const SoundClip* pick(const std::string& name, uint32_t& rng) { return pick({name}, rng); }
    size_t size() const { return groups_.size(); }
    std::vector<std::string> names() const;

private:
    struct Group {
        std::vector<std::unique_ptr<SoundClip>> clips;
        int last = -1;
    };
    std::unordered_map<std::string, Group> groups_;
};

enum class AudioBus : uint8_t { Effects, Ui };

struct VoiceDesc {
    const SoundClip* clip = nullptr; // when null, `synth` plays
    AudioVoice synth;
    float gain = 1.0f;
    float pitch = 1.0f;
    AudioBus bus = AudioBus::Effects;
    bool spatial = false;
    Vec3 pos{};
    float refDist = 2.0f;    // full level inside this distance, then falls off as refDist / distance
    float maxDist = 48.0f;   // fades out to silence by here
    float occlusion = 0.0f;  // 0 = clear line, ~0.45 = around a corner, 1 = through solid walls
    float occLowGain = 1.0f; // CS2 multi-band low-end transmission through walls (1 = default/clear)
    float occCutoffHz = 0.0f;// CS2 material-specific wall lowpass cutoff Hz (0 = derive from occlusion)
    float reverbSend = 0.2f; // how much reaches the room reverb (rises with distance for spatial voices)
    float startDelay = 0.0f; // seconds before it starts (speed of sound, scheduled reload clicks)
    float panL = 1.0f, panR = 1.0f; // non-spatial voices only
    int tag = 0;      // voices sharing a tag can be cancelled before they start (a reload interrupted)
    int priority = 1; // voice stealing removes lower priorities first
    bool duckable = false;   // CS2 soundmixers: ambient/weather beds duck during loud gunfire & blasts
    float duckTrigger = 0.0f;// 0..1 loudness ducking push on duckable beds (explosions / close shots)
};

struct ListenerState {
    Vec3 pos{};
    float yaw = 0.0f;
    bool valid = false;
};

// Room acoustics around the listener, worked out from the level geometry.
struct Environment {
    float reverbTime = 0.9f; // seconds to fall by 60 dB
    float wet = 0.08f;       // reverb level
    float damping = 0.6f;    // 0 bright .. 1 dull tail
    float earlyDelay = 0.03f;
    float early = 0.05f;     // early reflection level
    float enclosure = 0.0f;  // 0 open sky .. 1 fully enclosed
};

// Reverb: pre-delay with early reflection taps, two diffusers, then an 8-line feedback delay network.
class Reverb {
public:
    Reverb();
    void setParams(float rt60, float damping);
    void process(float in, float early, float earlyDelay, float& outL, float& outR);
    void clear();

private:
    static constexpr int N = 8;
    std::vector<float> line_[N];
    int pos_[N]{};
    float lp_[N]{};
    float g_[N]{};
    float dampA_ = 0.5f;
    std::vector<float> pre_;
    int prePos_ = 0;
    std::vector<float> ap_[2];
    int apPos_[2]{};
};

class AudioMixer {
public:
    AudioMixer();

    // Thread-safe controls (game thread).
    void play(const VoiceDesc& d);
    void cancelTag(int tag);
    void setListener(const ListenerState& l);
    void setEnvironment(const Environment& e);
    void setDeafen(float amount, float seconds); // muffles the world: flashbangs, explosions close by
    void setVolumes(float master, float effects, float ui, bool muted);
    void clear();

    // Audio thread: fills interleaved stereo float samples.
    void render(float* outStereo, int frames);

    int activeVoices() const;
    static constexpr int kMaxVoices = 112;

private:
    struct Voice {
        VoiceDesc d;
        double cursor = 0.0;
        float delayLeft = 0.0f;
        bool primed = false;
        // DSP state
        float occ = 0.0f;
        float lpA = 0.0f, lpB = 0.0f; // muffle / air absorption cascade (mono)
        float rearLp = 0.0f;
        float shL = 0.0f, shR = 0.0f; // head shadow shelves
        float hist[64]{};
        int histPos = 0;
        float gL = 0.0f, gR = 0.0f, dL = 0.0f, dR = 0.0f, send = 0.0f;
        float hfL = 1.0f, hfR = 1.0f, rearHf = 1.0f;
        float muffleA = 1.0f;
        bool muffle = false;
        bool done = false;
    };
    struct Targets {
        float gL, gR, dL, dR, send, hfL, hfR, rearHf, muffleA;
        bool muffle;
    };
    void renderBlock(float* out, int frames);
    Targets targetsFor(Voice& v, const ListenerState& l) const;
    float nextMono(Voice& v);
    void nextStereo(Voice& v, float& l, float& r);

    mutable std::mutex mutex_;
    std::vector<VoiceDesc> pending_;
    std::vector<int> cancelled_;
    ListenerState listenerIn_;
    Environment envIn_;
    float deafIn_ = 0.0f, deafSecondsIn_ = 1.0f;
    bool deafNew_ = false;
    float masterIn_ = 0.65f, fxIn_ = 1.0f, uiIn_ = 0.8f;
    bool mutedIn_ = false;
    bool clearIn_ = false;

    // Audio thread only.
    std::vector<Voice> voices_;
    int voiceCount_ = 0; // mirrored for activeVoices()
    ListenerState listener_;
    Environment env_, envSmooth_;
    bool envInit_ = false;
    Reverb reverb_;
    float deaf_ = 0.0f, deafRate_ = 0.0f;
    float duckEnv_ = 0.0f; // CS2 dynamic mixer ducking envelope for ambient beds during blasts/gunfire
    float deafLpL_[2]{}, deafLpR_[2]{};
    float limEnv_ = 1.0f;
    float master_ = 0.65f, fx_ = 1.0f, ui_ = 0.8f;
    float masterSmooth_ = 0.65f;
    bool muted_ = false;
};

} // namespace us
