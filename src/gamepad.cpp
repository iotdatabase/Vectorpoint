#include "gamepad.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>

namespace us {

namespace {

// Minimal XInput ABI structures (matches Windows XInput.h binary layout so no xinput.lib link dep is required).
struct XInputGamepadRaw {
    WORD wButtons;
    BYTE bLeftTrigger;
    BYTE bRightTrigger;
    SHORT sThumbLX;
    SHORT sThumbLY;
    SHORT sThumbRX;
    SHORT sThumbRY;
};
struct XInputStateRaw {
    DWORD dwPacketNumber;
    XInputGamepadRaw Gamepad;
};
struct XInputVibrationRaw {
    WORD wLeftMotorSpeed;
    WORD wRightMotorSpeed;
};

using FnXInputGetState = DWORD(WINAPI*)(DWORD, XInputStateRaw*);
using FnXInputSetState = DWORD(WINAPI*)(DWORD, XInputVibrationRaw*);

constexpr float kStickDeadzone = 0.16f;
constexpr float kTriggerThreshold = 0.15f;

} // namespace

void shapeGamepadStick(float rawX, float rawY, float deadzone, float curve, float& outX, float& outY) {
    const float mag = std::hypot(rawX, rawY);
    const float dz = clampf(deadzone, 0.0f, 0.85f);
    if (mag <= dz || mag < 1e-6f) {
        outX = 0.0f;
        outY = 0.0f;
        return;
    }
    const float norm = clampf((mag - dz) / std::max(0.05f, 1.0f - dz), 0.0f, 1.0f);
    const float shaped = std::pow(norm, std::max(1.0f, curve));
    outX = (rawX / mag) * shaped;
    outY = (rawY / mag) * shaped;
}

AimAssistResult computeGamepadAimAssist(const GameState& state, const Player& me, float yaw, float pitch, float dt,
                                        bool aimingDownSights, bool playerEngaged) {
    AimAssistResult res;
    if (!me.alive || dt <= 0.0f) return res;

    const Vec3 eye = playerEyePos(me);
    const Vec3 lookDir = anglesToDir(yaw, pitch);
    const float maxConeDeg = aimingDownSights ? 9.0f : 6.0f;
    const float maxConeRad = maxConeDeg * kPi / 180.0f;
    const float maxRange = aimingDownSights ? 46.0f : 28.0f;

    const GameMap& gm = getGameMap();
    float bestAng = maxConeRad;
    float bestTargetYaw = yaw;
    float bestTargetPitch = pitch;

    for (const Player& e : state.players) {
        if (!e.alive || e.team == me.team || e.id == me.id) continue;
        const float chestH = lerpf(lerpf(1.30f, 0.92f, e.duck), 0.34f, e.prone);
        const Vec3 targetPos = e.pos + Vec3{0.0f, chestH, 0.0f};
        const Vec3 toE = targetPos - eye;
        const float dist = length(toE);
        if (dist < 1.2f || dist > maxRange) continue;

        const Vec3 dir = toE / dist;
        const float cosA = clampf(dot(lookDir, dir), -1.0f, 1.0f);
        const float ang = std::acos(cosA);
        if (ang >= bestAng) continue;

        // Require clear line of sight and no volumetric smoke blocking vision (no through-wall/smoke tracking!).
        if (sightBlockedBySmoke(eye, targetPos, state.smokes)) continue;
        const RayHit wall = raycastWorld(gm, eye, dir, dist - 0.25f, {}, -1, nullptr, true, true);
        if (wall.hit) continue;

        bestAng = ang;
        bestTargetYaw = std::atan2(dir.x, dir.z);
        bestTargetPitch = std::asin(clampf(dir.y, -0.98f, 0.98f));
        res.hasTarget = true;
        res.targetId = e.id;
    }

    if (!res.hasTarget) return res;

    // Proximity inside the assist cone (1 at crosshair center, 0 at cone edge).
    const float prox = clampf(1.0f - bestAng / maxConeRad, 0.0f, 1.0f);
    const float minSlow = aimingDownSights ? 0.48f : 0.68f;
    res.lookSlowdown = lerpf(1.0f, minSlow, prox);

    // Subtle rotational tracking assist only when the player is actively moving or aiming.
    if (playerEngaged) {
        const float dYaw = wrapAngle(bestTargetYaw - yaw);
        const float dPitch = bestTargetPitch - pitch;
        const float strength = (aimingDownSights ? 3.8f : 1.9f) * prox;
        const float alpha = 1.0f - std::exp(-strength * std::min(dt, 0.05f));
        const float maxStep = (aimingDownSights ? 0.032f : 0.016f);
        res.pullYaw = clampf(dYaw * alpha, -maxStep, maxStep);
        res.pullPitch = clampf(dPitch * alpha * 0.72f, -maxStep * 0.75f, maxStep * 0.75f);
    }
    return res;
}

GamepadManager::GamepadManager() {
    static const char* kDlls[] = {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"};
    for (const char* name : kDlls) {
        HMODULE mod = LoadLibraryA(name);
        if (!mod) continue;
        auto* getFn = reinterpret_cast<void*>(GetProcAddress(mod, "XInputGetState"));
        auto* setFn = reinterpret_cast<void*>(GetProcAddress(mod, "XInputSetState"));
        if (getFn && setFn) {
            dll_ = mod;
            fnGetState_ = getFn;
            fnSetState_ = setFn;
            dllLoaded_ = true;
            break;
        }
        FreeLibrary(mod);
    }
}

GamepadManager::~GamepadManager() {
    stopRumble();
    if (dll_) {
        FreeLibrary(static_cast<HMODULE>(dll_));
        dll_ = nullptr;
    }
}

void GamepadManager::applyMotors(float low, float high) {
    if (!dllLoaded_ || !fnSetState_ || !state_.connected || state_.userIndex < 0) return;
    const float cl = clampf(low, 0.0f, 1.0f);
    const float ch = clampf(high, 0.0f, 1.0f);
    if (std::fabs(cl - sentLow_) < 0.015f && std::fabs(ch - sentHigh_) < 0.015f) return;
    sentLow_ = cl;
    sentHigh_ = ch;
    XInputVibrationRaw vib{};
    vib.wLeftMotorSpeed = static_cast<WORD>(cl * 65535.0f);
    vib.wRightMotorSpeed = static_cast<WORD>(ch * 65535.0f);
    reinterpret_cast<FnXInputSetState>(fnSetState_)(static_cast<DWORD>(state_.userIndex), &vib);
}

void GamepadManager::stopRumble() {
    rumbleLow_ = 0.0f;
    rumbleHigh_ = 0.0f;
    rumbleTtl_ = 0.0f;
    applyMotors(0.0f, 0.0f);
}

void GamepadManager::addRumble(float lowMotor, float highMotor, float durationSec) {
    if (durationSec <= 0.0f) return;
    rumbleLow_ = std::max(rumbleLow_, clampf(lowMotor, 0.0f, 1.0f));
    rumbleHigh_ = std::max(rumbleHigh_, clampf(highMotor, 0.0f, 1.0f));
    rumbleTtl_ = std::max(rumbleTtl_, clampf(durationSec, 0.02f, 0.85f));
}

void GamepadManager::triggerSimRumble(const std::vector<SimEvent>& events, int localId, bool enabled) {
    if (!enabled || localId < 0) return;
    for (const SimEvent& ev : events) {
        switch (ev.kind) {
        case SimEventKind::Shot:
            if (ev.sourceId == localId) {
                const WeaponSpec& sp = getWeaponSpec(ev.weapon);
                const bool heavy = (sp.category == WeaponCategory::Sniper || sp.category == WeaponCategory::Shotgun);
                const float silScale = ev.flag ? 0.65f : 1.0f;
                addRumble((heavy ? 0.58f : 0.22f) * silScale, (heavy ? 0.72f : 0.36f) * silScale, heavy ? 0.14f : 0.075f);
            }
            break;
        case SimEventKind::HeExplode:
            addRumble(0.88f, 0.55f, 0.34f);
            break;
        case SimEventKind::PlayerHurt:
            if (ev.targetId == localId) {
                const float k = clampf(ev.scalar / 60.0f, 0.28f, 1.0f);
                addRumble(0.75f * k, 0.45f * k, 0.22f);
            }
            break;
        case SimEventKind::HitConfirm:
            if (ev.sourceId == localId) {
                if (ev.flag || ev.flag2) addRumble(0.18f, 0.52f, 0.10f); // headshot or kill confirm snap
                else if (ev.mat == 2) addRumble(0.24f, 0.46f, 0.10f);    // Kevlar armor shatter!
            }
            break;
        case SimEventKind::StimInject:
            if (ev.sourceId == localId) addRumble(0.25f, 0.32f, 0.16f);
            break;
        case SimEventKind::ScorestreakCalled:
            if (ev.sourceId == localId) addRumble(0.32f, 0.28f, 0.18f);
            break;
        default:
            break;
        }
    }
}

void GamepadManager::poll(float dt, bool windowActive, bool vibrationEnabled) {
    // Advance haptic decay even when no physical controller is connected (keeps unit tests & state clean).
    if (rumbleTtl_ > 0.0f) {
        rumbleTtl_ = std::max(0.0f, rumbleTtl_ - dt);
        const float decay = std::exp(-dt * 9.0f);
        if (rumbleTtl_ <= 0.0f) {
            rumbleLow_ = rumbleHigh_ = 0.0f;
        } else {
            rumbleLow_ *= decay;
            rumbleHigh_ *= decay;
        }
    }

    state_.pressed = 0;
    state_.anyActivity = false;
    if (!dllLoaded_ || !fnGetState_) {
        state_.connected = false;
        return;
    }

    auto getFn = reinterpret_cast<FnXInputGetState>(fnGetState_);
    XInputStateRaw raw{};
    bool found = false;
    if (state_.connected && state_.userIndex >= 0) {
        if (getFn(static_cast<DWORD>(state_.userIndex), &raw) == ERROR_SUCCESS) {
            found = true;
        } else {
            state_.connected = false;
            state_.userIndex = -1;
            sentLow_ = sentHigh_ = -1.0f;
        }
    }
    if (!found) {
        scanCooldown_ -= dt;
        if (scanCooldown_ <= 0.0f) {
            scanCooldown_ = 1.0f; // avoid polling disconnected XInput slots every frame (can stall on Windows!)
            for (DWORD i = 0; i < 4; ++i) {
                if (getFn(i, &raw) == ERROR_SUCCESS) {
                    state_.connected = true;
                    state_.userIndex = static_cast<int>(i);
                    found = true;
                    break;
                }
            }
        }
    }

    if (!found || !windowActive) {
        state_.moveX = state_.moveY = state_.lookX = state_.lookY = 0.0f;
        state_.leftTrigger = state_.rightTrigger = 0.0f;
        state_.buttons = 0;
        prevButtons_ = 0;
        if (found) applyMotors(0.0f, 0.0f);
        return;
    }

    const XInputGamepadRaw& g = raw.Gamepad;
    const float lx = clampf(static_cast<float>(g.sThumbLX) / 32767.0f, -1.0f, 1.0f);
    const float ly = clampf(static_cast<float>(g.sThumbLY) / 32767.0f, -1.0f, 1.0f);
    const float rx = clampf(static_cast<float>(g.sThumbRX) / 32767.0f, -1.0f, 1.0f);
    const float ry = clampf(static_cast<float>(g.sThumbRY) / 32767.0f, -1.0f, 1.0f);

    shapeGamepadStick(lx, ly, kStickDeadzone, 1.35f, state_.moveX, state_.moveY);
    shapeGamepadStick(rx, ry, kStickDeadzone, 1.85f, state_.lookX, state_.lookY);

    const float lt = static_cast<float>(g.bLeftTrigger) / 255.0f;
    const float rt = static_cast<float>(g.bRightTrigger) / 255.0f;
    state_.leftTrigger = lt > kTriggerThreshold ? clampf((lt - kTriggerThreshold) / (1.0f - kTriggerThreshold), 0.0f, 1.0f) : 0.0f;
    state_.rightTrigger = rt > kTriggerThreshold ? clampf((rt - kTriggerThreshold) / (1.0f - kTriggerThreshold), 0.0f, 1.0f) : 0.0f;

    const uint32_t curBtns = static_cast<uint32_t>(g.wButtons);
    state_.pressed = curBtns & (~prevButtons_);
    state_.buttons = curBtns;
    prevButtons_ = curBtns;

    state_.bHoldSec = state_.held(GP_B) ? (state_.bHoldSec + dt) : 0.0f;
    state_.xHoldSec = state_.held(GP_X) ? (state_.xHoldSec + dt) : 0.0f;

    state_.anyActivity = (curBtns != 0) || (state_.leftTrigger > 0.05f) || (state_.rightTrigger > 0.05f) ||
                         (std::fabs(state_.moveX) > 0.05f) || (std::fabs(state_.moveY) > 0.05f) ||
                         (std::fabs(state_.lookX) > 0.05f) || (std::fabs(state_.lookY) > 0.05f);

    if (vibrationEnabled && rumbleTtl_ > 0.0f) {
        applyMotors(rumbleLow_, rumbleHigh_);
    } else {
        applyMotors(0.0f, 0.0f);
    }
}

} // namespace us
