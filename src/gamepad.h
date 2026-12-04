#pragma once
// Native Windows XInput controller support (dynamically loaded from xinput1_4 / xinput9_1_0 — no extra link dep).
// Provides radial deadzones + response curves, controller-only ADS slowdown & rotational aim assist, and dual-motor
// haptic rumble pulses driven directly by SimEvent combat telemetry.
#include "sim.h"
#include <cstdint>
#include <vector>

namespace us {

enum GamepadBtn : uint32_t {
    GP_DPAD_UP    = 0x0001,
    GP_DPAD_DOWN  = 0x0002,
    GP_DPAD_LEFT  = 0x0004,
    GP_DPAD_RIGHT = 0x0008,
    GP_START      = 0x0010,
    GP_BACK       = 0x0020,
    GP_LSTICK     = 0x0040,
    GP_RSTICK     = 0x0080,
    GP_LB         = 0x0100,
    GP_RB         = 0x0200,
    GP_A          = 0x1000,
    GP_B          = 0x2000,
    GP_X          = 0x4000,
    GP_Y          = 0x8000,
};

struct GamepadState {
    bool connected = false;
    int userIndex = -1;
    float moveX = 0.0f;       // left stick X (-1 left .. +1 right)
    float moveY = 0.0f;       // left stick Y (-1 back .. +1 forward)
    float lookX = 0.0f;       // right stick X (-1 left .. +1 right)
    float lookY = 0.0f;       // right stick Y (-1 down .. +1 up)
    float leftTrigger = 0.0f; // 0..1 (ADS)
    float rightTrigger = 0.0f;// 0..1 (Fire)
    uint32_t buttons = 0;     // currently held GamepadBtn mask
    uint32_t pressed = 0;     // rising-edge GamepadBtn mask this frame
    bool anyActivity = false; // true when any stick/trigger/button moved this frame
    float bHoldSec = 0.0f;    // hold B -> prone, tap B -> crouch
    float xHoldSec = 0.0f;    // hold X -> use/plant/defuse, tap X -> reload
    bool held(uint32_t b) const { return (buttons & b) != 0; }
    bool edge(uint32_t b) const { return (pressed & b) != 0; }
};

struct AimAssistResult {
    float lookSlowdown = 1.0f; // multiplier on right-stick turn speed (0.48..1.0)
    float pullYaw = 0.0f;      // subtle rotational yaw delta (rad) for this frame
    float pullPitch = 0.0f;    // subtle rotational pitch delta (rad) for this frame
    bool hasTarget = false;
    int targetId = -1;
};

// Radial deadzone + exponential curve shaping for analog thumbsticks.
void shapeGamepadStick(float rawX, float rawY, float deadzone, float curve, float& outX, float& outY);

// Controller-only tactical aim assist: ADS sticky slowdown + gentle rotational tracking when enemy has clear LOS.
AimAssistResult computeGamepadAimAssist(const GameState& state, const Player& me, float yaw, float pitch, float dt,
                                        bool aimingDownSights, bool playerEngaged);

class GamepadManager {
public:
    GamepadManager();
    ~GamepadManager();

    void poll(float dt, bool windowActive, bool vibrationEnabled);
    const GamepadState& state() const { return state_; }
    bool isAvailable() const { return dllLoaded_; }

    // Queue dual-motor haptic impulse (low = heavy bass rumble 0..1, high = crisp snap 0..1).
    void addRumble(float lowMotor, float highMotor, float durationSec);
    // Translate live combat SimEvents into calibrated haptic rumble feedback.
    void triggerSimRumble(const std::vector<SimEvent>& events, int localId, bool enabled);
    void stopRumble();

    float lowMotor() const { return rumbleLow_; }
    float highMotor() const { return rumbleHigh_; }
    float rumbleRemaining() const { return rumbleTtl_; }

private:
    void applyMotors(float low, float high);

    bool dllLoaded_ = false;
    void* dll_ = nullptr;
    void* fnGetState_ = nullptr;
    void* fnSetState_ = nullptr;
    GamepadState state_{};
    uint32_t prevButtons_ = 0;
    float rumbleLow_ = 0.0f;
    float rumbleHigh_ = 0.0f;
    float rumbleTtl_ = 0.0f;
    float sentLow_ = -1.0f;
    float sentHigh_ = -1.0f;
    float scanCooldown_ = 0.0f;
};

} // namespace us
