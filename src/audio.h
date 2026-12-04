#pragma once
#include "audio_mix.h"
#include "sim.h"
#include <string>

namespace us {

// Folder the game loads sound files from ("sounds\" next to "levels\").
std::string soundsDirectory();

// Game audio: turns match events into sounds (recorded files from the sounds folder when present,
// synthesized otherwise), places them in 3D with wall muffling and room reverb, and plays them on a
// dedicated audio thread through XAudio2 (waveOut as a fallback).
class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    bool init();
    void shutdown();

    void setMuted(bool m);
    bool isMuted() const { return muted_; }
    void setVolume(float v); // master
    float volume() const { return master_; }
    void setEffectsVolume(float v);
    float effectsVolume() const { return effects_; }
    void setUiVolume(float v);
    float uiVolume() const { return ui_; }

    void update(const GameState& state, const Player* listener, float dt);
    void setWeather(int weather) { weather_ = weather; }
    void triggerThunder(float delaySec, float intensity);
    void triggerShellClink(const Vec3& pos, int surface, bool shotgun, const Player* listener);

    const char* backend() const;
    // Dev aid: keeps a copy of everything played (up to `seconds`) and writes it as a WAV file on shutdown.
    void recordTo(const std::string& path, float seconds) { capturePath_ = path; captureFrames_ = static_cast<size_t>(seconds * kAudioRate); }
    int soundFilesLoaded() const { return filesLoaded_; }

private:
    enum EmitFlags { kOcclude = 1, kSoundSpeed = 2 };
    void applyVolumes();
    void pushEvents(const GameState& state, const Player* listener);
    void trackPlayers(const GameState& state, const Player* listener, float dt);
    bool emitAt(VoiceDesc d, const Vec3& pos, const Player* listener, float maxDist, int flags);
    void emitGlobal(VoiceDesc d, AudioBus bus = AudioBus::Effects);
    void emitFootstep(const Player& p, const Player* listener, bool left, float intensity, bool landing);
    // A robot's step (Vectorpoint vs Humanoids): a metal foot clanking down and its knee servo whirring; robot dogs
    // patter lighter and quicker.
    void emitRobotStep(const Player& p, const Player* listener, float intensity);
    void emitReload(const Player& p, WeaponId w, const Player* listener, bool self);
    // Ambient loops: the level's sound emitters, birds in its trees, a hum at its street lamps, a traffic bed when it
    // has roads and wind outdoors; each restarts its loop as it ends while the listener is in range.
    void updateAmbience(const Player* listener, float dt);
    void emitDraw(WeaponId w);
    // Uses a sound file when one of `names` is installed, otherwise the synthesized fallback.
    VoiceDesc sound(std::initializer_list<std::string> names, const AudioVoice& synth, float clipGain, float synthGain);
    float rand01();
    void audioThread();
    void captureBlock(const float* stereo, int frames);
    void writeCapture();
    int runXAudio2();
    int runWaveOut();

    bool initialized_ = false;
    bool muted_ = false;
    float master_ = 0.65f, effects_ = 1.0f, ui_ = 0.8f;
    int filesLoaded_ = 0;
    std::string capturePath_;
    size_t captureFrames_ = 0;
    std::vector<float> capture_; // audio thread only until shutdown

    AudioMixer mixer_;
    SoundBank bank_;
    uint32_t rng_ = 0x9E3779B9u;
    float envTimer_ = 0.0f;
    int impactsThisTick_ = 0;

    // Per-player tracking (indexed by player id): footsteps, reloads, weapon switches, scope.
    static constexpr int kMaxTracked = 16;
    float stepDist_[kMaxTracked]{};
    bool stepLeft_[kMaxTracked]{};
    bool stepGrounded_[kMaxTracked]{};
    float stepAir_[kMaxTracked]{};
    float humTimer_[kMaxTracked]{}; // robots: seconds to the next stretch of motor hum
    struct Track {
        bool init = false;
        bool alive = false;
        float reload = 0.0f;
        WeaponId weapon = WeaponId::None;
        int scope = 0;
    };
    Track track_[kMaxTracked];
    float lastDistantShot_[kMaxTracked]{}; // state.time of each shooter's last distant-report layer
    float bombBeepTimer_ = 0.0f;
    std::vector<float> ambTimer_; // per emitter: seconds until its loop has to start again
    std::string ambKey_;          // the map the emitters belong to (name + count)
    float bedTimer_[2]{};         // traffic, wind
    float weatherBedTimer_ = 0.0f;
    float indoorMuffle_ = 0.0f;   // 0 outdoors .. 1 under a solid roof (muffles rain & wind smoothly)
    int weather_ = 0;             // 0 Clear, 1 Rain & Puddles, 2 Sandstorm, 3 Mist
    float pendingThunderDelay_ = -1.0f;
    float pendingThunderPower_ = 0.8f;
    float clockBeepTimer_ = 0.0f;

    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace us
