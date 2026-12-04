#include "audio.h"
#include "acoustics.h"
#include "props.h"
#include "gltf_model.h" // characterStrideLength: footsteps land on the same cadence as the walk animation
#include <Windows.h>
#include <mmsystem.h>
#include <xaudio2.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>

namespace us {

static constexpr int kBlockFrames = 512; // ~11.6 ms per buffer
static constexpr int kQueued = 3;        // buffers kept queued on the device (~35 ms)
static constexpr int kBuffers = 4;
static constexpr int kReloadTag = 1000;  // + player id

std::string soundsDirectory() {
    auto isDir = [](const std::string& p) {
        DWORD a = GetFileAttributesA(p.c_str());
        return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
    };
    if (isDir("sounds")) return "sounds\\";
    char exe[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string dir = n ? std::string(exe, exe + n) : std::string();
    size_t s = dir.find_last_of("\\/");
    if (s != std::string::npos) dir.resize(s);
    if (isDir(dir + "\\..\\sounds")) return dir + "\\..\\sounds\\";
    if (isDir(dir + "\\sounds")) return dir + "\\sounds\\";
    return "sounds\\";
}

struct AudioEngine::Impl {
    std::thread thread;
    std::atomic<bool> running{false};
    std::atomic<int> backend{0}; // 0 starting, 1 XAudio2, 2 waveOut, -1 no device (retrying)
    std::atomic<bool> critical{false};
    HANDLE wake = nullptr;  // buffer finished, device error or shutdown
    HANDLE ready = nullptr; // the audio thread picked a backend (or found none)
};

namespace {
struct VoiceCallback : IXAudio2VoiceCallback {
    HANDLE ev = nullptr;
    STDMETHOD_(void, OnVoiceProcessingPassStart)(UINT32) override {}
    STDMETHOD_(void, OnVoiceProcessingPassEnd)() override {}
    STDMETHOD_(void, OnStreamEnd)() override {}
    STDMETHOD_(void, OnBufferStart)(void*) override {}
    STDMETHOD_(void, OnBufferEnd)(void*) override { SetEvent(ev); }
    STDMETHOD_(void, OnLoopEnd)(void*) override {}
    STDMETHOD_(void, OnVoiceError)(void*, HRESULT) override {}
};
struct EngineCallback : IXAudio2EngineCallback {
    std::atomic<bool>* critical = nullptr;
    HANDLE ev = nullptr;
    STDMETHOD_(void, OnProcessingPassStart)() override {}
    STDMETHOD_(void, OnProcessingPassEnd)() override {}
    STDMETHOD_(void, OnCriticalError)(HRESULT) override {
        critical->store(true);
        SetEvent(ev);
    }
};

// ---- synthesized fallbacks ----------------------------------------------------------------------------

AudioVoice tone(float dur, float f0, float f1, float g) {
    AudioVoice v;
    v.kind = 1;
    v.dur = dur;
    v.freq0 = f0;
    v.freq1 = f1;
    v.gainL = v.gainR = g;
    return v;
}

AudioVoice noiseBurst(float dur, float f0, float f1, float g, float alpha) {
    AudioVoice v = tone(dur, f0, f1, g);
    v.kind = 0;
    v.filterAlpha = alpha;
    return v;
}

// A metal part striking metal: `ring` is the bright resonance, `low` the body clack. `second`/`gap` add a
// second click (a magazine seating, a bolt going back then forward) and `slide` a short scrape before it.
AudioVoice click(float ring, float low, float second, float gap, float slide, uint32_t seed, float dur = 0.08f) {
    AudioVoice v;
    v.kind = 7;
    v.dur = dur + gap;
    v.tap = Biquad::bandpass(ring, 18.0f);
    v.crunch = Biquad::bandpass(ring * 1.53f, 12.0f);
    v.body = Biquad::bandpass(low, 3.0f);
    v.scuff = Biquad::bandpass(ring * 0.5f, 1.2f);
    v.aux = second;
    v.delay = gap;
    v.aux2 = slide;
    v.rng = seed | 1u;
    v.gainL = v.gainR = 1.0f;
    return v;
}

AudioVoice whoosh(float dur, float f0, float f1, uint32_t seed) {
    AudioVoice v;
    v.kind = 10;
    v.dur = dur;
    v.freq0 = f0;
    v.freq1 = f1;
    v.rng = seed | 1u;
    v.gainL = v.gainR = 1.0f;
    return v;
}

AudioVoice impactVoice(int surf, uint32_t seed, float r) {
    AudioVoice v;
    v.kind = 8;
    v.variant = surf;
    v.rng = seed | 1u;
    v.gainL = v.gainR = 1.0f;
    v.grainDecay = 0.93f;
    switch (surf) {
    case SurfMetal:
        v.dur = 0.45f;
        v.tap = Biquad::bandpass(3200.0f, 2.0f);
        v.ringF = 1900.0f + 900.0f * r;
        v.ringDecay = 0.09f;
        v.ringGain = 0.3f;
        v.heelDecay = 0.0015f;
        break;
    case SurfWood:
        v.dur = 0.16f;
        v.tap = Biquad::bandpass(900.0f, 1.5f);
        v.body = Biquad::bandpass(380.0f, 2.5f);
        v.ringF = 420.0f * (0.9f + 0.2f * r);
        v.ringDecay = 0.025f;
        v.ringGain = 0.35f;
        v.heelDecay = 0.003f;
        break;
    case SurfDirt:
        v.dur = 0.2f;
        v.body = Biquad::lowpass(500.0f, 0.7f);
        v.crunch = Biquad::bandpass(1400.0f, 0.9f);
        v.filterAlpha = 0.035f;
        v.grainDecay = 0.95f;
        v.heelDecay = 0.004f;
        break;
    case SurfTile:
        v.dur = 0.2f;
        v.tap = Biquad::bandpass(3800.0f, 1.4f);
        v.ringF = 1700.0f * (0.9f + 0.2f * r);
        v.ringDecay = 0.02f;
        v.ringGain = 0.3f;
        v.crunch = Biquad::bandpass(4200.0f, 1.0f);
        v.filterAlpha = 0.01f;
        v.heelDecay = 0.002f;
        break;
    case SurfFlesh:
        v.dur = 0.14f;
        v.body = Biquad::lowpass(260.0f, 0.8f);
        v.heelDecay = 0.006f;
        break;
    default:
        v.dur = 0.22f;
        v.tap = Biquad::bandpass(2200.0f * (0.85f + 0.3f * r), 1.2f);
        v.body = Biquad::lowpass(450.0f, 0.7f);
        v.crunch = Biquad::bandpass(3600.0f, 1.0f);
        v.filterAlpha = 0.02f;
        v.heelDecay = 0.0025f;
        break;
    }
    return v;
}

AudioVoice crackVoice(uint32_t seed) {
    AudioVoice v;
    v.kind = 6;
    v.dur = 0.2f;
    v.tap = Biquad::highpass(4500.0f, 0.7f);
    v.freq0 = 3200.0f;
    v.freq1 = 700.0f;
    v.aux = 1.0f;
    v.rng = seed | 1u;
    v.gainL = v.gainR = 0.5f;
    return v;
}

AudioVoice bodyFallVoice(uint32_t seed) {
    AudioVoice v;
    v.kind = 9;
    v.dur = 0.7f;
    v.body = Biquad::lowpass(170.0f, 0.8f);
    v.crunch = Biquad::bandpass(2600.0f, 1.2f);
    v.delay = 0.16f;
    v.grainDecay = 0.94f;
    v.rng = seed | 1u;
    v.gainL = v.gainR = 1.0f;
    return v;
}

AudioVoice distantBoom(float lp, float thump, float dur, uint32_t seed) {
    AudioVoice v;
    v.kind = 11;
    v.dur = dur;
    v.freq0 = lp;
    v.freq1 = thump;
    v.rng = seed | 1u;
    v.gainL = v.gainR = 0.5f;
    return v;
}

// Vectorpoint vs Humanoids: the robots and dogs are machines (metal hits, motors, no body falling).
static bool isMachine(const GameState& s, const Player& p) { return s.mode == GameMode::Strike && p.team == Team::CT; }

const char* weaponKey(WeaponId w) {
    switch (w) {
    case WeaponId::Glock18: return "glock18";
    case WeaponId::UspS: return "usps";
    case WeaponId::P250: return "p250";
    case WeaponId::Deagle: return "deagle";
    case WeaponId::Mac10: return "mac10";
    case WeaponId::Mp9: return "mp9";
    case WeaponId::Cv9k: return "mp9";
    case WeaponId::Nova: return "nova";
    case WeaponId::Galil: return "galil";
    case WeaponId::Famas: return "famas";
    case WeaponId::Ak47: return "ak47";
    case WeaponId::M4A4: return "m4a4";
    case WeaponId::Ar15: return "m4a4"; // same 5.56 report
    case WeaponId::M4A1S: return "m4a4"; // the Tactical M4: the M4's report, filtered as suppressed
    case WeaponId::SilverStrike: return "m4a4"; // Silver Strike Estoc: suppressed 5.56 carbine report
    case WeaponId::Awp: return "awp";
    // The custom AR-15 uses the second set of AR-15 recordings (shot_famas_*: an AR-15 pitched up a little, so it sounds
    // apart from the M4); the SCAR-20 (not in play) the AWP's heavy sniper report.
    case WeaponId::Sg553: return "famas";
    case WeaponId::Scar20: return "awp";
    case WeaponId::Knife: return "knife";
    default: return "other";
    }
}

const char* categoryKey(WeaponCategory c) {
    switch (c) {
    case WeaponCategory::Pistol: return "pistol";
    case WeaponCategory::SMG: return "smg";
    case WeaponCategory::Shotgun: return "shotgun";
    case WeaponCategory::Rifle: return "rifle";
    case WeaponCategory::Sniper: return "sniper";
    default: return "gun";
    }
}

float smoothRange(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
} // namespace

// ---------------------------------------------------------------------------------------------------------
// Device
// ---------------------------------------------------------------------------------------------------------

AudioEngine::AudioEngine() = default;
AudioEngine::~AudioEngine() { shutdown(); }

bool AudioEngine::init() {
    if (initialized_) return true;
    filesLoaded_ = bank_.loadDirectory(soundsDirectory());
    char msg[200];
    std::snprintf(msg, sizeof(msg), "Vectorpoint: %d sound files loaded from %s (%zu sounds)\n", filesLoaded_,
                  soundsDirectory().c_str(), bank_.size());
    OutputDebugStringA(msg);
    applyVolumes();

    impl_ = new Impl();
    impl_->wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    impl_->ready = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    impl_->running = true;
    impl_->thread = std::thread([this] { audioThread(); });
    WaitForSingleObject(impl_->ready, 2000);
    initialized_ = true;
    std::snprintf(msg, sizeof(msg), "Vectorpoint: audio output %s\n", backend());
    OutputDebugStringA(msg);
    return impl_->backend.load() > 0;
}

void AudioEngine::shutdown() {
    if (!impl_) return;
    impl_->running = false;
    SetEvent(impl_->wake);
    if (impl_->thread.joinable()) impl_->thread.join();
    writeCapture();
    CloseHandle(impl_->wake);
    CloseHandle(impl_->ready);
    delete impl_;
    impl_ = nullptr;
    initialized_ = false;
}

const char* AudioEngine::backend() const {
    if (!impl_) return "off";
    switch (impl_->backend.load()) {
    case 1: return "XAudio2";
    case 2: return "waveOut";
    case -1: return "no audio device";
    default: return "starting";
    }
}

void AudioEngine::audioThread() {
    HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    while (impl_->running) {
        int r = runXAudio2();
        if (r == 0) r = runWaveOut();
        if (r == 0) {
            impl_->backend = -1;
            SetEvent(impl_->ready);
            WaitForSingleObject(impl_->wake, 1000); // no device: try again shortly
        } else if (impl_->running) {
            Sleep(100); // the device went away (unplugged headphones): reopen on whatever is default now
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

int AudioEngine::runXAudio2() {
    IXAudio2* xa = nullptr;
    if (FAILED(XAudio2Create(&xa, 0, XAUDIO2_DEFAULT_PROCESSOR)) || !xa) return 0;
    EngineCallback ecb;
    ecb.critical = &impl_->critical;
    ecb.ev = impl_->wake;
    impl_->critical = false;
    xa->RegisterForCallbacks(&ecb);
    IXAudio2MasteringVoice* master = nullptr;
    if (FAILED(xa->CreateMasteringVoice(&master, XAUDIO2_DEFAULT_CHANNELS, kAudioRate))) {
        xa->UnregisterForCallbacks(&ecb);
        xa->Release();
        return 0;
    }
    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    wf.nChannels = 2;
    wf.nSamplesPerSec = kAudioRate;
    wf.wBitsPerSample = 32;
    wf.nBlockAlign = 8;
    wf.nAvgBytesPerSec = kAudioRate * 8;
    VoiceCallback vcb;
    vcb.ev = impl_->wake;
    IXAudio2SourceVoice* src = nullptr;
    if (FAILED(xa->CreateSourceVoice(&src, &wf, 0, XAUDIO2_DEFAULT_FREQ_RATIO, &vcb))) {
        master->DestroyVoice();
        xa->UnregisterForCallbacks(&ecb);
        xa->Release();
        return 0;
    }
    std::vector<float> bufs[kBuffers];
    for (auto& b : bufs) b.assign(kBlockFrames * 2, 0.0f);
    src->Start(0);
    impl_->backend = 1;
    SetEvent(impl_->ready);

    int next = 0;
    while (impl_->running && !impl_->critical) {
        XAUDIO2_VOICE_STATE st{};
        src->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        int queued = static_cast<int>(st.BuffersQueued);
        bool ok = true;
        while (queued < kQueued) {
            mixer_.render(bufs[next].data(), kBlockFrames);
            captureBlock(bufs[next].data(), kBlockFrames);
            XAUDIO2_BUFFER b{};
            b.AudioBytes = kBlockFrames * 8;
            b.pAudioData = reinterpret_cast<const BYTE*>(bufs[next].data());
            if (FAILED(src->SubmitSourceBuffer(&b))) {
                ok = false;
                break;
            }
            next = (next + 1) % kBuffers;
            ++queued;
        }
        if (!ok) break;
        WaitForSingleObject(impl_->wake, 20);
    }
    src->Stop(0);
    src->FlushSourceBuffers();
    src->DestroyVoice();
    master->DestroyVoice();
    xa->UnregisterForCallbacks(&ecb);
    xa->StopEngine();
    xa->Release();
    return 1;
}

int AudioEngine::runWaveOut() {
    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 2;
    wf.nSamplesPerSec = kAudioRate;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = 4;
    wf.nAvgBytesPerSec = kAudioRate * 4;
    HWAVEOUT wo = nullptr;
    if (waveOutOpen(&wo, WAVE_MAPPER, &wf, reinterpret_cast<DWORD_PTR>(impl_->wake), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR)
        return 0;
    WAVEHDR hdr[kBuffers]{};
    std::vector<int16_t> pcm[kBuffers];
    std::vector<float> f(kBlockFrames * 2);
    for (int i = 0; i < kBuffers; ++i) {
        pcm[i].assign(kBlockFrames * 2, 0);
        hdr[i].lpData = reinterpret_cast<LPSTR>(pcm[i].data());
        hdr[i].dwBufferLength = kBlockFrames * 4;
        waveOutPrepareHeader(wo, &hdr[i], sizeof(WAVEHDR));
    }
    impl_->backend = 2;
    SetEvent(impl_->ready);
    while (impl_->running) {
        for (int i = 0; i < kBuffers; ++i) {
            if (hdr[i].dwFlags & WHDR_INQUEUE) continue;
            mixer_.render(f.data(), kBlockFrames);
            captureBlock(f.data(), kBlockFrames);
            for (int k = 0; k < kBlockFrames * 2; ++k) pcm[i][k] = static_cast<int16_t>(clampf(f[k], -1.0f, 1.0f) * 32000.0f);
            waveOutWrite(wo, &hdr[i], sizeof(WAVEHDR));
        }
        WaitForSingleObject(impl_->wake, 20);
    }
    waveOutReset(wo);
    for (int i = 0; i < kBuffers; ++i) waveOutUnprepareHeader(wo, &hdr[i], sizeof(WAVEHDR));
    waveOutClose(wo);
    return 1;
}

void AudioEngine::captureBlock(const float* stereo, int frames) {
    if (captureFrames_ == 0 || capture_.size() >= captureFrames_ * 2) return;
    capture_.insert(capture_.end(), stereo, stereo + static_cast<size_t>(frames) * 2);
}

void AudioEngine::writeCapture() {
    if (capturePath_.empty() || capture_.empty()) return;
    FILE* f = nullptr;
    if (fopen_s(&f, capturePath_.c_str(), "wb") != 0 || !f) return;
    auto put32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto put16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    uint32_t bytes = static_cast<uint32_t>(capture_.size() * sizeof(float));
    std::fwrite("RIFF", 1, 4, f);
    put32(36 + bytes);
    std::fwrite("WAVEfmt ", 1, 8, f);
    put32(16);
    put16(3); // IEEE float
    put16(2);
    put32(kAudioRate);
    put32(kAudioRate * 8);
    put16(8);
    put16(32);
    std::fwrite("data", 1, 4, f);
    put32(bytes);
    std::fwrite(capture_.data(), sizeof(float), capture_.size(), f);
    std::fclose(f);
    capture_.clear();
}

// ---------------------------------------------------------------------------------------------------------
// Volumes
// ---------------------------------------------------------------------------------------------------------

void AudioEngine::applyVolumes() { mixer_.setVolumes(master_, effects_, ui_, muted_); }
void AudioEngine::setMuted(bool m) {
    muted_ = m;
    applyVolumes();
}
void AudioEngine::setVolume(float v) {
    master_ = clampf(v, 0.0f, 1.0f);
    applyVolumes();
}
void AudioEngine::setEffectsVolume(float v) {
    effects_ = clampf(v, 0.0f, 1.0f);
    applyVolumes();
}
void AudioEngine::setUiVolume(float v) {
    ui_ = clampf(v, 0.0f, 1.0f);
    applyVolumes();
}

// ---------------------------------------------------------------------------------------------------------
// Emitting sounds
// ---------------------------------------------------------------------------------------------------------

float AudioEngine::rand01() {
    rng_ = rng_ * 1664525u + 1013904223u;
    return static_cast<float>((rng_ >> 8) & 0xFFFF) / 65535.0f;
}

void AudioEngine::updateAmbience(const Player* listener, float dt) {
    const GameMap& map = getGameMap();
    std::vector<MapSound> em = map.sounds;
    for (const MapProp& p : map.props) {
        const PropModelDef* d = propModelOf(p);
        if (!d) continue;
        if (d->category == "Nature") em.push_back({AmbientKind::Birds, {p.x, p.y + 4.0f, p.z}, 22.0f, 0.7f});
        else if (d->lamp) em.push_back({AmbientKind::Hum, {p.x, p.y + 3.0f, p.z}, 6.0f, 0.5f});
    }
    const std::string key = map.name + "#" + std::to_string(em.size());
    if (key != ambKey_) {
        ambKey_ = key;
        ambTimer_.assign(em.size(), 0.0f);
        bedTimer_[0] = bedTimer_[1] = 0.0f;
    }
    static const char* clipName[] = {"amb_traffic", "amb_birds", "amb_wind", "amb_train", "amb_hum"};
    static const float kindGain[] = {1.0f, 0.8f, 0.7f, 1.1f, 0.7f};
    auto clipSeconds = [](const SoundClip* c) { return c ? c->frames() / static_cast<float>(c->rate) : 0.0f; };
    for (float& t : ambTimer_) t -= dt;
    if (!listener) return;
    const Vec3 ear = playerEyePos(*listener);
    // The nearest few of each kind in range play; the others wait to start when they are reached.
    int playing[static_cast<int>(AmbientKind::Count)] = {};
    std::vector<int> order(em.size());
    for (size_t i = 0; i < em.size(); ++i) order[i] = static_cast<int>(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return lengthSq(em[a].pos - ear) < lengthSq(em[b].pos - ear); });
    for (int i : order) {
        const MapSound& s = em[i];
        const int k = static_cast<int>(s.kind);
        const bool inRange = lengthSq(s.pos - ear) < s.radius * s.radius;
        if (!inRange || playing[k] >= (s.kind == AmbientKind::Birds ? 3 : 2)) {
            if (!inRange) ambTimer_[i] = std::min(ambTimer_[i], 0.0f);
            continue;
        }
        ++playing[k];
        if (ambTimer_[i] > 0.0f) continue;
        const SoundClip* c = bank_.pick(clipName[k], rng_);
        if (!c) continue;
        VoiceDesc d;
        d.clip = c;
        d.gain = s.volume * kindGain[k];
        d.pitch = 0.94f + 0.12f * std::fmod(i * 0.6180339f, 1.0f); // emitters of a kind not in step
        d.refDist = std::max(1.5f, s.radius * 0.3f);
        d.priority = 0;
        d.reverbSend = 0.1f;
        emitAt(d, s.pos, listener, s.radius, kOcclude);
        ambTimer_[i] = clipSeconds(c) / d.pitch - 0.05f;
    }
    // Beds heard everywhere: traffic in a town (roads, except downtown where car sounds are disabled), wind outdoors.
    bool roads = false;
    for (const MapBox& b : map.boxes) roads |= b.mat == SurfaceMat::Asphalt;
    const bool outdoor = map.visualModel.empty();
    const bool want[2] = {roads && map.name != "vp_downtown", outdoor && map.ground != SurfaceMat::DevFloor};
    static const char* bedClip[2] = {"amb_traffic", "amb_wind"};
    static const float bedGain[2] = {0.22f, 0.30f};
    for (int b = 0; b < 2; ++b) {
        bedTimer_[b] -= dt;
        if (!want[b] || bedTimer_[b] > 0.0f) continue;
        const SoundClip* c = bank_.pick(bedClip[b], rng_);
        if (!c) continue;
        VoiceDesc d;
        d.clip = c;
        d.gain = bedGain[b];
        d.priority = 0;
        d.reverbSend = 0.05f;
        emitGlobal(d);
        bedTimer_[b] = clipSeconds(c) - 0.05f;
    }

    // Dynamic Weather audio bed (Rain patter / Sandstorm wind howl / Mist breeze) with smooth indoor roof muffling + rolling thunder.
    static const std::vector<PlayerHitbox> kNone;
    bool underRoof = false;
    if (listener) {
        RayHit up = raycastWorld(map, ear + Vec3{0.0f, 0.25f, 0.0f}, {0.0f, 1.0f, 0.0f}, 28.0f, kNone, -1);
        underRoof = up.hit;
    }
    const float targetMuffle = underRoof ? 1.0f : 0.0f;
    indoorMuffle_ += (targetMuffle - indoorMuffle_) * std::min(1.0f, dt * 4.5f);
    weatherBedTimer_ -= dt;
    if (weather_ >= 1 && weather_ <= 3 && weatherBedTimer_ <= 0.0f) {
        VoiceDesc wd;
        const uint32_t seed = rng_ ^ static_cast<uint32_t>(ear.x * 131.0f + ear.z * 257.0f);
        rand01();
        if (weather_ == 1) {
            wd.synth = weatherVoice(0, 2.4f, indoorMuffle_, seed, 0.16f);
            wd.gain = 0.16f;
            weatherBedTimer_ = 1.65f; // 0.75 s seamless crossfade overlap
        } else if (weather_ == 2) {
            wd.synth = weatherVoice(1, 2.8f, indoorMuffle_, seed, 0.18f);
            wd.gain = 0.18f;
            weatherBedTimer_ = 1.95f;
        } else {
            wd.synth = weatherVoice(1, 3.0f, std::max(0.55f, indoorMuffle_), seed, 0.07f);
            wd.gain = 0.07f;
            weatherBedTimer_ = 2.15f;
        }
        wd.priority = 0;
        wd.duckable = true;
        wd.reverbSend = underRoof ? 0.28f : 0.06f;
        emitGlobal(wd);
    }
    if (pendingThunderDelay_ >= 0.0f) {
        pendingThunderDelay_ -= dt;
        if (pendingThunderDelay_ <= 0.0f) {
            pendingThunderDelay_ = -1.0f;
            VoiceDesc td;
            td.synth = weatherVoice(2, 4.4f, indoorMuffle_ * 0.55f, rng_, 0.36f * pendingThunderPower_);
            rand01();
            td.gain = 0.36f * pendingThunderPower_;
            td.priority = 2;
            td.reverbSend = 0.35f;
            emitGlobal(td);
        }
    }
}

void AudioEngine::triggerThunder(float delaySec, float intensity) {
    if (weather_ != 1) return;
    pendingThunderDelay_ = std::max(0.15f, delaySec);
    pendingThunderPower_ = clampf(intensity, 0.35f, 1.15f);
}

void AudioEngine::triggerShellClink(const Vec3& pos, int surface, bool shotgun, const Player* listener) {
    if (!initialized_ || !listener) return;
    VoiceDesc d;
    d.synth = shellClinkVoice(surface, shotgun, rng_ = rng_ * 1664525u + 1013904223u, 1.0f);
    d.gain = shotgun ? 0.24f : (surface == SurfDirt ? 0.14f : 0.20f);
    d.priority = 0;
    d.reverbSend = 0.14f;
    d.refDist = 1.6f;
    emitAt(d, pos, listener, 12.0f, kOcclude);
}

VoiceDesc AudioEngine::sound(std::initializer_list<std::string> names, const AudioVoice& synth, float clipGain, float synthGain) {
    VoiceDesc d;
    if (const SoundClip* c = bank_.pick(names, rng_)) {
        d.clip = c;
        d.gain = clipGain;
        d.pitch = 0.96f + 0.08f * rand01(); // no two shots or steps exactly alike
    } else {
        d.synth = synth;
        d.gain = synthGain;
    }
    return d;
}

void AudioEngine::emitGlobal(VoiceDesc d, AudioBus bus) {
    d.spatial = false;
    d.bus = bus;
    mixer_.play(d);
}

bool AudioEngine::emitAt(VoiceDesc d, const Vec3& pos, const Player* listener, float maxDist, int flags) {
    if (!listener) {
        d.spatial = false;
        mixer_.play(d);
        return true;
    }
    Vec3 eye = playerEyePos(*listener);
    float dist = length(pos - eye);
    if (dist > maxDist) return false;
    d.spatial = true;
    d.pos = pos;
    d.maxDist = maxDist;
    if (flags & kOcclude) {
        const WallTransmission wt = soundTransmission(getGameMap(), eye, pos);
        d.occlusion = wt.occlusion;
        d.occLowGain = wt.lowGain;
        d.occCutoffHz = wt.highCutHz;
    }
    if ((flags & kSoundSpeed) && dist > 6.0f) d.startDelay += dist / 343.0f; // far sounds arrive late
    mixer_.play(d);
    return true;
}

void AudioEngine::emitFootstep(const Player& p, const Player* listener, bool left, float intensity, bool landing) {
    bool self = listener && p.id == listener->id;
    float dist = (self || !listener) ? 0.0f : length(p.pos - listener->pos);
    if (!self && listener && dist > (intensity < 0.5f && !landing ? 14.0f : 36.0f)) return; // walking carries less far
    // Far steps lose their crisp click and grit first, leaving the dull thump.
    float closeness = self ? 1.0f : clampf(1.0f - dist / 30.0f, 0.2f, 1.0f);
    bool running = intensity > 0.5f && !landing;
    int surf = surfaceUnderFeet(getGameMap(), p.pos);

    AudioVoice v;
    v.kind = 5;
    v.variant = surf;
    v.dur = landing ? 0.34f : 0.26f;
    float pitch = (0.9f + 0.2f * rand01()) * (left ? 0.97f : 1.03f);
    v.body = Biquad::lowpass((landing ? 130.0f : 190.0f) * pitch, 0.8f);
    v.tap = Biquad::bandpass((landing ? 300.0f : 420.0f) * pitch, 1.6f);
    v.crunch = Biquad::bandpass((1700.0f + 900.0f * rand01()) * (0.55f + 0.45f * closeness), 0.9f);
    v.scuff = Biquad::bandpass((650.0f + 300.0f * rand01()) * (0.7f + 0.3f * closeness), 1.1f);
    v.kitBand = Biquad::bandpass(4200.0f + 1500.0f * rand01(), 2.5f);
    v.freq0 = landing ? 13.0f : 8.5f;                                      // thud + heel tap
    v.freq1 = (0.45f + 0.25f * rand01()) * (0.25f + 0.75f * closeness);    // grit
    v.filterAlpha = landing ? 0.020f : (running ? 0.011f + 0.006f * rand01() : 0.006f + 0.003f * rand01());
    v.grainDecay = 0.935f + 0.02f * rand01();
    v.aux = (0.6f + 0.4f * rand01()) * (landing ? 1.2f : 1.0f);
    v.aux2 = running ? (0.4f + 0.6f * rand01()) * closeness : (landing ? 0.8f * closeness : 0.0f);
    v.delay = landing ? 0.020f + 0.010f * rand01() : (running ? 0.030f + 0.015f * rand01() : 0.055f + 0.025f * rand01());
    v.heelDecay = landing ? 0.045f : (running ? 0.026f : 0.032f);
    v.ballDecay = running ? 0.045f : 0.065f;
    v.rng = rng_ ^ static_cast<uint32_t>(p.id * 2654435761u);
    rand01();
    // What the boot lands on.
    switch (surf) {
    case SurfMetal: // a ringing deck plate, little grit
        v.tap = Biquad::bandpass(700.0f * pitch, 2.2f);
        v.ringF = 950.0f + 250.0f * rand01();
        v.ringDecay = 0.07f;
        v.ringGain = 0.22f * closeness;
        v.freq1 *= 0.35f;
        break;
    case SurfWood: // hollow crate or boards
        v.body = Biquad::lowpass(150.0f * pitch, 1.0f);
        v.tap = Biquad::bandpass(260.0f * pitch, 2.8f);
        v.ringF = 190.0f * pitch;
        v.ringDecay = 0.035f;
        v.ringGain = 0.25f;
        v.freq1 *= 0.3f;
        break;
    case SurfDirt: // sand: soft thud, lots of crunch
        v.crunch = Biquad::bandpass((1100.0f + 500.0f * rand01()) * (0.6f + 0.4f * closeness), 0.8f);
        v.freq1 *= 1.5f;
        v.filterAlpha *= 1.6f;
        v.freq0 *= 0.8f;
        break;
    case SurfTile: // hard, clicky heel
        v.tap = Biquad::bandpass(900.0f * pitch, 2.0f);
        v.freq0 *= 1.1f;
        v.freq1 *= 0.45f;
        break;
    default: break;
    }
    float g = (self ? 0.26f : 0.40f) * intensity * (landing ? 1.1f : 1.0f);
    v.gainL = v.gainR = g;
    const std::string sn = soundSurfaceName(surf);
    VoiceDesc d = landing ? sound({"land_" + sn, "land", "step_" + sn, "step"}, v, 0.0f, 1.0f)
                          : sound({"step_" + sn, "step"}, v, 0.0f, 1.0f);
    if (d.clip) d.gain = (self ? 0.19f : 0.3f) * intensity; // normalised recordings sit near the synthesized level
    d.reverbSend = 0.12f;
    d.refDist = 6.0f;
    d.priority = self ? 2 : 1;
    auto send = [&](VoiceDesc vd) {
        if (self) {
            vd.panL = left ? 1.12f : 0.88f;
            vd.panR = left ? 0.88f : 1.12f;
            emitGlobal(vd);
        } else {
            emitAt(vd, p.pos + Vec3{0.0f, 0.25f, 0.0f}, listener, 36.0f, kOcclude);
        }
    };
    send(d);
    if (landing && !d.clip) { // the second foot follows a beat later
        v.t = -0.022f;
        v.body = Biquad::lowpass(135.0f, 0.9f);
        v.rng ^= 0x5bd1e995u;
        d.synth = v;
        send(d);
    }
    // Wet puddle footstep splash when stepping outdoors during Rain & Puddles.
    if (weather_ == 1) {
        static const std::vector<PlayerHitbox> kNone;
        RayHit roof = raycastWorld(getGameMap(), p.pos + Vec3{0.0f, 1.2f, 0.0f}, {0.0f, 1.0f, 0.0f}, 28.0f, kNone, -1);
        if (!roof.hit) {
            VoiceDesc sp;
            const float splashGain = (landing ? 0.24f : (running ? 0.16f : 0.09f)) * closeness;
            sp.synth = weatherVoice(3, landing ? 0.22f : 0.16f, 0.0f, rng_, splashGain);
            rand01();
            sp.gain = splashGain;
            sp.priority = 1;
            sp.reverbSend = 0.10f;
            send(sp);
        }
    }
}

void AudioEngine::emitRobotStep(const Player& p, const Player* listener, float intensity) {
    if (!listener || p.id == listener->id) return;
    const float dist = length(p.pos - listener->pos);
    if (dist > 30.0f) return;
    const float r = rand01();
    VoiceDesc d;
    // A humanoid's foot: a heavy clank with a thump; a dog's: a light, high tick.
    d.synth = p.dog ? clankVoice(1, 0.0f, 1500.0f + 300.0f * r, 0.025f, 0.25f, 0.0f, rng_, 0.22f * intensity)
                    : clankVoice(2, 0.035f, 520.0f + 120.0f * r, 0.05f, 1.0f, 0.5f, rng_, 0.32f * intensity);
    rand01();
    d.reverbSend = 0.15f;
    d.refDist = 5.0f;
    d.priority = 1;
    emitAt(d, p.pos + Vec3{0.0f, 0.2f, 0.0f}, listener, 30.0f, kOcclude);
    // ... and the joint's motor driving the next step.
    VoiceDesc w;
    const float f = p.dog ? 520.0f + 80.0f * r : 300.0f + 60.0f * r;
    w.synth = servoVoice(0, p.dog ? 0.09f : 0.16f, f, f * 1.35f, 0.0f, rng_ ^ 0x9e3779b9u, (p.dog ? 0.05f : 0.06f) * intensity);
    w.reverbSend = 0.1f;
    w.refDist = 3.0f;
    w.priority = 1;
    emitAt(w, p.pos + Vec3{0.0f, p.dog ? 0.4f : 0.9f, 0.0f}, listener, 18.0f, kOcclude);
}

void AudioEngine::emitReload(const Player& p, WeaponId w, const Player* listener, bool self) {
    const WeaponSpec& spec = getWeaponSpec(w);
    if (spec.magSize <= 0) return;
    float rt = std::max(0.3f, p.reloadLeft);
    const std::string wk = weaponKey(w), ck = categoryKey(spec.category);
    const int tag = kReloadTag + p.id;
    const float sg = self ? 0.30f : 0.40f;
    const float cg = self ? 1.0f : 1.3f; // recordings: other players' reloads a little louder (they are further away)
    auto stage = [&](VoiceDesc d, float at) {
        d.startDelay = at;
        d.tag = tag;
        d.reverbSend = 0.15f;
        d.priority = 2;
        if (self) {
            emitGlobal(d);
        } else {
            d.refDist = 3.0f;
            emitAt(d, playerEyePos(p) - Vec3{0.0f, 0.3f, 0.0f}, listener, 16.0f, kOcclude);
        }
    };
    if (spec.shellReload) {
        stage(sound({"reload_shell_" + wk, "reload_shell"}, click(1500.0f, 520.0f, 0.7f, 0.05f, 0.7f, rng_), 0.35f * cg, sg), rt * 0.45f);
        return;
    }
    if (bank_.has("reload_" + wk)) { // one recording of the whole reload
        stage(sound({"reload_" + wk}, AudioVoice{}, 0.4f * cg, 0.0f), 0.0f);
        return;
    }
    const bool pistol = spec.category == WeaponCategory::Pistol;
    const bool sniper = spec.category == WeaponCategory::Sniper;
    // Frame-synchronized with rifleReload / pistolReload choreography: mag release/pull (~14%),
    // firm mag-well seat click (65% pistol / 71% rifle), and bolt-catch slap / slide rack on dry reloads (~80%).
    stage(sound({"reload_magout_" + wk, "reload_magout_" + ck, "reload_magout"},
                click(pistol ? 2100.0f : 1700.0f, pistol ? 800.0f : 600.0f, 0.0f, 0.0f, 1.0f, rng_, 0.1f), 0.6f * cg, sg),
          rt * (pistol ? 0.09f : 0.14f));
    stage(sound({"reload_magin_" + wk, "reload_magin_" + ck, "reload_magin"},
                click(pistol ? 1750.0f : 1380.0f, pistol ? 680.0f : 470.0f, 0.85f, 0.032f, 0.42f, rng_ + 1u, 0.1f), 0.55f * cg, sg * 1.15f),
          rt * (pistol ? 0.65f : 0.71f));
    if (p.dryReload) {
        stage(sound({"reload_bolt_" + wk, "reload_bolt_" + ck, "reload_bolt"},
                    click(sniper ? 1850.0f : (pistol ? 2650.0f : 2150.0f), sniper ? 680.0f : (pistol ? 1120.0f : 820.0f), 0.92f,
                          sniper ? 0.11f : (pistol ? 0.048f : 0.065f), 0.32f, rng_ + 2u, 0.1f),
                    0.34f * cg, sg * 1.20f),
              rt * (pistol ? 0.77f : 0.80f));
    }
}

void AudioEngine::emitDraw(WeaponId w) {
    if (w == WeaponId::None || w == WeaponId::C4) return;
    if (w == WeaponId::Knife) {
        emitGlobal(sound({"draw_knife"}, click(4200.0f, 2600.0f, 0.0f, 0.0f, 1.0f, rng_, 0.18f), 0.3f, 0.18f));
    } else if (isGrenadeWeapon(w)) {
        emitGlobal(sound({"draw_grenade"}, click(2200.0f, 900.0f, 0.0f, 0.0f, 0.3f, rng_), 0.3f, 0.12f));
    } else {
        const char* ck = categoryKey(getWeaponSpec(w).category);
        emitGlobal(sound({std::string("draw_") + ck, "draw"}, click(1900.0f, 700.0f, 0.7f, 0.08f, 0.5f, rng_, 0.1f), 0.45f, 0.24f));
    }
}

void AudioEngine::pushEvents(const GameState& state, const Player* listener) {
    const GameMap& map = getGameMap();
    impactsThisTick_ = 0;
    const Vec3 eye = listener ? playerEyePos(*listener) : Vec3{};
    for (const auto& ev : state.events) {
        const bool mine = listener && ev.sourceId == listener->id;
        switch (ev.kind) {
        case SimEventKind::Shot: {
            const WeaponSpec& spec = getWeaponSpec(ev.weapon);
            const bool silenced = ev.flag;
            const bool awp = spec.category == WeaponCategory::Sniper;
            const std::string wk = weaponKey(ev.weapon), ck = categoryKey(spec.category);
            AudioVoice v;
            v.kind = 2;
            v.dur = awp ? 0.42f : (silenced ? 0.09f : 0.16f);
            v.freq0 = awp ? 110.0f : (ev.weapon == WeaponId::Ak47 ? 175.0f : (ev.weapon == WeaponId::Deagle ? 210.0f : 260.0f));
            v.freq1 = 45.0f;
            v.filterAlpha = silenced ? 0.25f : (awp ? 0.22f : 0.55f);
            v.tap = Biquad::bandpass(silenced ? 1600.0f : 2400.0f + 600.0f * rand01(), 1.5f);
            float vol = mine ? 0.55f : 0.42f;
            if (silenced) vol *= 0.38f;
            v.gainL = v.gainR = vol;
            v.rng = static_cast<uint32_t>(ev.sourceId * 977 + static_cast<int>(state.time * 1000.0f));
            // A silenced gun only uses its own recording: a generic one would be an unsuppressed shot.
            const float shotGain = mine ? 0.85f : 1.0f;
            VoiceDesc d = silenced ? sound({"shot_" + wk}, v, shotGain, 1.0f) : sound({"shot_" + wk, "shot_" + ck, "shot"}, v, shotGain, 1.0f);
            d.reverbSend = silenced ? 0.12f : 0.45f;
            d.priority = 3;
            if (mine || !listener) {
                emitGlobal(d);
                // Outdoor urban gunfire slapback echo tail (open plazas/streets; naturally attenuated indoors or suppressed).
                if (!silenced && indoorMuffle_ < 0.65f && spec.category != WeaponCategory::Melee) {
                    const float openScale = (1.0f - indoorMuffle_) * (awp ? 0.55f : (spec.category == WeaponCategory::Pistol ? 0.24f : 0.38f));
                    VoiceDesc echo;
                    echo.synth = tacticalVoice(3, v.rng ^ 0xEC40u, openScale);
                    echo.reverbSend = 0.45f;
                    echo.priority = 1;
                    emitGlobal(echo);
                }
                // Delayed metallic brass shell-casing clink hitting the floor (~0.45 s after shot; bolt-action after cycle).
                if (listener && spec.category != WeaponCategory::Melee && !isGrenadeWeapon(ev.weapon)) {
                    const float shDelay = (spec.category == WeaponCategory::Sniper && spec.cycleTime > 0.5f)
                                              ? (spec.cycleTime * 0.45f + 0.24f)
                                              : (0.42f + rand01() * 0.14f);
                    const float pitchHz = spec.category == WeaponCategory::Sniper ? 3800.0f
                                        : spec.category == WeaponCategory::Pistol ? 5600.0f
                                                                                  : 4700.0f;
                    const uint32_t cSeed = v.rng ^ 0xB4A55u;
                    AudioVoice cl = clankVoice(2, 0.085f + rand01() * 0.04f, pitchHz + rand01() * 750.0f,
                                               0.020f, 0.04f, 0.28f, cSeed, 0.11f);
                    VoiceDesc cd = sound({"shell_clink"}, cl, 0.25f, 0.85f);
                    cd.startDelay = shDelay;
                    cd.reverbSend = 0.22f;
                    cd.priority = 0;
                    emitGlobal(cd);
                }
                break;
            }
            const float dist = length(ev.pos - eye);
            const float farMix = smoothRange(14.0f, 45.0f, dist);
            d.refDist = silenced ? 3.0f : 7.0f;
            d.gain *= 1.0f - 0.55f * farMix;
            emitAt(d, ev.pos, listener, silenced ? 40.0f : 120.0f, kOcclude | kSoundSpeed);
            // One distant report per shooter every 0.15 s: under automatic fire the echoes run together anyway,
            // and each layer rings for a second.
            const int sid = ev.sourceId;
            const bool distantFree = sid < 0 || sid >= kMaxTracked || state.time - lastDistantShot_[sid] >= 0.15f ||
                                     state.time < lastDistantShot_[sid];
            if (!silenced && dist > 12.0f && distantFree) {
                if (sid >= 0 && sid < kMaxTracked) lastDistantShot_[sid] = state.time;
                // Far away a gunshot is mostly a dull boom and its echoes off the buildings.
                AudioVoice b = distantBoom(awp ? 480.0f : (spec.category == WeaponCategory::Pistol ? 820.0f : 650.0f),
                                           awp ? 45.0f : 58.0f, 1.0f, v.rng ^ 0x51EDu);
                VoiceDesc fd = sound({"shot_distant_" + ck, "shot_distant"}, b, 0.3f, 0.18f);
                fd.gain *= farMix;
                fd.refDist = 25.0f;
                fd.reverbSend = 0.6f;
                fd.priority = 2;
                emitAt(fd, ev.pos, listener, 160.0f, kOcclude | kSoundSpeed);
            }
            // A round passing close by cracks past your head (before the shot itself arrives).
            if (listener->alive && spec.category != WeaponCategory::Shotgun) {
                Vec3 ab = ev.endPos - ev.pos;
                float l2 = dot(ab, ab);
                if (l2 > 1.0f) {
                    float tt = clampf(dot(eye - ev.pos, ab) / l2, 0.0f, 1.0f);
                    Vec3 c = ev.pos + ab * tt;
                    float r = length(eye - c);
                    if (tt > 0.02f && tt < 0.995f && r < 3.5f && dist > 6.0f) {
                        VoiceDesc cd = sound({"bullet_crack", "bullet_whizz"}, crackVoice(v.rng ^ 0xC3ACu), 0.6f, 1.0f);
                        float k = 1.0f - r / 3.5f;
                        cd.gain *= 0.25f + 0.75f * k * k;
                        cd.refDist = 1.5f;
                        cd.reverbSend = 0.1f;
                        cd.priority = 3;
                        emitAt(cd, c, listener, 12.0f, 0);
                    }
                }
            }
            break;
        }
        case SimEventKind::BulletImpact: {
            if (!listener || impactsThisTick_ >= 6) break;
            if (!ev.flag && ev.mat == static_cast<uint8_t>(SurfaceMat::Glass)) {
                // Realistic 3-phase glass shatter:
                //   1) Immediate explosive plate-glass crack + crystal plate modes at the window
                //   2) Staggered mid-air cascading shard collisions along the blast vector
                //   3) Delayed floor-landing shard tinkles & skitter on the ground beyond the window!
                const uint32_t gSeed = rng_ ^ static_cast<uint32_t>(state.time * 4093.0f + ev.pos.x * 97.0f + ev.pos.z * 131.0f);
                const Vec3 blastDir = (length(ev.dir) > 0.05f) ? normalize(ev.dir) : (ev.endPos * -1.0f);
                {
                    VoiceDesc crack;
                    crack.synth = glassShatterVoice(0, gSeed, 0.88f);
                    crack.refDist = 5.5f;
                    crack.reverbSend = 0.42f;
                    crack.priority = 5;
                    emitAt(crack, ev.pos, listener, 52.0f, kOcclude | kSoundSpeed);
                }
                for (int k = 0; k < 2; ++k) {
                    VoiceDesc casc;
                    casc.synth = glassShatterVoice(1, gSeed ^ static_cast<uint32_t>(0x9E3779B9u * (k + 1)), k == 0 ? 0.62f : 0.44f);
                    casc.startDelay = 0.032f + k * 0.068f;
                    casc.refDist = 4.2f;
                    casc.reverbSend = 0.38f;
                    casc.priority = 4;
                    emitAt(casc, ev.pos + blastDir * (0.45f + k * 0.55f), listener, 44.0f, kOcclude | kSoundSpeed);
                }
                const Vec3 landPt = ev.pos + blastDir * 1.45f;
                const float landY = sampleSupportY(map, landPt.x, landPt.z, 0.25f, ev.pos.y + 0.1f);
                for (int k = 0; k < 2; ++k) {
                    VoiceDesc tink;
                    tink.synth = glassShatterVoice(2, gSeed ^ static_cast<uint32_t>(0x85EBCA6Bu * (k + 1)), k == 0 ? 0.46f : 0.30f);
                    tink.startDelay = 0.27f + k * 0.19f + rand01() * 0.04f;
                    tink.refDist = 3.2f;
                    tink.reverbSend = 0.32f;
                    tink.priority = 3;
                    emitAt(tink, {landPt.x + blastDir.x * (0.4f * k), landY + 0.05f, landPt.z + blastDir.z * (0.4f * k)},
                           listener, 34.0f, kOcclude | kSoundSpeed);
                }
                ++impactsThisTick_;
                break;
            }
            if (!ev.flag && ev.flag2) {
                // Grazing metallic/stone ricochet zing: sharp downward Doppler pitch sweep.
                VoiceDesc zing;
                float fStart = 2600.0f + rand01() * 900.0f;
                zing.synth = tone(0.19f, fStart, fStart * 0.34f, 0.26f);
                zing.refDist = 4.5f;
                zing.reverbSend = 0.42f;
                emitAt(zing, ev.pos + ev.endPos * 0.08f, listener, 45.0f, kOcclude | kSoundSpeed);
            }
            int surf;
            const Player* struck = ev.flag ? findPlayer(state, ev.targetId) : nullptr;
            if (struck && isMachine(state, *struck)) surf = SurfMetal; // armour plate, not flesh
            else if (ev.flag) surf = SurfFlesh;
            else if (ev.pos.y < 0.03f && ev.endPos.y > 0.9f) surf = soundSurfaceOf(map.ground);
            else surf = soundSurfaceOf(static_cast<SurfaceMat>(ev.mat));
            VoiceDesc d = sound({std::string("impact_") + soundSurfaceName(surf), "impact"},
                                impactVoice(surf, rng_ ^ static_cast<uint32_t>(state.time * 7919.0f), rand01()),
                                (ev.weapon == WeaponId::Knife && ev.flag) ? 0.65f : 0.45f,
                                (ev.weapon == WeaponId::Knife && ev.flag) ? 0.80f : 0.55f);
            d.refDist = 2.5f;
            d.reverbSend = 0.3f;
            if (emitAt(d, ev.pos + ev.endPos * 0.06f, listener, 32.0f, kOcclude | kSoundSpeed)) ++impactsThisTick_;
            if (ev.weapon == WeaponId::Knife && ev.flag && mine) {
                // Visceral melee stab crunch layer so connecting a knife hit feels unmistakable.
                VoiceDesc stab;
                stab.synth = noiseBurst(ev.scalar > 1.4f ? 0.11f : 0.075f, 340.0f, 140.0f, 0.34f, 0.20f);
                emitGlobal(stab);
            }
            break;
        }
        case SimEventKind::DryFire:
            if (mine) emitGlobal(sound({"dryfire"}, click(2600.0f, 900.0f, 0.0f, 0.0f, 0.0f, rng_), 0.15f, 0.22f));
            break;
        case SimEventKind::KnifeSwing: {
            VoiceDesc d = sound({"knife_swing"}, whoosh(ev.flag ? 0.26f : 0.18f, 900.0f, 3200.0f, rng_), 0.2f, 0.32f);
            if (mine) {
                emitGlobal(d);
            } else if (const Player* src = findPlayer(state, ev.sourceId)) {
                d.refDist = 2.0f;
                emitAt(d, playerEyePos(*src), listener, 10.0f, kOcclude);
            }
            break;
        }
        case SimEventKind::HitConfirm: {
            float f = ev.flag ? 1760.0f : 1120.0f;
            emitGlobal(sound({ev.flag ? "headshot_marker" : "hit_marker", "hit_marker"}, tone(ev.flag2 ? 0.09f : 0.055f, f, f * 0.92f, 0.22f),
                             0.5f, 1.0f),
                       AudioBus::Ui);
            if (ev.flag) {
                // Crisp metallic helmet-dink harmonic layer for unmistakable headshot crunch.
                VoiceDesc dink;
                dink.synth = tone(0.075f, 2640.0f, 1920.0f, 0.16f);
                emitGlobal(dink, AudioBus::Ui);
            }
            if (ev.mat == 1) {
                // Distinct Kevlar body armor absorption thud.
                VoiceDesc arm;
                arm.synth = tacticalVoice(0, rng_ ^ 0xA401u, 0.26f);
                emitGlobal(arm, AudioBus::Ui);
            } else if (ev.mat >= 2) {
                // Iconic ceramic armor plate shatter crack!
                VoiceDesc brk;
                brk.synth = tacticalVoice(1, rng_ ^ 0xA402u, 0.34f);
                emitGlobal(brk, AudioBus::Ui);
            }
            if (ev.flag2) {
                // Tactile kill-confirm sub-bass punch + crystalline harmonic.
                VoiceDesc kc;
                kc.synth = tacticalVoice(2, rng_ ^ 0xF141u, 0.30f);
                emitGlobal(kc, AudioBus::Ui);
            }
            break;
        }
        case SimEventKind::PlayerHurt:
            emitGlobal(sound({"hurt"}, noiseBurst(0.12f, 180.0f, 80.0f, 0.25f, 0.25f), 0.5f, 1.0f));
            break;
        case SimEventKind::PlayerKill: {
            const Player* victim = findPlayer(state, ev.targetId);
            if (!victim) break;
            if (isMachine(state, *victim)) {
                // A robot shuts down: its motors whine away with a crackle of arcing, then it clatters to the floor.
                const Vec3 at = victim->pos + Vec3{0.0f, victim->dog ? 0.5f : 1.1f, 0.0f};
                VoiceDesc w;
                w.synth = servoVoice(2, 1.4f, victim->dog ? 900.0f : 640.0f, 45.0f, 0.004f, rng_ ^ static_cast<uint32_t>(ev.targetId * 977),
                                     0.32f);
                w.refDist = 4.0f;
                w.reverbSend = 0.3f;
                w.priority = 2;
                emitAt(w, at, listener, 36.0f, kOcclude);
                VoiceDesc c;
                c.synth = victim->dog ? clankVoice(4, 0.06f, 1050.0f, 0.06f, 0.6f, 1.0f, rng_ ^ 0x51ed27u, 0.38f)
                                      : clankVoice(5, 0.08f, 640.0f, 0.1f, 1.2f, 1.0f, rng_ ^ 0x51ed27u, 0.42f);
                c.startDelay = victim->dog ? 0.25f : 0.35f;
                c.refDist = 4.0f;
                c.reverbSend = 0.3f;
                c.priority = 2;
                emitAt(c, victim->pos + Vec3{0.0f, 0.3f, 0.0f}, listener, 36.0f, kOcclude);
                break;
            }
            VoiceDesc d = sound({"body_fall"}, bodyFallVoice(rng_ ^ static_cast<uint32_t>(ev.targetId * 131)), 0.5f, 0.35f);
            d.startDelay = 0.32f; // the body takes a moment to hit the floor
            d.refDist = 4.0f;
            d.reverbSend = 0.25f;
            if (listener && victim->id == listener->id) emitGlobal(d);
            else emitAt(d, victim->pos + Vec3{0.0f, 0.3f, 0.0f}, listener, 30.0f, kOcclude);
            break;
        }
        case SimEventKind::GrenadeThrow: {
            VoiceDesc d = ev.flag ? VoiceDesc{nullptr, tacticalVoice(6, rng_ ^ 0xF1A2u, 0.32f), 1.0f}
                                  : sound({"grenade_throw"}, whoosh(0.3f, 380.0f, 1700.0f, rng_), 0.25f, 0.3f);
            if (mine) {
                emitGlobal(d);
            } else {
                d.refDist = 3.0f;
                emitAt(d, ev.pos, listener, 20.0f, kOcclude);
            }
            break;
        }
        case SimEventKind::GrenadeBounce: {
            AudioVoice b = impactVoice(SurfMetal, rng_, rand01());
            b.dur = 0.18f;
            b.ringDecay = 0.035f;
            b.ringF = 2300.0f + 500.0f * rand01();
            VoiceDesc d = sound({"grenade_bounce"}, b, 0.35f, 0.35f);
            d.refDist = 3.0f;
            emitAt(d, ev.pos + Vec3{0.0f, 0.1f, 0.0f}, listener, 28.0f, kOcclude);
            break;
        }
        case SimEventKind::HeExplode:
        case SimEventKind::BombExplode: {
            const bool big = ev.kind == SimEventKind::BombExplode;
            const Vec3 pos = ev.pos + Vec3{0.0f, 0.3f, 0.0f};
            AudioVoice v{3, 0.0f, big ? 1.4f : 0.58f, big ? 75.0f : 115.0f, 32.0f, big ? 0.85f : 0.65f, big ? 0.85f : 0.65f, 0.14f};
            VoiceDesc d = sound({big ? "explosion_c4" : "explosion_he", "explosion"}, v, 1.0f, 1.0f);
            d.refDist = big ? 20.0f : 8.0f;
            d.reverbSend = 0.5f;
            d.priority = 4;
            d.duckTrigger = big ? 0.95f : 0.72f;
            emitAt(d, pos, listener, big ? 250.0f : 120.0f, kOcclude | kSoundSpeed);
            if (!listener) break;
            const float dist = length(pos - eye);
            if (dist > 15.0f) {
                VoiceDesc fd = sound({"explosion_distant"}, distantBoom(300.0f, 35.0f, 1.6f, rng_), 0.4f, 0.5f);
                fd.gain *= smoothRange(15.0f, 50.0f, dist);
                fd.refDist = 40.0f;
                fd.reverbSend = 0.7f;
                fd.priority = 3;
                emitAt(fd, pos, listener, 250.0f, kOcclude | kSoundSpeed);
            }
            const float deafR = big ? 16.0f : 9.0f;
            if (dist < deafR) mixer_.setDeafen(0.8f * (1.0f - dist / deafR), big ? 3.0f : 1.8f);
            break;
        }
        case SimEventKind::FlashExplode: {
            VoiceDesc d = sound({"flashbang"}, AudioVoice{3, 0.0f, 0.25f, 180.0f, 90.0f, 0.45f, 0.45f, 0.35f}, 0.75f, 1.0f);
            d.refDist = 6.0f;
            d.reverbSend = 0.45f;
            d.priority = 3;
            emitAt(d, ev.pos, listener, 70.0f, kOcclude | kSoundSpeed);
            if (listener && listener->blindTimer > 0.6f) {
                float b = clampf(listener->blindTimer, 0.6f, 2.8f);
                emitGlobal(sound({"flash_ring"}, AudioVoice{4, 0.0f, b, 2950.0f, 2880.0f, 0.16f, 0.16f}, 0.4f, 1.0f), AudioBus::Ui);
                // The world goes dull and distant while the ears ring.
                mixer_.setDeafen(clampf(listener->blindTimer / 3.2f, 0.35f, 0.9f), listener->blindTimer * 0.9f + 0.4f);
            }
            break;
        }
        case SimEventKind::SmokePop: {
            VoiceDesc d = sound({"smoke_pop"}, AudioVoice{0, 0.0f, 0.45f, 400.0f, 200.0f, 0.30f, 0.30f, 0.18f}, 0.6f, 1.0f);
            d.refDist = 4.0f;
            emitAt(d, ev.pos, listener, 42.0f, kOcclude);
            break;
        }
        case SimEventKind::MolotovBurst: {
            VoiceDesc d = sound({"molotov"}, AudioVoice{0, 0.0f, 0.40f, 280.0f, 120.0f, 0.32f, 0.32f, 0.22f}, 0.45f, 1.0f);
            d.refDist = 4.0f;
            emitAt(d, ev.pos, listener, 40.0f, kOcclude);
            break;
        }
        case SimEventKind::BombPlantStart: {
            VoiceDesc d = sound({"bomb_plant_start"}, tone(0.08f, 920.0f, 1180.0f, 0.18f), 0.5f, 1.0f);
            d.refDist = 3.0f;
            emitAt(d, state.bomb.pos, listener, 35.0f, kOcclude);
            break;
        }
        case SimEventKind::BombPlanted: {
            emitGlobal(sound({"bomb_planted"}, tone(0.16f, 680.0f, 980.0f, 0.24f), 0.6f, 1.0f), AudioBus::Ui);
            VoiceDesc rq; rq.synth = tacticalVoice(5, rng_ ^ 0x5110u, 0.18f);
            emitGlobal(rq, AudioBus::Ui);
            break;
        }
        case SimEventKind::BombDefuseStart: {
            VoiceDesc d = sound({"bomb_defuse_start"}, tone(0.08f, 640.0f, 760.0f, 0.18f), 0.5f, 1.0f);
            d.refDist = 3.0f;
            emitAt(d, state.bomb.pos, listener, 35.0f, kOcclude);
            break;
        }
        case SimEventKind::BombDefused: {
            emitGlobal(sound({"bomb_defused"}, tone(0.22f, 520.0f, 880.0f, 0.24f), 0.6f, 1.0f), AudioBus::Ui);
            VoiceDesc rq; rq.synth = tacticalVoice(5, rng_ ^ 0x5120u, 0.18f);
            emitGlobal(rq, AudioBus::Ui);
            break;
        }
        case SimEventKind::BombPickup:
        case SimEventKind::LootPickup:
            if (mine) {
                if (ev.text.find("SUPPRESSOR") != std::string::npos) {
                    VoiceDesc sup;
                    sup.synth = tacticalVoice(4, rng_ ^ 0x5099u, 0.30f);
                    emitGlobal(sup, AudioBus::Effects);
                } else {
                    emitGlobal(sound({"pickup"}, click(1400.0f, 500.0f, 0.6f, 0.05f, 0.5f, rng_, 0.12f), 0.2f, 0.2f));
                }
            }
            break;
        case SimEventKind::RoundStart:
            emitGlobal(sound({"round_start"}, tone(0.14f, 440.0f, 660.0f, 0.18f), 0.6f, 1.0f), AudioBus::Ui);
            break;
        case SimEventKind::RoundEnd: {
            float f = (ev.team == Team::T) ? 349.0f : 440.0f;
            emitGlobal(sound({ev.team == Team::T ? "round_win_t" : "round_win_ct", "round_end"}, tone(0.28f, f, f * 1.25f, 0.20f), 0.6f, 1.0f),
                       AudioBus::Ui);
            break;
        }
        case SimEventKind::BuyResult:
            emitGlobal(sound({ev.flag ? "buy" : "buy_fail"}, tone(0.06f, ev.flag ? 760.0f : 190.0f, ev.flag ? 840.0f : 150.0f, 0.16f), 0.5f, 1.0f),
                       AudioBus::Ui);
            break;
        case SimEventKind::Mantle: {
            // Crisp boot-plant + gear cloth rub when vaulting/mantling over a barrier.
            AudioVoice mv = clankVoice(2, 0.11f, 340.0f, 0.045f, 0.48f, 0.25f, rng_ ^ 0xA171u, 0.34f);
            VoiceDesc md = sound({"mantle", "step_concrete"}, mv, 0.55f, 0.85f);
            md.refDist = 3.0f;
            md.reverbSend = 0.25f;
            if (mine || !listener) emitGlobal(md);
            else emitAt(md, ev.pos + Vec3{0, 0.8f, 0}, listener, 18.0f, kOcclude);
            break;
        }
        case SimEventKind::TacticalPing: {
            if (!listener || listener->team == ev.team) {
                // Crisp dual-tone tactical radio chirp (higher urgent double-ping for Enemy Spotted).
                float f0 = ev.flag ? 1320.0f : (ev.flag2 ? 980.0f : 780.0f);
                float f1 = ev.flag ? 1760.0f : (ev.flag2 ? 1240.0f : 1040.0f);
                emitGlobal(sound({"ping"}, tone(0.09f, f0, f1, 0.14f), 0.5f, 1.0f), AudioBus::Ui);
                VoiceDesc rq;
                rq.synth = tacticalVoice(5, rng_ ^ 0x5199u, 0.15f);
                emitGlobal(rq, AudioBus::Ui);
            }
            break;
        }
        case SimEventKind::ScorestreakCalled: {
            const bool friendly = !listener || listener->team == ev.team;
            const bool isMine = listener && ev.sourceId == listener->id;
            if (ev.mat >= 11 && !isMine) break; // unlock chime only for the earner
            if (!friendly && ev.mat != 3) break; // enemies only hear danger-close artillery warning!
            VoiceDesc rq;
            rq.synth = tacticalVoice(5, rng_ ^ 0xA411u, 0.22f);
            emitGlobal(rq, AudioBus::Ui);
            if (ev.mat == 3) {
                // Urgent artillery incoming dual warning klaxon
                emitGlobal(sound({"arty"}, tone(0.24f, 640.0f, 480.0f, 0.20f), 0.7f, 1.0f), AudioBus::Ui);
            } else if (ev.mat == 4) {
                // Crisp mechanical crate resupply latch
                emitGlobal(sound({"supply"}, tone(0.14f, 520.0f, 920.0f, 0.18f), 0.65f, 1.0f), AudioBus::Ui);
            } else {
                // Ascending tactical radio confirmation / unlock triad
                emitGlobal(sound({"streak"}, tone(0.16f, 820.0f, 1380.0f, 0.18f), 0.65f, 1.0f), AudioBus::Ui);
            }
            break;
        }
        case SimEventKind::MedalEarned: {
            if (listener && ev.sourceId == listener->id) {
                // Triumphant crystalline harmonic chime for tactical medal ribbon pop.
                emitGlobal(sound({"medal"}, tone(0.18f, 1046.0f, 1568.0f, 0.17f), 0.72f, 1.0f), AudioBus::Ui);
                VoiceDesc ch;
                ch.synth = tacticalVoice(2, rng_ ^ 0x7711u, 0.18f);
                emitGlobal(ch, AudioBus::Ui);
            }
            break;
        }
        case SimEventKind::SquadCommand: {
            if (!listener || listener->team == ev.team) {
                VoiceDesc rq;
                rq.synth = tacticalVoice(5, rng_ ^ 0xC0DEu, 0.20f);
                emitGlobal(rq, AudioBus::Ui);
                emitGlobal(sound({"radio"}, tone(0.11f, 880.0f, 1180.0f, 0.14f), 0.55f, 1.0f), AudioBus::Ui);
            }
            break;
        }
        case SimEventKind::StimInject: {
            if (listener && ev.sourceId == listener->id) {
                // Pressurized auto-injector hiss + crisp vitality adrenaline pulse!
                VoiceDesc hiss;
                hiss.synth = tacticalVoice(6, rng_ ^ 0x5714u, 0.24f);
                emitGlobal(hiss, AudioBus::Ui);
                emitGlobal(sound({"stim"}, tone(0.18f, 440.0f, 980.0f, 0.16f), 0.70f, 1.0f), AudioBus::Ui);
            }
            break;
        }
        case SimEventKind::LightBreak: {
            if (!listener) break;
            // Bulb shatter pop + brief electrical spark snap.
            AudioVoice pop = clankVoice(2, 0.032f, 4400.0f + rand01() * 900.0f, 0.028f, 0.25f, 0.45f, rng_ ^ 0x1167u, 0.44f);
            VoiceDesc d;
            d.synth = pop;
            d.refDist = 4.0f;
            d.reverbSend = 0.4f;
            emitAt(d, ev.pos, listener, 35.0f, kOcclude | kSoundSpeed);
            break;
        }
        case SimEventKind::CrateBreak: {
            if (!listener) break;
            // Heavy splintering wooden crate crash.
            AudioVoice wood = clankVoice(3, 0.055f, 420.0f + rand01() * 140.0f, 0.065f, 0.72f, 0.35f, rng_ ^ 0xC8A7u, 0.58f);
            VoiceDesc d;
            d.synth = wood;
            d.refDist = 5.0f;
            d.reverbSend = 0.35f;
            emitAt(d, ev.pos, listener, 45.0f, kOcclude | kSoundSpeed);
            break;
        }
        default: break;
        }
    }
}

void AudioEngine::trackPlayers(const GameState& state, const Player* listener, float dt) {
    // Footsteps for every player, one per foot plant: the distance between steps is half the walk
    // animation's stride, so the sounds land with the feet. Sprinting (Shift) is loud; walking makes soft steps
    // others hear close by; crouching stays silent to others and only makes soft steps for yourself.
    for (const Player& p : state.players) {
        if (p.id < 0 || p.id >= kMaxTracked) continue;
        const int id = p.id;
        const bool self = listener && p.id == listener->id;

        Track& tr = track_[id];
        const WeaponId w = p.activeWeapon();
        if (tr.init && p.alive && tr.alive) {
            if (w != tr.weapon) {
                mixer_.cancelTag(kReloadTag + id); // switching weapons interrupts a reload
                if (self) emitDraw(w);
            } else if (p.reloadLeft > tr.reload + 0.001f) {
                emitReload(p, w, listener, self); // a reload (or the next shotgun shell) began
            } else if (tr.reload > 0.0f && p.reloadLeft <= 0.0f && getWeaponSpec(w).shellReload) {
                VoiceDesc d = sound({"pump_" + std::string(weaponKey(w)), "pump"}, click(1900.0f, 700.0f, 0.9f, 0.09f, 0.6f, rng_, 0.1f),
                                    self ? 0.3f : 0.4f, self ? 0.32f : 0.4f);
                if (self) emitGlobal(d);
                else {
                    d.refDist = 3.0f;
                    emitAt(d, playerEyePos(p), listener, 16.0f, kOcclude);
                }
            }
            if (self && p.scopeLevel != tr.scope) {
                bool in = p.scopeLevel > tr.scope;
                emitGlobal(sound({in ? "scope_in" : "scope_out"}, click(3400.0f, 1300.0f, 0.0f, 0.0f, 0.0f, rng_, 0.05f), 0.12f, 0.13f));
            }
        } else if (tr.init && tr.alive && !p.alive) {
            mixer_.cancelTag(kReloadTag + id);
        }
        tr.init = true;
        tr.alive = p.alive;
        tr.reload = p.reloadLeft;
        tr.weapon = w;
        tr.scope = p.scopeLevel;

        if (!p.alive) {
            stepGrounded_[id] = true;
            stepAir_[id] = 0.0f;
            continue;
        }
        const bool machine = isMachine(state, p);
        if (machine && listener && !self) { // a robot's motors hum while it is near
            humTimer_[id] -= dt;
            const float dist = length(p.pos - listener->pos);
            if (humTimer_[id] <= 0.0f && dist < 12.0f) {
                humTimer_[id] = 1.0f + 0.1f * rand01();
                const float f = (p.dog ? 150.0f : 105.0f) * (1.0f + 0.06f * std::min(p.speed, 6.0f)) * (0.97f + 0.06f * rand01());
                VoiceDesc h;
                h.synth = servoVoice(1, 1.35f, f, f * 1.01f, 0.0f, rng_ ^ static_cast<uint32_t>(id * 7919), 0.05f + 0.012f * std::min(p.speed, 5.0f));
                h.refDist = 2.0f;
                h.reverbSend = 0.08f;
                h.priority = 0;
                emitAt(h, playerEyePos(p), listener, 12.0f, kOcclude);
            }
        }
        // (Machines do not sneak: they are heard however slowly they move.)
        bool quiet = machine ? p.speed < 0.6f : (p.crouch || p.isProne || p.speed < 1.2f); // silent to others
        float stepLen = 0.5f * characterStrideLength(p.speed, p.duck, Vec3{0.0f, 0.0f, 1.0f}, walkGaitTop(p.sprinting ? 1.0f : 0.0f));
        if (p.dog) stepLen = 0.5f * clampf(0.16f + 0.22f * p.speed, 0.16f, 0.5f); // a trot: a pair of feet each half stride
        if (p.grounded) {
            if (!stepGrounded_[id] && stepAir_[id] > 0.22f) {
                if (machine) emitRobotStep(p, listener, 1.0f);
                else emitFootstep(p, listener, stepLeft_[id], clampf(stepAir_[id] / 0.7f, 0.5f, 1.0f), true);
                stepDist_[id] = 0.0f;
            }
            stepAir_[id] = 0.0f;
            stepDist_[id] += p.speed * dt;
            if (p.speed < 0.3f) stepDist_[id] = std::min(stepDist_[id], stepLen * 0.5f);
            if (stepDist_[id] >= stepLen && p.speed > 0.6f) {
                stepDist_[id] = std::fmod(stepDist_[id] - stepLen, stepLen);
                if (!quiet || self) {
                    float intensity = quiet ? 0.28f : p.sprinting ? clampf(p.speed / 5.2f, 0.7f, 1.0f) : 0.36f;
                    if (machine) emitRobotStep(p, listener, p.sprinting ? 1.0f : 0.7f);
                    else emitFootstep(p, listener, stepLeft_[id], intensity, false);
                }
                stepLeft_[id] = !stepLeft_[id];
            }
        } else {
            stepAir_[id] += dt;
            stepDist_[id] = stepLen * 0.65f; // first step comes quickly after touching down
        }
        stepGrounded_[id] = p.grounded;
    }
}

void AudioEngine::update(const GameState& state, const Player* listener, float dt) {
    if (!initialized_) return;
    ListenerState ls;
    if (listener) {
        ls.pos = playerEyePos(*listener);
        ls.yaw = listener->yaw;
        ls.valid = true;
    }
    mixer_.setListener(ls);
    envTimer_ -= dt;
    if (listener && envTimer_ <= 0.0f) {
        envTimer_ = 0.12f;
        mixer_.setEnvironment(probeAcousticSpace(getGameMap(), ls.pos));
    }

    pushEvents(state, listener);
    trackPlayers(state, listener, dt);
    updateAmbience(listener, dt);

    // Planted C4 accelerating beeps
    if (state.phase == Phase::Live && state.bomb.state == BombState::Planted) {
        bombBeepTimer_ -= dt;
        if (bombBeepTimer_ <= 0.0f) {
            bool urgent = state.bomb.fuse < 10.0f;
            float f = urgent ? 1120.0f : 860.0f;
            VoiceDesc d = sound({"bomb_beep"}, tone(0.06f, f, f, urgent ? 0.34f : 0.24f), urgent ? 0.6f : 0.45f, 1.0f);
            d.refDist = 5.0f;
            d.priority = 3;
            emitAt(d, state.bomb.pos + Vec3{0.0f, 0.2f, 0.0f}, listener, 60.0f, kOcclude);
            bombBeepTimer_ = urgent ? 0.16f : (state.bomb.fuse < 20.0f ? 0.38f : 0.85f);
        }
    } else {
        bombBeepTimer_ = 0.0f;
    }

    // Round clock < 10s tick
    if (state.phase == Phase::Live && state.bomb.state != BombState::Planted && state.phaseTime < 10.0f) {
        clockBeepTimer_ -= dt;
        if (clockBeepTimer_ <= 0.0f) {
            emitGlobal(sound({"clock_tick"}, tone(0.04f, 560.0f, 520.0f, 0.10f), 0.4f, 1.0f), AudioBus::Ui);
            clockBeepTimer_ = 1.0f;
        }
    } else {
        clockBeepTimer_ = 0.0f;
    }
}

} // namespace us
