#include "acoustics.h"
#include "skins.h"
#include "props.h"
#include "renderer.h"
#include "weapon_models.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace us {

// Developer overrides from the environment, for inspecting the first-person arms: US_VM_WEAPON (weapon number in the
// hands), US_VM_FOV (degrees), US_VM_LOOK ("dx,dy,dz,yawDeg,pitchDeg" camera offset), US_ARMS_DEBUG (solver markers);
// for the centred hold US_VM_HIP ("drop,forward"), US_VM_WORK (reload grip "x,y,z"), US_VM_ARMS (always draw the arms)
// and US_VM_RIGHT (the right-hand hold instead).
static const char* devEnv(const char* name) {
#pragma warning(suppress : 4996)
    const char* v = std::getenv(name);
    return v && *v ? v : nullptr;
}

namespace {

const Renderer::Material kMaterials[] = {
    {0.55f, 48.0f, 0.00f, 1.0f}, // Metal
    {0.30f, 30.0f, 0.00f, 1.0f}, // DarkMetal
    {0.10f, 14.0f, 0.04f, 1.0f}, // Polymer
    {0.10f, 10.0f, 0.00f, 1.0f}, // Wood
    {0.03f, 6.0f, 0.00f, 1.0f},  // Rubber
    {0.90f, 90.0f, 0.20f, 1.0f}, // Glass
    {0.70f, 40.0f, 0.00f, 1.0f}, // Brass
    {0.02f, 4.0f, 0.10f, 1.0f},  // Cloth
    {0.08f, 10.0f, 0.06f, 1.0f}, // Skin
};

Renderer::Material matFor(wm::Mt m) { return kMaterials[static_cast<int>(m)]; }

Mat4 segment(const Vec3& a, const Vec3& b, float w, float d) {
    Vec3 dir = b - a;
    float len = std::max(0.001f, length(dir));
    dir = dir / len;
    float yaw = std::atan2(dir.x, dir.z);
    float pitch = std::asin(clampf(dir.y, -1.0f, 1.0f));
    Vec3 mid = (a + b) * 0.5f;
    return Mat4::scale(w, d, len) * Mat4::rotationX(-pitch) * Mat4::rotationY(yaw) * Mat4::translation(mid.x, mid.y, mid.z);
}

Mat4 orientTo(const Vec3& dir) {
    Vec3 d = normalize(dir);
    float yaw = std::atan2(d.x, d.z);
    float pitch = std::asin(clampf(d.y, -1.0f, 1.0f));
    return Mat4::rotationX(-pitch) * Mat4::rotationY(yaw);
}

Mat4 at(const Vec3& p) { return Mat4::translation(p.x, p.y, p.z); }
// Colour of the dust a bullet knocks off a surface.
Vec3 dustColorFor(int mat) {
    switch (static_cast<SurfaceMat>(mat)) {
    case SurfaceMat::Sandstone:
    case SurfaceMat::SandGround: return {0.78f, 0.68f, 0.50f};
    case SurfaceMat::WoodCrate:
    case SurfaceMat::DevWood: return {0.50f, 0.38f, 0.24f};
    case SurfaceMat::MetalDoor:
    case SurfaceMat::DevMetal: return {0.45f, 0.45f, 0.47f};
    case SurfaceMat::DevOrange: return {0.48f, 0.49f, 0.51f};
    case SurfaceMat::Brick: return {0.58f, 0.34f, 0.26f};
    case SurfaceMat::Grass: return {0.38f, 0.40f, 0.22f};
    case SurfaceMat::Asphalt:
    case SurfaceMat::Gravel: return {0.42f, 0.41f, 0.39f};
    case SurfaceMat::Plaster: return {0.78f, 0.72f, 0.62f};
    default: return {0.64f, 0.63f, 0.60f};
    }
}

Vec3 xform(const Vec3& v, const Mat4& m) {
    return {v.x * m.m[0][0] + v.y * m.m[1][0] + v.z * m.m[2][0] + m.m[3][0],
            v.x * m.m[0][1] + v.y * m.m[1][1] + v.z * m.m[2][1] + m.m[3][1],
            v.x * m.m[0][2] + v.y * m.m[1][2] + v.z * m.m[2][2] + m.m[3][2]};
}

float hashf(int a, int b) {
    uint32_t h = static_cast<uint32_t>(a) * 73856093u ^ static_cast<uint32_t>(b) * 19349663u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
}

float smooth01(float t) {
    t = clampf(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

Vec3 lerpv(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }

// Two-bone IK: returns the middle joint (knee / elbow) bending toward `pole`.
Vec3 ikJoint(const Vec3& root, const Vec3& target, float l1, float l2, const Vec3& pole) {
    Vec3 d = target - root;
    float dist = clampf(length(d), 0.01f, l1 + l2 - 0.001f);
    Vec3 dir = normalize(d);
    float cosA = clampf((l1 * l1 + dist * dist - l2 * l2) / (2.0f * l1 * dist), -1.0f, 1.0f);
    float sinA = std::sqrt(std::max(0.0f, 1.0f - cosA * cosA));
    Vec3 o = pole - dir * dot(pole, dir);
    o = length(o) > 1e-4f ? normalize(o) : Vec3{0, 1, 0};
    return root + dir * (l1 * cosA) + o * (l1 * sinA);
}

struct Outfit {
    Vec3 shirt, pants, vest, head, boots, gloves, skin, accent;
};

Outfit outfitFor(Team t) {
    if (t == Team::T) {
        return {{0.56f, 0.46f, 0.31f}, {0.42f, 0.36f, 0.26f}, {0.33f, 0.27f, 0.19f}, {0.12f, 0.11f, 0.10f},
                {0.20f, 0.15f, 0.10f}, {0.15f, 0.13f, 0.11f}, {0.80f, 0.62f, 0.48f}, {0.48f, 0.40f, 0.30f}};
    }
    return {{0.20f, 0.26f, 0.36f}, {0.17f, 0.20f, 0.25f}, {0.11f, 0.14f, 0.18f}, {0.16f, 0.19f, 0.16f},
            {0.08f, 0.08f, 0.08f}, {0.08f, 0.08f, 0.09f}, {0.78f, 0.60f, 0.47f}, {0.10f, 0.11f, 0.12f}};
}

} // namespace

Vec3 Renderer::testTint(const Vec3& c) const {
    if (!orangeTest_) return c;
    float lum = 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
    float k = clampf(0.38f + lum * 2.0f, 0.3f, 1.25f);
    return Vec3{1.0f, 0.43f, 0.07f} * k;
}

static float verticalFovFrom4x3(float hfovDeg) {
    float h = hfovDeg * kPi / 180.0f;
    return 2.0f * std::atan(std::tan(h * 0.5f) * 0.75f);
}

float Renderer::viewFov(const Player* viewer) {
    float hfov4x3 = 90.0f;
    if (viewer && viewer->alive && viewer->scopeLevel > 0 && getWeaponSpec(viewer->activeWeapon()).hasScope) {
        hfov4x3 = scopeFovDeg(viewer->activeWeapon(), viewer->scopeLevel);
    }
    return verticalFovFrom4x3(hfov4x3);
}

float Renderer::presentationFov() const {
    return shownFov_ > 0.05f ? shownFov_ : viewFov(nullptr);
}

void Renderer::updateAimPresentation(const Player* viewer, float dt) {
    dt = std::min(dt, 0.05f);
    const WeaponSpec* aimSpec = viewer ? &getWeaponSpec(viewer->activeWeapon()) : nullptr;
    bool canScope = viewer && viewer->alive && canAimDownSights(*aimSpec);
    bool redDot = canScope && hasRedDot(*aimSpec);
    bool irons = redDot && ironSightAim(viewer->activeWeapon(), viewer->team);
    bool acog = redDot && !irons && weaponRig(viewer->activeWeapon(), viewer->team).ownScope; // 4x scope built into the gun
    bool scoped = canScope && viewer->scopeLevel > 0;
    if (scoped) scopeZoom_ = std::max(1, viewer->scopeLevel);
    int vid = viewer ? viewer->id : -2;
    bool switchedViewer = vid != aimViewer_;
    if (switchedViewer) {
        scopeBlend_ = scoped ? 1.0f : 0.0f;
        recoilPos_ = recoilVel_ = recoilPitch_ = recoilPitchVel_ = 0.0f;
        recoilRoll_ = recoilRollVel_ = recoilCamPitch_ = recoilCamPitchVel_ = 0.0f;
        slide_ = 0.0f;
        aimViewer_ = vid;
    }
    // Snappy ADS handling scaled by Gunsmith Angled Grip / Micro Reflex bonus; exiting sights back to hip is extra fast
    // across all weapons (~45 ms for rifles/SMGs/pistols, ~62 ms for snipers).
    const float adsMul = viewer ? attachmentAdsSpeedMul(viewer->activeAttachments()) : 1.0f;
    float rate = (!canScope ? 22.0f : redDot ? (scoped ? 11.5f : 22.0f) : (scoped ? 6.8f : 16.0f)) * adsMul;
    if (scoped) scopeBlend_ = std::min(1.0f, scopeBlend_ + rate * dt);
    else scopeBlend_ = std::max(0.0f, scopeBlend_ - rate * dt);

    if (const char* f = devEnv("US_VM_AIM"); f && canScope) scopeBlend_ = clampf(static_cast<float>(std::atof(f)), 0.0f, 1.0f); // dev
    float zoomT = canScope ? smooth01(redDot ? scopeBlend_ : (scopeBlend_ - 0.20f) / 0.55f) : 0.0f;
    const float scopeDeg = viewer ? scopeFovDeg(viewer->activeWeapon(), scopeZoom_) : 23.0f;
    // Dynamic sprint FOV punch (+4.5 deg when sprinting at hip, smoothly cleared when aiming).
    float wantSprintFov = (viewer && viewer->alive && viewer->sprinting && viewer->speed > 3.5f) ? 4.5f : 0.0f;
    sprintFov_ += (wantSprintFov - sprintFov_) * (1.0f - std::exp(-dt * 8.0f));
    float baseFov = 90.0f + sprintFov_ * (1.0f - zoomT);
    const uint8_t attOptic = viewer ? viewer->activeAttachments().optic : 0;
    const bool hasSmallOptic = viewer && redDot && (attOptic >= 1 || weaponRig(viewer->activeWeapon(), viewer->team).dot);
    const float aimFovDeg = acog           ? kAcogFovDeg
                          : attOptic == 3  ? kMag3xFovDeg
                          : hasSmallOptic  ? kRedDotFovDeg
                          : irons          ? kIronSightFovDeg
                          : redDot         ? kRedDotFovDeg
                                           : scopeDeg;
    // True Picture-in-Picture (PiP) Optical Scopes: keep the peripheral main camera unzoomed while the dedicated
    // half-res secondary lens pass renders the zoomed optical sight picture inside the 3D scope eyepiece!
    pipEligible_ = pipScopes_ && canScope && acog && scopeBlend_ > 0.45f;
    pipFov_ = verticalFovFrom4x3(aimFovDeg);
    const float mainAimDeg = pipEligible_ ? (baseFov * 0.88f) : aimFovDeg;
    float targetDeg = lerpf(baseFov, mainAimDeg, zoomT);
    const float fovTrack = scoped ? 24.0f : 38.0f;
    if (switchedViewer) zoomDeg_ = targetDeg;
    else zoomDeg_ += (targetDeg - zoomDeg_) * (1.0f - std::exp(-dt * fovTrack));
    shownFov_ = verticalFovFrom4x3(zoomDeg_);

    // Coupled per-caliber 3-DOF firearm recoil physics:
    //  - Z shoulder/palm compression spring (fast rearward kick, damped buffer settle)
    //  - Muzzle pitch flip spring (peaks slightly after Z kick due to bore-over-grip torque lever)
    //  - Rifling/bolt torque roll spring + subtle camera percussion spring
    float zStiff = 235.0f, zDamp = 23.0f;
    float pStiff = 175.0f, pDamp = 19.0f;
    if (aimSpec) {
        if (aimSpec->category == WeaponCategory::SMG) {
            zStiff = 295.0f; zDamp = 27.0f; pStiff = 225.0f; pDamp = 23.0f;
        } else if (aimSpec->category == WeaponCategory::Pistol) {
            const bool heavyPistol = viewer && viewer->activeWeapon() == WeaponId::Deagle;
            zStiff = heavyPistol ? 165.0f : 245.0f; zDamp = heavyPistol ? 18.0f : 22.0f;
            pStiff = heavyPistol ? 125.0f : 195.0f; pDamp = heavyPistol ? 15.0f : 19.5f;
        } else if (aimSpec->category == WeaponCategory::Sniper || aimSpec->category == WeaponCategory::Shotgun) {
            zStiff = 145.0f; zDamp = 17.5f; pStiff = 115.0f; pDamp = 15.5f;
        }
    }
    recoilVel_ += (-zStiff * recoilPos_ - zDamp * recoilVel_) * dt;
    recoilPos_ = clampf(recoilPos_ + recoilVel_ * dt, -0.14f, 1.15f);
    recoilVel_ = clampf(recoilVel_, -38.0f, 38.0f);

    // Subtle mechanical coupling: rearward acceleration feeds upward bore-axis torque into muzzle pitch.
    recoilPitchVel_ += (-pStiff * recoilPitch_ - pDamp * recoilPitchVel_ + recoilPos_ * 14.0f) * dt;
    recoilPitch_ = clampf(recoilPitch_ + recoilPitchVel_ * dt, -0.16f, 1.25f);
    recoilPitchVel_ = clampf(recoilPitchVel_, -36.0f, 36.0f);

    recoilRollVel_ += (-165.0f * recoilRoll_ - 18.0f * recoilRollVel_) * dt;
    recoilRoll_ = clampf(recoilRoll_ + recoilRollVel_ * dt, -0.26f, 0.26f);
    recoilRollVel_ = clampf(recoilRollVel_, -14.0f, 14.0f);

    recoilCamPitchVel_ += (-210.0f * recoilCamPitch_ - 24.0f * recoilCamPitchVel_) * dt;
    recoilCamPitch_ = clampf(recoilCamPitch_ + recoilCamPitchVel_ * dt, -0.020f, 0.075f);
    recoilCamPitchVel_ = clampf(recoilCamPitchVel_, -6.0f, 6.0f);

    // Tactile reload mechanical micro-impulses: subtle mag-slap thump on mag seating & crisp bolt-release snap at finish.
    if (viewer && viewer->alive && !switchedViewer) {
        if (viewer->reloadLeft > 0.0f && viewer->reloadMagSeated && !prevReloadMagSeated_) {
            recoilPitchVel_ += 1.65f;
            recoilRollVel_ += 0.95f;
            recoilCamPitchVel_ += 0.055f;
        }
        if (prevReloadLeft_ > 0.0f && viewer->reloadLeft <= 0.0f && viewer->activeSlot != WeaponSlot::Knife &&
            !isGrenadeWeapon(viewer->activeWeapon())) {
            recoilVel_ -= 0.95f;
            recoilPitchVel_ -= 1.25f;
            recoilCamPitchVel_ -= 0.045f;
        }
        prevReloadMagSeated_ = viewer->reloadMagSeated;
        prevReloadLeft_ = viewer->reloadLeft;
    } else {
        prevReloadMagSeated_ = viewer ? viewer->reloadMagSeated : false;
        prevReloadLeft_ = viewer ? viewer->reloadLeft : 0.0f;
    }

    slide_ = std::max(0.0f, slide_ - dt * slideRate_);

    float breath = smooth01((scopeBlend_ - 0.55f) / 0.28f);
    // Laying down (prone) braces the rifle like a bipod, cutting scope breathing sway by ~82%.
    const float stanceSteady = viewer ? lerpf(lerpf(1.0f, 0.72f, viewer->duck), 0.18f, viewer->prone) : 1.0f;
    float move = viewer ? clampf(viewer->speed / 4.0f, 0.0f, 1.0f) : 0.0f;
    breathPhase_ += dt * (1.05f + move * 1.2f);
    breathYaw_ = (std::sin(breathPhase_) * 0.0010f + std::sin(breathPhase_ * 2.6f) * 0.0028f * move) * breath * stanceSteady;
    breathPitch_ = (std::sin(breathPhase_ * 1.7f) * 0.0008f + std::cos(breathPhase_ * 3.1f) * 0.0020f * move) * breath * stanceSteady;

    // CS2-style dynamic sniper scope movement inaccuracy blur & optical tube sway.
    float targetBlur = 0.0f;
    float targetSwayX = 0.0f, targetSwayY = 0.0f;
    if (viewer && viewer->alive && scopeBlend_ > 0.25f) {
        const float spdFrac = clampf(viewer->speed / 3.2f, 0.0f, 1.0f);
        const float airAdd = viewer->grounded ? 0.0f : 0.95f;
        const float recoilAdd = clampf(std::fabs(recoilCamPitch_) * 14.0f, 0.0f, 0.75f);
        targetBlur = clampf(spdFrac * 0.92f + airAdd + recoilAdd, 0.0f, 1.0f);
        const Vec3 rightV{std::cos(viewer->yaw), 0.0f, -std::sin(viewer->yaw)};
        const float latVel = dot(viewer->vel, rightV);
        targetSwayX = clampf(-latVel * 0.0045f + breathYaw_ * 4.5f, -0.022f, 0.022f);
        targetSwayY = clampf(-viewer->vel.y * 0.0032f + breathPitch_ * 4.5f, -0.020f, 0.020f);
    }
    const float blurRate = targetBlur > scopeMoveBlur_ ? 18.0f : 13.0f;
    scopeMoveBlur_ += (targetBlur - scopeMoveBlur_) * (1.0f - std::exp(-dt * blurRate));
    scopeSwayX_ += (targetSwayX - scopeSwayX_) * (1.0f - std::exp(-dt * 12.0f));
    scopeSwayY_ += (targetSwayY - scopeSwayY_) * (1.0f - std::exp(-dt * 12.0f));
}

const UiRect* Renderer::hitRect(float x, float y) const {
    for (auto it = clickTargets_.rbegin(); it != clickTargets_.rend(); ++it)
        if (it->contains(x, y)) return &*it;
    return nullptr;
}

UiAction Renderer::hitTest(float x, float y, bool rightClick) const {
    for (auto it = clickTargets_.rbegin(); it != clickTargets_.rend(); ++it) {
        if (it->contains(x, y)) {
            UiAction a = it->action;
            if (rightClick) {
                if (a.type == UiAction::BuyWeapon) a.type = UiAction::SellWeapon;
                else return {};
            }
            return a;
        }
    }
    return {};
}

void Renderer::addDynLight(const Vec3& pos, const Vec3& color, float range, float ttl) {
    if (range <= 0.1f || ttl <= 0.0f) return;
    if (dynLights_.size() >= static_cast<size_t>(kMaxDynLights)) {
        auto it = std::min_element(dynLights_.begin(), dynLights_.end(),
                                   [](const DynLight& a, const DynLight& b) { return a.ttl < b.ttl; });
        *it = {pos, range, color, ttl, ttl};
        return;
    }
    dynLights_.push_back({pos, range, color, ttl, ttl});
}

void Renderer::uploadLightCb(const GameState* s, float time, float dt) {
    if (!lightCb_) return;
    for (int i = static_cast<int>(dynLights_.size()) - 1; i >= 0; --i) {
        dynLights_[i].ttl -= dt;
        if (dynLights_[i].ttl <= 0.0f) dynLights_.erase(dynLights_.begin() + i);
    }
    struct GpuLight {
        Vec3 pos;
        float range;
        Vec3 color;
        float score;
    };
    std::vector<GpuLight> frame;
    frame.reserve(dynLights_.size() + 12);
    auto push = [&](const Vec3& pos, const Vec3& color, float range) {
        float d2 = lengthSq(pos - camPos_);
        float maxD = range + 45.0f;
        if (d2 > maxD * maxD) return;
        float lum = color.x * 0.3f + color.y * 0.59f + color.z * 0.11f;
        frame.push_back({pos, range, color, lum * range / (1.0f + d2 * 0.04f)});
    };
    for (const DynLight& l : dynLights_) {
        float fade = clampf(l.ttl / std::max(1e-4f, l.maxTtl), 0.0f, 1.0f);
        push(l.pos, l.color * (fade * fade), l.range);
    }
    if (s) {
        // Molotov / incendiary fires: warm flickering firelight.
        for (const FireZone& f : s->fires) {
            if (f.ttl <= 0.0f) continue;
            float flick = 0.85f + 0.25f * std::sin(time * 19.0f + f.center.x * 3.1f) * std::cos(time * 13.0f + f.center.z * 2.7f);
            float fade = std::min(1.0f, f.ttl);
            push(f.center + Vec3{0.0f, 0.7f, 0.0f}, Vec3{6.5f, 2.3f, 0.45f} * (flick * fade), 10.5f);
        }
        // Burning / exploded parked vehicles: crackling firelight illuminating the chassis, asphalt, and night fog.
        for (const GameState::VehicleState& v : s->vehicles) {
            if (!v.exploded && v.burnTimer <= 0.0f) continue;
            const float flick = 0.82f + 0.26f * std::sin(time * 22.0f + v.propIdx * 3.1f) * std::cos(time * 14.5f + v.propIdx * 1.9f);
            push(v.pos + Vec3{0.0f, 1.55f, 0.0f}, Vec3{7.4f, 2.65f, 0.50f} * flick, 12.5f);
        }
        // Night Ops tactical road flares: vivid crackling crimson/emerald illumination reflecting in rain puddles & smoke!
        for (const TacticalFlare& fl : s->flares) {
            if (fl.ttl <= 0.0f) continue;
            const float fade = clampf(fl.ttl / 2.2f, 0.0f, 1.0f);
            const float sizzle = 0.86f + 0.14f * std::sin(time * 47.0f + fl.id * 3.7f) * std::cos(time * 31.0f + fl.id * 1.9f);
            const Vec3 col = fl.team == Team::CT ? Vec3{1.15f, 8.8f, 3.8f} : Vec3{9.6f, 1.35f, 0.75f};
            push(fl.pos + Vec3{0.0f, 0.32f, 0.0f}, col * (fade * sizzle), 18.0f);
        }
        // Ignited red fuel drums about to detonate: pulsing orange hiss glow!
        for (const DrumState& d : s->drums) {
            if (d.exploded || !d.explosive || d.fuse <= 0.0f) continue;
            const float pulse = 0.75f + 0.35f * std::sin(time * 38.0f + d.propIdx * 2.1f);
            push(d.pos + Vec3{0.0f, 0.92f, 0.0f}, Vec3{5.8f, 2.4f, 0.45f} * pulse, 7.5f);
        }
        // Planted C4 blinking red LED.
        if (s->bomb.state == BombState::Planted) {
            float rate = lerpf(1.6f, 8.0f, clampf(1.0f - s->bomb.fuse / MatchConfig::kFuseTime, 0.0f, 1.0f));
            float blink = std::sin(time * rate * kTwoPi) > 0.65f ? 1.0f : 0.15f;
            push(s->bomb.pos + Vec3{0.0f, 0.18f, 0.0f}, Vec3{3.2f, 0.15f, 0.08f} * blink, 3.8f);
        }
        // Enemy & teammate tactical weapon flashlights: project live bounce light onto walls, puddles, and smoke clouds
        // so you can spot enemy flashlight sweeps coming around corners before they peek!
        if (!isToonLevel()) {
            const GameMap& gm = getGameMap();
            static const std::vector<PlayerHitbox> kNoHbs;
            for (const Player& pl : s->players) {
                if (!pl.alive || !pl.flashlightOn || pl.id == lastViewerId_) continue;
                if (lengthSq(pl.pos - camPos_) > 55.0f * 55.0f) continue;
                const bool sm = pl.id >= 0 && pl.id < kMaxAnim && dispValid_[pl.id];
                const float py = sm ? dispYaw_[pl.id] : pl.yaw;
                const float pp = sm ? dispPitch_[pl.id] : pl.pitch;
                const Vec3 fDir = anglesToDir(py, pp);
                const Vec3 rDir{std::cos(py), 0.0f, -std::sin(py)};
                const float eyeH = lerpf(lerpf(MatchConfig::kStandEye, MatchConfig::kCrouchEye, pl.duck), MatchConfig::kProneEye, pl.prone);
                const Vec3 orig = pl.pos + Vec3{0.0f, eyeH - 0.16f, 0.0f} + fDir * 0.52f + rDir * 0.14f;
                const RayHit bh = raycastWorld(gm, orig, fDir, 22.0f, kNoHbs, -1);
                const float dHit = bh.hit ? bh.t : 22.0f;
                const float beamPower = (lightingMood_ == 3 ? 3.8f : 2.1f) * clampf(1.15f - dHit / 26.0f, 0.25f, 1.0f);
                const Vec3 tint = pl.team == Team::CT ? Vec3{0.92f, 0.98f, 1.08f} : Vec3{1.08f, 0.96f, 0.80f};
                if (bh.hit) push(bh.point - fDir * 0.35f, tint * beamPower, 10.5f);
                push(orig + fDir * std::min(1.3f, dHit * 0.5f), tint * (beamPower * 0.42f), 5.2f);
            }
        }
    }
    // Active unbroken map point lights & streetlamps (active in both matches and Map Builder live preview!).
    // In Night Ops, boost streetlamp throw & intensity so streets, puddles, and smoke clouds light up dramatically.
    if (effectsQuality_ >= 1 || lightingMood_ == 3) {
        const GameMap& gm = getGameMap();
        const float lightBoost = lightingMood_ == 3 ? 2.35f : (lightingMood_ == 2 ? 0.78f : 0.34f);
        const float rangeBoost = lightingMood_ == 3 ? 1.38f : 1.0f;
        for (size_t li = 0; li < gm.lights.size(); ++li) {
            if (s && li < s->brokenLights.size() && s->brokenLights[li]) continue;
            const MapLight& ml = gm.lights[li];
            push(ml.pos, ml.color * (ml.intensity * lightBoost), ml.range * rangeBoost);
        }
    }
    static constexpr size_t kLightCap[4] = {4, 8, 12, kMaxDynLights};
    const size_t maxLights = kLightCap[std::clamp(effectsQuality_, 0, 3)];
    if (frame.size() > maxLights) {
        std::partial_sort(frame.begin(), frame.begin() + maxLights, frame.end(),
                          [](const GpuLight& a, const GpuLight& b) { return a.score > b.score; });
        frame.resize(maxLights);
    }

    static constexpr int kMaxAoCapsules = 12;
    static constexpr int kMaxSmokeClouds = 6;
    struct LightCbData {
        Mat4 lightViewProjFar;
        float meta[4];
        float pos[kMaxDynLights][4];
        float col[kMaxDynLights][4];
        float spotPos[4];
        float spotDir[4];
        float spotCol[4];
        float moodSun[4];
        float moodFog[4];
        float weather[4];
        Mat4 spotViewProj;
        float spotShadowMeta[4];
        float aoCapsules[kMaxAoCapsules][4];
        float smokeClouds[kMaxSmokeClouds][4];
        float proxyMeta[4];
    };
    static_assert(sizeof(LightCbData) == sizeof(Mat4) * 2 + sizeof(float) * 4 * (1 + kMaxDynLights * 2 + 7 + kMaxAoCapsules + kMaxSmokeClouds + 1),
                  "LightCbData size mismatch with D3D11 constant buffer");
    LightCbData data{};
    if (s && !isToonLevel()) {
        // Populate CS2-style character capsule AO proxies (aoproxy_splat) for closest alive combatants.
        struct CapCand { Vec3 pos; float rad; float d2; };
        std::vector<CapCand> caps;
        caps.reserve(s->players.size());
        for (const Player& pl : s->players) {
            if (!pl.alive) continue;
            const float d2 = lengthSq(pl.pos - camPos_);
            if (d2 > 42.0f * 42.0f) continue;
            const float r = pl.dog ? 0.36f : (pl.prone > 0.5f ? 0.62f : (pl.duck > 0.5f ? 0.48f : 0.44f));
            caps.push_back({pl.pos, r, d2});
        }
        if (caps.size() > static_cast<size_t>(kMaxAoCapsules)) {
            std::partial_sort(caps.begin(), caps.begin() + kMaxAoCapsules, caps.end(),
                              [](const CapCand& a, const CapCand& b) { return a.d2 < b.d2; });
            caps.resize(kMaxAoCapsules);
        }
        for (size_t i = 0; i < caps.size(); ++i) {
            data.aoCapsules[i][0] = caps[i].pos.x;
            data.aoCapsules[i][1] = caps[i].pos.y;
            data.aoCapsules[i][2] = caps[i].pos.z;
            data.aoCapsules[i][3] = caps[i].rad;
        }
        data.proxyMeta[0] = static_cast<float>(caps.size());

        // Populate active volumetric smoke clouds for soft ground sun-shadow projection.
        int sc = 0;
        for (const SmokeCloud& sm : s->smokes) {
            if (sc >= kMaxSmokeClouds) break;
            const float smokeAge = std::max(0.0f, sm.maxTtl - sm.ttl);
            const float grow = clampf(smokeAge / 0.55f, 0.0f, 1.0f);
            const float fade = clampf(sm.ttl / 2.4f, 0.0f, 1.0f);
            const float effR = sm.radius * grow * fade;
            if (effR < 0.25f) continue;
            data.smokeClouds[sc][0] = sm.center.x;
            data.smokeClouds[sc][1] = sm.center.y + 1.15f;
            data.smokeClouds[sc][2] = sm.center.z;
            data.smokeClouds[sc][3] = effR;
            ++sc;
        }
        data.proxyMeta[1] = static_cast<float>(sc);
    }
    data.spotViewProj = spotViewProj_;
    data.spotShadowMeta[0] = (spotActive_ && spotShadowReady_) ? 1.0f : 0.0f;
    data.spotShadowMeta[1] = 1.0f / static_cast<float>(std::max(1, spotShadowSize_));
    data.spotShadowMeta[2] = sampleTerrainY(getGameMap(), camPos_.x, camPos_.z);
    data.spotShadowMeta[3] = (!isToonLevel() && realismFx_) ? 1.0f : 0.0f;
    data.lightViewProjFar = lightViewProjFar_;
    data.meta[0] = static_cast<float>(frame.size());
    static constexpr float kShadowMode[4] = {0.0f, 0.33f, 0.66f, 1.0f};
    data.meta[1] = (shadowMapReady_ && shadowSize_ > 0) ? kShadowMode[std::clamp(shadowQuality_, 0, 3)] : 0.0f;
    const float shDim = static_cast<float>(std::max(1, shadowSize_));
    data.meta[2] = 1.0f / (shDim * 2.0f);
    data.meta[3] = 1.0f / shDim;
    partLightRange_ = 0.0f;
    partLightCol_ = {};
    for (size_t i = 0; i < frame.size(); ++i) {
        data.pos[i][0] = frame[i].pos.x;
        data.pos[i][1] = frame[i].pos.y;
        data.pos[i][2] = frame[i].pos.z;
        data.pos[i][3] = 1.0f / std::max(frame[i].range, 0.05f);
        data.col[i][0] = frame[i].color.x;
        data.col[i][1] = frame[i].color.y;
        data.col[i][2] = frame[i].color.z;
        data.col[i][3] = 0.0f;
        if (i == 0) {
            partLightPos_ = frame[i].pos;
            partLightRange_ = frame[i].range;
            partLightCol_ = frame[i].color;
        }
    }
    // Tactical weapon flashlight spotlight cone (32 m throw, 13 deg hotspot / 24 deg spill).
    if (spotActive_) {
        const float range = 34.0f;
        const float cosIn = std::cos(13.0f * kPi / 180.0f);
        const float cosOut = std::cos(24.0f * kPi / 180.0f);
        data.spotPos[0] = spotPos_.x;
        data.spotPos[1] = spotPos_.y;
        data.spotPos[2] = spotPos_.z;
        data.spotPos[3] = 1.0f / range;
        data.spotDir[0] = spotDir_.x;
        data.spotDir[1] = spotDir_.y;
        data.spotDir[2] = spotDir_.z;
        data.spotDir[3] = cosOut;
        const float boost = lightingMood_ == 3 ? 5.8f : 4.2f;
        data.spotCol[0] = 1.05f * boost;
        data.spotCol[1] = 0.98f * boost;
        data.spotCol[2] = 0.86f * boost;
        data.spotCol[3] = 1.0f / std::max(cosIn - cosOut, 1e-3f);
        if (partLightRange_ < 0.1f) {
            partLightPos_ = spotPos_ + spotDir_ * 4.0f;
            partLightRange_ = 16.0f;
            partLightCol_ = {2.2f, 2.0f, 1.7f};
        }
    }
    // Dynamic Time-of-Day lighting mood parameters.
    static constexpr float kMoodSun[4][4] = {
        {1.00f, 0.92f, 0.80f, 1.00f}, // 0 Daylight
        {1.28f, 0.72f, 0.38f, 0.94f}, // 1 Golden Hour
        {0.82f, 0.88f, 0.95f, 0.44f}, // 2 Overcast
        {0.52f, 0.66f, 1.04f, 0.22f}, // 3 Night Ops
    };
    static constexpr float kMoodFog[4][4] = {
        {0.62f, 0.68f, 0.78f, 0.0f},
        {0.76f, 0.56f, 0.44f, 1.0f},
        {0.50f, 0.56f, 0.64f, 2.0f},
        {0.05f, 0.07f, 0.13f, 3.0f},
    };
    const int mm = std::clamp(lightingMood_, 0, 3);
    for (int k = 0; k < 4; ++k) {
        data.moodSun[k] = kMoodSun[mm][k];
        data.moodFog[k] = kMoodFog[mm][k];
    }
    const bool allowWeather = !isToonLevel();
    const int wm = allowWeather ? std::clamp(weatherMode_, 0, 3) : 0;
    // Update storm lightning timer, flash envelope, and smooth indoor/outdoor rain exposure.
    if (allowWeather && wm == 1) {
        static const std::vector<PlayerHitbox> kNone;
        RayHit roof = raycastWorld(getGameMap(), camPos_ + Vec3{0.0f, 0.25f, 0.0f}, {0.0f, 1.0f, 0.0f}, 28.0f, kNone, -1);
        const float targetExp = roof.hit ? 0.0f : 1.0f;
        outdoorRainExposure_ += (targetExp - outdoorRainExposure_) * std::min(1.0f, dt * 3.2f);
        lightningTimer_ -= dt;
        if (lightningForce_ || lightningTimer_ <= 0.0f) {
            lightningForce_ = false;
            lightningFlash_ = 1.0f;
            lightningAz_ = 0.45f + fxRand() * (kTwoPi - 0.9f);
            lightningTimer_ = 11.0f + fxRand() * 14.0f;
            pendingThunderDelay_ = 0.85f + fxRand() * 2.1f;
            pendingThunderPower_ = 0.72f + fxRand() * 0.35f;
        }
        if (lightningFlash_ > 0.001f) {
            lightningFlash_ = std::max(0.0f, lightningFlash_ - dt * 2.6f);
        }
    } else {
        outdoorRainExposure_ = std::max(0.0f, outdoorRainExposure_ - dt * 4.0f);
        lightningFlash_ = 0.0f;
    }
    const float boltFlick = lightningFlash_ > 0.01f
                                ? lightningFlash_ * (0.72f + 0.28f * std::fabs(std::sin(time * 42.0f)))
                                : 0.0f;
    if (allowWeather) {
        float wetness = 0.0f;
        float cloudSh = (mm == 3) ? 0.0f : (mm == 2 ? 0.14f : 0.24f);
        if (wm == 1) { // Rain & Puddles: diffused overcast sun, soaking wetness, dark moving storm cloud shadows + lightning flash!
            wetness = 1.0f;
            cloudSh = (mm == 3) ? 0.0f : 0.40f;
            data.moodSun[3] *= 0.48f;
            if (boltFlick > 0.01f) {
                data.moodSun[0] = lerpf(data.moodSun[0], 0.82f, boltFlick * 0.75f);
                data.moodSun[1] = lerpf(data.moodSun[1], 0.92f, boltFlick * 0.75f);
                data.moodSun[2] = lerpf(data.moodSun[2], 1.28f, boltFlick * 0.75f);
                data.moodSun[3] += boltFlick * (mm == 3 ? 1.15f : 0.85f);
                cloudSh *= (1.0f - boltFlick * 0.7f);
            }
        } else if (wm == 2) { // Sandstorm: warm amber dust sun & moving dust-veil shadows
            cloudSh = (mm == 3) ? 0.0f : 0.34f;
            data.moodSun[0] = lerpf(data.moodSun[0], 1.26f, 0.55f);
            data.moodSun[1] = lerpf(data.moodSun[1], 0.82f, 0.55f);
            data.moodSun[2] = lerpf(data.moodSun[2], 0.46f, 0.55f);
            data.moodSun[3] *= 0.72f;
        } else if (wm == 3) { // Mist: light morning dew & softened sunlight
            wetness = 0.26f;
            cloudSh = (mm == 3) ? 0.0f : 0.28f;
            data.moodSun[3] *= 0.76f;
        }
        data.weather[0] = static_cast<float>(wm);
        data.weather[1] = wetness;
        data.weather[2] = frameTime_;
        data.weather[3] = cloudSh;
        // Dynamic Sky-to-Ambient Lighting Sync: moving overhead cloud cover + lightning bolts modulate world & character
        // skylight irradiance in real time (zero flicker, skipped on toon levels).
        const float cloudPhase = std::sin(frameTime_ * 0.22f + camPos_.x * 0.015f) * std::cos(frameTime_ * 0.14f + camPos_.z * 0.015f);
        float skyAmbSync = 1.0f + cloudPhase * (cloudSh * 0.34f);
        if (boltFlick > 0.01f) skyAmbSync += boltFlick * (mm == 3 ? 1.55f : 0.62f);
        data.proxyMeta[2] = clampf(skyAmbSync, 0.72f, 2.8f);
        data.proxyMeta[3] = boltFlick;
    } else {
        data.proxyMeta[2] = 1.0f;
        data.proxyMeta[3] = 0.0f;
    }
    D3D11_MAPPED_SUBRESOURCE ms;
    if (SUCCEEDED(ctx_->Map(lightCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        std::memcpy(ms.pData, &data, sizeof(data));
        ctx_->Unmap(lightCb_, 0);
    }
    ctx_->VSSetConstantBuffers(5, 1, &lightCb_);
    ctx_->PSSetConstantBuffers(5, 1, &lightCb_);
}

void Renderer::onSimEvents(const GameState& state, int viewerId) {
    const Player* viewer = findPlayer(state, viewerId);
    for (const SimEvent& ev : state.events) {
        switch (ev.kind) {
        case SimEventKind::Shot: {
            if (ev.sourceId >= 0 && ev.sourceId < kMaxAnim) fireImpulse_[ev.sourceId] = 1.0f;
            // Bullet-reactive downed ragdolls: shooting a corpse wakes it, imparts directional limb impulse, and splatters blood.
            {
                Vec3 sDelta = ev.endPos - ev.pos;
                float sDist = length(sDelta);
                if (sDist > 0.25f) {
                    Vec3 sDir = sDelta / sDist;
                    const float impSpd = clampf(getWeaponSpec(ev.weapon).damage * 0.14f, 2.2f, 9.5f);
                    for (int r = 0; r < kMaxAnim; ++r) {
                        if (!rag_[r].active()) continue;
                        int hitJ = -1;
                        Vec3 hitP{};
                        if (rag_[r].hitRay(ev.pos, sDir, sDist, hitJ, hitP)) {
                            rag_[r].push(hitJ, sDir * impSpd + Vec3{0.0f, 1.2f, 0.0f});
                            if (fxReady()) fxBlood(hitP, sDir * -1.0f, sDir, ev.weapon, HitChest, false);
                            break;
                        }
                    }
                }
            }
            const Player* shooter = findPlayer(state, ev.sourceId);
            Vec3 start = ev.pos;
            bool own = viewer && ev.sourceId == viewer->id;
            if (shooter) {
                Vec3 fwd = anglesToDir(shooter->yaw, shooter->pitch);
                Vec3 right{std::cos(shooter->yaw), 0.0f, -std::sin(shooter->yaw)};
                Vec3 up = normalize(cross(fwd, right));
                start = shooter->dog ? ev.pos + fwd * 0.36f : ev.pos + fwd * 0.75f + right * 0.14f + Vec3{0, -0.12f, 0};
                const WeaponSpec& spec = getWeaponSpec(ev.weapon);
                const bool isBolt = boltAction(spec);
                if (spec.magSize > 0 && !(own && isBolt)) {
                    int n = ++fxCounter_;
                    TransientVfx shell;
                    shell.kind = 5;
                    shell.flag = (spec.category == WeaponCategory::Shotgun); // crimson 12-gauge hull vs brass casing
                    shell.a = ev.pos + fwd * (own ? 0.38f : 0.5f) + right * (own ? 0.14f : 0.15f) + up * (own ? -0.09f : -0.22f);
                    shell.v = right * (1.85f + hashf(n, 1) * 0.9f) + up * (1.45f + hashf(n, 2) * 0.85f) - fwd * 0.28f + shooter->vel;
                    shell.spin = 14.0f + hashf(n, 3) * 16.0f;
                    shell.maxTtl = shell.ttl = 2.4f + effectsQuality_ * 0.85f;
                    vfx_.push_back(shell);
                }
                if (own && isBolt) sniperBoltPending_ = true;
                // Dynamic muzzle flash light (silenced guns emit only a faint gas glow).
                if (!ev.flag) {
                    addDynLight(start, {12.0f, 6.2f, 2.2f}, own ? 7.5f : 9.0f, 0.065f);
                } else {
                    addDynLight(start, {1.4f, 0.8f, 0.35f}, 3.2f, 0.045f);
                }
                if (!own && !ev.flag) {
                    if (fxReady()) {
                        fxMuzzle(start, fwd);
                    } else {
                        TransientVfx mf;
                        mf.kind = 6;
                        mf.a = start;
                        mf.b = fwd;
                        mf.maxTtl = mf.ttl = 0.05f;
                        vfx_.push_back(mf);
                    }
                } else if (own && fxReady()) {
                    // Subtle barrel smoke wisp in first person (even on suppressed guns!).
                    Particle wisp;
                    wisp.pos = start + fwd * 0.05f;
                    wisp.vel = fwd * 0.6f + Vec3{0.0f, 0.35f, 0.0f} + shooter->vel * 0.3f;
                    wisp.color = lightAt(start) * 0.72f;
                    wisp.alpha = ev.flag ? 0.16f : 0.24f;
                    wisp.size = 0.045f;
                    wisp.grow = 0.18f;
                    wisp.drag = 2.6f;
                    wisp.gravity = -0.35f;
                    wisp.rot = fxRand() * kTwoPi;
                    wisp.rotVel = (fxRand() - 0.5f) * 1.4f;
                    wisp.life = wisp.maxLife = 0.55f + fxRand() * 0.25f;
                    wisp.fadeIn = 0.08f;
                    wisp.tile = TileSmoke;
                    particles_.emit(wisp);
                }
            }
            // Realistic tracer cadence: never on silenced/subsonic guns; every 4th round on autos, always on sniper/high-power.
            const WeaponSpec& tspec = getWeaponSpec(ev.weapon);
            ++tracerCounter_;
            bool showTracer = !ev.flag && !tspec.silenced &&
                              (tspec.category == WeaponCategory::Sniper || (tracerCounter_ % 4 == 0) ||
                               tspec.category == WeaponCategory::Shotgun);
            float dist = length(ev.endPos - start);
            if (showTracer && dist > 2.5f) {
                TransientVfx t;
                t.kind = 0;
                t.a = start;
                t.b = ev.endPos;
                t.maxTtl = t.ttl = std::max(0.025f, dist / 460.0f);
                vfx_.push_back(t);
            }
            if (own) {
                const WeaponSpec& kickSpec = getWeaponSpec(ev.weapon);
                const bool isPistol = kickSpec.category == WeaponCategory::Pistol;
                const bool isSmg = kickSpec.category == WeaponCategory::SMG;
                const bool isHeavy = kickSpec.category == WeaponCategory::Sniper || kickSpec.category == WeaponCategory::Shotgun ||
                                     ev.weapon == WeaponId::Deagle;
                // Coupled 3-DOF impulse: rearward shoulder/palm slam + bore-axis muzzle flip + torque roll + camera punch.
                const float zKick = (isHeavy ? 4.4f : isSmg ? 2.4f : 2.9f) + kickSpec.viewKick * (isHeavy ? 82.0f : 62.0f);
                const float pitchKick = (isPistol ? 4.2f : isHeavy ? 3.8f : isSmg ? 1.7f : 2.3f) +
                                        kickSpec.viewKick * (isPistol ? 98.0f : isHeavy ? 72.0f : 54.0f);
                recoilVel_ += zKick;
                recoilPitchVel_ += pitchKick;
                float rndRoll = hashf(++fxCounter_, 9) - 0.5f;
                recoilRollVel_ += rndRoll * (isHeavy ? 2.2f : isPistol ? 1.5f : 1.15f) + kickSpec.viewKick * (rndRoll >= 0.0f ? 28.0f : -28.0f);
                recoilCamPitchVel_ += (isHeavy ? 0.36f : isPistol ? 0.14f : isSmg ? 0.075f : 0.12f) + kickSpec.viewKick * 4.5f;
                // Cycle-synced slide / bolt carrier reciprocation!
                if (isPistol || kickSpec.category == WeaponCategory::Rifle || isSmg) {
                    slide_ = 1.0f;
                    slideRate_ = 1.0f / clampf(kickSpec.cycleTime * 0.82f, 0.028f, 0.14f);
                }
                if (!ev.flag) muzzleFlash_ = 0.055f;
                // Accumulate barrel heat so thin curling heat/smoke wisps rise off the hot barrel after sustained fire!
                barrelHeat_ = clampf(barrelHeat_ + (isHeavy ? 0.34f : 0.20f), 0.0f, 1.0f);
            } else if (viewer && viewer->alive && !ev.flag) {
                // Supersonic bullet near-miss crack/whiz detection when enemy rounds whip close past the viewer's head!
                const Player* shP = findPlayer(state, ev.sourceId);
                if (shP && shP->team != viewer->team) {
                    const Vec3 camR{std::cos(lastCamYaw_), 0.0f, -std::sin(lastCamYaw_)};
                    const NearMissSample nm = computeBulletNearMiss(start, ev.endPos, camPos_, camR, 2.2f);
                    if (nm.hit) {
                        nearMissT_ = 0.36f;
                        nearMissSide_ = nm.side;
                        postShock_ = std::max(postShock_, clampf((2.2f - nm.dist) / 2.2f, 0.12f, 0.38f));
                        // Fast supersonic air-streak zipping past the peripheral view
                        TransientVfx whiz;
                        whiz.kind = 0;
                        whiz.a = nm.closest - normalize(ev.endPos - start) * 2.2f;
                        whiz.b = nm.closest + normalize(ev.endPos - start) * 2.8f;
                        whiz.maxTtl = whiz.ttl = 0.045f;
                        vfx_.push_back(whiz);
                    }
                }
            }
            // Magnetic compass enemy gunfire blip: unsuppressed enemy shots show up as pulsing red bearings!
            if (!ev.flag && viewer && ev.sourceId != viewer->id) {
                const Player* shooter = findPlayer(state, ev.sourceId);
                if (shooter && shooter->team != viewer->team) {
                    compassBlips_.push_back({ev.pos, 2.2f, 2.2f});
                    if (compassBlips_.size() > 14) compassBlips_.erase(compassBlips_.begin());
                }
            }
            break;
        }
        case SimEventKind::ReloadStart: {
            // Physicalized empty magazine drop on dry speed-reloads: tumbles under gravity and bounces on floors/walls.
            const Player* src = findPlayer(state, ev.sourceId);
            const WeaponSpec& rspec = getWeaponSpec(ev.weapon);
            if (src && ev.flag && rspec.magSize > 0 && !rspec.shellReload && effectsQuality_ >= 1) {
                int n = ++fxCounter_;
                Vec3 fwd = anglesToDir(src->yaw, src->pitch);
                Vec3 right{std::cos(src->yaw), 0.0f, -std::sin(src->yaw)};
                Vec3 eye = playerEyePos(*src);
                TransientVfx mag;
                mag.kind = 8; // dropped magazine
                mag.flag = rspec.category != WeaponCategory::Pistol; // true = rifle/SMG mag, false = pistol mag
                mag.a = eye + fwd * 0.36f + right * 0.05f + Vec3{0.0f, -0.26f, 0.0f};
                mag.v = right * (0.25f + (hashf(n, 1) - 0.5f) * 0.4f) + Vec3{0.0f, -0.45f, 0.0f} + src->vel * 0.85f;
                mag.spin = 6.5f + hashf(n, 2) * 7.0f;
                mag.maxTtl = mag.ttl = 4.5f + effectsQuality_ * 1.2f;
                vfx_.push_back(mag);
            }
            break;
        }
        case SimEventKind::BulletImpact: {
            // A bullet striking a player knocks the body (hit reaction) and, if it kills, the ragdoll is pushed there.
            if (ev.flag && ev.targetId >= 0 && ev.targetId < kMaxAnim) {
                if (const Player* victim = findPlayer(state, ev.targetId)) {
                    float yawV = dispValid_[victim->id] ? dispYaw_[victim->id] : victim->yaw;
                    Mat4 toLocal = Mat4::rotationY(-yawV);
                    HitImpulse hi;
                    hi.point = xform(ev.pos - victim->pos, toLocal);
                    Vec3 d = length(ev.dir) > 1e-4f ? ev.dir : (ev.pos - victim->pos) * -1.0f;
                    hi.dir = normalize(xform(d, toLocal) - xform(Vec3{}, toLocal));
                    float ke = ev.scalar > 0.01f ? ev.scalar : clampf(getWeaponSpec(ev.weapon).damage / 40.0f, 0.25f, 2.5f);
                    hi.strength = clampf(ke * 1.15f, 0.25f, 2.8f);
                    hi.group = ev.group;
                    hi.duck = victim->duck;
                    hi.mechanical = victim->dog;
                    hitReact_[victim->id].hit(hi);
                    killHitPoint_[victim->id] = ev.pos;
                    killHitValid_[victim->id] = true;
                }
            }
            // Blood from hits on the first-person player would fill the screen; the HUD damage flash covers it.
            if (ev.flag && viewer && viewer->alive && distXZ(ev.pos, viewer->pos) < 0.8f) break;
            if (fxReady()) {
                int mat = ev.mat;
                if (!ev.flag && ev.pos.y < 0.03f && ev.endPos.y > 0.9f) mat = static_cast<int>(getGameMap().ground);
                // The dressing (frames, shutters, base course) stands a few centimetres proud of the walls the game
                // collides with: put the impact on its surface rather than hidden behind it.
                Vec3 hitPos = ev.flag ? ev.pos : snapToDetail(ev.pos, ev.endPos, &mat);
                // Only mechanical dog drones throw sparks; all human soldiers bleed real blood.
                const Player* struck = ev.flag ? findPlayer(state, ev.targetId) : nullptr;
                const bool machine = struck && struck->dog;
                if (!ev.flag && mat == static_cast<int>(SurfaceMat::Glass)) {
                    fxGlassShatter(ev.pos, ev.endPos, ev.dir);
                } else if (ev.flag && !machine) {
                    fxBlood(ev.pos, ev.endPos, ev.dir, ev.weapon, ev.group, ev.flag2);
                } else {
                    fxImpact(hitPos, ev.endPos, false, machine ? static_cast<int>(SurfaceMat::MetalDoor) : mat);
                }
                // Grazing ricochet off hard surface: bright spark fan + visible deflected bullet tracer!
                if (!ev.flag && ev.flag2 && length(ev.dir) > 0.1f) {
                    Vec3 rdir = normalize(ev.dir);
                    TransientVfx rt;
                    rt.kind = 0;
                    rt.a = hitPos + ev.endPos * 0.02f;
                    rt.b = rt.a + rdir * 16.0f;
                    rt.maxTtl = rt.ttl = 0.055f;
                    vfx_.push_back(rt);
                    const int sparkCount = 8 + effectsQuality_ * 4;
                    for (int k = 0; k < sparkCount; ++k) {
                        Particle sp;
                        sp.pos = hitPos + ev.endPos * 0.02f;
                        sp.vel = normalize(rdir * 1.4f + ev.endPos * 0.5f + fxRandDir() * 0.65f) * (5.5f + 8.5f * fxRand());
                        sp.color = {7.5f, 4.8f, 1.4f};
                        sp.size = 0.011f + 0.006f * fxRand();
                        sp.stretch = 0.022f;
                        sp.gravity = 9.8f;
                        sp.drag = 1.2f;
                        sp.life = sp.maxLife = 0.18f + 0.25f * fxRand();
                        sp.fadeIn = 0.0f;
                        sp.additive = true;
                        sp.tile = TileGlow;
                        particles_.emit(sp);
                    }
                    addDynLight(hitPos + ev.endPos * 0.06f, {8.0f, 5.2f, 1.8f}, 3.6f, 0.05f);
                }
                // Sandbags bulge in front of and behind their stand-in: a flat hole would float or hide, so they
                // only puff sand.
                const MapProp* hitProp = ev.flag ? nullptr : propAt(ev.pos);
                const bool isGlassHit = mat == static_cast<int>(SurfaceMat::Glass);
                if (!ev.flag && !isGlassHit && ev.weapon != WeaponId::Knife && !(hitProp && hitProp->type == PropType::Sandbags)) {
                    // Bullet hole: a dark crater with a dirty smudge of broken surface around it.
                    Particle hole;
                    hole.decal = true;
                    hole.normal = ev.endPos;
                    hole.pos = hitPos + ev.endPos * 0.01f;
                    hole.size = 0.024f;
                    hole.rot = fxRand() * kTwoPi;
                    const bool metalHit = mat == static_cast<int>(SurfaceMat::MetalDoor) || mat == static_cast<int>(SurfaceMat::DevMetal);
                    hole.color = metalHit ? Vec3{0.08f, 0.08f, 0.09f} : Vec3{0.02f, 0.02f, 0.02f};
                    hole.gloss = metalHit ? 0.55f : 0.05f;
                    hole.alpha = 0.95f;
                    hole.life = hole.maxLife = 45.0f + effectsQuality_ * 12.0f;
                    hole.fadeIn = 0.001f;
                    hole.tile = TileGlow;
                    particles_.emit(hole);
                    Particle ring = hole;
                    ring.pos = hitPos + ev.endPos * 0.009f;
                    ring.size = 0.062f;
                    ring.color = dustColorFor(mat) * 0.35f;
                    ring.gloss = metalHit ? 0.35f : 0.0f;
                    ring.alpha = 0.58f;
                    ring.tile = TileSmoke;
                    particles_.emit(ring);
                }
                break;
            }
            TransientVfx puff;
            puff.kind = 1;
            puff.a = ev.pos;
            puff.flag = ev.flag;
            puff.maxTtl = puff.ttl = ev.flag ? 0.3f : 0.45f;
            vfx_.push_back(puff);
            int n = ++fxCounter_;
            int count = ev.flag ? 5 : 4;
            for (int k = 0; k < count; ++k) {
                TransientVfx sp;
                sp.kind = 7;
                sp.a = ev.pos;
                Vec3 rnd{hashf(n, k * 3) - 0.5f, hashf(n, k * 3 + 1) - 0.2f, hashf(n, k * 3 + 2) - 0.5f};
                Vec3 nrm = ev.flag ? Vec3{0, 0.4f, 0} : ev.endPos;
                sp.v = nrm * (1.6f + hashf(n, k + 40) * 1.8f) + rnd * 2.4f;
                sp.flag = ev.flag;
                sp.maxTtl = sp.ttl = 0.22f + hashf(n, k + 60) * 0.2f;
                vfx_.push_back(sp);
            }
            if (!ev.flag && ev.mat != static_cast<uint8_t>(SurfaceMat::Glass)) {
                TransientVfx hole;
                hole.kind = 4;
                hole.a = ev.pos;
                hole.b = ev.endPos;
                hole.maxTtl = hole.ttl = 14.0f;
                vfx_.push_back(hole);
            }
            break;
        }
        case SimEventKind::KnifeSwing:
            if (viewer && ev.sourceId == viewer->id) {
                knifeSwing_ = ev.flag ? 0.42f : 0.32f;
                knifeHeavy_ = ev.flag;
            }
            break;
        case SimEventKind::GrenadeThrow:
            if (viewer && ev.sourceId == viewer->id) {
                if (ev.flag) flareAnimT_ = 0.55f;
                else throwAnim_ = 0.45f;
            }
            break;
        case SimEventKind::TacticalPing:
            if (viewer && ev.sourceId == viewer->id) pingAnimT_ = 0.38f;
            break;
        case SimEventKind::ScorestreakCalled:
            if (viewer) {
                const bool isMine = ev.sourceId == viewer->id;
                const bool friendly = ev.team == viewer->team;
                if (isMine && ev.mat >= 1 && ev.mat <= 3) pingAnimT_ = 0.42f;
                if ((ev.mat >= 11 && isMine) || (ev.mat <= 4 && (friendly || ev.mat == 3))) {
                    pickupToastText_ = ev.text.empty() ? "SCORESTREAK DEPLOYED" : ev.text;
                    pickupToastT_ = 2.6f;
                }
            }
            break;
        case SimEventKind::MedalEarned:
            if (viewer && ev.sourceId == viewer->id) {
                const MedalKind mk = static_cast<MedalKind>(std::clamp<int>(ev.mat, 0, kMedalCount - 1));
                const MedalInfo& mi = medalInfo(mk);
                if (medalQueue_.size() < 6) {
                    medalQueue_.push_back({mk, mi.name, mi.desc, mi.xp, 2.5f, 2.5f});
                }
            }
            break;
        case SimEventKind::StimInject:
            if (viewer && ev.sourceId == viewer->id) {
                pingAnimT_ = 0.36f;
                pickupToastText_ = ev.text.empty() ? "MED-STIM INJECTED (+45 HP)" : ev.text;
                pickupToastT_ = 2.4f;
            }
            break;
        case SimEventKind::HeExplode:
        case SimEventKind::BombExplode: {
            const bool big = ev.kind == SimEventKind::BombExplode;
            if (viewer) {
                float edist = length(ev.pos - viewer->pos);
                float maxR = big ? 38.0f : 18.0f;
                if (edist < maxR) {
                    float f = 1.0f - edist / maxR;
                    postShock_ = std::min(1.0f, postShock_ + (big ? 0.95f : 0.65f) * f * f);
                }
            }
            addDynLight(ev.pos + Vec3{0.0f, 0.6f, 0.0f}, big ? Vec3{55.0f, 24.0f, 6.0f} : Vec3{28.0f, 12.0f, 3.0f},
                        big ? 28.0f : 16.0f, big ? 0.55f : 0.30f);
            for (int r = 0; r < kMaxAnim; ++r)
                if (rag_[r].active()) rag_[r].pushBlast(ev.pos, big ? 20.0f : 9.0f, big ? 11.0f : 6.5f);
            if (fxReady()) {
                fxExplosion(ev.pos, big);
                // Persistent multi-layered blast scorch mark (charred black core + outer soot/ash halo).
                Particle scorch;
                scorch.decal = true;
                scorch.normal = {0.0f, 1.0f, 0.0f};
                float fy = sampleSupportY(getGameMap(), ev.pos.x, ev.pos.z, 0.2f, ev.pos.y);
                scorch.pos = {ev.pos.x, fy + 0.015f, ev.pos.z};
                scorch.size = big ? 3.8f : 1.75f;
                scorch.rot = fxRand() * kTwoPi;
                scorch.color = {0.03f, 0.028f, 0.025f};
                scorch.alpha = 0.72f;
                scorch.life = scorch.maxLife = 90.0f;
                scorch.fadeIn = 0.005f;
                scorch.tile = TileSmoke;
                particles_.emit(scorch);
                Particle core = scorch;
                core.pos.y = fy + 0.018f;
                core.size = big ? 1.95f : 0.85f;
                core.color = {0.008f, 0.008f, 0.009f};
                core.alpha = 0.92f;
                core.tile = TileGlow;
                particles_.emit(core);
                // Flying 3D charred concrete/rubble blast debris chunks.
                const int dCount = (big ? 16 : 9) + effectsQuality_ * 2;
                int dn = ++fxCounter_;
                for (int k = 0; k < dCount; ++k) {
                    TransientVfx db;
                    db.kind = 9;
                    db.a = ev.pos + Vec3{0, 0.18f, 0};
                    db.b = {0.14f + 0.08f * hashf(dn, k + 90), 0.13f + 0.07f * hashf(dn, k + 91), 0.12f + 0.06f * hashf(dn, k + 92)};
                    float scD = (big ? 0.055f : 0.035f) * (0.7f + 0.8f * hashf(dn, k + 95));
                    db.size = {scD, scD * 0.65f, scD * 1.25f};
                    db.v = Vec3{(hashf(dn, k * 3) - 0.5f) * 10.5f, 3.8f + hashf(dn, k * 3 + 1) * 6.5f, (hashf(dn, k * 3 + 2) - 0.5f) * 10.5f};
                    db.spin = 8.0f + hashf(dn, k + 80) * 12.0f;
                    db.maxTtl = db.ttl = 1.4f + hashf(dn, k + 70) * 1.1f;
                    vfx_.push_back(db);
                }
                break;
            }
            TransientVfx e;
            e.kind = 2;
            e.a = ev.pos;
            e.flag = big;
            e.maxTtl = e.ttl = e.flag ? 1.6f : 0.7f;
            vfx_.push_back(e);
            break;
        }
        case SimEventKind::LightBreak: {
            // Shot-out lamp / light panel: bright white-blue electrical spark shower + brief arc flash!
            addDynLight(ev.pos, {14.0f, 16.0f, 22.0f}, 8.0f, 0.08f);
            if (fxReady()) {
                const int cnt = 14 + effectsQuality_ * 4;
                for (int k = 0; k < cnt; ++k) {
                    Particle sp;
                    sp.pos = ev.pos;
                    sp.vel = fxRandDir() * (2.5f + 5.5f * fxRand()) + Vec3{0.0f, -1.2f, 0.0f};
                    sp.color = {5.5f, 7.2f, 10.0f};
                    sp.size = 0.014f + 0.008f * fxRand();
                    sp.stretch = 0.025f;
                    sp.gravity = 9.8f;
                    sp.drag = 1.5f;
                    sp.life = sp.maxLife = 0.30f + 0.35f * fxRand();
                    sp.fadeIn = 0.0f;
                    sp.additive = true;
                    sp.tile = TileGlow;
                    particles_.emit(sp);
                }
            }
            break;
        }
        case SimEventKind::CrateBreak: {
            // Shattered wooden cover crate: burst of tumbling 3D wood planks/splinters + sawdust cloud + floor debris!
            int cn = ++fxCounter_;
            const int chunks = 16 + effectsQuality_ * 4;
            for (int k = 0; k < chunks; ++k) {
                TransientVfx sp;
                sp.kind = 9;
                sp.a = ev.pos + Vec3{(hashf(cn, k * 4) - 0.5f) * 0.75f, (hashf(cn, k * 4 + 1) - 0.5f) * 0.75f, (hashf(cn, k * 4 + 2) - 0.5f) * 0.75f};
                float wShade = 0.78f + 0.32f * hashf(cn, k + 80);
                sp.b = {0.46f * wShade, 0.30f * wShade, 0.16f * wShade};
                const bool plank = (k % 3 == 0);
                sp.size = plank ? Vec3{0.075f, 0.022f, 0.34f + 0.18f * hashf(cn, k + 90)}
                                : Vec3{0.024f, 0.014f, 0.12f + 0.09f * hashf(cn, k + 91)};
                sp.v = ev.endPos * (2.2f + hashf(cn, k + 20) * 3.2f) +
                       Vec3{(hashf(cn, k * 3) - 0.5f) * 4.8f, 1.8f + hashf(cn, k * 3 + 1) * 3.8f, (hashf(cn, k * 3 + 2) - 0.5f) * 4.8f};
                sp.spin = 7.5f + hashf(cn, k + 60) * 11.0f;
                sp.maxTtl = sp.ttl = 2.6f + hashf(cn, k + 50) * 1.4f;
                vfx_.push_back(sp);
            }
            if (fxReady()) {
                for (int k = 0; k < 10; ++k) {
                    Particle d;
                    d.pos = ev.pos + fxRandDir() * 0.38f;
                    d.vel = fxRandDir() * (0.9f + 1.3f * fxRand()) + Vec3{0, 0.75f, 0};
                    d.color = {0.52f, 0.38f, 0.24f};
                    d.alpha = 0.56f;
                    d.size = 0.28f + 0.18f * fxRand();
                    d.grow = 0.48f;
                    d.drag = 2.2f;
                    d.gravity = 0.35f;
                    d.life = d.maxLife = 1.4f + 0.9f * fxRand();
                    d.tile = TileSmoke;
                    particles_.emit(d);
                }
                // Lingering sawdust & broken wood scatter decal on the floor where the crate stood.
                float fy = sampleSupportY(getGameMap(), ev.pos.x, ev.pos.z, 0.25f, ev.pos.y + 0.2f);
                Particle deb;
                deb.decal = true;
                deb.normal = {0.0f, 1.0f, 0.0f};
                deb.pos = {ev.pos.x, fy + 0.014f, ev.pos.z};
                deb.size = 0.85f;
                deb.rot = fxRand() * kTwoPi;
                deb.color = {0.26f, 0.17f, 0.09f};
                deb.alpha = 0.72f;
                deb.life = deb.maxLife = 60.0f;
                deb.fadeIn = 0.01f;
                deb.tile = TileSmoke;
                particles_.emit(deb);
            }
            break;
        }
        case SimEventKind::MolotovBurst:
            addDynLight(ev.pos + Vec3{0.0f, 0.7f, 0.0f}, {16.0f, 6.0f, 1.2f}, 12.0f, 0.28f);
            if (fxReady()) fxFire(ev.pos);
            break;
        case SimEventKind::StationHit:
            if (ev.targetId >= 0 && ev.targetId < static_cast<int>(std::size(stationHitAt_))) stationHitAt_[ev.targetId] = state.time;
            break;
        case SimEventKind::StationDestroyed: {
            addDynLight(ev.pos, {20.0f, 14.0f, 28.0f}, 18.0f, 0.38f);
            for (int r = 0; r < kMaxAnim; ++r)
                if (rag_[r].active()) rag_[r].pushBlast(ev.pos, 9.0f, 6.0f);
            if (fxReady()) {
                fxExplosion(ev.pos, false);
                break;
            }
            TransientVfx e;
            e.kind = 2;
            e.a = ev.pos;
            e.maxTtl = e.ttl = 0.7f;
            vfx_.push_back(e);
            break;
        }
        case SimEventKind::FlashExplode: {
            addDynLight(ev.pos + Vec3{0.0f, 0.4f, 0.0f}, {42.0f, 44.0f, 50.0f}, 24.0f, 0.14f);
            if (fxReady()) {
                fxFlash(ev.pos);
                break;
            }
            TransientVfx e;
            e.kind = 3;
            e.a = ev.pos;
            e.maxTtl = e.ttl = 0.25f;
            vfx_.push_back(e);
            break;
        }
        case SimEventKind::PlayerKill: {
            // How the body will be thrown: along the shot, harder for heavy guns, up and out for grenades.
            const Player* victim = findPlayer(state, ev.targetId);
            if (!victim || victim->id < 0 || victim->id >= kMaxAnim) break;
            const Player* killer = findPlayer(state, ev.sourceId);
            Vec3 dir = killer ? (victim->pos - killer->pos) : Vec3{};
            dir.y = 0.0f;
            if (length(dir) < 0.1f) {
                float a = hashf(victim->id, fxCounter_++) * kTwoPi;
                dir = {std::sin(a), 0.0f, std::cos(a)};
            }
            dir = normalize(dir);
            const WeaponSpec& ws = getWeaponSpec(ev.weapon);
            bool grenade = isGrenadeWeapon(ev.weapon);
            float speed = grenade ? 4.0f
                          : ws.category == WeaponCategory::Sniper  ? 5.0f
                          : ws.category == WeaponCategory::Shotgun ? 4.5f
                          : ws.category == WeaponCategory::Rifle   ? 3.0f
                          : ws.category == WeaponCategory::Melee   ? 1.5f
                                                                   : 2.3f;
            killPush_[victim->id] = dir * speed + Vec3{0.0f, grenade ? 2.5f : 0.4f, 0.0f};
            killHead_[victim->id] = ev.flag;
            killPending_[victim->id] = true;
            // Pop crisp center-screen Kill-Confirm / Multi-Kill streak toast for the local player.
            const Player* locP = humanPlayer(state);
            if (locP && killer && killer->id == locP->id && victim->id != locP->id && killer->team != victim->team) {
                const int mk = std::max(1, locP->multiKillCount);
                killToastStreak_ = mk;
                killToastHead_ = ev.flag;
                killToastMax_ = mk >= 2 ? 2.35f : 1.75f;
                killToastT_ = killToastMax_;
                static const char* kStreakNames[] = {"ELIMINATION", "DOUBLE KILL", "TRIPLE KILL", "QUAD KILL", "ACE / RAMPAGE!"};
                killToastMain_ = kStreakNames[std::clamp(mk - 1, 0, 4)];
                killToastSub_ = victim->name + (ev.flag ? "  \xC2\xB7  HEADSHOT" : "");
            }
            break;
        }
        case SimEventKind::HitConfirm:
            if (viewer && ev.sourceId == viewer->id) {
                hitMarkerT_ = ev.flag2 ? 0.32f : 0.22f;
                hitMarkerHead_ = ev.flag;
                hitMarkerKill_ = ev.flag2;
                hitMarkerArmor_ = ev.mat;
                hitMarkerDmg_ = ev.scalar;
            }
            break;
        case SimEventKind::PlayerHurt:
            if (viewer && ev.targetId == viewer->id) {
                hurtFlash_ = std::min(1.0f, hurtFlash_ + 0.35f + ev.scalar / 60.0f);
                postShock_ = std::min(1.0f, postShock_ + 0.35f + ev.scalar / 110.0f);
                // The arms flinch with the hit: the weapon jolts down and rolls away from the side it came from.
                vmHurt_ = std::min(1.0f, vmHurt_ + 0.25f + ev.scalar / 80.0f);
                const Player* src = findPlayer(state, ev.sourceId);
                float side = 0.0f;
                if (src) {
                    Vec3 to = src->pos - viewer->pos;
                    side = clampf(to.x * std::cos(viewer->yaw) - to.z * std::sin(viewer->yaw), -1.0f, 1.0f);
                    dmgArcs_.push_back({src->pos, 1.45f, 1.45f, true});
                    if (dmgArcs_.size() > 6) dmgArcs_.erase(dmgArcs_.begin());
                }
                vmHurtSide_ = side >= 0.0f ? 1.0f : -1.0f;
            }
            break;
        case SimEventKind::LootPickup:
            if (viewer && ev.sourceId == viewer->id && !ev.text.empty()) {
                pickupToastText_ = ev.text;
                pickupToastT_ = 2.0f;
                if (ev.text.rfind("SUPPRESSOR", 0) == 0) {
                    suppAnimT_ = 0.52f;
                    suppAnimAttach_ = (ev.text.find("ATTACHED") != std::string::npos);
                }
            }
            break;
        case SimEventKind::RoundStart:
            vfx_.clear();
            settledShells_.clear();
            glassShards_.clear();
            settledShards_.clear();
            particles_.clear();
            dmgArcs_.clear();
            compassBlips_.clear();
            hitMarkerT_ = 0.0f;
            killToastT_ = 0.0f;
            pickupToastT_ = 0.0f;
            postShock_ = 0.0f;
            suppAnimT_ = flareAnimT_ = pingAnimT_ = 0.0f;
            for (HitReaction& h : hitReact_) h.reset();
            for (bool& b : poolSpawned_) b = false;
            break;
        default:
            break;
        }
    }
    if (vfx_.size() > 900) vfx_.erase(vfx_.begin(), vfx_.begin() + (vfx_.size() - 900));
}

void Renderer::setCamera(const Vec3& eye, float yaw, float pitch, float fovY, float zn, float zf, float roll) {
    camPos_ = eye;
    camYawRender_ = yaw;
    Vec3 dir = anglesToDir(yaw, pitch);
    view_ = Mat4::lookAtLH(eye, eye + dir, {0, 1, 0});
    if (std::fabs(roll) > 1e-5f) view_ = view_ * Mat4::rotationZ(roll);
    proj_ = Mat4::perspectiveLH(fovY, width_ / float(height_), zn, zf);
    unjitProj_ = proj_;
    unjitViewProj_ = view_ * unjitProj_;
    if (taaJitterActive_ && sceneW_ > 1 && sceneH_ > 1) {
        static constexpr float kHaltonX[8] = {0.5f, 0.25f, 0.75f, 0.125f, 0.625f, 0.375f, 0.875f, 0.0625f};
        static constexpr float kHaltonY[8] = {0.3333333f, 0.6666667f, 0.1111111f, 0.4444444f, 0.7777778f, 0.2222222f, 0.5555556f, 0.8888889f};
        const uint32_t ji = temporalFrame_ & 7u;
        const float jx = (kHaltonX[ji] - 0.5f) * 1.7f / static_cast<float>(sceneW_);
        const float jy = (kHaltonY[ji] - 0.5f) * 1.7f / static_cast<float>(sceneH_);
        proj_.m[2][0] += jx;
        proj_.m[2][1] += jy;
    }
    viewProj_ = view_ * proj_;
    camWorld_ = Mat4::rotationZ(-roll) * Mat4::rotationX(-pitch) * Mat4::rotationY(yaw) * Mat4::translation(eye.x, eye.y, eye.z);
}

void Renderer::uploadDrawTex(const Mat4& world, const Vec3& color, float alpha, bool unlit, ID3D11ShaderResourceView* srv,
                             float shadow, bool textured) {
    D3D11_MAPPED_SUBRESOURCE ms;
    if (FAILED(ctx_->Map(cb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return;
    DrawCb* cb = static_cast<DrawCb*>(ms.pData);
    std::memcpy(cb->world, world.m, sizeof(cb->world));
    std::memcpy(cb->viewProj, viewProj_.m, sizeof(cb->viewProj));
    {
        // Rows of the cofactor matrix = inverse-transpose * det, so non-uniform scales light correctly.
        Vec3 r0{world.m[0][0], world.m[0][1], world.m[0][2]};
        Vec3 r1{world.m[1][0], world.m[1][1], world.m[1][2]};
        Vec3 r2{world.m[2][0], world.m[2][1], world.m[2][2]};
        Vec3 c0 = cross(r1, r2), c1 = cross(r2, r0), c2 = cross(r0, r1);
        float det = dot(r0, c0);
        float inv = std::fabs(det) > 1e-12f ? 1.0f / det : 1.0f;
        float nm[16] = {c0.x * inv, c0.y * inv, c0.z * inv, 0, c1.x * inv, c1.y * inv, c1.z * inv, 0,
                        c2.x * inv, c2.y * inv, c2.z * inv, 0, 0, 0, 0, 1};
        std::memcpy(cb->normalMat, nm, sizeof(nm));
    }
    std::memcpy(cb->lightViewProj, lightViewProj_.m, sizeof(cb->lightViewProj));
    cb->material[0] = material_.spec;
    cb->material[1] = material_.gloss;
    cb->material[2] = material_.rim;
    cb->material[3] = material_.ambient;
    cb->color[0] = color.x;
    cb->color[1] = color.y;
    cb->color[2] = color.z;
    cb->color[3] = alpha;
    cb->camPos[0] = camPos_.x;
    cb->camPos[1] = camPos_.y;
    cb->camPos[2] = camPos_.z;
    cb->camPos[3] = unlit ? 1.0f : 0.0f;
    for (int i = 0; i < 6; ++i) {
        cb->amb[i * 4 + 0] = ambCube_[i].x;
        cb->amb[i * 4 + 1] = ambCube_[i].y;
        cb->amb[i * 4 + 2] = ambCube_[i].z;
        cb->amb[i * 4 + 3] = 0.0f;
    }
    cb->extra[0] = emissive_;
    cb->extra[1] = unlitGain_;
    cb->extra[2] = kSunIntensity;
    cb->extra[3] = (aoReady_ && aoUse_ && !unlit && alpha > 0.99f) ? (aoFullRes_ ? 2.0f : 1.0f) : 0.0f;
    for (int k = 0; k < 4; ++k) cb->surface[k] = surface_[k];
    cb->fog[0] = 45.0f;
    cb->fog[1] = 240.0f;
    cb->fog[2] = textured ? 1.0f : 0.0f;
    cb->fog[3] = shadow;
    cb->sunDir[0] = sunDir_.x;
    cb->sunDir[1] = sunDir_.y;
    cb->sunDir[2] = sunDir_.z;
    cb->sunDir[3] = useShadowMap_ ? 1.0f : 0.0f;
    ctx_->Unmap(cb_, 0);
    ID3D11ShaderResourceView* bound = srv ? srv : textures_[TexWhite];
    ctx_->PSSetShaderResources(0, 1, &bound);
}

void Renderer::uploadDraw(const Mat4& world, const Vec3& color, float alpha, bool unlit, int tex, float shadow) {
    uploadDrawTex(world, color, alpha, unlit, textures_[tex], shadow, tex != TexWhite);
}

void Renderer::drawSky(const Vec3& eye) {
    ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
    const Mat4 dome = Mat4::scale(300, 300, 300) * Mat4::translation(eye.x, eye.y, eye.z);
    if (psSky_) {
        Material saved = material_;
        material_.spec = static_cast<float>(GetTickCount64() % 3600000ULL) / 1000.0f; // cloud drift time
        static constexpr float kCloudCov[4] = {0.55f, 0.60f, 0.36f, 0.66f};
        material_.gloss = kCloudCov[std::clamp(lightingMood_, 0, 3)]; // cloud coverage threshold per mood
        material_.rim = lightningFlash_;                             // Mtl.z: active storm lightning flash (0..1)
        material_.ambient = lightningAz_;                            // Mtl.w: lightning strike azimuth (radians)
        const bool isToonSky = !levelModel_.empty() && levelModel_[0].toon;
        unlitGain_ = isToonSky ? 0.72f : 1.0f;
        ctx_->PSSetShader(psSky_, nullptr, 0);
        drawMesh(sky_, dome, {1, 1, 1}, 1.0f, true);
        ctx_->PSSetShader(ps_, nullptr, 0);
        material_ = saved;
        ctx_->OMSetDepthStencilState(dssDefault_, 0);
    } else {
        unlitGain_ = 1.15f; // sky brightness in linear HDR, matched to the sky light used by the baker
        drawMesh(sky_, dome, {1, 1, 1}, 1.0f, true);
        ctx_->OMSetDepthStencilState(dssDefault_, 0);
        Vec3 sunPos = eye + sunDir_ * 280.0f;
        unlitGain_ = 14.0f; // the sun disc is far brighter than anything else: it blooms
        drawMesh(sphere_, Mat4::scale(9, 9, 9) * Mat4::translation(sunPos.x, sunPos.y, sunPos.z), {1.0f, 0.97f, 0.88f}, 1.0f, true);
    }
    unlitGain_ = 1.6f;
}

void Renderer::drawMesh(const Mesh& m, const Mat4& world, const Vec3& color, float alpha, bool unlit, int tex, float shadow) {
    if (!m.vb) return;
    if (depthOnly_ && alpha < 0.99f) return; // see-through things stay out of the AO depth prepass
    uploadDraw(world, color, alpha, unlit, tex, shadow);
    UINT stride = sizeof(Vertex), offset = 0;
    ctx_->IASetVertexBuffers(0, 1, &m.vb, &stride, &offset);
    ctx_->IASetIndexBuffer(m.ib, DXGI_FORMAT_R32_UINT, 0);
    ctx_->DrawIndexed(m.indexCount, 0, 0);
    ++drawCalls_;
}

void Renderer::drawModelParts(const std::vector<ModelPart>& parts, const Mat4& world, const Mat4* bones, int boneCount,
                              float shadow, int team) {
    if (parts.empty()) return;
    if (bones && boneCb_ && boneCount > 0) {
        D3D11_MAPPED_SUBRESOURCE ms;
        if (SUCCEEDED(ctx_->Map(boneCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
            auto* out = static_cast<Mat4*>(ms.pData);
            for (int i = 0; i < kMaxSkinBones; ++i) out[i] = i < boneCount ? bones[i] : Mat4::identity();
            ctx_->Unmap(boneCb_, 0);
        }
    }
    // Colour passes shade skinned characters with their own shader; depth-only passes keep no pixel shader.
    const bool charShade = psChar_ && charCb_ && !depthOnly_ && !shadowPass_;
    if (charShade) {
        ctx_->VSSetConstantBuffers(2, 1, &charCb_);
        ctx_->PSSetConstantBuffers(2, 1, &charCb_);
        ctx_->PSSetShaderResources(6, 1, &skinDetail_);
    }
    auto drawList = [&](bool alpha) {
        float savedSurf0 = surface_[0];
        float savedClip = surface_[3];
        float savedRef = surface_[1], savedRefPaint = surface_[2];
        if (alpha) {
            float bf[4] = {0, 0, 0, 0};
            ctx_->OMSetBlendState(bsAlpha_, bf, 0xFFFFFFFF);
            surface_[3] = 0.06f; // skip near-empty texels so they neither show nor hide what is behind
        }
        for (const ModelPart& part : parts) {
            const bool inPass = part.cutout ? !alpha : part.alpha == alpha;
            if (!inPass || part.glass || (hideIronSights_ && part.ironSight) || (!hideIronSights_ && part.foldedSight) ||
                !part.vb || part.indexCount == 0)
                continue;
            if (part.cutout) surface_[3] = 0.5f; // alpha test (leaves)
            if (finishFilter_ == 1 && part.keepFinish) continue;  // a loadout finish: the parts that take it
            if (finishFilter_ == 2 && !part.keepFinish) continue; // ... the parts that keep their own look
            if (team >= 0 && part.team >= 0 && part.team != team) continue;
            if (boneMask_ && !maskLegsOnly_ && part.notArms) continue; // first-person arms (skip non-arm parts)
            if (part.modSlot >= 0) {
                const uint8_t choice = activeMod_ ? activeMod_->slot[part.modSlot + 1] : 0;
                if ((part.modMask & (1u << choice)) == 0) continue;
            }
            bool skin = part.skinned && bones && layoutSkin_ && vsSkin_;
            bool pbrStatic = !skin && !partPs_ && charShade && (part.normal || part.orm || part.metal > 0.01f || part.rough < 0.55f);
            ctx_->IASetInputLayout(skin ? layoutSkin_ : layout_);
            ctx_->VSSetShader(skin ? vsSkin_ : vs_, nullptr, 0);
            if (charShade) {
                ctx_->PSSetShader((skin || pbrStatic) ? psChar_ : (partPs_ ? partPs_ : ps_), nullptr, 0);
                if (skin || pbrStatic) {
                    D3D11_MAPPED_SUBRESOURCE cm;
                    if (SUCCEEDED(ctx_->Map(charCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &cm))) {
                        float* c = static_cast<float*>(cm.pData);
                        c[0] = skin ? static_cast<float>(part.shade) : 0.0f;
                        c[1] = part.normal ? static_cast<float>(part.normalY) : 0.0f;
                        c[2] = part.orm ? static_cast<float>(part.ormKind) : 0.0f;
                        c[3] = (skin && part.shade == ModelPart::Skin && skinDetail_) ? part.detail : 0.0f;
                        c[4] = part.rough;
                        c[5] = part.metal;
                        c[6] = part.normalStrength;
                        c[7] = skin ? part.sheen : 0.0f;
                        for (int b = 0; b < kMaxSkinBones; ++b) c[8 + b] = (skin && boneMask_) ? boneMask_[b] : 1.0f;
                        ctx_->Unmap(charCb_, 0);
                    }
                    ID3D11ShaderResourceView* maps[2] = {part.normal, part.orm};
                    ctx_->PSSetShaderResources(4, 2, maps);
                    surface_[0] = (skin && !boneMask_ && playerContrast_) ? 1.0f : 0.0f;
                }
            }
            if (partPs_) { // PSWeapon: the texture's typical luminance, plain and painted texels, and the part's maps
                surface_[1] = part.finishRef;
                surface_[2] = part.finishRefPaint;
                if (charShade && !skin) {
                    D3D11_MAPPED_SUBRESOURCE cm;
                    if (SUCCEEDED(ctx_->Map(charCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &cm))) {
                        float* c = static_cast<float*>(cm.pData);
                        std::memset(c, 0, sizeof(float) * 8);
                        c[0] = alpha ? 0.0f : 1.0f; // opaque weapon tag (HDR alpha 0 masks out SSR/sun-shaft bleed)
                        c[1] = part.normal ? static_cast<float>(part.normalY) : 0.0f;
                        c[2] = part.orm ? static_cast<float>(part.ormKind) : 0.0f;
                        c[4] = part.rough;
                        c[5] = part.metal;
                        c[6] = part.normalStrength;
                        for (int b = 0; b < kMaxSkinBones; ++b) c[8 + b] = 1.0f;
                        ctx_->Unmap(charCb_, 0);
                    }
                    ID3D11ShaderResourceView* maps[2] = {part.normal, part.orm};
                    ctx_->PSSetShaderResources(4, 2, maps);
                }
            }
            emissive_ = part.emissive * emissiveScale_;
            ID3D11ShaderResourceView* alb = part.albedo;
            if (part.modCamoGroup >= 0 && activeMod_ && activeModSlot_ >= 0) {
                if (ID3D11ShaderResourceView* camoSrv = models_.characterCamoAlbedo(activeModSlot_, activeMod_->slot[0], part.modCamoGroup))
                    alb = camoSrv;
            }
            if ((depthOnly_ || shadowPass_) && psCutoutDepth_) {
                ctx_->PSSetShader(part.cutout ? psCutoutDepth_ : nullptr, nullptr, 0);
            }
            uploadDrawTex(world, {part.tint[0], part.tint[1], part.tint[2]}, 1.0f, false, alb ? alb : textures_[TexWhite],
                          shadow, true);
            UINT stride = part.stride, offset = 0;
            ctx_->IASetVertexBuffers(0, 1, &part.vb, &stride, &offset);
            ctx_->IASetIndexBuffer(part.ib, DXGI_FORMAT_R32_UINT, 0);
            ctx_->DrawIndexed(part.indexCount, 0, 0);
            ++drawCalls_;
            if (part.cutout) surface_[3] = savedClip;
        }
        if ((depthOnly_ || shadowPass_) && psCutoutDepth_) {
            ctx_->PSSetShader(nullptr, nullptr, 0);
        }
        if (alpha) {
            float bf[4] = {0, 0, 0, 0};
            ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
        }
        surface_[0] = savedSurf0;
        surface_[3] = savedClip;
        surface_[1] = savedRef;
        surface_[2] = savedRefPaint;
    };
    drawList(false);
    if (!depthOnly_) drawList(true);
    emissive_ = 0.0f;
    ctx_->IASetInputLayout(layout_);
    ctx_->VSSetShader(vs_, nullptr, 0);
    if (charShade) {
        ctx_->PSSetShader(ps_, nullptr, 0);
        ID3D11ShaderResourceView* none[3] = {nullptr, nullptr, nullptr};
        ctx_->PSSetShaderResources(4, 3, none);
    }
}

const wm::Rig& Renderer::weaponRig(WeaponId w, Team team) const {
    const WeaponAsset* asset = models_.weapon(w, team);
    const wm::Rig& base = asset ? asset->rig : wm::model(w).rig;
    const WeaponCalibration& cal = weaponCalibration(w);
    if (!cal.active) return base;
    const size_t idx = static_cast<size_t>(w);
    if (idx >= static_cast<size_t>(WeaponId::Count)) return base;
    wm::Rig& adj = calRigCache_[idx];
    adj = base;
    adj.grip += cal.gripOff;
    adj.muzzle += cal.muzzleOff;
    adj.scopeEye += cal.scopeOff;
    adj.sight += cal.scopeOff;
    adj.ironRear += cal.scopeOff;
    adj.ironFront += cal.scopeOff;
    return adj;
}

void Renderer::queueAlpha(const Mat4& world, const Vec3& color, float alpha, bool unlit, bool sphere, const Vec3& p) {
    if (alpha <= 0.003f) return;
    alphaDraws_.push_back({lengthSq(p - camPos_), world, color, alpha, unlit, sphere});
}

void Renderer::queueAlphaMesh(const Mesh& mesh, const Mat4& world, const Vec3& color, float alpha, bool unlit, const Vec3& p) {
    if (alpha <= 0.003f) return;
    alphaDraws_.push_back({lengthSq(p - camPos_), world, color, alpha, unlit, false, &mesh});
}

void Renderer::flushAlpha() {
    std::sort(alphaDraws_.begin(), alphaDraws_.end(), [](const AlphaDraw& a, const AlphaDraw& b) { return a.dist > b.dist; });
    float bf[4] = {0, 0, 0, 0};
    ctx_->OMSetBlendState(bsAlpha_, bf, 0xFFFFFFFF);
    ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
    for (const auto& d : alphaDraws_) {
        drawMesh(d.mesh ? *d.mesh : (d.sphere ? sphere_ : cube_), d.world, d.color, d.alpha, d.unlit);
    }
    alphaDraws_.clear();
    ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
    ctx_->OMSetDepthStencilState(dssDefault_, 0);
}

void Renderer::drawLevelModel() {
    if (levelModel_.empty()) return;
    const bool isLit = levelModel_[0].lit;
    const bool isToon = levelModel_[0].toon;
    auto uploadLevelCb = [&](const ModelPart& part) {
        if (!levelCb_) return;
        D3D11_MAPPED_SUBRESOURCE lm;
        if (FAILED(ctx_->Map(levelCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &lm))) return;
        const float v[24] = {
            part.normal ? static_cast<float>(part.normalY) : 0.0f,
            part.orm ? static_cast<float>(part.ormKind) : 0.0f,
            part.rough,
            part.metal,
            part.normalStrength,
            hasProbeVol_ ? 1.0f : 0.0f,
            static_cast<float>(lightingMood_),
            realismFx_ ? 1.0f : 0.0f,
            probeOrigin_.x, probeOrigin_.y, probeOrigin_.z, part.windAmp,
            probeInvStep_.x, probeInvStep_.y, probeInvStep_.z, 0.0f,
            probeInvDim_.x, probeInvDim_.y, probeInvDim_.z, 0.0f,
            part.pomDepth, part.puddleLevel, part.subsurface, part.microDetail,
        };
        std::memcpy(lm.pData, v, sizeof(v));
        ctx_->Unmap(levelCb_, 0);
    };
    if (isLit) {
        if (!depthOnly_ && !shadowPass_ && (!psLevelPbr_ || !levelCb_)) {
            setMaterial({0.06f, 14.0f, 0.02f, 1.0f});
            drawModelParts(levelModel_, Mat4::identity(), nullptr, 0, 1.0f, -1);
            resetMaterial();
            return;
        }
        float bf[4] = {0, 0, 0, 0};
        ctx_->IASetInputLayout(layout_);
        ctx_->VSSetShader(vs_, nullptr, 0);
        if (levelCb_) ctx_->VSSetConstantBuffers(6, 1, &levelCb_);
        const bool colorPass = !depthOnly_ && !shadowPass_;
        if (colorPass) {
            ctx_->PSSetShader(psLevelPbr_, nullptr, 0);
            ctx_->PSSetConstantBuffers(6, 1, &levelCb_);
            if (linearClamp_) ctx_->PSSetSamplers(2, 1, &linearClamp_);
            if (hasProbeVol_) ctx_->PSSetShaderResources(9, 3, probeSrv_);
        } else {
            ctx_->PSSetShader(nullptr, nullptr, 0);
        }
        setMaterial({0.06f, 14.0f, 0.02f, 1.0f});
        bool windVsActive = false;
        for (int pass = 0; pass < 2; ++pass) {
            if (pass == 1 && !colorPass) break;
            if (pass == 1) {
                ctx_->OMSetBlendState(bsAlpha_, bf, 0xFFFFFFFF);
                ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
            }
            for (const ModelPart& part : levelModel_) {
                const bool isBlend = part.alpha && !part.cutout;
                if (isBlend != (pass == 1) || !part.vb || part.indexCount == 0) continue;
                emissive_ = part.emissive;
                surface_[3] = part.cutout ? 0.5f : (isBlend ? 0.02f : 0.0f);
                const bool wantWind = part.windAmp > 0.001f && vsLevelWind_ && levelCb_;
                if (wantWind != windVsActive) {
                    ctx_->VSSetShader(wantWind ? vsLevelWind_ : vs_, nullptr, 0);
                    windVsActive = wantWind;
                }
                if (colorPass || wantWind) uploadLevelCb(part);
                if (colorPass) {
                    ID3D11ShaderResourceView* maps[2] = {part.normal, part.orm};
                    ctx_->PSSetShaderResources(4, 2, maps);
                } else if (psCutoutDepth_) {
                    ctx_->PSSetShader(part.cutout ? psCutoutDepth_ : nullptr, nullptr, 0);
                }
                uploadDrawTex(Mat4::identity(), {part.tint[0], part.tint[1], part.tint[2]}, 1.0f, false,
                              part.albedo ? part.albedo : textures_[TexWhite], 1.0f, true);
                UINT stride = part.stride, offset = 0;
                ctx_->IASetVertexBuffers(0, 1, &part.vb, &stride, &offset);
                ctx_->IASetIndexBuffer(part.ib, DXGI_FORMAT_R32_UINT, 0);
                ctx_->DrawIndexed(part.indexCount, 0, 0);
            }
        }
        if (windVsActive) ctx_->VSSetShader(vs_, nullptr, 0);
        ID3D11Buffer* nullCb = nullptr;
        ctx_->VSSetConstantBuffers(6, 1, &nullCb);
        emissive_ = 0.0f;
        surface_[3] = 0.0f;
        resetMaterial();
        ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dssDefault_, 0);
        if (colorPass) {
            ID3D11ShaderResourceView* none2[2] = {nullptr, nullptr};
            ID3D11ShaderResourceView* none3[3] = {nullptr, nullptr, nullptr};
            ctx_->PSSetShaderResources(4, 2, none2);
            ctx_->PSSetShaderResources(9, 3, none3);
            ctx_->PSSetConstantBuffers(6, 1, &nullCb);
            ctx_->PSSetShader(ps_, nullptr, 0);
        } else {
            ctx_->PSSetShader(nullptr, nullptr, 0);
        }
        return;
    }
    float bf[4] = {0, 0, 0, 0};
    ctx_->IASetInputLayout(layout_);
    ctx_->VSSetShader(vs_, nullptr, 0);
    const bool colorPass = !depthOnly_ && !shadowPass_;
    ctx_->PSSetShader(colorPass ? psBaked_ : nullptr, nullptr, 0);
    if (colorPass && !isToon && levelCb_) ctx_->PSSetConstantBuffers(6, 1, &levelCb_);
    setMaterial({0.0f, 1.0f, 0.0f, isToon ? 0.86f : 1.3f}); // Mtl.w paired with fixed 0.90 toon exposure (calm matte Shopify Skate tones)
    surface_[0] = isToon ? 1.0f : 0.0f;                     // Surf.x > 0.5 activates comic 2-tone cel shading in PSBaked
    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 1 && !colorPass) break;
        if (pass == 1) {
            ctx_->OMSetBlendState(bsAlpha_, bf, 0xFFFFFFFF);
            ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
        }
        for (const ModelPart& part : levelModel_) {
            if (!colorPass && part.inkHull) continue; // silhouette ink hulls must not self-shadow their inner meshes
            const bool isBlend = part.alpha && !part.cutout;
            if (isBlend != (pass == 1) || !part.vb || part.indexCount == 0) continue;
            emissive_ = part.emissive;
            surface_[1] = part.inkHull ? 1.0f : 0.0f; // Surf.y > 0.5: inverted-hull comic silhouette clipping
            surface_[3] = part.cutout ? 0.5f : (isBlend ? 0.02f : 0.0f);
            if (colorPass && !isToon && levelCb_) {
                uploadLevelCb(part);
                ID3D11ShaderResourceView* maps[2] = {part.normal, part.orm};
                ctx_->PSSetShaderResources(4, 2, maps);
            } else if (!colorPass && psCutoutDepth_) {
                ctx_->PSSetShader(part.cutout ? psCutoutDepth_ : nullptr, nullptr, 0);
            }
            const Vec3 colTint = isToon ? Vec3{part.tint[0], part.tint[1], part.tint[2]} : Vec3{1, 1, 1};
            uploadDrawTex(Mat4::identity(), colTint, 1.0f, false, part.albedo ? part.albedo : textures_[TexWhite], 1.0f, true);
            UINT stride = part.stride, offset = 0;
            ctx_->IASetVertexBuffers(0, 1, &part.vb, &stride, &offset);
            ctx_->IASetIndexBuffer(part.ib, DXGI_FORMAT_R32_UINT, 0);
            ctx_->DrawIndexed(part.indexCount, 0, 0);
        }
    }
    emissive_ = 0.0f;
    surface_[0] = 0.0f;
    surface_[1] = 0.0f;
    surface_[3] = 0.0f;
    resetMaterial();
    ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
    ctx_->OMSetDepthStencilState(dssDefault_, 0);
    if (colorPass && !isToon && levelCb_) {
        ID3D11ShaderResourceView* none2[2] = {nullptr, nullptr};
        ID3D11Buffer* nullCb = nullptr;
        ctx_->PSSetShaderResources(4, 2, none2);
        ctx_->PSSetConstantBuffers(6, 1, &nullCb);
    }
    ctx_->PSSetShader(colorPass ? ps_ : nullptr, nullptr, 0);
}

void Renderer::drawWorld() {
    // A level built from a model: the model is what is seen, plus the boxes it does not draw (added in the editor) and
    // the props.
    const bool model = !levelModel_.empty() && psBaked_ && !levelModelHidden_;
    if (model) drawLevelModel();
    if (!world_.vb || !vsWorld_ || !psWorld_ || !layoutWorld_) {
        if (model) {
            drawDestructibleBoxes();
            drawProps();
            drawModelProps();
        }
        return;
    }
    UINT stride = sizeof(WorldVertex), offset = 0;
    float bf[4] = {0, 0, 0, 0};
    ctx_->IASetInputLayout(layoutWorld_);
    ctx_->VSSetShader(vsWorld_, nullptr, 0);
    ctx_->PSSetShader(depthOnly_ ? nullptr : psWorld_, nullptr, 0);
    ctx_->PSSetShaderResources(2, 1, &lightmapSrv_);
    ctx_->PSSetSamplers(2, 1, &linearClamp_);
    ctx_->IASetVertexBuffers(0, 1, &world_.vb, &stride, &offset);
    ctx_->IASetIndexBuffer(world_.ib, DXGI_FORMAT_R32_UINT, 0);
    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 1 && depthOnly_) break;
        if (pass == 1) {
            ctx_->OMSetBlendState(bsAlpha_, bf, 0xFFFFFFFF);
            ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
        }
        for (const auto& b : worldBatches_) {
            if (b.alpha != (pass == 1) || (model && b.inModel)) continue;
            // Dev materials: flat test-room colours with only a hint of specular; light panels glow.
            if (b.tex >= TexDevOrange && b.tex <= TexDevLight) setMaterial({0.05f, 14.0f, 0.0f, 1.0f});
            else resetMaterial();
            emissive_ = b.emissive ? 3.2f : 0.0f;
            // Photo-scanned materials: bind their normal and roughness/AO maps.
            bool pbr = b.tex < kPbrMats && matPbr_[b.tex];
            bool antiTile = pbr && (b.tex == TexGround || b.tex == TexAsphalt || b.tex == TexSandstone ||
                                    b.tex == TexConcrete || b.tex == TexGrass || b.tex == TexGravel ||
                                    b.tex == TexPlaster || b.tex == TexRoof);
            surface_[0] = pbr ? 1.0f : 0.0f;
            surface_[1] = antiTile ? 1.0f : 0.0f;
            surface_[2] = 1.0f;
            surface_[3] = (b.tex == TexMetal || b.tex == TexDevMetal) ? 0.82f : 0.0f;
            if (pbr) {
                ID3D11ShaderResourceView* maps[2] = {matNormal_[b.tex], matRao_[b.tex]};
                ctx_->PSSetShaderResources(4, 2, maps);
            }
            uploadDraw(Mat4::identity(), {1, 1, 1}, 1.0f, false, b.tex, 1.0f);
            ctx_->DrawIndexed(b.indexCount, b.startIndex, b.baseVertex);
        }
    }
    emissive_ = 0.0f;
    for (float& s : surface_) s = 0.0f;
    resetMaterial();
    ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
    ctx_->OMSetDepthStencilState(dssDefault_, 0);
    ctx_->IASetInputLayout(layout_);
    ctx_->VSSetShader(vs_, nullptr, 0);
    ctx_->PSSetShader(depthOnly_ ? nullptr : ps_, nullptr, 0);
    // Overhead cables (dark rubber with a little sheen), lit like other dynamic objects.
    if (cables_.vb) {
        setMaterial({0.22f, 24.0f, 0.0f, 1.0f});
        drawMesh(cables_, Mat4::identity(), {0.035f, 0.033f, 0.030f}, 1.0f, false, TexWhite, 1.0f);
        resetMaterial();
    }
    drawDestructibleBoxes();
    drawProps();
    drawModelProps();
}

const std::vector<ModelPart>* Renderer::propModelParts(int index) {
    const auto& cat = propModels();
    if (index < 0 || index >= static_cast<int>(cat.size())) return nullptr;
    if (propModelParts_.size() < cat.size()) {
        propModelParts_.resize(cat.size());
        propModelTried_.resize(cat.size(), 0);
    }
    if (!propModelTried_[index]) {
        propModelTried_[index] = 1;
        models_.loadLevelModel(cat[index].path, propModelParts_[index], true);
    }
    return propModelParts_[index].empty() ? nullptr : &propModelParts_[index];
}

void Renderer::drawPropModelAt(int index, const Mat4& world, const Vec3& pos) {
    const auto& cat = propModels();
    if (index < 0 || index >= static_cast<int>(cat.size())) return;
    const PropModelDef& d = cat[index];
    const float sx = length({world.m[0][0], world.m[0][1], world.m[0][2]});
    const float sy = length({world.m[1][0], world.m[1][1], world.m[1][2]});
    const float sz = length({world.m[2][0], world.m[2][1], world.m[2][2]});
    const float maxS = std::max({1.0f, sx, sy, sz});
    const Vec3 centre = pos + Vec3{0.0f, (d.lo.y + d.hi.y) * 0.5f * std::max(0.25f, sy), 0.0f};
    const float radius = 0.5f * length(d.hi - d.lo) * maxS;
    if (lengthSq(centre - camPos_) > (450.0f + radius) * (450.0f + radius)) return; // far off
    const std::vector<ModelPart>* parts = propModelParts(index);
    if (!parts) return;
    if (!depthOnly_ && !shadowPass_) setAmbientAt(centre);
    setMaterial({0.12f, 16.0f, 0.04f, 1.0f});
    drawModelParts(*parts, world, nullptr, 0, 1.0f);
    resetMaterial();
}

void Renderer::drawModelProps() {
    for (const MapProp& p : getGameMap().props)
        if (p.type == PropType::Model)
            drawPropModelAt(p.variant, Mat4::scale(p.scaleX, p.scaleY, p.scaleZ) * Mat4::rotationY(p.yaw) * Mat4::translation(p.x, p.y, p.z), {p.x, p.y, p.z});
    drawDoors();
    drawGlassBoxes();
}

void Renderer::updateDoors(const GameState* s, float dt) {
    const auto& props = getGameMap().props;
    doorOpen_.resize(props.size(), 0.0f);
    doorDir_.resize(props.size(), 1.0f);
    doorBroken_.assign(props.size(), 0);
    if (s && !s->doors.empty()) {
        for (const DoorState& ds : s->doors) {
            if (ds.propIdx >= 0 && ds.propIdx < static_cast<int>(props.size())) {
                doorOpen_[ds.propIdx] = ds.open;
                doorDir_[ds.propIdx] = ds.dir;
                doorBroken_[ds.propIdx] = ds.broken ? 1 : 0;
            }
        }
    } else {
        for (size_t i = 0; i < props.size(); ++i) {
            const MapProp& p = props[i];
            if (p.type != PropType::Door) continue;
            float want = 0.0f;
            if (s)
                for (const Player& pl : s->players) {
                    if (!pl.alive) continue;
                    const float dx = pl.pos.x - p.x, dz = pl.pos.z - p.z;
                    if (dx * dx + dz * dz < 2.6f * 2.6f && std::fabs(pl.pos.y - p.y) < 2.0f) want = 1.0f;
                }
            doorOpen_[i] += (want - doorOpen_[i]) * std::min(1.0f, dt * (want > doorOpen_[i] ? 5.0f : 2.0f));
        }
    }
    if (s) {
        drumVis_ = s->drums;
        boxHealthVis_ = s->boxHealth;
    } else {
        drumVis_.clear();
        boxHealthVis_.clear();
    }
}

void Renderer::drawDoors() {
    const auto& props = getGameMap().props;
    for (size_t i = 0; i < props.size(); ++i) {
        const MapProp& p = props[i];
        if (p.type != PropType::Door) continue;
        const float w = p.length * std::max(0.25f, p.scaleX), h = (p.count / 100.0f) * std::max(0.25f, p.scaleY);
        const float open = i < doorOpen_.size() ? doorOpen_[i] : 0.0f;
        const float dir = i < doorDir_.size() ? doorDir_[i] : 1.0f;
        const Mat4 frame = Mat4::rotationY(p.yaw) * Mat4::translation(p.x, p.y, p.z); // x along the wall, z through it
        const Vec3 wood = p.variant == 1 ? Vec3{0.42f, 0.44f, 0.46f} : Vec3{0.55f, 0.40f, 0.28f};
        const int tex = p.variant == 1 ? TexMetal : TexTrim;
        if (!depthOnly_ && !shadowPass_) setAmbientAt({p.x, p.y + 1.2f, p.z});
        setMaterial({0.18f, 18.0f, 0.04f, 1.0f});
        // Frame: two jambs and a head, proud of the wall on both faces.
        const float fw = 0.07f, fd = 0.22f;
        drawMesh(cube_, Mat4::scale(fw, h + fw, fd) * Mat4::translation(-w * 0.5f + fw * 0.5f, (h + fw) * 0.5f, 0.0f) * frame, wood * 0.8f, 1.0f, false, TexTrim);
        drawMesh(cube_, Mat4::scale(fw, h + fw, fd) * Mat4::translation(w * 0.5f - fw * 0.5f, (h + fw) * 0.5f, 0.0f) * frame, wood * 0.8f, 1.0f, false, TexTrim);
        drawMesh(cube_, Mat4::scale(w, fw, fd) * Mat4::translation(0.0f, h + fw * 0.5f, 0.0f) * frame, wood * 0.8f, 1.0f, false, TexTrim);
        // The leaf, hinged on the left jamb, swinging away from whoever opened/blasted it up to 95 degrees (omitted if breached!).
        const bool broken = i < doorBroken_.size() && doorBroken_[i] != 0;
        if (!broken) {
            const float lw = w - fw * 2.0f - 0.01f, lh = h - 0.02f, lt = 0.045f;
            const float ang = -open * 1.658f * dir;
            const Mat4 hinge = Mat4::rotationY(ang) * Mat4::translation(-w * 0.5f + fw, 0.0f, 0.0f) * frame;
            drawMesh(cube_, Mat4::scale(lw, lh, lt) * Mat4::translation(lw * 0.5f, lh * 0.5f + 0.01f, 0.0f) * hinge, wood, 1.0f, false, tex);
            // Handles on both faces.
            for (float side : {-1.0f, 1.0f})
                drawMesh(cube_, Mat4::scale(0.12f, 0.03f, 0.03f) * Mat4::translation(lw - 0.12f, 1.0f, side * (lt * 0.5f + 0.035f)) * hinge,
                         {0.75f, 0.70f, 0.55f});
        }
        resetMaterial();
    }
}

void Renderer::drawDestructibleBoxes() {
    const GameMap& map = getGameMap();
    for (size_t bi = 0; bi < map.boxes.size(); ++bi) {
        const MapBox& b = map.boxes[bi];
        const bool isCrate = isDestructibleCrateBox(b);
        const bool isLight = (b.mat == SurfaceMat::DevLight && !b.inModel && b.prop == 0);
        if (!isCrate && !isLight) continue;
        Vec3 c{(b.minX + b.maxX) * 0.5f, (b.minY + b.maxY) * 0.5f, (b.minZ + b.maxZ) * 0.5f};
        Vec3 sz{std::max(0.02f, b.maxX - b.minX), std::max(0.02f, b.maxY - b.minY), std::max(0.02f, b.maxZ - b.minZ)};
        Mat4 w = Mat4::scale(sz.x, sz.y, sz.z) * Mat4::translation(c.x, c.y, c.z);
        if (isCrate) {
            if (b.broken) continue; // shattered wooden crate vanishes cleanly from color, shadows, and depth prepass!
            if (!depthOnly_ && !shadowPass_) setAmbientAt(c);
            float shade = 0.90f + 0.16f * hashf(static_cast<int>(b.minX * 10.0f), static_cast<int>(b.minZ * 10.0f));
            // Progressive splinter/damage darkening as bullets chew through the crate's 115 HP.
            float dmg = 0.0f;
            if (bi < boxHealthVis_.size() && boxHealthVis_[bi] > 0.0f && boxHealthVis_[bi] < 115.0f)
                dmg = clampf(1.0f - boxHealthVis_[bi] / 115.0f, 0.0f, 1.0f);
            Vec3 tint{shade * (1.0f - 0.30f * dmg), shade * (1.0f - 0.36f * dmg), shade * (1.0f - 0.42f * dmg)};
            setMaterial({0.10f, 14.0f, 0.03f, 1.0f});
            const int tex = (b.mat == SurfaceMat::DevWood) ? TexDevWood : TexCrate;
            drawMesh(cube_, w, tint, 1.0f, false, tex, 1.0f);
            resetMaterial();
        } else {
            if (!depthOnly_ && !shadowPass_) setAmbientAt(c);
            if (!b.broken) {
                emissive_ = 3.2f;
                drawMesh(cube_, w, {1.0f, 0.98f, 0.92f}, 1.0f, false, TexDevLight, 1.0f);
                emissive_ = 0.0f;
            } else {
                // Shot-out light fixture remains as a dark busted ceiling panel (zero emission).
                setMaterial({0.25f, 28.0f, 0.05f, 1.0f});
                drawMesh(cube_, w, {0.07f, 0.075f, 0.085f}, 1.0f, false, TexDevMetal, 1.0f);
                resetMaterial();
            }
        }
    }
}

void Renderer::drawGlassBoxes() {
    if (depthOnly_ || shadowPass_) return;
    const GameMap& map = getGameMap();
    bool anyGlass = false;
    for (const MapBox& b : map.boxes)
        if (b.mat == SurfaceMat::Glass) { anyGlass = true; break; }
    if (!anyGlass) return;
    // Draw slim architectural outer window frames (they remain standing even after the glass pane shatters).
    setMaterial({0.28f, 36.0f, 0.06f, 1.0f});
    for (const MapBox& b : map.boxes) {
        if (b.mat != SurfaceMat::Glass) continue;
        Vec3 c{(b.minX + b.maxX) * 0.5f, (b.minY + b.maxY) * 0.5f, (b.minZ + b.maxZ) * 0.5f};
        Vec3 sz{std::max(0.02f, b.maxX - b.minX), std::max(0.02f, b.maxY - b.minY), std::max(0.02f, b.maxZ - b.minZ)};
        setAmbientAt(c);
        const float ft = 0.045f;
        const float fd = std::max(0.05f, std::min(sz.x, sz.z) + 0.025f);
        const bool alongX = sz.x >= sz.z;
        const Vec3 frameCol{0.14f, 0.15f, 0.17f};
        if (alongX) {
            drawMesh(cube_, Mat4::scale(sz.x, ft, fd) * Mat4::translation(c.x, b.minY + ft * 0.5f, c.z), frameCol, 1.0f, false, TexTrim);
            drawMesh(cube_, Mat4::scale(sz.x, ft, fd) * Mat4::translation(c.x, b.maxY - ft * 0.5f, c.z), frameCol, 1.0f, false, TexTrim);
            drawMesh(cube_, Mat4::scale(ft, sz.y, fd) * Mat4::translation(b.minX + ft * 0.5f, c.y, c.z), frameCol, 1.0f, false, TexTrim);
            drawMesh(cube_, Mat4::scale(ft, sz.y, fd) * Mat4::translation(b.maxX - ft * 0.5f, c.y, c.z), frameCol, 1.0f, false, TexTrim);
            if (!b.inModel && b.kind == BoxKind::Wall && sz.x >= 2.2f) {
                drawMesh(cube_, Mat4::scale(ft * 0.72f, sz.y - ft * 2.0f, fd * 0.85f) * Mat4::translation(c.x, c.y, c.z), frameCol, 1.0f, false, TexTrim);
            }
        } else {
            drawMesh(cube_, Mat4::scale(fd, ft, sz.z) * Mat4::translation(c.x, b.minY + ft * 0.5f, c.z), frameCol, 1.0f, false, TexTrim);
            drawMesh(cube_, Mat4::scale(fd, ft, sz.z) * Mat4::translation(c.x, b.maxY - ft * 0.5f, c.z), frameCol, 1.0f, false, TexTrim);
            drawMesh(cube_, Mat4::scale(fd, sz.y, ft) * Mat4::translation(c.x, c.y, b.minZ + ft * 0.5f), frameCol, 1.0f, false, TexTrim);
            drawMesh(cube_, Mat4::scale(fd, sz.y, ft) * Mat4::translation(c.x, c.y, b.maxZ - ft * 0.5f), frameCol, 1.0f, false, TexTrim);
            if (!b.inModel && b.kind == BoxKind::Wall && sz.z >= 2.2f) {
                drawMesh(cube_, Mat4::scale(fd * 0.85f, sz.y - ft * 2.0f, ft * 0.72f) * Mat4::translation(c.x, c.y, c.z), frameCol, 1.0f, false, TexTrim);
            }
        }
    }
    resetMaterial();
    // Draw intact translucent reflective glass panes (and jagged corner remnants after shattering!).
    float bf[4] = {0, 0, 0, 0};
    ctx_->OMSetBlendState(bsAlpha_, bf, 0xFFFFFFFF);
    ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
    setMaterial({0.95f, 110.0f, 0.30f, 0.90f});
    for (const MapBox& b : map.boxes) {
        if (b.mat != SurfaceMat::Glass) continue;
        Vec3 c{(b.minX + b.maxX) * 0.5f, (b.minY + b.maxY) * 0.5f, (b.minZ + b.maxZ) * 0.5f};
        Vec3 sz{std::max(0.02f, b.maxX - b.minX), std::max(0.02f, b.maxY - b.minY), std::max(0.02f, b.maxZ - b.minZ)};
        setAmbientAt(c);
        const bool alongX = sz.x >= sz.z;
        if (!b.broken) {
            Mat4 w = Mat4::scale(sz.x, sz.y, sz.z) * Mat4::translation(c.x, c.y, c.z);
            drawMesh(cube_, w, {0.62f, 0.82f, 0.90f}, 0.25f, false, TexWhite);
            // Crisp diagonal glass sky-glare reflection streaks so intact panes read unmistakably as clear plate glass.
            if (!b.inModel && b.kind == BoxKind::Wall && sz.y >= 0.6f) {
                const float span = alongX ? sz.x : sz.z;
                const float thick = std::min(sz.x, sz.z) + 0.004f;
                const float streakH = std::min(span, sz.y) * 0.68f;
                for (int s = 0; s < 2; ++s) {
                    const float gw = (s == 0) ? 0.055f : 0.024f;
                    const float off = (s == 0) ? -span * 0.14f : (-span * 0.14f + 0.085f);
                    const float gh = (s == 0) ? streakH : streakH * 0.72f;
                    if (alongX) {
                        Mat4 gl = Mat4::scale(gw, gh, thick) * Mat4::rotationZ(0.46f) * Mat4::translation(c.x + off, c.y + sz.y * 0.04f, c.z);
                        drawMesh(cube_, gl, {0.92f, 0.98f, 1.0f}, (s == 0) ? 0.09f : 0.055f, false, TexWhite);
                    } else {
                        Mat4 gl = Mat4::scale(thick, gh, gw) * Mat4::rotationX(0.46f) * Mat4::translation(c.x, c.y + sz.y * 0.04f, c.z + off);
                        drawMesh(cube_, gl, {0.92f, 0.98f, 1.0f}, (s == 0) ? 0.09f : 0.055f, false, TexWhite);
                    }
                }
            }
        } else if (!b.inModel && b.kind == BoxKind::Wall) {
            // Organic razor-sharp jagged broken-glass teeth clinging inside all four edges of the shattered window frame!
            const float ft = 0.045f;
            const float span = alongX ? sz.x : sz.z;
            const float ct = std::max(0.010f, std::min(sz.x, sz.z) * 0.35f);
            const int seed = static_cast<int>(std::lround((b.minX * 31.0f + b.minZ * 57.0f + b.minY * 19.0f) * 10.0f));
            const Vec3 remCol{0.66f, 0.86f, 0.94f};
            // Orient shard prism so its flat face lies in the window plane (alongX: XY plane; alongZ: ZY plane).
            const Mat4 planeRot = alongX ? Mat4::rotationX(kPi * 0.5f) : (Mat4::rotationX(kPi * 0.5f) * Mat4::rotationY(kPi * 0.5f));
            auto drawTooth = [&](float uFrac, float yPos, float w, float h, float roll, int vIdx, float alpha) {
                const float u = clampf(uFrac, 0.04f, 0.96f);
                const Vec3 pos = alongX ? Vec3{lerpf(b.minX + ft, b.maxX - ft, u), yPos, c.z}
                                        : Vec3{c.x, yPos, lerpf(b.minZ + ft, b.maxZ - ft, u)};
                Mat4 m = Mat4::scale(w, ct, h) * Mat4::rotationY(roll) * planeRot * Mat4::translation(pos.x, pos.y, pos.z);
                drawMesh(glassShard_[vIdx & 3], m, remCol, alpha, false, TexWhite);
            };
            // Bottom sill teeth (dense jagged shards standing up out of the sill)
            const int botN = std::clamp(static_cast<int>(span * 4.2f), 4, 12);
            for (int k = 0; k < botN; ++k) {
                if (hashf(seed, k + 10) < 0.22f) continue;
                const float uf = (k + 0.25f + 0.50f * hashf(seed, k + 20)) / static_cast<float>(botN);
                const float tw = 0.09f + 0.14f * hashf(seed, k + 30);
                const float th = 0.08f + 0.17f * hashf(seed, k + 40);
                const float roll = (hashf(seed, k + 50) - 0.5f) * 0.75f;
                drawTooth(uf, b.minY + ft + th * 0.34f, tw, th, roll, (seed + k) & 3, 0.38f);
            }
            // Top edge & corner hanging teeth
            const int topN = std::clamp(static_cast<int>(span * 2.8f), 3, 8);
            for (int k = 0; k < topN; ++k) {
                const float uf = (k + 0.2f + 0.6f * hashf(seed, k + 110)) / static_cast<float>(topN);
                const bool nearCorner = (uf < 0.22f || uf > 0.78f);
                if (!nearCorner && hashf(seed, k + 120) < 0.52f) continue;
                const float tw = 0.09f + 0.15f * hashf(seed, k + 130);
                const float th = (nearCorner ? 0.13f : 0.08f) + 0.14f * hashf(seed, k + 140);
                const float roll = kPi + (hashf(seed, k + 150) - 0.5f) * 0.65f;
                drawTooth(uf, b.maxY - ft - th * 0.34f, tw, th, roll, (seed + k + 1) & 3, 0.36f);
            }
            // Left & right jamb teeth jutting inward
            const int sideN = std::clamp(static_cast<int>(sz.y * 2.6f), 2, 6);
            for (int side = 0; side < 2; ++side) {
                for (int k = 0; k < sideN; ++k) {
                    if (hashf(seed + side * 71, k + 210) < 0.35f) continue;
                    const float vf = (k + 0.25f + 0.50f * hashf(seed + side * 71, k + 220)) / static_cast<float>(sideN);
                    const float py = lerpf(b.minY + ft + 0.08f, b.maxY - ft - 0.08f, vf);
                    const float tw = 0.09f + 0.15f * hashf(seed + side * 71, k + 230);
                    const float th = 0.08f + 0.13f * hashf(seed + side * 71, k + 240);
                    const float roll = (side == 0 ? -kPi * 0.5f : kPi * 0.5f) + (hashf(seed + side * 71, k + 250) - 0.5f) * 0.55f;
                    const float uOff = (side == 0) ? (tw * 0.34f / std::max(0.2f, span)) : (1.0f - tw * 0.34f / std::max(0.2f, span));
                    drawTooth(uOff, py, tw, th, roll, (seed + side + k + 2) & 3, 0.36f);
                }
            }
        }
    }
    resetMaterial();
    ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
    ctx_->OMSetDepthStencilState(dssDefault_, 0);
}

void Renderer::drawProps() {
    if (!vsProp_ || !psProp_ || !layoutProp_) return;
    bool any = !dynamicDrums_.empty();
    for (const Mesh& m : props_) any = any || m.vb;
    if (!any) return;
    UINT stride = sizeof(PropGpuVertex), offset = 0;
    ctx_->IASetInputLayout(layoutProp_);
    ctx_->VSSetShader(vsProp_, nullptr, 0);
    ctx_->PSSetShader(depthOnly_ ? nullptr : psProp_, nullptr, 0);
    resetMaterial();
    for (int k = 0; k < kPropMaterials; ++k) {
        const Mesh& m = props_[k];
        if (!m.vb) continue;
        bool maps = propNormal_[k] && propRao_[k];
        surface_[0] = maps ? 1.0f : 0.0f;
        surface_[1] = static_cast<float>(k);
        surface_[2] = 1.0f;
        surface_[3] = 0.0f;
        if (maps && !depthOnly_) {
            ID3D11ShaderResourceView* mp[2] = {propNormal_[k], propRao_[k]};
            ctx_->PSSetShaderResources(4, 2, mp);
        }
        uploadDrawTex(Mat4::identity(), {1, 1, 1}, 1.0f, false, propAlbedo_[k] ? propAlbedo_[k] : textures_[TexWhite], 1.0f, true);
        ctx_->IASetVertexBuffers(0, 1, &m.vb, &stride, &offset);
        ctx_->IASetIndexBuffer(m.ib, DXGI_FORMAT_R32_UINT, 0);
        ctx_->DrawIndexed(m.indexCount, 0, 0);
    }
    // Draw dynamic steel drums with live tipping / rolling physics (exploded red fuel drums vanish cleanly).
    for (const DynamicDrumMesh& dm : dynamicDrums_) {
        Vec3 pos = dm.basePos;
        float tilt = 0.0f, fallYaw = dm.yaw;
        bool gone = false;
        for (const DrumState& ds : drumVis_) {
            if (ds.propIdx == dm.propIdx) {
                pos = ds.pos;
                tilt = ds.tilt;
                fallYaw = ds.fallYaw;
                gone = ds.exploded;
                break;
            }
        }
        if (gone) continue;
        // Pivot around base; lift slightly by sin(tilt) * radius so the fallen barrel rests on its side rim.
        Mat4 world = tilt > 1e-3f
                         ? Mat4::rotationY(-fallYaw) * Mat4::rotationX(tilt) * Mat4::rotationY(fallYaw) *
                               Mat4::translation(pos.x, pos.y + std::sin(tilt) * prop::kDrumRadius, pos.z)
                         : Mat4::translation(pos.x, pos.y, pos.z);
        for (int k = 0; k < kPropMaterials; ++k) {
            const Mesh& m = dm.meshes[k];
            if (!m.vb) continue;
            bool maps = propNormal_[k] && propRao_[k];
            surface_[0] = maps ? 1.0f : 0.0f;
            surface_[1] = static_cast<float>(k);
            surface_[2] = 1.0f;
            surface_[3] = 0.0f;
            if (maps && !depthOnly_) {
                ID3D11ShaderResourceView* mp[2] = {propNormal_[k], propRao_[k]};
                ctx_->PSSetShaderResources(4, 2, mp);
            }
            uploadDrawTex(world, {1, 1, 1}, 1.0f, false, propAlbedo_[k] ? propAlbedo_[k] : textures_[TexWhite], 1.0f, true);
            ctx_->IASetVertexBuffers(0, 1, &m.vb, &stride, &offset);
            ctx_->IASetIndexBuffer(m.ib, DXGI_FORMAT_R32_UINT, 0);
            ctx_->DrawIndexed(m.indexCount, 0, 0);
        }
    }
    for (float& s : surface_) s = 0.0f;
    ctx_->IASetInputLayout(layout_);
    ctx_->VSSetShader(vs_, nullptr, 0);
    ctx_->PSSetShader(depthOnly_ ? nullptr : ps_, nullptr, 0);
}

const MapProp* Renderer::propAt(const Vec3& p) const {
    const GameMap& map = getGameMap();
    const float e = 0.02f;
    for (const MapBox& b : map.boxes) {
        if (b.prop == 0) continue;
        if (p.x < b.minX - e || p.x > b.maxX + e || p.y < b.minY - e || p.y > b.maxY + e || p.z < b.minZ - e || p.z > b.maxZ + e) continue;
        return propOf(map, b);
    }
    return nullptr;
}

Vec3 Renderer::snapToDetail(const Vec3& p, const Vec3& n, int* mat) const {
    int axis = std::fabs(n.x) > 0.9f ? 0 : std::fabs(n.y) > 0.9f ? 1 : std::fabs(n.z) > 0.9f ? 2 : -1;
    if (axis < 0 || detailBoxes_.empty()) return p;
    auto comp = [](const Vec3& v, int a) { return a == 0 ? v.x : a == 1 ? v.y : v.z; };
    float dir = comp(n, axis) > 0.0f ? 1.0f : -1.0f;
    Vec3 q = p;
    for (int pass = 0; pass < 3; ++pass) {
        Vec3 probe = q + n * 0.002f;
        bool moved = false;
        for (const MapBox& b : detailBoxes_) {
            if (probe.x <= b.minX || probe.x >= b.maxX || probe.y <= b.minY || probe.y >= b.maxY || probe.z <= b.minZ || probe.z >= b.maxZ)
                continue;
            float target = axis == 0 ? (dir > 0 ? b.maxX : b.minX) : axis == 1 ? (dir > 0 ? b.maxY : b.minY) : (dir > 0 ? b.maxZ : b.minZ);
            if ((target - comp(q, axis)) * dir <= 0.0f || std::fabs(target - comp(p, axis)) > 0.15f) continue; // only thin dressing
            if (axis == 0) q.x = target;
            else if (axis == 1) q.y = target;
            else q.z = target;
            if (mat) *mat = static_cast<int>(b.mat);
            moved = true;
            break;
        }
        if (!moved) break;
    }
    return q;
}

// Rifle optic: the AUG's own scope (loaded from its model) clamped onto the receiver top measured under the
// optic's footprint (rig.mount). Its eyepiece is what the eye lines up with when aiming.
static Mat4 opticPlacement(const wm::Rig& rig) { return Mat4::translation(0.0f, rig.mount.y, rig.mount.z); }

static Vec3 opticEyepiece(const wm::Rig& rig, const WeaponAsset* optic) {
    if (rig.ownScope) return rig.scopeEye; // a scope built into the gun (SG 553)
    Vec3 eye = optic ? optic->rig.sight : Vec3{0.0f, 0.04f, -0.08f};
    return eye + Vec3{0.0f, rig.mount.y, rig.mount.z};
}

void Renderer::drawRedDotSight(const wm::Rig& rig, const Mat4& base, float shadow, bool viewmodel, bool /*redDot*/) {
    const WeaponAsset* optic = models_.optic();
    if (!optic) return;
    Mat4 m = opticPlacement(rig) * base;
    Material mat{gunReflections_ ? (viewmodel ? 0.18f : 0.14f) : 0.0f, viewmodel ? 24.0f : 18.0f,
                 gunReflections_ ? 0.02f : 0.0f, viewmodel ? 0.95f : 1.0f};
    setMaterial(mat);
    drawModelParts(optic->parts, m, nullptr, 0, shadow);
    drawLensGlass(*optic, m, shadow, viewmodel);
}

// Lenses: clear multi-coated glass rather than the flat lens-mask texture. A dark, slightly green-blue tint lets you
// see a little way into the tube, while a glossy, strongly reflective surface picks up the sky, a fresnel rim at grazing
// angles and a sharp sun glint. The illuminated dot is only visible from behind the eyepiece, so nothing is painted on
// the glass when the scope isn't in use. Used for the fitted rifle optic and for scopes built into a gun model.
void Renderer::drawLensGlass(const WeaponAsset& optic, const Mat4& m, float shadow, bool viewmodel,
                             const Vec3* customTint, float customAlpha, bool studioPreview) {
    if (optic.lenses.empty()) return;
    // Small reflex / closed-tube / holographic sights with realistic subtly-tinted multi-coated optical glass:
    // Crystal-clear semi-transparent tint in Gunsmith & hip-fire (~24-30% opacity) with glossy Fresnel rim & AR sheen,
    // smoothly clearing center reflections in ADS while keeping a realistic subtle ~14% optical tint on the glass pane!
    if (customTint && customAlpha > 0.0f) {
        const float adsFade = (viewmodel && !studioPreview) ? smooth01(scopeBlend_ / 0.45f) : 0.0f;
        // Count how many glass panes this optic has (typically front + rear = 2) so stacked alpha stays crisp & realistic:
        // ~28-33% combined optical glass tint in Gunsmith/hip, smoothly clearing to a subtle ~13-15% tinted crystal pane in ADS!
        int glassPanes = 0;
        for (const ModelPart& part : optic.parts)
            if (part.glass && part.vb && part.indexCount > 0) ++glassPanes;
        const float paneFactor = glassPanes >= 2 ? 0.62f : 1.0f;
        const float paneAlpha = lerpf(customAlpha * paneFactor, std::min(customAlpha * 0.30f, 0.082f), adsFade);
        Material arGlass{gunReflections_ ? lerpf(1.45f, 0.52f, adsFade) : 0.0f, 180.0f,
                         gunReflections_ ? lerpf(0.70f, 0.28f, adsFade) : 0.0f, 0.44f};
        setMaterial(arGlass);
        float bf[4] = {0, 0, 0, 0};
        ctx_->OMSetBlendState(bsAlpha_, bf, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
        ctx_->IASetInputLayout(layout_);
        ctx_->VSSetShader(vs_, nullptr, 0);
        for (const ModelPart& part : optic.parts) {
            if (!part.glass || !part.vb || part.indexCount == 0) continue;
            uploadDrawTex(m, *customTint, paneAlpha, false, textures_[TexWhite], shadow, false);
            UINT stride = part.stride, offset = 0;
            ctx_->IASetVertexBuffers(0, 1, &part.vb, &stride, &offset);
            ctx_->IASetIndexBuffer(part.ib, DXGI_FORMAT_R32_UINT, 0);
            ctx_->DrawIndexed(part.indexCount, 0, 0);
        }
        // In Gunsmith inspection only (never in live ADS!), add a whisper-subtle diagonal AR studio sheen on the outer objective lens
        if (studioPreview && gunReflections_) {
            const float prevUnlit = unlitGain_;
            unlitGain_ = 0.85f;
            for (const WeaponAsset::Lens& L : optic.lenses) {
                if (L.facing < 0.0f) continue;
                Vec3 c1 = L.c + Vec3{-0.20f * L.r, 0.32f * L.r, L.facing * 0.0007f};
                Mat4 dm1 = Mat4::scale(0.46f * L.r, 0.11f * L.r, 0.0002f) * Mat4::rotationZ(0.36f) * at(c1) * m;
                drawMesh(sphere_, dm1, {0.82f, 0.93f, 1.00f}, 0.11f, true);
                Vec3 c2 = L.c + Vec3{0.34f * L.r, -0.30f * L.r, L.facing * 0.0009f};
                Mat4 dm2 = Mat4::scale(0.055f * L.r, 0.055f * L.r, 0.0002f) * at(c2) * m;
                drawMesh(sphere_, dm2, {0.96f, 0.99f, 1.00f}, 0.20f, true);
            }
            unlitGain_ = prevUnlit;
        }
        ctx_->OMSetDepthStencilState(dssDefault_, 0);
        ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
        resetMaterial();
        return;
    }
    // On built-in first-person red-dot/reflex optics (e.g. Silver Strike enclosed scope), keep crystal-clear optical tint!
    if (viewmodel && optic.rig.dot) {
        const float adsFade = studioPreview ? 0.0f : smooth01(scopeBlend_ / 0.40f);
        int glassPanes = 0;
        for (const ModelPart& part : optic.parts)
            if (part.glass && part.vb && part.indexCount > 0) ++glassPanes;
        const float paneFactor = glassPanes >= 2 ? 0.62f : 1.0f;
        const float glassA = lerpf(0.22f, 0.11f, adsFade) * paneFactor;
        Material clearGlass{gunReflections_ ? lerpf(0.85f, 0.35f, adsFade) : 0.0f, 145.0f,
                            gunReflections_ ? lerpf(0.32f, 0.14f, adsFade) : 0.0f, 0.34f};
        setMaterial(clearGlass);
        float bf[4] = {0, 0, 0, 0};
        ctx_->OMSetBlendState(bsAlpha_, bf, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
        ctx_->IASetInputLayout(layout_);
        ctx_->VSSetShader(vs_, nullptr, 0);
        for (const ModelPart& part : optic.parts) {
            if (!part.glass || !part.vb || part.indexCount == 0) continue;
            uploadDrawTex(m, {0.09f, 0.22f, 0.30f}, glassA, false, textures_[TexWhite], shadow, false);
            UINT stride = part.stride, offset = 0;
            ctx_->IASetVertexBuffers(0, 1, &part.vb, &stride, &offset);
            ctx_->IASetIndexBuffer(part.ib, DXGI_FORMAT_R32_UINT, 0);
            ctx_->DrawIndexed(part.indexCount, 0, 0);
        }
        ctx_->OMSetDepthStencilState(dssDefault_, 0);
        ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
        resetMaterial();
        return;
    }
    Material glass{gunReflections_ ? 1.35f : 0.0f, 140.0f, gunReflections_ ? 0.55f : 0.0f, 0.35f};
    setMaterial(glass);
    float bf[4] = {0, 0, 0, 0};
    ctx_->OMSetBlendState(bsAlpha_, bf, 0xFFFFFFFF);
    ctx_->IASetInputLayout(layout_);
    ctx_->VSSetShader(vs_, nullptr, 0);
    for (const ModelPart& part : optic.parts) {
        if (!part.glass || !part.vb || part.indexCount == 0) continue;
        uploadDrawTex(m, {0.025f, 0.055f, 0.065f}, 0.70f, false, textures_[TexWhite], shadow, false);
        UINT stride = part.stride, offset = 0;
        ctx_->IASetVertexBuffers(0, 1, &part.vb, &stride, &offset);
        ctx_->IASetIndexBuffer(part.ib, DXGI_FORMAT_R32_UINT, 0);
        ctx_->DrawIndexed(part.indexCount, 0, 0);
    }
    // Optical depth and coatings on each lens: a darker core (you are looking into a tube), a faint
    // purple-green anti-reflection sheen, a curved reflection of the sky across the upper part of the glass
    // and a small sharp glint.
    for (const WeaponAsset::Lens& L : optic.lenses) {
        auto disc = [&](float ox, float oy, float sx, float sy, float rot, float lift, const Vec3& col, float a) {
            Vec3 c = L.c + Vec3{ox * L.r, oy * L.r, L.facing * lift};
            Mat4 dm = Mat4::scale(sx * L.r, sy * L.r, 0.0002f) * Mat4::rotationZ(rot) * at(c) * m;
            drawMesh(sphere_, dm, col, a, true);
        };
        disc(0.0f, 0.0f, 0.62f, 0.62f, 0.0f, 0.0004f, {0.0f, 0.01f, 0.015f}, 0.45f);        // depth
        if (gunReflections_) {
            disc(0.10f, -0.12f, 0.85f, 0.85f, 0.0f, 0.0006f, {0.30f, 0.14f, 0.42f}, 0.10f); // coating sheen
            disc(-0.18f, 0.20f, 0.70f, 0.70f, 0.0f, 0.0007f, {0.18f, 0.40f, 0.30f}, 0.07f);
            disc(-0.22f, 0.42f, 0.55f, 0.16f, 0.35f, 0.0009f, {0.80f, 0.88f, 0.95f}, 0.22f);// sky reflection
            disc(0.38f, -0.30f, 0.06f, 0.06f, 0.0f, 0.0011f, {1.0f, 1.0f, 1.0f}, 0.50f);    // glint
        }
    }
    ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
    resetMaterial();
}

// Glowing green/red insert on the tip of an iron-sight front post (viewmodel only): at the hip it reads as a small
// fibre-optic dot; aiming down the sights it sits exactly on the screen centre.
void Renderer::drawFrontSightDot(const wm::Rig& rig, const Mat4& base, bool redDot) {
    Vec3 dot = rig.ironFront + Vec3{0.0f, -0.0017f, -0.0035f};
    const Vec3 haloCol = redDot ? Vec3{1.0f, 0.15f, 0.08f} : Vec3{0.20f, 1.0f, 0.35f};
    const Vec3 coreCol = redDot ? Vec3{1.0f, 0.12f, 0.06f} : Vec3{0.35f, 1.0f, 0.45f};
    float bf[4] = {0, 0, 0, 0};
    ctx_->OMSetBlendState(bsAlpha_, bf, 0xFFFFFFFF);
    drawMesh(sphere_, Mat4::scale(0.0040f, 0.0040f, 0.0008f) * at(dot) * base, haloCol, 0.30f, true);
    ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
    drawMesh(sphere_, Mat4::scale(0.0017f, 0.0017f, 0.0008f) * at(dot + Vec3{0, 0, -0.0004f}) * base, coreCol, 1.0f, true);
}

// A collimated green/red-dot sight (viewmodel): the dot sits at infinity along the sight's axis, so it shows only while the
// eye looks along that axis through both lenses, wherever the eye is behind them, and it always marks where the sight
// points. Every point on that line of sight lands on the same pixel, so it is drawn just in front of the rear lens
// (nothing of the gun is nearer the eye there), sized to a constant small angle.
void Renderer::drawGreenDot(const wm::Rig& rig, const Mat4& base, bool redDot, float dotScale) {
    const Vec3 rear = xform(rig.ironRear, base), front = xform(rig.ironFront, base);
    Vec3 axis = front - rear;
    const float len = length(axis);
    if (len < 1e-4f) return;
    axis = axis / len;
    const float baseScale = length(Vec3{base.m[0][0], base.m[0][1], base.m[0][2]});
    const float r = std::max(rig.dotRadius, 0.004f) * 0.92f * (baseScale > 1e-4f ? baseScale : 1.0f);
    const float tFront = dot(front - camPos_, axis), tRear = dot(rear - camPos_, axis);
    if (tRear <= 0.01f) return;
    const Vec3 hitFront = camPos_ + axis * tFront, hitRear = camPos_ + axis * tRear;
    const float offFront = length(hitFront - front), offRear = length(hitRear - rear);
    if (offFront > r || offRear > r) return;
    // Fades out over the last bit of the aperture, as the dot slides off the edge of the glass.
    const float fade = clampf((r - std::max(offFront, offRear)) / (0.25f * r), 0.0f, 1.0f);
    const Vec3 p = hitRear - axis * 0.003f;
    const float d = tRear - 0.003f;
    if (rig.holo) {
        // A holographic sight: the HUD draws its ring and dot at this point (it is at infinity like the dot, so only the
        // direction counts), clipped to the window by the same fade.
        const Vec3 cp = xform(p, viewProj_);
        const float w = p.x * viewProj_.m[0][3] + p.y * viewProj_.m[1][3] + p.z * viewProj_.m[2][3] + viewProj_.m[3][3];
        if (w > 1e-4f) {
            holoPx_[0] = (cp.x / w * 0.5f + 0.5f) * float(width_);
            holoPx_[1] = (0.5f - cp.y / w * 0.5f) * float(height_);
            holoPx_[2] = fade;
            // The window's half height on screen bounds the ring.
            holoPx_[3] = r / std::max(d, 0.01f) / std::tan(vmFov_ * 0.5f) * (float(height_) * 0.5f);
        }
        return;
    }
    const float core = 0.0024f * dotScale * d, halo = 0.0070f * dotScale * d; // crisp collimated sight dot
    const Vec3 cOuter = redDot ? Vec3{1.0f, 0.14f, 0.08f} : Vec3{0.25f, 1.0f, 0.35f};
    const Vec3 cMid = redDot ? Vec3{1.0f, 0.24f, 0.14f} : Vec3{0.35f, 1.0f, 0.45f};
    const Vec3 cCore = redDot ? Vec3{1.0f, 0.72f, 0.65f} : Vec3{0.70f, 1.0f, 0.72f};
    float bf[4] = {0, 0, 0, 0};
    ctx_->OMSetBlendState(bsAlpha_, bf, 0xFFFFFFFF);
    ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
    drawMesh(sphere_, Mat4::scale(halo, halo, halo) * at(p), cOuter, 0.16f * fade, true);
    drawMesh(sphere_, Mat4::scale(halo * 0.5f, halo * 0.5f, halo * 0.5f) * at(p), cMid, 0.30f * fade, true);
    drawMesh(sphere_, Mat4::scale(core, core, core) * at(p), cCore, 1.0f * fade, true);
    ctx_->OMSetDepthStencilState(dssDefault_, 0);
    ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
}

// PSWeapon's constants: the finish, and the way back from world space to the gun's own (the pattern sits on the gun).
void Renderer::setSkinSpace(const Mat4& world, int skin) {
    const WeaponSkin& k = kWeaponSkins[clampSkin(skin)];
    // Row vectors: p = o * A + t, so o = (p - t) * inverse(A).
    float A[3][3], I[3][3];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) A[r][c] = world.m[r][c];
    float det = A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0]) +
                A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0]);
    float id = std::fabs(det) > 1e-12f ? 1.0f / det : 0.0f;
    I[0][0] = (A[1][1] * A[2][2] - A[1][2] * A[2][1]) * id;
    I[0][1] = (A[0][2] * A[2][1] - A[0][1] * A[2][2]) * id;
    I[0][2] = (A[0][1] * A[1][2] - A[0][2] * A[1][1]) * id;
    I[1][0] = (A[1][2] * A[2][0] - A[1][0] * A[2][2]) * id;
    I[1][1] = (A[0][0] * A[2][2] - A[0][2] * A[2][0]) * id;
    I[1][2] = (A[0][2] * A[1][0] - A[0][0] * A[1][2]) * id;
    I[2][0] = (A[1][0] * A[2][1] - A[1][1] * A[2][0]) * id;
    I[2][1] = (A[0][1] * A[2][0] - A[0][0] * A[2][1]) * id;
    I[2][2] = (A[0][0] * A[1][1] - A[0][1] * A[1][0]) * id;
    float cb[48] = {}; // SkinCb: InvWorld, SkinMode, SkinC0..3, WrapA..C
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) cb[r * 4 + c] = I[r][c];
    for (int c = 0; c < 3; ++c) cb[12 + c] = -(world.m[3][0] * I[0][c] + world.m[3][1] * I[1][c] + world.m[3][2] * I[2][c]);
    cb[15] = 1.0f;
    const WrapGpu* wg = nullptr;
    const WeaponWrap* wrap = wrapFor(skin, &wg);
    if (wrap && wg && wg->img.srv) {
        // An image wrap laid over the model's box: the picture spans the gun's length / size, centred on its middle.
        const WeaponAsset* asset = wrapAsset_;
        const Vec3 lo = asset ? asset->bmin : Vec3{0, -0.1f, -0.3f}, hi = asset ? asset->bmax : Vec3{0, 0.1f, 0.5f};
        const float len = std::max(0.1f, hi.z - lo.z);
        cb[16] = 6.0f;
        cb[18] = 0.0f;
        cb[19] = wrapRoughness(wrap->finish);
        cb[36] = len / std::max(0.1f, wrap->size);
        cb[37] = static_cast<float>(wg->img.w) / static_cast<float>(std::max(1u, wg->img.h));
        cb[38] = wrap->rotate * kPi / 180.0f;
        cb[39] = wrap->wear;
        cb[40] = wrap->moveX;
        cb[41] = wrap->moveY;
        cb[42] = 0.5f * (lo.z + hi.z);
        cb[43] = 0.5f * (lo.y + hi.y);
        cb[44] = wrapClearCoat(wrap->finish);
        cb[46] = std::clamp(wrap->brightness, 0.20f, 1.50f);
        ID3D11ShaderResourceView* srv = wg->img.srv;
        ctx_->PSSetShaderResources(7, 1, &srv);
    } else if (skin > 0 && !isWrapSkin(skin)) {
        cb[16] = static_cast<float>(k.pattern);
        cb[17] = k.scale;
        cb[18] = k.metal;
        cb[19] = skinRoughness(k);
        for (int i = 0; i < 4; ++i)
            for (int c = 0; c < 3; ++c) cb[20 + i * 4 + c] = k.c[i][c];
        cb[39] = 0.05f; // a little wear on edges
        cb[44] = k.pattern == 5 ? 0.0f : 0.25f;
    } // else the factory finish: mode 0, the texture as it is
    cb[45] = gunReflections_ ? 1.0f : 0.0f; // WrapC.y: toggle gun light reflections / specular on or off
    if (cb[46] <= 0.0f) cb[46] = 1.0f;      // WrapC.z: default brightness 1.0 for non-wrap skins
    D3D11_MAPPED_SUBRESOURCE ms;
    if (FAILED(ctx_->Map(skinCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return;
    std::memcpy(ms.pData, cb, sizeof(cb));
    ctx_->Unmap(skinCb_, 0);
    ctx_->PSSetConstantBuffers(3, 1, &skinCb_);
    if (noiseSrv_) ctx_->PSSetShaderResources(8, 1, &noiseSrv_);
}

void Renderer::drawWeaponModel(WeaponId w, const Mat4& base, float shadow, bool viewmodel, const WeaponPose& pose, Team team,
                               int skin, bool suppressFrontSight) {
    bool redDot = hasRedDot(getWeaponSpec(w));
    bool irons = redDot && ironSightAim(w, team);
    if (const WeaponAsset* asset = models_.weapon(w, team)) {
        if (!isWrapSkin(skin)) skin = clampSkin(skin);
        if (isWrapSkin(skin) && !wrapFor(skin, nullptr)) skin = 0; // a wrap that is gone: the factory finish
        // Every part goes through the weapon shader (its normal and surface maps); in colour passes only.
        const bool pbr = psWeapon_ && skinCb_ && charCb_ && psChar_ && !depthOnly_ && !shadowPass_;
        const bool finish = pbr && skin != 0;
        const float wpnAmb = isToonLevel() ? (viewmodel ? 0.34f : 0.42f) : (viewmodel ? 0.95f : 1.0f);
        const Material factory{gunReflections_ ? (viewmodel ? 0.18f : 0.14f) : 0.0f, viewmodel ? 24.0f : 18.0f,
                               gunReflections_ ? 0.02f : 0.0f, wpnAmb};
        setMaterial(factory);
        wrapAsset_ = asset;
        auto draw = [&](const std::vector<ModelPart>& parts, const Mat4& m) {
            if (!pbr) {
                drawModelParts(parts, m, nullptr, 0, shadow);
                return;
            }
            partPs_ = psWeapon_;
            ctx_->PSSetShader(psWeapon_, nullptr, 0);
            setSkinSpace(m, 0);
            if (!finish) {
                drawModelParts(parts, m, nullptr, 0, shadow);
            } else {
                // Rounds, triggers, glass and inner parts keep their own look; the rest of the gun - sights and
                // optics, grips, handles and suppressors included - takes the finish.
                finishFilter_ = 2;
                drawModelParts(parts, m, nullptr, 0, shadow);
                setSkinSpace(m, skin);
                finishFilter_ = 1;
                drawModelParts(parts, m, nullptr, 0, shadow);
                finishFilter_ = 0;
                ID3D11ShaderResourceView* none = nullptr;
                ctx_->PSSetShaderResources(7, 1, &none);
            }
            partPs_ = nullptr;
            ctx_->PSSetShader(ps_, nullptr, 0);
        };
        hideIronSights_ = suppressFrontSight;
        draw(asset->parts, base);
        hideIronSights_ = false;
        if (pose.magVisible) draw(asset->magParts, pose.mag * base);
        draw(asset->boltParts, Mat4::translation(0.0f, 0.0f, pose.boltOff) * base);
        if (pose.shellVisible) draw(asset->shellParts, pose.shell * base);
        resetMaterial();
        drawLensGlass(*asset, base, shadow, viewmodel); // scopes built into the model (SG 553, SCAR-20, CV9-K optic)
        const bool useRedDot = gunUsesRedDot(w);
        if (irons) {
            if (viewmodel) {
                if (asset->rig.dot)
                    drawGreenDot(asset->rig, base, useRedDot,
                                 (w == WeaponId::Cv9k || w == WeaponId::SilverStrike) ? 0.46f : 1.0f);
                else if (!suppressFrontSight) drawFrontSightDot(asset->rig, base, useRedDot);
            }
        } else if (redDot && !asset->rig.ownScope) {
            drawRedDotSight(asset->rig, base, shadow, viewmodel, useRedDot);
        }
        return;
    }
    const wm::Model& model = wm::model(w);
    for (const wm::Part& p : model.parts) {
        if (p.tag == wm::TagMag && !pose.magVisible) continue;
        Vec3 c = p.c;
        if (p.tag == wm::TagMag) c = xform(c, pose.mag);
        if (p.tag == wm::TagBolt) c.z += pose.boltOff;
        Material mat = matFor(p.mt);
        if (viewmodel) {
            mat.ambient = 1.45f;
            mat.rim += 0.05f;
        }
        if (!gunReflections_) {
            mat.spec = 0.0f;
            mat.rim = 0.0f;
        }
        setMaterial(mat);
        const Mesh* mesh = &cube_;
        Mat4 local = Mat4::scale(p.s.x, p.s.y, p.s.z);
        switch (p.shape) {
        case wm::Shape::Box: mesh = &cube_; break;
        case wm::Shape::RBox: mesh = &rbox_; break;
        case wm::Shape::Cyl: mesh = &cyl_; break;
        case wm::Shape::Sphere:
            mesh = &sphere_;
            local = Mat4::scale(p.s.x * 0.5f, p.s.y * 0.5f, p.s.z * 0.5f);
            break;
        }
        if (p.rotX != 0.0f) local = local * Mat4::rotationX(p.rotX);
        if (p.rotY != 0.0f) local = local * Mat4::rotationY(p.rotY);
        local = local * at(c) * base;
        drawMesh(*mesh, local, testTint(p.col), 1.0f, false, TexWhite, shadow);
    }
    resetMaterial();
    if (redDot) drawRedDotSight(model.rig, base, shadow, viewmodel, gunUsesRedDot(w));
}

template <class T> static void releaseCom(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

void Renderer::loadWrapPicture(WrapGpu& g, const std::string& path) {
    if (g.path == path && g.img.srv) return;
    releaseCom(g.img.srv);
    releaseCom(g.bmp);
    g.img = LoadedImage{};
    g.path = path;
    if (!path.empty() && !loadImageFile(device_, path, 2048, 192, g.img))
        OutputDebugStringA(("Vectorpoint wraps: could not load " + path + "\n").c_str());
}

void Renderer::setWraps(const std::vector<WeaponWrap>& wraps, const std::string& dir) {
    wrapDir_ = dir;
    wrapDefs_ = wraps;
    if (wrapGpu_.size() > wraps.size()) {
        for (size_t i = wraps.size(); i < wrapGpu_.size(); ++i) {
            releaseCom(wrapGpu_[i].img.srv);
            releaseCom(wrapGpu_[i].bmp);
        }
    }
    wrapGpu_.resize(wraps.size());
    for (size_t i = 0; i < wraps.size(); ++i) loadWrapPicture(wrapGpu_[i], wraps[i].file.empty() ? std::string() : dir + wraps[i].file);
}

void Renderer::setWrapEdit(const WeaponWrap* wrap) {
    wrapEditing_ = wrap != nullptr;
    if (!wrap) return;
    wrapEditDef_ = *wrap;
    loadWrapPicture(wrapEditGpu_, wrap->file.empty() ? std::string() : wrapDir_ + wrap->file);
}

const WeaponWrap* Renderer::wrapFor(int skin, const WrapGpu** gpu) const {
    if (skin == kWrapEditSkin) {
        if (!wrapEditing_ || !wrapEditGpu_.img.srv) return nullptr;
        if (gpu) *gpu = &wrapEditGpu_;
        return &wrapEditDef_;
    }
    const int i = skin - kWrapSkinBase;
    if (i < 0 || i >= static_cast<int>(wrapDefs_.size()) || i >= static_cast<int>(wrapGpu_.size()) || !wrapGpu_[i].img.srv) return nullptr;
    if (gpu) *gpu = &wrapGpu_[i];
    return &wrapDefs_[i];
}

bool Renderer::wrapPictureOk(int skin) const { return wrapFor(skin, nullptr) != nullptr; }

ID2D1Bitmap* Renderer::wrapThumb(int skin) {
    WrapGpu* g = nullptr;
    if (skin == kWrapEditSkin) g = wrapEditing_ ? &wrapEditGpu_ : nullptr;
    else if (skin - kWrapSkinBase >= 0 && skin - kWrapSkinBase < static_cast<int>(wrapGpu_.size())) g = &wrapGpu_[skin - kWrapSkinBase];
    if (!g || g->img.thumb.empty() || !d2dRt_) return nullptr;
    if (!g->bmp) {
        // Direct2D wants premultiplied BGRA.
        std::vector<unsigned char> bgra(g->img.thumb.size());
        for (size_t i = 0; i + 3 < bgra.size(); i += 4) {
            const unsigned a = g->img.thumb[i + 3];
            bgra[i + 0] = static_cast<unsigned char>(g->img.thumb[i + 2] * a / 255);
            bgra[i + 1] = static_cast<unsigned char>(g->img.thumb[i + 1] * a / 255);
            bgra[i + 2] = static_cast<unsigned char>(g->img.thumb[i + 0] * a / 255);
            bgra[i + 3] = static_cast<unsigned char>(a);
        }
        D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        d2dRt_->CreateBitmap(D2D1::SizeU(g->img.tw, g->img.th), bgra.data(), g->img.tw * 4, bp, &g->bmp);
    }
    return g->bmp;
}

void Renderer::limb(const Vec3& a, const Vec3& b, float radius, const Mat4& base, const Vec3& col, float sh) {
    drawMesh(cyl_, segment(a, b, radius * 2.0f, radius * 2.0f) * base, col, 1.0f, false, TexWhite, sh);
}

// Rotation is simulated at 64 Hz but drawn at the display rate. Like position, it has to be interpolated
// between ticks: otherwise a frame that happens to contain two ticks turns the body twice as far and
// everything away from its centre (hands, gun, head) visibly twitches.
static float renderYaw(const Player& p, float interp) { return wrapAngle(p.prevYaw + wrapAngle(p.yaw - p.prevYaw) * interp); }
static float renderPitch(const Player& p, float interp) { return p.prevPitch + (p.pitch - p.prevPitch) * interp; }

void Renderer::setPlayerCharacter(int playerId, Team team, int slot) {
    if (playerId < 0 || playerId >= kMaxAnim) return;
    playerChar_[playerId][team == Team::T ? 0 : 1] = slot + 1;
}

void Renderer::clearPlayerCharacters() {
    for (auto& row : playerChar_) row[0] = row[1] = 0;
}

int Renderer::charSlot(const Player& p) const {
    int stock = ModelLibrary::teamSlot(p.team);
    if (p.id < 0 || p.id >= kMaxAnim) return stock;
    int s = playerChar_[p.id][p.team == Team::T ? 0 : 1] - 1;
    return (s >= 0 && models_.hasCharacter(s)) ? s : stock;
}

void Renderer::startRagdoll(const Player& p) {
    const int id = p.id;
    if (!models_.hasCharacter(charSlot(p))) return;
    const float sc = models_.characterScale(charSlot(p));
    const float lift = -std::min(0.0f, models_.characterFoot(charSlot(p)));
    ragYaw_[id] = p.yaw;
    ragPos_[id] = p.pos;
    Vec3 cur[RjCount], before[RjCount];
    const bool fresh = ragJointFrame_[id] > 0 && ragJointFrame_[id] >= frameIndex_ - 3;
    if (fresh) {
        for (int k = 0; k < RjCount; ++k) {
            cur[k] = ragJoints_[id][k];
            before[k] = ragJointsPrev_[id][k];
        }
    } else {
        // Not drawn lately (e.g. the local player in first person): start from a standing pose.
        CharacterAnim stand;
        Vec3 jm[RjCount];
        if (!models_.characterJoints(charSlot(p), stand, jm)) return;
        Mat4 world = Mat4::translation(0, lift, 0) * Mat4::scale(sc, sc, sc) * Mat4::rotationY(p.yaw) * at(p.pos);
        for (int k = 0; k < RjCount; ++k) cur[k] = before[k] = xform(jm[k], world);
    }
    const bool mechanical = models_.characterMechanical(charSlot(p));
    rag_[id].start(cur, before, fresh ? std::max(ragJointDt_[id], 1e-3f) : 1.0f, mechanical);
    if (killPending_[id] && killHitValid_[id] && !killHead_[id]) {
        // Pushed where the bullet struck: the nearest joint takes most of it, the next nearest some, the chest a little.
        const Vec3 v = killPush_[id];
        int best = -1, second = -1;
        float bd = 1e9f, sd = 1e9f;
        for (int k = 0; k < RjCount; ++k) {
            float d = lengthSq(rag_[id].joint(k) - killHitPoint_[id]);
            if (d < bd) {
                second = best;
                sd = bd;
                best = k;
                bd = d;
            } else if (d < sd) {
                second = k;
                sd = d;
            }
        }
        if (best >= 0) rag_[id].push(best, v * 1.1f);
        if (second >= 0) rag_[id].push(second, v * 0.5f);
        if (best != RjChest) rag_[id].push(RjChest, v * 0.3f);
        killPending_[id] = false;
    }
    if (killPending_[id]) {
        const Vec3 v = killPush_[id];
        if (killHead_[id]) {
            // Headshot ballistic collapse: crisp head snap along shot vector + legs buckle immediately under gravity.
            rag_[id].push(RjHead, v * 1.45f + Vec3{0.0f, 0.35f, 0.0f});
            rag_[id].push(RjChest, v * 0.36f);
            rag_[id].push(RjPelvis, Vec3{0.0f, -0.85f, 0.0f});
        } else {
            rag_[id].push(RjChest, v * 1.05f);
            rag_[id].push(RjShoulderL, v * 0.72f);
            rag_[id].push(RjShoulderR, v * 0.72f);
            rag_[id].push(RjPelvis, v * 0.45f);
        }
        killPending_[id] = false;
    }
    // The knees give way first, so the body folds naturally instead of tipping over like a rigid plank.
    const Vec3 fwd{std::sin(p.yaw), 0.0f, std::cos(p.yaw)};
    float side = hashf(id * 17 + 3, frameIndex_) - 0.5f;
    float kneeDrop = killHead_[id] ? 1.25f : 0.95f;
    rag_[id].push(RjKneeL, fwd * kneeDrop + Vec3{side, -0.35f, 0.0f});
    rag_[id].push(RjKneeR, fwd * kneeDrop - Vec3{side, 0.35f, 0.0f});
}

bool Renderer::drawRagdollPlayer(const Player& p, int id) {
    const float sc = models_.characterScale(charSlot(p));
    const float lift = -std::min(0.0f, models_.characterFoot(charSlot(p)));
    Mat4 world = Mat4::translation(0, lift, 0) * Mat4::scale(sc, sc, sc) * Mat4::rotationY(ragYaw_[id]) * at(ragPos_[id]);
    Mat4 inv = at(ragPos_[id] * -1.0f) * Mat4::rotationY(-ragYaw_[id]) * Mat4::scale(1.0f / sc, 1.0f / sc, 1.0f / sc) *
               Mat4::translation(0, -lift, 0);
    Vec3 jm[RjCount];
    for (int k = 0; k < RjCount; ++k) jm[k] = xform(rag_[id].joint(k), inv);
    Mat4 bones[kMaxSkinBones];
    int boneCount = 0;
    if (!models_.poseCharacterRagdoll(charSlot(p), jm, bones, boneCount)) return false;
    const Vec3 c = rag_[id].joint(RjPelvis);
    setAmbientAt(c + Vec3{0.0f, 0.4f, 0.0f});
    float sh = useShadowMap_ ? 1.0f : dynamicShadow(c + Vec3{0.0f, 0.3f, 0.0f});
    setMaterial({0.08f, 12.0f, 0.06f, 1.05f});
    const int cs = charSlot(p);
    activeMod_ = frameMod_[p.team == Team::T ? 0 : 1];
    activeModSlot_ = cs;
    drawModelParts(models_.characterParts(cs), world, bones, boneCount, sh, p.team == Team::T ? 0 : 1);
    activeMod_ = nullptr;
    activeModSlot_ = -1;
    resetMaterial();
    return true;
}

void Renderer::updateCharacterAnim(const GameState& s, float dt, float time, float interp) {
    ++frameIndex_;
    frameDt_ = dt;
    for (const Player& p : s.players) {
        int id = p.id;
        if (id < 0 || id >= kMaxAnim) continue;
        // Displayed rotation: interpolated between ticks, then smoothed over ~40 ms so bots' start-stop aim
        // turns don't put sharp corners into the body motion. Large jumps (respawn, death) snap.
        {
            float ty = renderYaw(p, interp), tp = renderPitch(p, interp);
            float ks = 1.0f - std::exp(-dt * 25.0f);
            if (!dispValid_[id] || !p.alive || std::fabs(wrapAngle(ty - dispYaw_[id])) > 2.5f) {
                dispYaw_[id] = ty;
                dispPitch_[id] = tp;
                dispValid_[id] = true;
            } else {
                dispYaw_[id] = wrapAngle(dispYaw_[id] + wrapAngle(ty - dispYaw_[id]) * ks);
                dispPitch_[id] += (tp - dispPitch_[id]) * ks;
            }
        }
        const float pyaw = dispYaw_[id];
        const bool machine = p.dog;
        if (wasAlive_[id] && !p.alive) {
            deathTime_[id] = time;
            if (!p.dog) startRagdoll(p);
            if (machine && fxReady()) {
                fxMachineDeath(p.pos + Vec3{0.0f, p.dog ? 0.5f : 1.15f, 0.0f});
                poolSpawned_[id] = true; // (no blood under a robot)
            }
        }
        // A destroyed robot smoulders for a while.
        if (machine && !p.alive && time - deathTime_[id] < 7.0f && fxReady()) {
            smoulder_[id] -= dt;
            if (smoulder_[id] <= 0.0f) {
                smoulder_[id] = 0.12f + 0.1f * fxRand();
                const Vec3 c = !p.dog && rag_[id].active() ? rag_[id].joint(RjChest) : p.pos + Vec3{0.0f, p.dog ? 0.3f : 0.4f, 0.0f};
                fxSmoulder(c);
            }
        }
        if (!p.alive && deathTime_[id] <= 0.0f) deathTime_[id] = time - 10.0f;
        if (p.alive) {
            deathTime_[id] = 0.0f;
            rag_[id].stop();
            hitReact_[id].update(dt);
        } else {
            hitReact_[id].reset();
        }
        wasAlive_[id] = p.alive;
        if (p.dog) updateDogAnim(p, dt, interp);

        float k = 1.0f - std::exp(-dt * 12.0f);
        duckVis_[id] = lerpf(duckVis_[id], p.duck, k);
        proneVis_[id] = lerpf(proneVis_[id], p.prone, k);
        if (!p.alive) {
            fireImpulse_[id] = 0.0f;
            kickVis_[id] = 0.0f;
            aimPose_[id] = lerpf(aimPose_[id], 0.0f, k);
        } else {
            fireImpulse_[id] *= std::exp(-dt * 8.0f);
            // Recoil reaches its peak over ~25 ms and then follows the impulse back down.
            float kr = fireImpulse_[id] > kickVis_[id] ? 40.0f : 30.0f;
            kickVis_[id] += (fireImpulse_[id] - kickVis_[id]) * (1.0f - std::exp(-dt * kr));
            bool aiming = p.scopeLevel > 0 && canAimDownSights(getWeaponSpec(p.activeWeapon()));
            aimPose_[id] = lerpf(aimPose_[id], aiming ? 1.0f : 0.0f, 1.0f - std::exp(-dt * 6.5f));
        }
        float speed = std::hypot(p.vel.x, p.vel.z);
        speedVis_[id] = lerpf(speedVis_[id], p.alive ? speed : 0.0f, 1.0f - std::exp(-dt * 16.0f));

        // Character-space linear acceleration for inertial forward launch / braking / lateral cut torso lean.
        if (!p.alive || !prevVelValid_[id]) {
            prevVel_[id] = p.vel;
            prevVelValid_[id] = p.alive;
            accelVis_[id] = {};
        } else if (dt > 1e-4f) {
            Vec3 rawA{(p.vel.x - prevVel_[id].x) / dt, 0.0f, (p.vel.z - prevVel_[id].z) / dt};
            float al = std::hypot(rawA.x, rawA.z);
            if (al > 18.0f) {
                rawA.x *= 18.0f / al;
                rawA.z *= 18.0f / al;
            }
            float sy = std::sin(pyaw), cy = std::cos(pyaw);
            Vec3 localA{rawA.x * cy - rawA.z * sy, 0.0f, rawA.x * sy + rawA.z * cy};
            accelVis_[id] = lerpv(accelVis_[id], localA, 1.0f - std::exp(-dt * 9.0f));
            prevVel_[id] = p.vel;
        }

        // Travel direction in character space (+X right, +Z forward), smoothed so strafe changes blend.
        if (speed > 0.20f) {
            float sy = std::sin(pyaw), cy = std::cos(pyaw);
            Vec3 local{(p.vel.x * cy - p.vel.z * sy) / speed, 0.0f, (p.vel.x * sy + p.vel.z * cy) / speed};
            moveDirVis_[id] = lerpv(moveDirVis_[id], local, 1.0f - std::exp(-dt * 14.0f));
        } else if (length(moveDirVis_[id]) < 1e-3f) {
            moveDirVis_[id] = {0, 0, 1};
        }

        // Airborne detection: responds immediately on jump launch or ledge drops, while filtering single-tick stair flicker.
        float airBefore = airTime_[id];
        bool wasAir = airTime_[id] > 0.08f || !wasGrounded_[id];
        airTime_[id] = (p.alive && !p.grounded) ? airTime_[id] + dt : 0.0f;
        bool airborne = p.alive && !p.grounded && (airTime_[id] > 0.08f || p.vel.y > 1.8f || p.vel.y < -2.4f);
        bool onGround = !airborne;
        if (airborne) {
            if (!wasAir) jumpLead_[id] = std::sin(gaitPhase_[id]) >= 0.0f ? 1.0f : -1.0f;
            peakFallVel_[id] = std::max(peakFallVel_[id], -p.vel.y);
        }

        // Feet blend cleanly into and out of the locomotion cycle without lingering mid-stride skates when stopping.
        float target = (p.alive && onGround) ? clampf(speed / 0.85f, 0.0f, 1.0f) : 0.0f;
        float gRate = target < gaitAmount_[id] ? 12.0f : 9.0f;
        gaitAmount_[id] = lerpf(gaitAmount_[id], target, 1.0f - std::exp(-dt * gRate));
        if (p.alive && onGround && speed < 0.15f) {
            stillTime_[id] += dt;
            if (stillTime_[id] > 0.35f) gaitPhase_[id] = 0.08f * kTwoPi; // fresh step-off phase when starting to move again
        } else {
            stillTime_[id] = 0.0f;
        }
        // Combat exertion accumulates during sprints/tactical sprints/jumps and recovers smoothly when walking or resting.
        if (p.alive) {
            const float exGain = (p.tacSprint ? 0.65f : p.sprinting ? 0.38f : airborne ? 0.28f : 0.0f);
            const float exCool = (speed < 1.2f ? 0.20f : 0.10f);
            exertion_[id] = clampf(exertion_[id] + (exGain > 0.0f ? exGain : -exCool) * dt, 0.0f, 1.0f);
        } else {
            exertion_[id] = 0.0f;
        }

        // Hips toward the travel: up to 54 degrees for a forward diagonal or sideways move, half the angle off straight
        // back when backpedalling (which side wins near sideways has some hysteresis so the hips don't flip back and
        // forth). Less crouched or aiming; none standing still.
        {
            const Vec3 md = moveDirVis_[id];
            const float th = std::atan2(md.x, md.z);
            if (!hipBack_[id] && std::fabs(th) > 1.90f) hipBack_[id] = true;
            else if (hipBack_[id] && std::fabs(th) < 1.25f) hipBack_[id] = false;
            float want = hipBack_[id] ? 0.5f * wrapAngle(th - (th >= 0.0f ? kPi : -kPi)) : 0.6f * clampf(th, -kPi * 0.5f, kPi * 0.5f);
            want *= clampf((speedVis_[id] - 0.4f) / 0.8f, 0.0f, 1.0f) * (1.0f - 0.4f * duckVis_[id]) * (1.0f - 0.5f * aimPose_[id]);
            if (!p.alive) want = 0.0f;
            hipTurn_[id] += (want - hipTurn_[id]) * (1.0f - std::exp(-dt * 9.0f));
            sprintVis_[id] = lerpf(sprintVis_[id], p.alive && p.sprinting ? 1.0f : 0.0f, 1.0f - std::exp(-dt * 9.0f));
            tacSprintVis_[id] = lerpf(tacSprintVis_[id], p.alive && p.tacSprint ? 1.0f : 0.0f, 1.0f - std::exp(-dt * 11.0f));
            slideVis_[id] = lerpf(slideVis_[id], p.alive && p.sliding ? 1.0f : 0.0f, 1.0f - std::exp(-dt * 15.0f));
        }
        const float bodyScale = models_.characterBodyScale(charSlot(p));
        const Vec3 hipDir = yawEngine(moveDirVis_[id], -hipTurn_[id]);
        float cycle = characterStrideLength(speedVis_[id], duckVis_[id], hipDir, walkGaitTop(sprintVis_[id]), bodyScale); // world metres per two steps
        if (onGround) gaitPhase_[id] = std::fmod(gaitPhase_[id] + dt * speed / cycle * kTwoPi, kTwoPi * 64.0f);

        // Per-foot terrain height & slope normal sampling (stairs, curbs, ramps).
        {
            const GameMap& map = getGameMap();
            const Vec3 pPos = p.prevPos + (p.pos - p.prevPos) * interp;
            const float sy = std::sin(pyaw), cy = std::cos(pyaw);
            const float fk = 1.0f - std::exp(-dt * 24.0f);
            for (int f = 0; f < 2; ++f) {
                float fx, fz;
                if (p.alive && ragJointFrame_[id] >= frameIndex_ - 2) {
                    const Vec3& aj = ragJoints_[id][f == 0 ? RjAnkleL : RjAnkleR];
                    fx = aj.x;
                    fz = aj.z;
                } else {
                    float side = f == 0 ? -0.14f : 0.14f;
                    float fwdOff = f == 0 ? 0.07f : -0.07f; // natural staggered combat foot stance catches stair steps immediately
                    fx = pPos.x + cy * side + sy * fwdOff;
                    fz = pPos.z - sy * side + cy * fwdOff;
                }
                float wantY = 0.0f;
                Vec3 wantN{0.0f, 1.0f, 0.0f};
                if (p.alive && onGround) {
                    float fy = sampleSupportY(map, fx, fz, 0.08f, pPos.y + 0.35f);
                    wantY = clampf(fy - pPos.y, -0.35f, 0.35f);
                    bool foundRamp = false;
                    for (const MapRamp& r : map.ramps) {
                        if (fx >= r.minX - 0.10f && fx <= r.maxX + 0.10f && fz >= r.minZ - 0.10f && fz <= r.maxZ + 0.10f) {
                            float u = r.alongX ? (fx - r.minX) / std::max(0.01f, r.maxX - r.minX)
                                               : (fz - r.minZ) / std::max(0.01f, r.maxZ - r.minZ);
                            float ry = lerpf(r.y0, r.y1, clampf(u, 0.0f, 1.0f));
                            if (std::fabs(ry - fy) < 0.10f) {
                                Vec3 wn = rampNormal(r);
                                // World normal -> character space (undo pyaw: +X right, +Z forward)
                                wantN = {wn.x * cy - wn.z * sy, wn.y, wn.x * sy + wn.z * cy};
                                foundRamp = true;
                                break;
                            }
                        }
                    }
                    if (!foundRamp) {
                        // 3-point tripod ground probe (toe/heel + left/right camber) so boots conform to hills, mud ruts,
                        // and side-slopes while ignoring vertical stair risers (> 0.11 m).
                        const float fAhead = sampleSupportY(map, fx + sy * 0.11f, fz + cy * 0.11f, 0.05f, fy + 0.12f);
                        const float fBehind = sampleSupportY(map, fx - sy * 0.11f, fz - cy * 0.11f, 0.05f, fy + 0.12f);
                        const float fRight = sampleSupportY(map, fx + cy * 0.075f, fz - sy * 0.075f, 0.04f, fy + 0.10f);
                        const float fLeft = sampleSupportY(map, fx - cy * 0.075f, fz + sy * 0.075f, 0.04f, fy + 0.10f);
                        const float dyFwd = fAhead - fBehind;
                        const float dySide = fRight - fLeft;
                        const float nz = (std::fabs(dyFwd) > 0.010f && std::fabs(dyFwd) < 0.11f) ? (-dyFwd / 0.22f) : 0.0f;
                        const float nx = (std::fabs(dySide) > 0.008f && std::fabs(dySide) < 0.09f) ? (-dySide / 0.15f) : 0.0f;
                        if (std::fabs(nx) > 1e-4f || std::fabs(nz) > 1e-4f) {
                            wantN = normalize(Vec3{nx, 1.0f, nz});
                        }
                    }
                }
                if (length(footNormalVis_[id][f]) < 0.5f) footNormalVis_[id][f] = {0.0f, 1.0f, 0.0f};
                footGroundVis_[id][f] = lerpf(footGroundVis_[id][f], wantY, fk);
                footNormalVis_[id][f] = normalize(lerpv(footNormalVis_[id][f], wantN, fk));
            }
            // Character-space uphill/downhill slope pitch from averaged foot ground normals (+ uphill, - downhill).
            const Vec3 avgN = normalize(footNormalVis_[id][0] + footNormalVis_[id][1]);
            const float wantSlope = (p.alive && onGround) ? clampf(std::atan2(-avgN.z, std::max(0.25f, avgN.y)), -0.35f, 0.35f) : 0.0f;
            slopePitchVis_[id] = lerpf(slopePitchVis_[id], wantSlope, 1.0f - std::exp(-dt * 10.0f));
        }

        airVis_[id] = lerpf(airVis_[id], airborne ? 1.0f : 0.0f, 1.0f - std::exp(-dt * (airborne ? 11.0f : 18.0f)));
        // Velocity-scaled spring landing shock absorption (compression + natural rebound, ignoring tiny stair-edge ticks).
        if (p.alive && p.grounded && !wasGrounded_[id]) {
            float impactVel = peakFallVel_[id];
            if (airBefore > 0.09f || impactVel > 2.8f) {
                float pwr = clampf((impactVel - 2.0f) / 7.5f, 0.18f, 1.35f);
                landPower_[id] = std::max(landPower_[id] * 0.5f, pwr);
                landTime_[id] = 0.0f;
            }
            peakFallVel_[id] = 0.0f;
        }
        if (landPower_[id] > 1e-3f) {
            landTime_[id] += dt;
            float u = clampf(landTime_[id] / 0.38f, 0.0f, 1.0f);
            landImpulse_[id] = landPower_[id] * std::sin(kPi * std::pow(u, 0.55f)) * std::exp(-landTime_[id] * 3.2f);
            if (u >= 1.0f) {
                landPower_[id] = 0.0f;
                landImpulse_[id] = 0.0f;
            }
        } else {
            landImpulse_[id] = 0.0f;
        }
        wasGrounded_[id] = p.grounded;

        float yawRate = dt > 1e-5f ? wrapAngle(pyaw - lastYaw_[id]) / dt : 0.0f;
        turnRate_[id] = lerpf(turnRate_[id], clampf(yawRate, -8.0f, 8.0f), 1.0f - std::exp(-dt * 6.0f));
        lastYaw_[id] = pyaw;

        // Turn in place with true upper/lower-body yaw split: feet stay planted across a ~53 deg upper-body deadband,
        // then execute a weighted two-beat pivot step (lead foot on the turning side first, trailing foot second).
        bool standing = p.alive && p.grounded && gaitAmount_[id] < 0.35f;
        if (!standing) {
            // Smoothly release lower-body heading into travel rather than hard-snapping on step-off.
            footYaw_[id] = wrapAngle(footYaw_[id] + wrapAngle(pyaw - footYaw_[id]) * (1.0f - std::exp(-dt * 14.0f)));
            stepping_[id] = false;
            turnSettle_[id] = 0.0f;
        } else if (stepping_[id]) {
            stepTo_[id] = stepFrom_[id] + clampf(wrapAngle(pyaw - stepFrom_[id]), -1.45f, 1.45f); // follow a still-turning body
            stepT_[id] += dt / 0.44f;
            if (stepT_[id] >= 1.0f) {
                footYaw_[id] = wrapAngle(stepTo_[id]);
                stepping_[id] = false;
                turnSettle_[id] = 0.0f;
            }
        } else {
            float twist = wrapAngle(pyaw - footYaw_[id]);
            turnSettle_[id] = std::fabs(turnRate_[id]) < 0.4f ? turnSettle_[id] + dt : 0.0f;
            if (std::fabs(twist) > 0.92f || (std::fabs(twist) > 0.24f && turnSettle_[id] > 0.85f)) {
                stepping_[id] = true;
                stepT_[id] = 0.0f;
                stepFrom_[id] = footYaw_[id];
                stepTo_[id] = footYaw_[id] + clampf(twist, -1.45f, 1.45f);
                stepLeadRight_[id] = twist > 0.0f; // +yaw turns right
            }
        }
    }
    const GameMap& map = getGameMap();
    for (int i = 0; i < kMaxAnim; ++i)
        if (rag_[i].active()) rag_[i].step(map, dt);
    particles_.update(dt, &getGameMap());
    // A pool of blood spreads under a body once it has come to rest.
    for (int i = 0; i < kMaxAnim; ++i) {
        if (!rag_[i].active()) {
            poolSpawned_[i] = false;
            continue;
        }
        if (poolSpawned_[i] || !rag_[i].asleep() || !fxReady()) continue;
        poolSpawned_[i] = true;
        Vec3 c = (rag_[i].joint(RjChest) + rag_[i].joint(RjPelvis)) * 0.5f;
        Particle pool;
        pool.decal = true;
        pool.normal = {0.0f, 1.0f, 0.0f};
        pool.pos = {c.x, sampleSupportY(map, c.x, c.z, 0.05f, c.y + 0.3f) + 0.013f, c.z};
        pool.size = 0.07f;
        pool.grow = 0.14f;
        pool.maxSize = 0.62f + 0.24f * fxRand();
        pool.rot = fxRand() * kTwoPi;
        pool.color = {0.12f, 0.004f, 0.005f};
        pool.gloss = 0.90f; // wet arterial blood pool reflects sun and sky
        pool.alpha = 0.96f;
        pool.life = pool.maxLife = 75.0f;
        pool.fadeIn = 0.001f;
        pool.tile = TileBlood;
        particles_.emit(pool);
        if (killHead_[i] || effectsQuality_ >= 2) {
            Vec3 hc = rag_[i].joint(killHead_[i] ? RjHead : RjChest);
            Particle p2 = pool;
            p2.pos = {hc.x + (fxRand() - 0.5f) * 0.18f, sampleSupportY(map, hc.x, hc.z, 0.05f, hc.y + 0.3f) + 0.014f,
                      hc.z + (fxRand() - 0.5f) * 0.18f};
            p2.maxSize = 0.34f + 0.18f * fxRand();
            p2.rot = fxRand() * kTwoPi;
            particles_.emit(p2);
        }
    }
}

// Row-vector matrix of the rotation given as a rotation vector (axis * radians, engine axes).
static Mat4 rotationVector(const Vec3& r) {
    float a = length(r);
    if (a < 1e-6f) return Mat4::identity();
    Vec3 k = r / a;
    float c = std::cos(a), s = std::sin(a), t = 1.0f - c;
    const float R[3][3] = {{t * k.x * k.x + c, t * k.x * k.y - s * k.z, t * k.x * k.z + s * k.y},
                           {t * k.x * k.y + s * k.z, t * k.y * k.y + c, t * k.y * k.z - s * k.x},
                           {t * k.x * k.z - s * k.y, t * k.y * k.z + s * k.x, t * k.z * k.z + c}};
    Mat4 m = Mat4::identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) m.m[i][j] = R[j][i];
    return m;
}

bool Renderer::drawImportedPlayer(const Player& p, const Vec3& pos, bool carryingBomb, float time) {
    setAmbientAt(pos + Vec3{0.0f, 1.0f, 0.0f});
    if (!models_.hasCharacter(charSlot(p))) return false;
    int id = std::clamp(p.id, 0, kMaxAnim - 1);
    if (!p.alive && rag_[id].active() && drawRagdollPlayer(p, id)) return true;
    float death = 0.0f;
    float fallDir = 1.0f;
    if (!p.alive) {
        death = smooth01((time - deathTime_[id]) / 0.65f);
        fallDir = hashf(id, static_cast<int>(deathTime_[id] * 7.0f)) > 0.5f ? 1.0f : -1.0f;
    }
    float duck = p.alive ? duckVis_[id] : 0.0f;
    float prone = p.alive ? proneVis_[id] : 0.0f;
    float gait = p.alive ? gaitAmount_[id] : 0.0f;
    float phase = gaitPhase_[id];
    float pitch = p.alive ? p.pitch : 0.0f;
    float kick = p.alive ? kickVis_[id] : 0.0f;
    float aim = p.alive ? aimPose_[id] : 0.0f;
    WeaponId w = p.alive ? p.activeWeapon() : WeaponId::None;
    const WeaponSpec& spec = getWeaponSpec(w);
    const wm::Rig& rig = weaponRig(w, p.team);

    CharacterAnim anim;
    anim.duck = duck * (1.0f - prone);
    anim.prone = prone;
    anim.gaitPhase = phase;
    anim.gait = gait * (1.0f - 0.85f * prone);
    anim.speed = speedVis_[id];
    anim.hipTurn = p.alive ? hipTurn_[id] : 0.0f;
    anim.sprint = p.alive ? sprintVis_[id] : 0.0f;
    anim.tacSprint = p.alive ? tacSprintVis_[id] : 0.0f;
    anim.slide = p.alive ? slideVis_[id] : 0.0f;
    anim.lean = p.alive ? p.lean : 0.0f;
    const float bodyScale = models_.characterBodyScale(charSlot(p));
    anim.strideLen = characterStrideLength(speedVis_[id], duck, yawEngine(moveDirVis_[id], -anim.hipTurn),
                                           walkGaitTop(anim.sprint), bodyScale);
    anim.moveDir = moveDirVis_[id];
    for (int f = 0; f < 2; ++f) {
        anim.footGroundY[f] = p.alive ? footGroundVis_[id][f] : 0.0f;
        anim.footNormal[f] = (p.alive && length(footNormalVis_[id][f]) > 0.5f) ? footNormalVis_[id][f] : Vec3{0.0f, 1.0f, 0.0f};
    }
    anim.pitch = pitch;
    anim.air = p.alive ? airVis_[id] : 0.0f;
    anim.vertVel = p.vel.y;
    anim.jumpLead = jumpLead_[id] == 0.0f ? 1.0f : jumpLead_[id];
    anim.land = p.alive ? landImpulse_[id] : 0.0f;
    anim.turn = p.alive ? turnRate_[id] : 0.0f;
    anim.accel = p.alive ? accelVis_[id] : Vec3{};
    anim.exertion = p.alive ? exertion_[id] : 0.0f;
    anim.slopePitch = p.alive ? slopePitchVis_[id] : 0.0f;
    anim.kick = kick;
    anim.time = time + static_cast<float>(id) * 1.37f;
    anim.grounded = p.grounded;
    anim.alive = p.alive;
    anim.armed = p.alive && w != WeaponId::None;
    if (!p.alive) {
        anim.deathT = time - deathTime_[id];
        anim.fallDir = fallDir;
        anim.deathSide = hashf(id * 31 + 7, static_cast<int>(deathTime_[id] * 7.0f)) * 2.0f - 1.0f;
    }
    if (p.alive) {
        // Feet keep their planted heading; fades out smoothly as the locomotion cycle takes over.
        float fade = clampf(1.0f - gait / 0.35f, 0.0f, 1.0f);
        float weightShift = 0.0f;
        for (int s = 0; s < 2; ++s) {
            float heading = footYaw_[id];
            float lift = 0.0f;
            if (stepping_[id]) {
                bool lead = (s == 1) == stepLeadRight_[id];
                float t = stepT_[id];
                float pf = clampf(lead ? t / 0.58f : (t - 0.42f) / 0.58f, 0.0f, 1.0f);
                heading = stepFrom_[id] + (stepTo_[id] - stepFrom_[id]) * smooth01(pf);
                float arc = std::sin(kPi * pf);
                lift = 0.068f * arc;
                // Shift hip weight onto the opposite planted support leg while this boot is in the air.
                weightShift += (s == 0 ? 1.0f : -1.0f) * arc;
            }
            anim.footYaw[s] = wrapAngle(heading - p.yaw) * fade;
            anim.footLift[s] = lift * fade;
        }
        anim.stepWeightShift = clampf(weightShift, -1.0f, 1.0f) * fade;
    }
    const CharacterMotion motion = computeCharacterMotion(anim);

    // Feedback-free world-space foot pinning: locks planted boots cleanly through starts, strides, and braking
    // stops so boots never ice-skate on concrete, stairs, or mud.
    {
        const float sy = std::sin(p.yaw), cy = std::cos(p.yaw);
        const bool updatePin = footPinFrame_[id] != frameIndex_;
        const float fdt = updatePin ? clampf(time - footPinTime_[id], 0.0f, 0.1f) : 0.0f;
        if (updatePin) {
            footPinFrame_[id] = frameIndex_;
            footPinTime_[id] = time;
        }
        const bool settling = gait > 0.02f || std::fabs(accelVis_[id].z) > 0.9f || std::fabs(accelVis_[id].x) > 0.9f;
        for (int s = 0; s < 2; ++s) {
            Vec3 baseSide = s == 0 ? Vec3{-0.11f, 0.0f, 0.0f} : Vec3{0.11f, 0.0f, 0.0f};
            Vec3 localFoot = baseSide + yawEngine(motion.foot[s] * bodyScale, anim.hipTurn);
            Vec3 nomWorld{pos.x + localFoot.x * cy + localFoot.z * sy, 0.0f,
                          pos.z - localFoot.x * sy + localFoot.z * cy};
            if (updatePin) {
                const float plantFrac = clampf((motion.planted[s] - 0.48f) / 0.32f, 0.0f, 1.0f);
                const bool wantPin = p.alive && anim.air < 0.15f && anim.slide < 0.15f && !stepping_[id] &&
                                     settling && plantFrac > 0.15f;
                if (!wantPin) {
                    footPinned_[id][s] = false;
                    footPinBlend_[id][s] *= std::exp(-fdt * 18.0f);
                } else {
                    float dist = std::hypot(footPinWorld_[id][s].x - nomWorld.x, footPinWorld_[id][s].z - nomWorld.z);
                    if (!footPinned_[id][s] || dist > 0.45f) {
                        footPinWorld_[id][s] = nomWorld;
                        footPinned_[id][s] = true;
                    } else if (dist > 0.18f) {
                        // Elastic clamp so the pin never snaps or overstretches the leg.
                        float pull = (dist - 0.18f) / dist;
                        footPinWorld_[id][s].x += (nomWorld.x - footPinWorld_[id][s].x) * pull;
                        footPinWorld_[id][s].z += (nomWorld.z - footPinWorld_[id][s].z) * pull;
                    }
                    footPinBlend_[id][s] = lerpf(footPinBlend_[id][s], plantFrac, 1.0f - std::exp(-fdt * 30.0f));
                }
            }
            if (p.alive && footPinBlend_[id][s] > 1e-3f) {
                float dx = footPinWorld_[id][s].x - nomWorld.x;
                float dz = footPinWorld_[id][s].z - nomWorld.z;
                anim.footWorldOff[s] = {dx * cy - dz * sy, 0.0f, dx * sy + dz * cy};
                anim.footLockW[s] = footPinBlend_[id][s];
            }
        }
    }

    // The weapon is placed by its contact points (butt in the shoulder, hands on grip/foregrip/handguard) and rides
    // on the chest, so it inherits the crouch, gait bob, sway, lean, and live 3rd-person reload motion.
    bool showGun = p.alive && w != WeaponId::None;
    Mat4 gunLocal = Mat4::identity();
    WeaponPose wpose3p{};
    if (showGun) {
        const float holdPitch = pitch + prone * (kPi * 0.44f);
        float relPh = -1.0f;
        const float relDur = (!p.dryReload && !spec.shellReload) ? (spec.reloadTime * 0.78f) : spec.reloadTime;
        if (p.reloadLeft > 0.0f && relDur > 0.0f && !spec.shellReload) {
            relPh = 1.0f - clampf(p.reloadLeft / relDur, 0.0f, 1.0f);
        }
        WeaponHold hold = computeWeaponHold(rig, spec.category, motion, holdPitch, aim, kick, anim.gait, phase,
                                            anim.sprint, anim.tacSprint, anim.slide, relPh, p.dryReload,
                                            anim.accel, anim.land);
        gunLocal = hold.gun;
        anim.ikRight = true;
        anim.handR = hold.handR;
        anim.handL = hold.handL;
        anim.acrossR = hold.acrossR;
        anim.palmR = hold.palmR;
        anim.acrossL = hold.acrossL;
        anim.palmL = hold.palmL;
        anim.poleR = hold.poleR;
        anim.poleL = hold.poleL;
        anim.gripRadR = hold.gripRadR;
        anim.gripRadL = hold.gripRadL;
        anim.gripLeft = hold.gripLeft;
        anim.orientHands = hold.orientHands;
        anim.triggerRight = hold.triggerRight;
        anim.ikLeft = hold.ikLeft;
        anim.aimTwist = hold.twist;
        anim.aim = aim;
        // Animate 3rd-person magazine pull/insert and bolt reciprocation on firing.
        if (relPh >= 0.0f && rig.hasMag) {
            if (relPh >= 0.14f && relPh < 0.34f) {
                float s = smooth01((relPh - 0.14f) / 0.20f);
                wpose3p.mag = at(rig.magAxis * (-0.18f * s) + Vec3{-0.04f * s, -0.06f * s, -0.04f * s});
            } else if (relPh >= 0.34f && relPh < 0.50f) {
                wpose3p.magVisible = false;
            } else if (relPh >= 0.50f && relPh < 0.70f) {
                float s = smooth01((relPh - 0.50f) / 0.20f);
                wpose3p.mag = at(rig.magAxis * (-0.16f * (1.0f - s)) + Vec3{-0.04f * (1.0f - s), -0.05f * (1.0f - s), -0.03f * (1.0f - s)});
            }
        }
        wpose3p.boltOff = -0.042f * clampf(kick, 0.0f, 1.0f);
    }
    if (p.alive && hitReact_[id].active()) {
        const HitPose hp = hitReact_[id].pose();
        const float msc = std::max(0.05f, models_.characterScale(charSlot(p)));
        anim.hitTorso = hp.torso;
        anim.hitHead = hp.head;
        anim.hitPelvis = hp.pelvis / msc;
        anim.hitKnee[0] = hp.knee[0];
        anim.hitKnee[1] = hp.knee[1];
        if (showGun) {
            // The weapon and the hands on it ride the knocked upper body (about the waist), and a struck arm jerks back.
            Vec3 waist = Vec3{0.0f, HitReaction::kWaistY / msc, 0.0f} + motion.pelvis;
            Mat4 rotM = rotationVector(hp.torso);
            Mat4 m = at(waist * -1.0f) * rotM * at(waist + anim.hitPelvis);
            gunLocal = gunLocal * m;
            anim.handR = xform(anim.handR, m) + Vec3{0.04f, -0.02f, -0.07f} * hp.arm[1];
            anim.handL = xform(anim.handL, m) + Vec3{-0.04f, -0.02f, -0.07f} * hp.arm[0];
            auto rotDir = [&](const Vec3& d) {
                Vec3 r{d.x * rotM.m[0][0] + d.y * rotM.m[1][0] + d.z * rotM.m[2][0],
                       d.x * rotM.m[0][1] + d.y * rotM.m[1][1] + d.z * rotM.m[2][1],
                       d.x * rotM.m[0][2] + d.y * rotM.m[1][2] + d.z * rotM.m[2][2]};
                return length(r) > 1e-5f ? normalize(r) : d;
            };
            anim.acrossR = rotDir(anim.acrossR);
            anim.palmR = rotDir(anim.palmR);
            anim.acrossL = rotDir(anim.acrossL);
            anim.palmL = rotDir(anim.palmL);
        }
    }

    Mat4 bones[kMaxSkinBones];
    int boneCount = 0;
    Vec3 jointsModel[RjCount];
    bool capture = p.alive && ragJointFrame_[id] != frameIndex_; // once per frame (shadow/AO passes draw again)
    if (cullPlayer_ && !capture) return true; // out of this pass's view, nothing to remember
    if (poseCache_.empty()) poseCache_.resize(static_cast<size_t>(kMaxAnim) * kMaxSkinBones);
    Mat4* cachedBones = &poseCache_[static_cast<size_t>(id) * kMaxSkinBones];
    if (!capture && poseCacheFrame_[id] == frameIndex_ && poseCacheCount_[id] > 0) {
        boneCount = poseCacheCount_[id]; // posed earlier this frame (the shadow or AO pass)
        std::copy(cachedBones, cachedBones + boneCount, bones);
    } else {
        if (!models_.poseCharacter(charSlot(p), anim, bones, boneCount, capture ? jointsModel : nullptr)) {
            if (!capture || !models_.poseCharacter(charSlot(p), anim, bones, boneCount)) return false;
            capture = false;
        }
        boneCount = std::min(boneCount, kMaxSkinBones);
        std::copy(bones, bones + boneCount, cachedBones);
        poseCacheCount_[id] = boneCount;
        poseCacheFrame_[id] = frameIndex_;
    }

    float sc = models_.characterScale(charSlot(p));
    float lift = -std::min(0.0f, models_.characterFoot(charSlot(p)));
    Mat4 world = Mat4::translation(0, lift, 0) * Mat4::scale(sc, sc, sc) * Mat4::rotationY(p.yaw) * at(pos);
    if (p.alive && prone > 1e-3f) {
        // Lay the soldier flat on their stomach facing +Z with legs trailing behind, matching the prone hitbox.
        world = Mat4::translation(0, lift, 0) * Mat4::scale(sc, sc, sc) * Mat4::rotationX(prone * kPi * 0.48f) *
                Mat4::translation(0, 0.16f * prone, -1.10f * prone) * Mat4::rotationY(p.yaw) * at(pos);
    } else if (!p.alive) {
        // Topple about the feet with the collapse curve (accelerates, hits, rebounds), twisting a little sideways.
        float f = motion.fall;
        float fall = fallDir * f * kPi * 0.5f;
        float twist = 0.25f * anim.deathSide * std::min(f, 1.0f);
        world = Mat4::translation(0, lift, 0) * Mat4::scale(sc, sc, sc) * Mat4::rotationX(fall) * Mat4::rotationZ(twist * 0.4f) *
                Mat4::translation(0, 0.10f * std::min(f, 1.0f), 0) * Mat4::rotationY(p.yaw + twist) * at(pos);
    }
    if (capture) {
        // Remember where the joints are, so a ragdoll can take over from this exact pose and motion.
        bool consecutive = ragJointFrame_[id] == frameIndex_ - 1;
        for (int k = 0; k < RjCount; ++k) {
            Vec3 w = xform(jointsModel[k], world);
            ragJointsPrev_[id][k] = consecutive ? ragJoints_[id][k] : w;
            ragJoints_[id][k] = w;
        }
        ragJointDt_[id] = frameDt_;
        ragJointFrame_[id] = frameIndex_;
    }
    if (cullPlayer_) return true; // posed for the ragdoll's sake only
    // With 2-cascade CSM rendering static walls & props, dynamic characters receive real per-pixel shadows without binary popping!
    const bool toonLvl = isToonLevel();
    float sh = toonLvl ? 0.42f : (useShadowMap_ ? 1.0f : dynamicShadow(pos + Vec3{0, 1.0f, 0}));
    setMaterial({0.08f, 12.0f, 0.06f, toonLvl ? 1.08f : 1.05f});
    const int cs = charSlot(p);
    activeMod_ = frameMod_[p.team == Team::T ? 0 : 1];
    activeModSlot_ = cs;
    drawModelParts(models_.characterParts(cs), world, bones, boneCount, sh, p.team == Team::T ? 0 : 1);
    activeMod_ = nullptr;
    activeModSlot_ = -1;
    resetMaterial();
    if (!maskLegsOnly_ && showGun)
        drawWeaponModel(w, gunLocal * world, sh, false, wpose3p, p.team, p.weaponSkin[static_cast<int>(w)],
                        p.activeAttachments().optic > 0);
    if (!maskLegsOnly_ && carryingBomb && p.alive) {
        Mat4 pack = Mat4::rotationY(kPi) * at(Vec3{0.0f, 1.18f, -0.18f} + motion.chest) * world;
        drawWeaponModel(WeaponId::C4, pack, sh, false, {}, p.team);
    }
    return true;
}

void Renderer::drawPlayerModel(const Player& p, const Vec3& pos, bool carryingBomb, float time) {
    if (p.dog) {
        setAmbientAt(pos + Vec3{0.0f, 0.5f, 0.0f});
        drawRobotDog(p, pos, time);
        return;
    }
    setAmbientAt(pos + Vec3{0.0f, 1.0f, 0.0f});
    if (drawImportedPlayer(p, pos, carryingBomb, time)) return;
    int id = std::clamp(p.id, 0, kMaxAnim - 1);
    bool isT = p.team == Team::T;
    Outfit o = outfitFor(p.team);
    float dim = p.alive ? 1.0f : 0.8f;
    auto C = [&](const Vec3& c) { return testTint(c * dim); };

    float death = 0.0f;
    float fallDir = 1.0f;
    if (!p.alive) {
        death = smooth01((time - deathTime_[id]) / 0.65f);
        fallDir = hashf(id, static_cast<int>(deathTime_[id] * 7.0f)) > 0.5f ? 1.0f : -1.0f;
    }
    float duck = p.alive ? duckVis_[id] : 0.55f * std::sin(death * kPi);
    float g = p.alive ? gaitAmount_[id] : 0.0f;
    float ph = gaitPhase_[id];
    float kick = p.alive ? kickVis_[id] : 0.0f;
    float aim = p.alive ? aimPose_[id] : 0.0f;

    Mat4 base = Mat4::rotationY(p.yaw) * at(pos);
    if (!p.alive) base = Mat4::rotationX(fallDir * death * kPi * 0.5f) * at({0, 0.13f * death, 0}) * base;
    float sh = dynamicShadow(pos + Vec3{0, 1.0f, 0});

    Material cloth = matFor(wm::Mt::Cloth);
    Material skinM = matFor(wm::Mt::Skin);
    Material rubber = matFor(wm::Mt::Rubber);
    Material hard{0.18f, 20.0f, 0.06f, 1.0f};
    auto rb = [&](const Vec3& c, const Vec3& sz, const Vec3& col, const Mat4& frame, float rx = 0.0f) {
        Mat4 m = Mat4::scale(sz.x, sz.y, sz.z);
        if (rx != 0.0f) m = m * Mat4::rotationX(rx);
        drawMesh(rbox_, m * at(c) * frame, col, 1.0f, false, TexWhite, sh);
    };
    auto sp = [&](const Vec3& c, const Vec3& r, const Vec3& col, const Mat4& frame) {
        drawMesh(sphere_, Mat4::scale(r.x, r.y, r.z) * at(c) * frame, col, 1.0f, false, TexWhite, sh);
    };

    // Movement direction in body space
    float sy = std::sin(p.yaw), cy = std::cos(p.yaw);
    float vf = p.vel.x * sy + p.vel.z * cy;
    float vs = p.vel.x * cy - p.vel.z * sy;
    float vlen = std::hypot(vf, vs);
    float mx = vlen > 0.1f ? vs / vlen : 0.0f;
    float mz = vlen > 0.1f ? vf / vlen : 1.0f;

    float hipY = lerpf(0.93f, 0.56f, duck) - 0.03f * g * (0.5f + 0.5f * std::cos(2.0f * ph));
    bool airborne = p.alive && !p.grounded;

    // Legs
    setMaterial(cloth);
    for (int side = -1; side <= 1; side += 2) {
        float s = static_cast<float>(side);
        float phase = ph + (side > 0 ? kPi : 0.0f);
        float stride = 0.32f * g;
        float off = std::sin(phase) * stride;
        float lift = std::max(0.0f, std::cos(phase)) * 0.13f * g;
        Vec3 foot{0.11f * s + mx * off, lift, mz * off};
        Vec3 crouchFoot{0.15f * s, 0.0f, side > 0 ? -0.13f : 0.15f};
        foot = lerpv(foot, crouchFoot + Vec3{mx * off * 0.4f, lift * 0.5f, mz * off * 0.4f}, duck);
        if (airborne) foot += Vec3{0, 0.22f, 0.06f};
        if (!p.alive) foot = {0.12f * s, 0.0f, 0.0f};
        Vec3 ankle = foot + Vec3{0, 0.085f, 0};
        Vec3 hip{0.10f * s, hipY, 0.0f};
        Vec3 knee = ikJoint(hip, ankle, 0.45f, 0.44f, Vec3{0.12f * s, 0.0f, 1.0f});
        limb(hip, knee, 0.085f, base, C(o.pants), sh);
        limb(knee, ankle, 0.064f, base, C(o.pants), sh);
        sp(knee, {0.07f, 0.07f, 0.07f}, C(o.pants), base);
        if (!isT) {
            setMaterial(hard);
            rb(knee + Vec3{0, 0.0f, 0.06f}, {0.11f, 0.12f, 0.05f}, C(o.vest), base);
            setMaterial(cloth);
        }
        setMaterial(rubber);
        rb(ankle + Vec3{0, -0.035f, 0.045f}, {0.11f, 0.10f, 0.27f}, C(o.boots), base);
        setMaterial(cloth);
    }
    if (maskLegsOnly_) return;

    // Pelvis and belt
    rb({0, hipY + 0.03f, 0}, {0.33f, 0.17f, 0.22f}, C(o.pants), base);
    setMaterial(rubber);
    rb({0, hipY + 0.11f, 0}, {0.35f, 0.05f, 0.235f}, C(o.boots), base);
    rb({0.19f, hipY - 0.03f, 0.0f}, {0.06f, 0.15f, 0.10f}, C(o.accent), base);
    setMaterial(cloth);

    // Upper body pivots at the waist; it leans with crouch / gait and follows part of the aim pitch.
    float pitch = p.alive ? p.pitch : 0.0f;
    Vec3 waist{0, hipY + 0.14f, 0};
    Mat4 torso = Mat4::rotationX(0.22f * duck + 0.06f * g - pitch * 0.35f - 0.10f * kick) * at(waist) * base;
    rb({0, 0.03f, 0}, {0.31f, 0.16f, 0.19f}, C(o.shirt), torso);
    rb({0, 0.20f, 0}, {0.38f, 0.30f, 0.22f}, C(o.shirt), torso);
    if (isT) {
        rb({0, 0.13f, 0.01f}, {0.36f, 0.15f, 0.255f}, C(o.vest), torso);
        for (int i = -1; i <= 1; ++i) rb({i * 0.085f, 0.12f, 0.14f}, {0.07f, 0.11f, 0.05f}, C(o.accent), torso);
        rb({0, 0.38f, 0.0f}, {0.20f, 0.07f, 0.18f}, C(o.accent), torso);
    } else {
        setMaterial(hard);
        rb({0, 0.20f, 0.005f}, {0.41f, 0.31f, 0.27f}, C(o.vest), torso);
        setMaterial(cloth);
        for (int i = -1; i <= 1; ++i) rb({i * 0.10f, 0.10f, 0.15f}, {0.085f, 0.10f, 0.05f}, C(o.vest * 1.3f), torso);
        for (int s = -1; s <= 1; s += 2) rb({0.13f * s, 0.36f, 0.0f}, {0.07f, 0.03f, 0.24f}, C(o.vest), torso);
        rb({0.12f, 0.30f, 0.15f}, {0.05f, 0.08f, 0.03f}, C(o.accent), torso);
    }
    if (carryingBomb) rb({0, 0.2f, -0.18f}, {0.30f, 0.34f, 0.14f}, C({0.42f, 0.36f, 0.24f}), torso);

    // Neck and head
    Mat4 head = Mat4::rotationZ(-0.18f * aim) * Mat4::rotationX(-pitch * 0.45f + 0.12f * aim) * at({0, 0.44f, 0.0f}) * torso;
    limb({0, 0.36f, 0}, {0, 0.44f, 0}, 0.05f, torso, C(isT ? o.head : o.skin), sh);
    Vec3 H{0, 0.09f, 0.01f};
    setMaterial(isT ? cloth : skinM);
    sp(H, {0.098f, 0.115f, 0.108f}, C(isT ? o.head : o.skin), head);
    setMaterial(skinM);
    if (isT) {
        rb(H + Vec3{0, 0.02f, 0.094f}, {0.12f, 0.032f, 0.02f}, C(o.skin), head);
        setMaterial(cloth);
        sp(H + Vec3{0, 0.06f, -0.005f}, {0.105f, 0.07f, 0.112f}, C(o.accent), head);
    } else {
        rb(H + Vec3{0, -0.005f, 0.105f}, {0.025f, 0.04f, 0.03f}, C(o.skin), head);
        rb(H + Vec3{0, -0.07f, 0.015f}, {0.14f, 0.06f, 0.13f}, C(o.skin), head);
        setMaterial(hard);
        sp(H + Vec3{0, 0.045f, -0.005f}, {0.118f, 0.088f, 0.128f}, C(o.head), head);
        for (int s = -1; s <= 1; s += 2) {
            rb(H + Vec3{0.112f * s, 0.03f, 0.0f}, {0.02f, 0.03f, 0.15f}, C(o.head * 0.8f), head);
            drawMesh(cyl_, Mat4::scale(0.07f, 0.07f, 0.03f) * Mat4::rotationY(kPi * 0.5f) * at(H + Vec3{0.105f * s, -0.005f, 0}) * head,
                     C(o.accent), 1.0f, false, TexWhite, sh);
        }
        rb(H + Vec3{0, 0.085f, 0.115f}, {0.05f, 0.035f, 0.025f}, C(o.accent), head);
    }
    setMaterial(skinM);
    for (int s = -1; s <= 1; s += 2) sp(H + Vec3{0.035f * s, 0.02f, 0.099f}, {0.013f, 0.011f, 0.006f}, {0.05f, 0.04f, 0.04f}, head);

    // Arms follow the aim. A shot punches them up and back; scoping pulls the stock into the cheek.
    Mat4 arms = Mat4::rotationX(-pitch * 0.65f - 0.30f * kick) * Mat4::rotationZ(0.05f * aim) * at({0, 0.30f, 0}) * torso;
    WeaponId w = p.activeWeapon();
    const WeaponSpec& spec = getWeaponSpec(w);
    const wm::Rig& rig = weaponRig(w, p.team);
    bool longGun = spec.category == WeaponCategory::Rifle || spec.category == WeaponCategory::Sniper ||
                   spec.category == WeaponCategory::Shotgun || spec.category == WeaponCategory::SMG;
    Mat4 gunLocal;
    if (longGun) {
        Vec3 ready{0.10f, -0.11f, 0.30f};
        Vec3 loose{0.16f, -0.19f, 0.22f};
        Vec3 ads{0.015f, -0.01f, 0.13f};
        Vec3 gunPos = lerpv(lerpv(ready, loose, g * (1.0f - aim)), ads, aim);
        gunPos.z -= 0.07f * kick;
        gunPos.y += 0.03f * kick;
        gunLocal = Mat4::rotationX(-0.50f * kick) * Mat4::rotationY(-0.04f * (1.0f - aim)) * at(gunPos);
    } else if (spec.category == WeaponCategory::Pistol) {
        Vec3 gunPos = lerpv(Vec3{0.06f, -0.10f, 0.40f}, Vec3{0.11f, -0.16f, 0.32f}, g);
        gunPos.z -= 0.045f * kick;
        gunLocal = Mat4::rotationX(-0.60f * kick) * at(gunPos);
    } else if (spec.category == WeaponCategory::Bomb) {
        gunLocal = at({0.06f, -0.30f, 0.30f});
    } else {
        gunLocal = Mat4::rotationX(0.5f) * at({0.18f, -0.28f, 0.25f});
    }

    Vec3 rShoulder{0.20f, 0.02f + 0.04f * aim, 0.03f * aim};
    Vec3 lShoulder{-0.20f, 0.02f, 0.0f};
    Vec3 rHand = xform(rig.grip, gunLocal);
    Vec3 lHand = (rig.twoHanded && w != WeaponId::None) ? xform(rig.fore, gunLocal) : Vec3{-0.24f, -0.40f, 0.06f};
    if (!p.alive) {
        rHand = {0.45f, -0.22f, 0.05f};
        lHand = {-0.45f, -0.22f, 0.05f};
    }
    Vec3 sleeve = o.shirt;
    for (int side = 0; side < 2; ++side) {
        Vec3 sh0 = side == 0 ? rShoulder : lShoulder;
        Vec3 hand = side == 0 ? rHand : lHand;
        Vec3 pole = side == 0 ? Vec3{0.7f, -1.0f, -0.3f} : Vec3{-0.7f, -1.0f, -0.3f};
        Vec3 elbow = ikJoint(sh0, hand, 0.30f, 0.29f, pole);
        setMaterial(cloth);
        sp(sh0, {0.078f, 0.078f, 0.078f}, C(isT ? sleeve : o.vest), arms);
        limb(sh0, elbow, 0.052f, arms, C(sleeve), sh);
        sp(elbow, {0.05f, 0.05f, 0.05f}, C(sleeve), arms);
        setMaterial(isT ? skinM : cloth);
        limb(elbow, hand, 0.045f, arms, C(isT ? o.skin : sleeve), sh);
        setMaterial(rubber);
        sp(hand, {0.045f, 0.04f, 0.06f}, C(o.gloves), arms);
    }
    resetMaterial();
    if (p.alive && w != WeaponId::None) drawWeaponModel(w, gunLocal * arms, sh, false, {}, p.team, p.weaponSkin[static_cast<int>(w)]);
}

// ---------------------------------------------------------------------------------------------------------
// Robot dogs
// ---------------------------------------------------------------------------------------------------------

// Dog space (tools/dogbuild.cpp prints these): x right, y up, z forward, centred on the body, feet on y = 0. Each leg turns
// in its own fore-and-aft plane about the hip motor; the knee points back; the foot is a ring at the shin's end.
namespace {
struct DogLeg {
    float hz, hy, kz, ky, fz, fy; // hip, knee, foot contact (z forward, y up)
};
constexpr DogLeg kDogFront{0.4360f, 0.4284f, 0.1207f, 0.2448f, 0.4718f, 0.0f};
constexpr DogLeg kDogRear{-0.2321f, 0.4284f, -0.5474f, 0.2448f, -0.1963f, 0.0f};
constexpr float kDogTurretX = -0.0076f, kDogTurretZ = 0.1853f, kDogGunY = 0.7327f;
const char* const kDogPartNames[11] = {"dog_body",     "dog_turret",   "dog_gun",      "dog_thigh_fl", "dog_shin_fl", "dog_thigh_fr",
                                       "dog_shin_fr", "dog_thigh_rl", "dog_shin_rl", "dog_thigh_rr", "dog_shin_rr"};

// Turns a point about the x axis by `a` (radians, from +z toward +y) round the pivot (y, z).
Mat4 dogSwing(float a, float py, float pz) {
    return Mat4::translation(0.0f, -py, -pz) * Mat4::rotationX(-a) * Mat4::translation(0.0f, py, pz);
}
} // namespace

void Renderer::updateDogAnim(const Player& p, float dt, float interp) {
    const int id = p.id;
    const float by = wrapAngle(p.prevBodyYaw + wrapAngle(p.bodyYaw - p.prevBodyYaw) * interp);
    const float turn = dt > 1e-4f ? std::fabs(wrapAngle(by - dogBodyVis_[id])) / dt : 0.0f;
    dogBodyVis_[id] = by;
    float fwd = p.vel.x * std::sin(by) + p.vel.z * std::cos(by); // + forward, - backing up
    // dev: US_DOG_GAIT="speed[,phase]" trots every dog on the spot at that speed (and holds that point of the cycle)
    const char* devGait = devEnv("US_DOG_GAIT");
    if (devGait) fwd = static_cast<float>(std::atof(devGait));
    const float step = p.alive ? std::max(std::fabs(fwd), std::min(turn, 4.0f) * 0.3f) : 0.0f;
    const float want = p.alive && p.grounded ? clampf(step / 0.5f, 0.0f, 1.0f) : 0.0f;
    dogGait_[id] += (want - dogGait_[id]) * (1.0f - std::exp(-dt * 8.0f));
    // Longer strides as it speeds up, then a quicker cadence (the legs reach about 0.5 m).
    const float stride = clampf(0.16f + step * 0.22f, 0.16f, 0.5f);
    const float sign = fwd < -0.2f ? -1.0f : 1.0f;
    dogStride_[id] += (stride * sign - dogStride_[id]) * (1.0f - std::exp(-dt * 6.0f));
    const float freq = dogGait_[id] > 0.02f ? std::max(1.8f, step / stride) : 0.0f; // cycles per second
    dogPhase_[id] = std::fmod(dogPhase_[id] + freq * dt, 1.0f);
    if (const char* comma = devGait ? std::strchr(devGait, ',') : nullptr) {
        dogPhase_[id] = static_cast<float>(std::atof(comma + 1));
        dogGait_[id] = 1.0f;
        dogStride_[id] = stride * sign;
    }
}

void Renderer::drawRobotDog(const Player& p, const Vec3& pos, float time) {
    if (cullPlayer_) return;
    if (!dogLoadTried_) {
        dogLoadTried_ = true;
        models_.loadRigidModel("characters\\soldiers\\robot_dog\\robot_dog.gltf", dogParts_, dogNames_);
        for (int k = 0; k < 11; ++k) {
            dogPart_[k] = -1;
            for (size_t i = 0; i < dogNames_.size(); ++i)
                if (dogNames_[i] == kDogPartNames[k]) dogPart_[k] = static_cast<int>(i);
        }
    }
    const int id = std::clamp(p.id, 0, kMaxAnim - 1);
    const float g = dogGait_[id];
    const float ph = dogPhase_[id];
    const float by = dogBodyVis_[id];
    // Destroyed: the body sinks onto folded legs and lists to one side, the gun droops.
    float death = p.alive ? 0.0f : smooth01((time - deathTime_[id]) / 0.7f);
    if (const char* dev = devEnv("US_DOG_DEATH")) death = clampf(static_cast<float>(std::atof(dev)), 0.0f, 1.0f); // dev
    const float side = hashf(id, static_cast<int>(deathTime_[id] * 7.0f)) > 0.5f ? 1.0f : -1.0f;
    const float bob = 0.012f * g * (0.5f - 0.5f * std::cos(ph * 4.0f * kPi)); // dips at each diagonal pair's footfall
    const float drop = 0.27f * death + bob;
    const Mat4 body = Mat4::translation(0.0f, -0.43f, 0.0f) * Mat4::rotationZ(side * 0.2f * death) * Mat4::rotationX(0.06f * death) *
                      Mat4::translation(0.0f, 0.43f - drop, 0.0f);
    const Mat4 world = body * Mat4::rotationY(by) * at(pos);

    Mat4 local[11];
    for (Mat4& m : local) m = Mat4::identity();
    // Turret and gun: the aim relative to the body.
    const float rel = wrapAngle(p.yaw - by);
    const float pitch = p.alive ? p.pitch : -0.35f * death;
    local[1] = Mat4::translation(-kDogTurretX, 0.0f, -kDogTurretZ) * Mat4::rotationY(p.alive ? rel : rel * (1.0f - death)) *
               Mat4::translation(kDogTurretX, 0.0f, kDogTurretZ);
    local[2] = dogSwing(pitch, kDogGunY, kDogTurretZ) * local[1];
    // Legs: a trot (diagonal pairs together), each foot planted for half the cycle and swung forward for the other half.
    for (int leg = 0; leg < 4; ++leg) { // fl, fr, rl, rr
        const bool front = leg < 2;
        const DogLeg& L = front ? kDogFront : kDogRear;
        const float u = std::fmod(ph + ((leg == 0 || leg == 3) ? 0.0f : 0.5f), 1.0f);
        float off, lift = 0.0f;
        if (u < 0.5f) {
            off = 0.25f - u; // planted: slides back under the body as it moves on
        } else {
            const float w = (u - 0.5f) * 2.0f;
            off = -0.25f + 0.5f * (0.5f - 0.5f * std::cos(w * kPi));
            lift = std::sin(w * kPi);
        }
        float tz = L.fz + off * dogStride_[id] * g + (front ? 0.06f : -0.06f) * death;
        float ty = L.fy + lift * 0.075f * g + drop; // the feet stay on the floor while the body sinks
        // Two-bone IK in the leg's plane; the knee bends backward (as modelled).
        const float l1 = std::hypot(L.kz - L.hz, L.ky - L.hy), l2 = std::hypot(L.fz - L.kz, L.fy - L.ky);
        float dz = tz - L.hz, dy = ty - L.hy;
        float d = clampf(std::hypot(dz, dy), std::fabs(l1 - l2) + 0.01f, l1 + l2 - 0.005f);
        const float phi = std::atan2(dy, dz);
        const float alpha = std::acos(clampf((l1 * l1 + d * d - l2 * l2) / (2.0f * l1 * d), -1.0f, 1.0f));
        const float ka = phi - alpha;
        const float kz = L.hz + l1 * std::cos(ka), ky = L.hy + l1 * std::sin(ka);
        const float fz = L.hz + d * std::cos(phi), fy = L.hy + d * std::sin(phi);
        const float thigh = ka - std::atan2(L.ky - L.hy, L.kz - L.hz);
        const float shin = std::atan2(fy - ky, fz - kz) - std::atan2(L.fy - L.ky, L.fz - L.kz);
        local[3 + leg * 2] = dogSwing(thigh, L.hy, L.hz);
        local[4 + leg * 2] = Mat4::translation(0.0f, -L.ky, -L.kz) * Mat4::rotationX(-shin) * Mat4::translation(0.0f, ky, kz);
    }

    const float sh = dynamicShadow(pos + Vec3{0.0f, 0.5f, 0.0f});
    if (dogParts_.empty()) { // (model missing) a stand-in
        drawMesh(rbox_, Mat4::scale(0.44f, 0.2f, 1.16f) * Mat4::translation(0.0f, 0.44f, 0.0f) * world, {0.06f, 0.06f, 0.07f}, 1.0f, false,
                 TexWhite, sh);
        drawMesh(rbox_, Mat4::scale(0.06f, 0.14f, 0.6f) * Mat4::translation(0.0f, 0.78f, 0.22f) * local[2] * world, {0.03f, 0.03f, 0.03f},
                 1.0f, false, TexWhite, sh);
        return;
    }
    const bool pbr = psWeapon_ && skinCb_ && charCb_ && psChar_ && !depthOnly_ && !shadowPass_;
    setMaterial({0.25f, 24.0f, 0.06f, 1.0f});
    dogOne_.resize(1);
    for (int k = 0; k < 11; ++k) {
        if (dogPart_[k] < 0) continue;
        const Mat4 m = local[k] * world;
        dogOne_[0] = dogParts_[dogPart_[k]];
        if (pbr) {
            partPs_ = psWeapon_;
            ctx_->PSSetShader(psWeapon_, nullptr, 0);
            setSkinSpace(m, 0);
        }
        drawModelParts(dogOne_, m, nullptr, 0, sh);
    }
    if (pbr) {
        partPs_ = nullptr;
        ctx_->PSSetShader(ps_, nullptr, 0);
    }
    resetMaterial();
}

void Renderer::drawPlayers(const GameState& s, const FrameParams& fp, int viewerId, bool firstPerson) {
    for (const Player& p : s.players) {
        if (firstPerson && p.id == viewerId && p.alive) {
            // Visible first-person tactical legs & boots when looking down (masked strictly to lower body, positioned cleanly under view)!
            if (!shadowPass_ && !depthOnly_ && !p.dog && p.prone < 0.25f && scopeBlend_ < 0.65f) {
                Vec3 pos = p.prevPos + (p.pos - p.prevPos) * fp.interp;
                const float viewYaw = fp.camYaw;
                const Vec3 fwd{std::sin(viewYaw), 0.0f, std::cos(viewYaw)};
                // Keep hip cut cleanly behind the bottom frustum plane while framing knees, shins, and combat boots!
                const float lookDown = smooth01((-fp.camPitch - 0.55f) / 0.70f);
                Vec3 legPos = pos - fwd * lerpf(0.18f, 0.25f, lookDown);
                Player shown = p;
                shown.yaw = viewYaw;
                shown.pitch = 0.0f;
                const int cs = charSlot(p);
                const bool hasMask = models_.characterLegsMask(cs, fpLegsMask_);
                if (hasMask) boneMask_ = fpLegsMask_;
                maskLegsOnly_ = true;
                cullPlayer_ = false;
                drawPlayerModel(shown, legPos, false, fp.time);
                maskLegsOnly_ = false;
                boneMask_ = nullptr;
            }
            continue;
        }
        Vec3 pos = p.prevPos + (p.pos - p.prevPos) * fp.interp;
        if (!p.alive) pos = p.pos;
        // Far characters stay out of the sun-shadow and screen-AO depth passes: at that range their shadow and contact
        // shading are a few pixels, while posing and drawing a 16-strong match three times a frame halved the frame rate.
        const float camDist = length(pos - camPos_);
        if (shadowPass_ && camDist > 52.0f) continue;
        if (depthOnly_ && !shadowPass_ && camDist > 22.0f) continue;
        bool carrying = s.bomb.state == BombState::Carried && s.bomb.carrierId == p.id;
        Player shown = p;
        bool smoothed = p.id >= 0 && p.id < kMaxAnim && dispValid_[p.id];
        shown.yaw = smoothed ? dispYaw_[p.id] : renderYaw(p, fp.interp);
        shown.pitch = smoothed ? dispPitch_[p.id] : renderPitch(p, fp.interp);
        // A ragdoll's body can lie away from the player's position: those are always drawn.
        const int aid = std::clamp(p.id, 0, kMaxAnim - 1);
        const bool ragdoll = !p.alive && rag_[aid].active();
        cullPlayer_ = !ragdoll && !sphereInView(pos + Vec3{0.0f, 0.9f, 0.0f}, p.alive ? 1.3f : 2.0f);
        drawPlayerModel(shown, pos, carrying, fp.time);
        cullPlayer_ = false;
    }
}

bool Renderer::sphereInView(const Vec3& c, float r) const {
    // Row vectors (clip = [x y z 1] * M): the frustum planes come from the matrix's columns (D3D depth 0..1).
    const Mat4& m = viewProj_;
    auto colv = [&](int j, float out[4]) {
        for (int k = 0; k < 4; ++k) out[k] = m.m[k][j];
    };
    float X[4], Y[4], Z[4], W[4];
    colv(0, X);
    colv(1, Y);
    colv(2, Z);
    colv(3, W);
    float planes[6][4];
    for (int k = 0; k < 4; ++k) {
        planes[0][k] = W[k] + X[k];
        planes[1][k] = W[k] - X[k];
        planes[2][k] = W[k] + Y[k];
        planes[3][k] = W[k] - Y[k];
        planes[4][k] = Z[k];
        planes[5][k] = W[k] - Z[k];
    }
    for (const auto& pl : planes) {
        const float len = std::sqrt(pl[0] * pl[0] + pl[1] * pl[1] + pl[2] * pl[2]);
        if (len < 1e-8f) continue;
        if (pl[0] * c.x + pl[1] * c.y + pl[2] * c.z + pl[3] < -r * len) return false;
    }
    return true;
}

void Renderer::drawEntities(const GameState& s, float time) {
    setAmbientAt(camPos_);
    for (const DroppedItem& d : s.drops) {
        float sh = dynamicShadow(d.pos + Vec3{0, 0.2f, 0});
        if (d.isDefuseKit) {
            if (const WeaponAsset* kit = models_.defuser()) {
                setMaterial({0.12f, 14.0f, 0.04f, 1.0f});
                drawModelParts(kit->parts, Mat4::rotationY(d.id * 1.3f) * at(d.pos + Vec3{0, 0.02f, 0}), nullptr, 0, sh);
                resetMaterial();
            } else {
                setMaterial(matFor(wm::Mt::Polymer));
                drawMesh(rbox_, Mat4::scale(0.18f, 0.06f, 0.12f) * Mat4::rotationY(d.id * 1.3f) * at(d.pos + Vec3{0, 0.03f, 0}),
                         testTint({0.15f, 0.35f, 0.18f}), 1.0f, false, TexWhite, sh);
                resetMaterial();
            }
            continue;
        }
        Mat4 m = Mat4::rotationZ(kPi * 0.5f) * Mat4::rotationY(d.id * 1.3f) * at(d.pos + Vec3{0, 0.05f, 0});
        drawWeaponModel(d.weapon, m, sh, false);
    }

    const BombInfo& b = s.bomb;
    if (b.state == BombState::Dropped || b.state == BombState::Planted) {
        float sh = dynamicShadow(b.pos + Vec3{0, 0.2f, 0});
        Mat4 m = Mat4::rotationY(0.4f) * at(b.pos + Vec3{0, 0.04f, 0});
        drawWeaponModel(WeaponId::C4, m, sh, false);
        if (b.state == BombState::Planted && s.phase != Phase::Post) {
            float interval = clampf(b.fuse / MatchConfig::kFuseTime, 0.08f, 1.0f);
            bool on = std::fmod(time, interval) < std::min(0.1f, interval * 0.5f);
            if (on) {
                Vec3 led = b.pos + Vec3{0.03f, 0.1f, 0.04f};
                drawMesh(sphere_, Mat4::scale(0.02f, 0.02f, 0.02f) * at(led), {1.0f, 0.1f, 0.05f}, 1.0f, true);
                queueAlpha(Mat4::scale(0.09f, 0.09f, 0.09f) * at(led), {1.0f, 0.2f, 0.1f}, 0.35f, true, true, led);
            }
        }
    }

    for (const ActiveGrenade& g : s.grenades) {
        Mat4 m = Mat4::rotationX(g.life * 12.0f) * at(g.pos);
        drawWeaponModel(g.type, m, 1.0f, false);
    }
    // Burning Night Ops tactical road flares: dark casing tube + intensely glowing burning magnesium tip + soft bloom halo.
    if (!s.flares.empty()) {
        for (const TacticalFlare& fl : s.flares) {
            if (fl.ttl <= 0.0f) continue;
            const float yaw = static_cast<float>(fl.id) * 1.7f;
            const Mat4 tube = Mat4::scale(0.036f, 0.036f, 0.24f) * Mat4::rotationY(yaw) * at(fl.pos + Vec3{0.0f, 0.02f, 0.0f});
            const Vec3 bodyCol = fl.team == Team::CT ? Vec3{0.10f, 0.34f, 0.20f} : Vec3{0.48f, 0.10f, 0.08f};
            drawMesh(cyl_, tube, bodyCol, 1.0f, false, TexWhite, 1.0f);
            if (!depthOnly_ && !shadowPass_) {
                const float fade = clampf(fl.ttl / 2.2f, 0.0f, 1.0f);
                const float sizz = 0.85f + 0.20f * std::sin(time * 52.0f + fl.id * 2.3f);
                const Vec3 tipOff{std::sin(yaw) * 0.12f, 0.03f, std::cos(yaw) * 0.12f};
                const Vec3 tipPos = fl.pos + tipOff;
                const Vec3 coreCol = fl.team == Team::CT ? Vec3{0.65f, 1.0f, 0.80f} : Vec3{1.0f, 0.62f, 0.45f};
                const Vec3 haloCol = fl.team == Team::CT ? Vec3{0.18f, 1.0f, 0.48f} : Vec3{1.0f, 0.14f, 0.08f};
                unlitGain_ = 9.5f * fade * sizz;
                drawMesh(sphere_, Mat4::scale(0.042f, 0.042f, 0.042f) * at(tipPos), coreCol, 1.0f, true);
                unlitGain_ = 1.6f;
                queueAlpha(Mat4::scale(0.32f, 0.32f, 0.32f) * at(tipPos), haloCol, 0.42f * fade * sizz, true, true, tipPos);
            }
        }
    }
    if (s.mode == GameMode::Versus && s.versus.objective == Objective::Flag) drawVersusFlags(s, time);

    // 3D Domination Capture Zones (A / B / C): steel flagpole, animated raising/lowering team pennant & glowing floor ring!
    if (s.mode == GameMode::Versus && s.versus.objective == Objective::Domination) {
        for (int zi = 0; zi < 3; ++zi) {
            const DomZone& z = s.versus.domZones[zi];
            const Vec3 col = z.contested ? ((std::sin(time * 12.0f) > 0.0f) ? Vec3{1.0f, 0.25f, 0.20f} : Vec3{0.96f, 0.96f, 0.96f})
                           : z.owner == 0 ? Vec3{0.96f, 0.64f, 0.16f}
                           : z.owner == 1 ? Vec3{0.26f, 0.80f, 1.00f}
                                          : Vec3{0.82f, 0.85f, 0.90f};
            // Base plinth + 4.0m steel mast
            drawMesh(cyl_, Mat4::scale(0.32f, 0.18f, 0.32f) * at(z.pos + Vec3{0.0f, 0.09f, 0.0f}), {0.22f, 0.24f, 0.27f}, 1.0f, false, TexWhite, 1.0f);
            drawMesh(cyl_, Mat4::scale(0.055f, 4.0f, 0.055f) * at(z.pos + Vec3{0.0f, 2.0f, 0.0f}), {0.72f, 0.75f, 0.80f}, 1.0f, false, TexWhite, 1.0f);
            // Raising/lowering team pennant flag proportional to |z.progress|
            const float raise = std::fabs(z.progress);
            const float flagY = 0.85f + 2.85f * raise;
            const float wave = std::sin(time * 4.5f + zi * 2.1f) * 0.18f;
            const Vec3 flagCol = z.progress > 0.05f ? Vec3{0.96f, 0.64f, 0.16f}
                               : z.progress < -0.05f ? Vec3{0.26f, 0.80f, 1.00f}
                                                     : Vec3{0.82f, 0.85f, 0.90f};
            drawMesh(cube_, Mat4::scale(0.95f, 0.56f, 0.04f) * Mat4::translation(0.50f, 0.0f, 0.0f) *
                            Mat4::rotationY(wave + zi * 0.7f) * at(z.pos + Vec3{0.0f, flagY, 0.0f}),
                     flagCol, 1.0f, false, TexWhite, 1.0f);
            // Glowing 24-segment capture zone perimeter ring on the floor
            if (!depthOnly_ && !shadowPass_) {
                const float pulse = z.contested ? (0.65f + 0.35f * std::sin(time * 12.0f)) : (0.72f + 0.18f * std::sin(time * 3.0f + zi));
                unlitGain_ = 3.8f * pulse;
                constexpr int kSegs = 24;
                const float segLen = (kTwoPi * z.radius / float(kSegs)) * 0.86f;
                for (int k = 0; k < kSegs; ++k) {
                    const float ang = (float(k) + 0.5f) * (kTwoPi / float(kSegs));
                    const Vec3 p{z.pos.x + std::sin(ang) * z.radius, z.pos.y + 0.04f, z.pos.z + std::cos(ang) * z.radius};
                    drawMesh(cube_, Mat4::scale(segLen, 0.045f, 0.08f) * Mat4::rotationY(ang) * at(p), col, 1.0f, true);
                }
                unlitGain_ = 1.6f;
            }
        }
    }

    // Tactical Scorestreak 3D World Entities: Overhead Recon UAV, Parachute Supply Crates, Artillery Beacons & Shells!
    const GameMap& map = getGameMap();
    for (int ti = 0; ti < 2; ++ti) {
        if (s.uavTimer[ti] <= 0.0f) continue;
        const float ang = s.uavSweepPhase[ti] + ti * kPi;
        const float cx = map.width * 0.5f, cz = map.depth * 0.5f;
        const float orbitR = std::clamp(std::min(map.width, map.depth) * 0.28f, 10.0f, 22.0f);
        const Vec3 uPos{cx + std::cos(ang) * orbitR, 24.0f + ti * 2.5f, cz + std::sin(ang) * orbitR};
        const float heading = std::atan2(-std::sin(ang), std::cos(ang));
        const Mat4 uBase = Mat4::rotationZ(-0.24f) * Mat4::rotationY(heading) * at(uPos);
        const Vec3 bodyCol{0.18f, 0.20f, 0.23f};
        drawMesh(cube_, Mat4::scale(0.36f, 0.22f, 2.20f) * uBase, bodyCol, 1.0f, false, TexWhite, 1.0f); // fuselage
        drawMesh(cube_, Mat4::scale(3.60f, 0.07f, 0.44f) * uBase, {0.22f, 0.24f, 0.28f}, 1.0f, false, TexWhite, 1.0f); // main wing
        drawMesh(cube_, Mat4::scale(1.10f, 0.06f, 0.26f) * Mat4::translation(0.0f, 0.14f, -0.95f) * uBase, bodyCol, 1.0f, false, TexWhite, 1.0f); // tailplane
        if (!depthOnly_ && !shadowPass_) {
            const float blink = (std::sin(time * 9.0f) > 0.0f) ? 1.0f : 0.25f;
            const Vec3 strobe = ti == 0 ? Vec3{1.0f, 0.65f, 0.15f} : Vec3{0.25f, 0.85f, 1.0f};
            unlitGain_ = 6.5f * blink;
            drawMesh(sphere_, Mat4::scale(0.14f, 0.14f, 0.14f) * Mat4::translation(0.0f, -0.14f, 0.55f) * uBase, strobe, 1.0f, true);
            unlitGain_ = 1.6f;
        }
    }
    for (const auto& cr : s.supplyCrates) {
        if (cr.opened) continue;
        const Vec3 cPos = cr.pos + Vec3{0.0f, 0.42f, 0.0f};
        const Mat4 cBase = Mat4::rotationY(cr.landed ? 0.25f : std::sin(time * 1.8f + cr.id) * 0.22f) * at(cPos);
        // Military olive-drab armored supply case + amber latch bands
        drawMesh(cube_, Mat4::scale(0.96f, 0.72f, 0.68f) * cBase, {0.22f, 0.28f, 0.18f}, 1.0f, false, TexWhite, 1.0f);
        drawMesh(cube_, Mat4::scale(1.00f, 0.10f, 0.72f) * Mat4::translation(0.0f, 0.22f, 0.0f) * cBase, {0.82f, 0.56f, 0.14f}, 1.0f, false, TexWhite, 1.0f);
        drawMesh(cube_, Mat4::scale(0.14f, 0.76f, 0.72f) * Mat4::translation(-0.32f, 0.0f, 0.0f) * cBase, {0.10f, 0.12f, 0.10f}, 1.0f, false, TexWhite, 1.0f);
        drawMesh(cube_, Mat4::scale(0.14f, 0.76f, 0.72f) * Mat4::translation( 0.32f, 0.0f, 0.0f) * cBase, {0.10f, 0.12f, 0.10f}, 1.0f, false, TexWhite, 1.0f);
        if (!cr.landed) {
            // Silk parachute canopy + 4 suspension risers while descending
            const Vec3 chPos = cPos + Vec3{0.0f, 3.1f, 0.0f};
            drawMesh(sphere_, Mat4::scale(2.6f, 0.95f, 2.6f) * at(chPos), {0.86f, 0.84f, 0.78f}, 1.0f, false, TexWhite, 1.0f);
            for (int k = 0; k < 4; ++k) {
                const float sx = (k & 1) ? 0.42f : -0.42f;
                const float sz = (k & 2) ? 0.30f : -0.30f;
                limb(cPos + Vec3{sx, 0.36f, sz}, chPos + Vec3{sx * 2.4f, -0.15f, sz * 2.4f}, 0.014f, Mat4::identity(), {0.72f, 0.70f, 0.66f}, 1.0f);
            }
        }
        if (!depthOnly_ && !shadowPass_) {
            const float pulse = 0.55f + 0.45f * std::sin(time * 7.5f);
            unlitGain_ = 8.0f * pulse;
            drawMesh(sphere_, Mat4::scale(0.08f, 0.08f, 0.08f) * Mat4::translation(0.0f, 0.42f, 0.0f) * cBase,
                     {0.25f, 1.0f, 0.48f}, 1.0f, true);
            unlitGain_ = 1.6f;
            queueAlpha(Mat4::scale(0.45f, 0.45f, 0.45f) * at(cPos + Vec3{0.0f, 0.44f, 0.0f}),
                       {0.22f, 0.96f, 0.42f}, 0.34f * pulse, true, true, cPos);
        }
    }
    if (!depthOnly_ && !shadowPass_) {
        for (const auto& as : s.artilleryStrikes) {
            const float pulse = 0.50f + 0.50f * std::sin(time * 13.0f);
            // Pulsing red target laser designator & ground danger ring
            unlitGain_ = 9.0f * pulse;
            drawMesh(sphere_, Mat4::scale(0.18f, 0.18f, 0.18f) * at(as.target + Vec3{0.0f, 0.18f, 0.0f}),
                     {1.0f, 0.18f, 0.12f}, 1.0f, true);
            drawMesh(cyl_, Mat4::scale(0.045f, 14.0f, 0.045f) * at(as.target + Vec3{0.0f, 7.0f, 0.0f}),
                     {1.0f, 0.16f, 0.12f}, 1.0f, true);
            unlitGain_ = 1.6f;
            queueAlpha(Mat4::scale(2.8f, 0.16f, 2.8f) * at(as.target + Vec3{0.0f, 0.08f, 0.0f}),
                       {1.0f, 0.18f, 0.10f}, 0.28f * pulse, true, true, as.target);
            // Blazing descending shell streak right before next impact
            if (as.shellsFired < as.totalShells) {
                const float rem = as.nextShellAt - as.elapsed;
                if (rem > 0.0f && rem < 0.45f) {
                    const float h = rem * 68.0f;
                    const Vec3 shPos = as.target + Vec3{0.0f, h, 0.0f};
                    unlitGain_ = 11.0f;
                    drawMesh(cyl_, Mat4::scale(0.10f, 1.8f, 0.10f) * at(shPos), {1.0f, 0.68f, 0.20f}, 1.0f, true);
                    unlitGain_ = 1.6f;
                }
            }
        }
    }
    // 3D Laser-Tripwire Claymore Mines ([J]): curved dark olive housing, scissor legs & twin glowing crimson laser beams!
    for (const auto& cm : s.claymores) {
        if (cm.detonated) continue;
        const Mat4 base = Mat4::rotationY(cm.yaw) * at(cm.pos);
        // Curved M18A1 body & angled support legs
        drawMesh(cube_, Mat4::scale(0.24f, 0.13f, 0.055f) * Mat4::translation(0.0f, 0.13f, 0.0f) * base, {0.16f, 0.22f, 0.14f}, 1.0f, false, TexWhite, 1.0f);
        drawMesh(cube_, Mat4::scale(0.02f, 0.11f, 0.02f) * Mat4::rotationZ(0.28f) * Mat4::translation(-0.08f, 0.05f, 0.0f) * base, {0.10f, 0.11f, 0.12f}, 1.0f, false, TexWhite, 1.0f);
        drawMesh(cube_, Mat4::scale(0.02f, 0.11f, 0.02f) * Mat4::rotationZ(-0.28f) * Mat4::translation(0.08f, 0.05f, 0.0f) * base, {0.10f, 0.11f, 0.12f}, 1.0f, false, TexWhite, 1.0f);
        if (!depthOnly_ && !shadowPass_ && cm.armed) {
            // Twin crimson laser tripwires fanning +/- 18 deg forward (2.6m reach)!
            const float flick = 0.85f + 0.15f * std::sin(time * 28.0f + cm.id);
            unlitGain_ = 7.5f * flick;
            for (float sgn : {-1.0f, 1.0f}) {
                const float lYaw = cm.yaw + sgn * 0.31f;
                const Vec3 lDir = anglesToDir(lYaw, 0.0f);
                const Vec3 lMid = cm.pos + Vec3{0.0f, 0.14f, 0.0f} + lDir * 1.32f;
                drawMesh(cube_, Mat4::scale(0.012f, 0.012f, 2.60f) * Mat4::rotationY(lYaw) * at(lMid), {1.0f, 0.12f, 0.10f}, 1.0f, true);
            }
            unlitGain_ = 1.6f;
        }
    }
    // Damaged / Burning / Exploded Parked Vehicles: photorealistic Blender Cycles volumetric flames, rising sparks & soot plumes!
    if (!depthOnly_ && !shadowPass_ && fxReady()) {
        const GameMap& gm = getGameMap();
        for (const auto& v : s.vehicles) {
            if (!v.exploded && v.health >= v.maxHealth * 0.65f) continue;
            const bool onFire = (v.burnTimer > 0.0f) || v.exploded;
            float vYaw = 0.0f;
            if (v.propIdx >= 0 && v.propIdx < static_cast<int>(gm.props.size())) vYaw = gm.props[v.propIdx].yaw;
            const Vec3 vFwd{std::sin(vYaw), 0.0f, std::cos(vYaw)};
            const Vec3 vRight{std::cos(vYaw), 0.0f, -std::sin(vYaw)};
            const Vec3 hood = v.pos + Vec3{0.0f, 1.05f, 0.0f};
            if (onFire) {
                const int vSeed = v.propIdx * 37 + 19;
                const float globalFlick = 0.84f + 0.16f * std::sin(time * 18.0f + v.propIdx * 3.1f);
                // Soft warm molten heat bounce inside engine bay / windshield (never a solid sphere!)
                Particle hGlow;
                hGlow.pos = hood + Vec3{0.0f, 0.35f, 0.0f};
                hGlow.size = 1.65f;
                hGlow.color = Vec3{1.55f, 0.50f, 0.10f} * globalFlick;
                hGlow.alpha = 0.42f;
                hGlow.additive = true;
                hGlow.tile = TileGlow;
                frameSprites_.push_back(hGlow);

                // Multi-layered cluster of animated 4x4 Blender Cycles volumetric flames licking across engine bay & roof
                // Combine low broad firebed flames (bridging engine hood cleanly) + taller curling upper tongues!
                const int nFlames = v.exploded ? 15 : 12;
                for (int k = 0; k < nFlames; ++k) {
                    const bool isBed = k < 4;
                    const float uAlong = (hashf(vSeed, k + 1) - 0.42f) * (v.exploded ? 2.15f : 1.45f);
                    const float uSide = (hashf(vSeed, k + 23) - 0.5f) * 1.15f;
                    const float coreBias = 1.0f - clampf(std::fabs(uSide) / 0.78f, 0.0f, 0.60f);
                    const float scale = isBed ? (0.72f + 0.28f * hashf(vSeed, k + 41))
                                              : ((0.52f + 0.42f * hashf(vSeed, k + 41)) * (0.80f + 0.30f * coreBias));
                    const float asp = isBed ? (0.94f + 0.16f * hashf(vSeed, k + 131))
                                            : (1.32f + 0.32f * hashf(vSeed, k + 131));
                    const float flick = 0.84f + 0.22f * std::sin(time * (11.0f + k * 1.3f) + k * 2.4f);
                    const float fps = 13.0f + 5.0f * hashf(vSeed, k + 67);
                    const int phase = static_cast<int>(hashf(vSeed, k + 89) * 16.0f);
                    const int frame = (static_cast<int>(time * fps) + phase) & 15;
                    Particle fl;
                    fl.size = scale * (0.94f + 0.08f * flick);
                    fl.aspect = asp;
                    fl.pos = hood + vFwd * uAlong + vRight * uSide +
                             Vec3{0.0f, fl.size * fl.aspect * (isBed ? 0.42f : 0.62f) + 0.05f * hashf(vSeed, k + 111), 0.0f};
                    fl.rot = (hashf(vSeed, k + 151) - 0.5f) * 0.24f + 0.06f * std::sin(time * 5.2f + k);
                    fl.color = (isBed ? Vec3{2.85f, 1.95f, 1.25f} : Vec3{3.35f, 2.45f, 1.62f}) * flick;
                    fl.alpha = 0.94f;
                    fl.fireFlip = true;
                    fl.flipGrid = 4;
                    fl.flipFrame = static_cast<uint8_t>(frame);
                    fl.flipMirror = (k & 1) != 0;
                    fl.tile = TileFire;
                    frameSprites_.push_back(fl);
                }

                // Crackling rising incandescent embers & sparks
                if (fxRand() < 0.70f) {
                    Particle sp;
                    sp.pos = hood + vFwd * ((fxRand() - 0.45f) * 1.4f) + vRight * ((fxRand() - 0.5f) * 1.1f) + Vec3{0.0f, 0.35f + fxRand() * 0.4f, 0.0f};
                    sp.vel = {(fxRand() - 0.5f) * 1.1f, 2.1f + fxRand() * 2.2f, (fxRand() - 0.5f) * 1.1f};
                    sp.color = {8.5f, 3.4f, 0.65f};
                    sp.alpha = 0.95f;
                    sp.size = 0.022f + 0.016f * fxRand();
                    sp.stretch = 0.024f;
                    sp.drag = 0.9f;
                    sp.gravity = -0.35f;
                    sp.life = sp.maxLife = 0.55f + fxRand() * 0.65f;
                    sp.fadeIn = 0.05f;
                    sp.additive = true;
                    sp.tile = TileGlow;
                    particles_.emit(sp);
                }
            }
            if (fxRand() < (onFire ? 0.62f : 0.28f)) {
                Particle sm;
                sm.pos = hood + vFwd * ((fxRand() - 0.45f) * 1.2f) + vRight * ((fxRand() - 0.5f) * 0.9f) + Vec3{0.0f, onFire ? 0.85f : 0.20f, 0.0f};
                sm.vel = {(fxRand() - 0.5f) * 0.65f, 1.65f + fxRand() * 1.0f, (fxRand() - 0.5f) * 0.65f};
                sm.color = onFire ? Vec3{0.045f, 0.042f, 0.040f} : Vec3{0.24f, 0.24f, 0.26f};
                sm.alpha = onFire ? 0.76f : 0.52f;
                sm.size = 0.48f + fxRand() * 0.32f;
                sm.grow = 0.92f;
                sm.life = sm.maxLife = 1.6f + fxRand() * 0.9f;
                sm.drag = 0.42f;
                sm.gravity = -0.38f;
                sm.rot = fxRand() * kTwoPi;
                sm.rotVel = (fxRand() - 0.5f) * 1.2f;
                sm.tile = TileSmoke;
                particles_.emit(sm);
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------------------
// Particle effects
// ---------------------------------------------------------------------------------------------------------

static Vec3 mulv(const Vec3& a, const Vec3& b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }

static Vec3 dustColor(int mat) { return dustColorFor(mat); }

float Renderer::fxRand() {
    fxSeed_ = fxSeed_ * 1664525u + 1013904223u;
    return static_cast<float>((fxSeed_ >> 8) & 0xFFFF) / 65535.0f;
}

Vec3 Renderer::fxRandDir() {
    for (int i = 0; i < 16; ++i) {
        Vec3 v{fxRand() * 2.0f - 1.0f, fxRand() * 2.0f - 1.0f, fxRand() * 2.0f - 1.0f};
        float l = length(v);
        if (l > 0.05f && l <= 1.0f) return v / l;
    }
    return {0.0f, 1.0f, 0.0f};
}

// Light falling on a point: the baked ambient there, plus the sun if nothing blocks it, scaled by active lighting mood.
Vec3 Renderer::lightAt(const Vec3& p) {
    Vec3 cube[6];
    bake_.ambientAt(p, cube);
    Vec3 amb = (cube[0] + cube[1] + cube[2] * 1.5f + cube[3] * 0.5f + cube[4] + cube[5]) / 6.0f;
    static constexpr float kAmbScale[4] = {1.0f, 0.92f, 0.72f, 0.18f};
    static constexpr float kSunScale[4] = {1.0f, 0.94f, 0.44f, 0.20f};
    static constexpr Vec3 kSunTint[4] = {{1.0f, 0.92f, 0.80f}, {1.28f, 0.72f, 0.38f}, {0.82f, 0.88f, 0.95f}, {0.52f, 0.66f, 1.04f}};
    const int mm = std::clamp(lightingMood_, 0, 3);
    amb = amb * kAmbScale[mm];
    if (mm == 3) amb = Vec3{amb.x * 0.62f, amb.y * 0.74f, amb.z * 1.08f};
    static const std::vector<PlayerHitbox> kNone;
    RayHit h = raycastWorld(getGameMap(), p + sunDir_ * 0.05f, sunDir_, 60.0f, kNone, -1, nullptr, true, true);
    return h.hit ? amb : amb + kSunTint[mm] * (kSunIntensity * 0.45f * kSunScale[mm]);
}

void Renderer::fxImpact(const Vec3& p, const Vec3& n, bool flesh, int mat) {
    if (flesh) return;
    const Vec3 light = lightAt(p + n * 0.2f);
    const Vec3 dust = mulv(dustColor(mat), light);
    const SurfaceMat m = static_cast<SurfaceMat>(mat);
    const bool isMetal = (m == SurfaceMat::MetalDoor || m == SurfaceMat::DevMetal);
    const bool isWood = (m == SurfaceMat::WoodCrate || m == SurfaceMat::DevWood);
    const bool isGlass = (m == SurfaceMat::Glass);
    const bool isHardStone = (m == SurfaceMat::Concrete || m == SurfaceMat::Sandstone || m == SurfaceMat::Brick ||
                              m == SurfaceMat::Asphalt || m == SurfaceMat::Sidewalk || m == SurfaceMat::Plaster ||
                              m == SurfaceMat::FloorTile || m == SurfaceMat::Roof || m == SurfaceMat::DevOrange ||
                              m == SurfaceMat::DevGrey || m == SurfaceMat::DevFloor || m == SurfaceMat::DevDark ||
                              m == SurfaceMat::DevWhite);

    // 1. Immediate pulverized dust / sawdust puff + slower lingering curling smoke plume.
    const int puffCount = isMetal ? 1 : (2 + (effectsQuality_ >= 2 ? 1 : 0));
    for (int k = 0; k < puffCount; ++k) {
        Particle d;
        d.pos = p + n * 0.03f;
        d.vel = n * (0.75f + 0.95f * fxRand()) + fxRandDir() * 0.40f;
        d.color = isMetal ? light * 0.42f : dust;
        d.alpha = isMetal ? 0.34f : 0.58f;
        d.size = 0.055f + 0.035f * fxRand();
        d.grow = 0.52f + 0.32f * fxRand();
        d.life = d.maxLife = 0.9f + 0.7f * fxRand();
        d.drag = 2.4f;
        d.gravity = -0.14f;
        d.rot = fxRand() * kTwoPi;
        d.rotVel = (fxRand() - 0.5f) * 1.6f;
        d.tile = TileSmoke;
        particles_.emit(d);
    }
    if (!isGlass && effectsQuality_ >= 1) {
        // Lingering hanging smoke/dust wisp that curls upward and catches nearby flashlights & muzzle flashes.
        Particle linger;
        linger.pos = p + n * 0.05f;
        linger.vel = n * (0.30f + 0.35f * fxRand()) + Vec3{(fxRand() - 0.5f) * 0.22f, 0.24f + 0.16f * fxRand(), (fxRand() - 0.5f) * 0.22f};
        linger.color = isMetal ? light * 0.46f : (dust * 0.88f);
        linger.alpha = isMetal ? 0.22f : 0.32f;
        linger.size = 0.08f + 0.04f * fxRand();
        linger.grow = 0.42f + 0.20f * fxRand();
        linger.life = linger.maxLife = 1.75f + 1.05f * fxRand();
        linger.drag = 1.6f;
        linger.gravity = -0.16f;
        linger.rot = fxRand() * kTwoPi;
        linger.rotVel = (fxRand() - 0.5f) * 1.1f;
        linger.fadeIn = 0.10f;
        linger.tile = TileSmoke;
        particles_.emit(linger);
    } else if (isGlass) {
        // Glistening tumbling 3D shattered glass shards with crisp icy-cyan specular glints!
        const int shards = 16 + effectsQuality_ * 4;
        for (int k = 0; k < shards; ++k) {
            Particle gs;
            gs.pos = p + fxRandDir() * 0.16f;
            gs.vel = n * (0.9f + 2.8f * fxRand()) + fxRandDir() * (1.2f + 1.8f * fxRand()) + Vec3{0.0f, 0.8f * fxRand(), 0.0f};
            gs.color = {0.80f + 0.20f * fxRand(), 0.94f, 1.0f};
            gs.alpha = 0.92f;
            gs.size = 0.022f + 0.026f * fxRand();
            gs.life = gs.maxLife = 0.85f + 0.65f * fxRand();
            gs.drag = 0.30f;
            gs.gravity = 9.8f;
            gs.stretch = 0.028f;
            gs.fadeIn = 0.0f;
            gs.rot = fxRand() * kTwoPi;
            gs.rotVel = (fxRand() - 0.5f) * 14.0f;
            gs.tile = TileGlow;
            particles_.emit(gs);
        }
    }
    // 2. Fine high-speed particle chips.
    for (int k = 0; k < 4; ++k) {
        Particle c;
        c.pos = p + n * 0.02f;
        c.vel = n * (1.6f + 2.2f * fxRand()) + fxRandDir() * 1.7f;
        c.color = dust * 0.48f;
        c.size = 0.011f;
        c.life = c.maxLife = 0.48f + 0.32f * fxRand();
        c.gravity = 9.8f;
        c.stretch = 0.012f;
        c.fadeIn = 0.0f;
        c.tile = TileGlow;
        particles_.emit(c);
    }
    // 3. Tumbling 3D physical concrete chips, brick chunks, wood splinters, or glinting glass shards!
    if (effectsQuality_ >= 1) {
        int dn = ++fxCounter_;
        if (isHardStone) {
            const int chips = 3 + effectsQuality_ * 2;
            const Vec3 chipCol = dustColor(mat) * 0.72f;
            for (int k = 0; k < chips; ++k) {
                TransientVfx ch;
                ch.kind = 9;
                ch.a = p + n * 0.025f;
                float shade = 0.75f + 0.40f * hashf(dn, k + 10);
                ch.b = chipCol * shade;
                float s = 0.016f + 0.018f * hashf(dn, k + 20);
                ch.size = {s, s * (0.55f + 0.45f * hashf(dn, k + 25)), s * (0.8f + 0.6f * hashf(dn, k + 30))};
                ch.v = n * (1.8f + 3.2f * hashf(dn, k + 40)) + fxRandDir() * 2.2f + Vec3{0.0f, 0.9f, 0.0f};
                ch.spin = 10.0f + 14.0f * hashf(dn, k + 50);
                ch.maxTtl = ch.ttl = 1.1f + 0.9f * hashf(dn, k + 60);
                vfx_.push_back(ch);
            }
            // Occasional hot spark pops off embedded concrete aggregate / rebar.
            const int pops = 2 + effectsQuality_;
            for (int k = 0; k < pops; ++k) {
                Particle sp;
                sp.pos = p + n * 0.02f;
                sp.vel = n * (2.2f + 2.8f * fxRand()) + fxRandDir() * 2.6f;
                sp.color = {5.5f, 3.0f, 0.9f};
                sp.size = 0.009f;
                sp.stretch = 0.018f;
                sp.gravity = 9.8f;
                sp.life = sp.maxLife = 0.12f + 0.16f * fxRand();
                sp.fadeIn = 0.0f;
                sp.additive = true;
                sp.tile = TileGlow;
                particles_.emit(sp);
            }
        } else if (isWood) {
            const int splinters = 4 + effectsQuality_ * 2;
            for (int k = 0; k < splinters; ++k) {
                TransientVfx ch;
                ch.kind = 9;
                ch.a = p + n * 0.025f;
                float shade = 0.78f + 0.34f * hashf(dn, k + 11);
                ch.b = {0.48f * shade, 0.31f * shade, 0.16f * shade};
                ch.size = {0.012f, 0.008f, 0.055f + 0.055f * hashf(dn, k + 22)};
                ch.v = n * (1.6f + 2.8f * hashf(dn, k + 33)) + fxRandDir() * 2.1f + Vec3{0.0f, 0.8f, 0.0f};
                ch.spin = 12.0f + 16.0f * hashf(dn, k + 44);
                ch.maxTtl = ch.ttl = 1.3f + 0.9f * hashf(dn, k + 55);
                vfx_.push_back(ch);
            }
        }
    }
    if (isMetal) {
        addDynLight(p + n * 0.05f, {6.5f, 3.8f, 1.1f}, 3.4f, 0.045f);
        const int sparkCnt = 10 + effectsQuality_ * 4;
        for (int k = 0; k < sparkCnt; ++k) {
            Particle s;
            s.pos = p + n * 0.02f;
            s.vel = n * (2.4f + 3.4f * fxRand()) + fxRandDir() * 3.2f;
            s.color = (k % 3 == 0) ? Vec3{8.5f, 6.2f, 2.6f} : Vec3{6.5f, 3.2f, 0.9f};
            s.size = 0.011f + 0.006f * fxRand();
            s.stretch = 0.026f;
            s.gravity = 9.8f;
            s.drag = 0.9f;
            s.life = s.maxLife = 0.20f + 0.28f * fxRand();
            s.fadeIn = 0.0f;
            s.additive = true;
            s.tile = TileGlow;
            particles_.emit(s);
        }
    }
    if (isGlass) {
        fxGlassShatter(p, n, n * -1.0f);
    }
}

void Renderer::fxGlassShatter(const Vec3& hitPos, const Vec3& normal, const Vec3& shotDir) {
    const GameMap& map = getGameMap();
    const Vec3 blast = (length(shotDir) > 0.05f) ? normalize(shotDir)
                     : ((length(normal) > 0.05f) ? normalize(normal * -1.0f) : Vec3{0.0f, 0.0f, 1.0f});
    // Find the shattered glass window box matching this impact so we fracture the ENTIRE pane!
    const MapBox* pane = nullptr;
    float bestDist = 0.65f;
    for (const MapBox& b : map.boxes) {
        if (b.mat != SurfaceMat::Glass) continue;
        const float cx = clampf(hitPos.x, b.minX, b.maxX);
        const float cy = clampf(hitPos.y, b.minY, b.maxY);
        const float cz = clampf(hitPos.z, b.minZ, b.maxZ);
        const float d = length(hitPos - Vec3{cx, cy, cz});
        if (d < bestDist) {
            bestDist = d;
            pane = &b;
        }
    }

    const int gn = ++fxCounter_;
    const float qualScale = 0.72f + effectsQuality_ * 0.24f;
    if (pane) {
        const Vec3 sz{std::max(0.04f, pane->maxX - pane->minX), std::max(0.08f, pane->maxY - pane->minY),
                      std::max(0.04f, pane->maxZ - pane->minZ)};
        const bool alongX = sz.x >= sz.z;
        const float span = alongX ? sz.x : sz.z;
        const float h = sz.y;
        const float midC = alongX ? (pane->minZ + pane->maxZ) * 0.5f : (pane->minX + pane->maxX) * 0.5f;
        const float cellTarget = clampf(0.24f / qualScale, 0.16f, 0.30f);
        const int cols = std::clamp(static_cast<int>(std::lround(span / cellTarget)), 4, 10);
        const int rows = std::clamp(static_cast<int>(std::lround(h / cellTarget)), 4, 7);
        const float du = span / static_cast<float>(cols);
        const float dv = h / static_cast<float>(rows);

        int idx = 0;
        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < cols; ++c) {
                ++idx;
                const float ju = (hashf(gn, idx * 7 + 1) - 0.5f) * 0.55f;
                const float jv = (hashf(gn, idx * 7 + 2) - 0.5f) * 0.55f;
                const float u = clampf((c + 0.5f + ju) / static_cast<float>(cols), 0.05f, 0.95f);
                const float v = clampf((r + 0.5f + jv) / static_cast<float>(rows), 0.05f, 0.95f);
                const Vec3 pos = alongX ? Vec3{lerpf(pane->minX + 0.04f, pane->maxX - 0.04f, u),
                                               lerpf(pane->minY + 0.04f, pane->maxY - 0.04f, v), midC}
                                        : Vec3{midC, lerpf(pane->minY + 0.04f, pane->maxY - 0.04f, v),
                                               lerpf(pane->minZ + 0.04f, pane->maxZ - 0.04f, u)};
                const Vec3 fromHit = pos - hitPos;
                const float dHit = length(fromHit);
                const Vec3 radDir = (dHit > 0.03f) ? (fromHit * (1.0f / dHit)) : Vec3{0.0f, 0.4f, 0.0f};

                // Real glass fracture physics: impact core blasts violently forward along bullet vector;
                // mid/outer pane ripples loose a fraction of a second later and cascades downward!
                const float coreW = clampf(1.0f - dHit / 0.95f, 0.0f, 1.0f);
                const float fwdSpd = lerpf(0.65f, 6.2f, coreW * coreW) * (0.70f + 0.65f * hashf(gn, idx * 7 + 3));
                const float radSpd = lerpf(0.25f, 2.3f, coreW) * (0.60f + 0.80f * hashf(gn, idx * 7 + 4));
                const float upPop = (0.15f + 1.15f * coreW) * hashf(gn, idx * 7 + 5);

                GlassShardVfx gs;
                gs.pos = pos + blast * (0.015f + 0.025f * coreW);
                gs.vel = blast * fwdSpd + radDir * radSpd + Vec3{0.0f, upPop, 0.0f};
                // Start aligned in the glass window plane so the fracture wave visibly breaks apart from the intact pane!
                gs.rot = {kPi * 0.5f, alongX ? 0.0f : kPi * 0.5f, (hashf(gn, idx * 7 + 6) - 0.5f) * kTwoPi};
                const float spinAmp = lerpf(5.5f, 20.0f, coreW);
                gs.rotVel = {(hashf(gn, idx * 11 + 1) - 0.5f) * spinAmp,
                             (hashf(gn, idx * 11 + 2) - 0.5f) * spinAmp,
                             (hashf(gn, idx * 11 + 3) - 0.5f) * spinAmp * 1.15f};
                const float sizeMul = lerpf(1.28f, 0.68f, coreW * coreW) * (0.72f + 0.56f * hashf(gn, idx * 11 + 4));
                gs.size = {clampf(du * sizeMul, 0.055f, 0.30f), 0.0085f, clampf(dv * sizeMul, 0.055f, 0.28f)};
                const float tint = 0.88f + 0.20f * hashf(gn, idx * 11 + 5);
                gs.color = {0.72f * tint, 0.89f * tint, 0.96f * tint};
                gs.delay = (dHit < 0.24f) ? 0.0f : clampf((dHit - 0.20f) * 0.055f, 0.0f, 0.095f);
                gs.maxTtl = gs.ttl = 2.8f + 1.6f * hashf(gn, idx * 11 + 6);
                gs.glintPhase = hashf(gn, idx * 11 + 7) * kTwoPi;
                gs.variant = (gn + idx) & 3;
                glassShards_.push_back(gs);
            }
        }
    } else {
        // Fallback radial shard burst when glass box isn't found directly.
        const int cnt = 24 + effectsQuality_ * 6;
        for (int k = 0; k < cnt; ++k) {
            GlassShardVfx gs;
            gs.pos = hitPos + fxRandDir() * 0.22f;
            gs.vel = blast * (1.8f + 4.4f * hashf(gn, k + 10)) + fxRandDir() * 2.4f + Vec3{0.0f, 0.9f, 0.0f};
            gs.rot = {hashf(gn, k + 20) * kTwoPi, hashf(gn, k + 21) * kTwoPi, hashf(gn, k + 22) * kTwoPi};
            gs.rotVel = {(hashf(gn, k + 30) - 0.5f) * 18.0f, (hashf(gn, k + 31) - 0.5f) * 18.0f, (hashf(gn, k + 32) - 0.5f) * 18.0f};
            const float s = 0.06f + 0.14f * hashf(gn, k + 40);
            gs.size = {s, 0.008f, s * (0.65f + 0.70f * hashf(gn, k + 41))};
            gs.color = {0.75f, 0.90f, 0.97f};
            gs.maxTtl = gs.ttl = 2.6f + 1.4f * hashf(gn, k + 50);
            gs.glintPhase = hashf(gn, k + 51) * kTwoPi;
            gs.variant = (gn + k) & 3;
            glassShards_.push_back(gs);
        }
    }

    // Fine high-velocity back-spall glass needles kicking briefly back toward the shooter (classic plate-glass bullet physics!).
    const int spallCnt = 6 + effectsQuality_ * 2;
    for (int k = 0; k < spallCnt; ++k) {
        GlassShardVfx sp;
        sp.pos = hitPos - blast * 0.03f + fxRandDir() * 0.10f;
        sp.vel = blast * -(0.9f + 1.9f * hashf(gn, k + 300)) + fxRandDir() * 1.4f + Vec3{0.0f, 0.6f, 0.0f};
        sp.rot = {hashf(gn, k + 310) * kTwoPi, hashf(gn, k + 311) * kTwoPi, hashf(gn, k + 312) * kTwoPi};
        sp.rotVel = {(hashf(gn, k + 320) - 0.5f) * 26.0f, (hashf(gn, k + 321) - 0.5f) * 26.0f, (hashf(gn, k + 322) - 0.5f) * 26.0f};
        sp.size = {0.045f + 0.055f * hashf(gn, k + 330), 0.006f, 0.035f + 0.045f * hashf(gn, k + 331)};
        sp.color = {0.84f, 0.95f, 1.0f};
        sp.maxTtl = sp.ttl = 1.8f + 0.9f * hashf(gn, k + 340);
        sp.glintPhase = hashf(gn, k + 341) * kTwoPi;
        sp.variant = 3; // needle splinter
        glassShards_.push_back(sp);
    }

    if (glassShards_.size() > 360) {
        glassShards_.erase(glassShards_.begin(), glassShards_.begin() + (glassShards_.size() - 360));
    }

    // Sparkling pulverized glass-dust mist & diamond micro-glints right at the bullet entry/exit!
    if (fxReady()) {
        for (int k = 0; k < 3; ++k) {
            Particle mist;
            mist.pos = hitPos + blast * (0.04f + 0.08f * fxRand()) + fxRandDir() * 0.10f;
            mist.vel = blast * (1.2f + 1.8f * fxRand()) + fxRandDir() * 0.7f + Vec3{0.0f, 0.25f, 0.0f};
            mist.color = {0.84f, 0.94f, 1.0f};
            mist.alpha = 0.24f;
            mist.size = 0.12f + 0.08f * fxRand();
            mist.grow = 0.55f;
            mist.life = mist.maxLife = 0.42f + 0.28f * fxRand();
            mist.drag = 3.2f;
            mist.gravity = 0.35f;
            mist.rot = fxRand() * kTwoPi;
            mist.rotVel = (fxRand() - 0.5f) * 2.5f;
            mist.tile = TileSmoke;
            particles_.emit(mist);
        }
        const int glints = 22 + effectsQuality_ * 8;
        for (int k = 0; k < glints; ++k) {
            Particle sh;
            sh.pos = hitPos + fxRandDir() * 0.24f;
            sh.vel = blast * (1.8f + 5.2f * fxRand()) + fxRandDir() * 2.6f + Vec3{0.0f, 0.7f * fxRand(), 0.0f};
            sh.color = {1.45f, 1.85f, 2.15f};
            sh.alpha = 0.92f;
            sh.size = 0.014f + 0.018f * fxRand();
            sh.gravity = 9.8f;
            sh.drag = 0.45f;
            sh.stretch = 0.018f;
            sh.rot = fxRand() * kTwoPi;
            sh.rotVel = (fxRand() - 0.5f) * 18.0f;
            sh.life = sh.maxLife = 0.55f + 0.55f * fxRand();
            sh.fadeIn = 0.0f;
            sh.tile = TileGlow;
            particles_.emit(sh);
        }
    }
}

void Renderer::fxBlood(const Vec3& hit, const Vec3& n, const Vec3& shotDir, WeaponId weapon, int hitGroup, bool isKill) {
    const Vec3 light = lightAt(hit) * 0.85f;
    const WeaponSpec& spec = getWeaponSpec(weapon);
    const bool headshot = hitGroup == HitHead;
    const bool heavyCal = spec.category == WeaponCategory::Sniper || spec.category == WeaponCategory::Shotgun || spec.damage >= 48.0f;
    static constexpr float kQualMul[4] = {0.55f, 0.85f, 1.20f, 1.70f};
    const float qm = kQualMul[std::clamp(effectsQuality_, 0, 3)];
    const float intensity = (headshot ? 1.45f : 1.0f) * (heavyCal ? 1.35f : 1.0f) * (isKill ? 1.30f : 1.0f);

    // Shot direction: exit spray shoots out the back side of the character; entry splashback bursts along surface normal.
    Vec3 exitDir = length(shotDir) > 0.05f ? normalize(shotDir) : normalize(n * -1.0f + Vec3{0.0f, -0.05f, 0.0f});
    Vec3 entryDir = length(n) > 0.05f ? normalize(n) : exitDir * -1.0f;
    Vec3 exitPos = hit + exitDir * 0.24f;

    // 1. Entry & exit arterial aerosol mist (fine red crimson cloud).
    const int mistCount = std::max(2, static_cast<int>(std::lround((3.0f + (headshot ? 2.5f : 0.0f)) * qm)));
    for (int k = 0; k < mistCount; ++k) {
        const bool exitMist = (k % 2 == 1);
        Particle b;
        b.pos = exitMist ? exitPos : hit;
        Vec3 baseDir = exitMist ? exitDir : entryDir;
        b.vel = baseDir * ((exitMist ? 1.6f : 0.7f) + 1.1f * fxRand()) + fxRandDir() * 0.65f + Vec3{0.0f, 0.25f, 0.0f};
        b.color = mulv(headshot ? Vec3{0.50f, 0.02f, 0.02f} : Vec3{0.40f, 0.022f, 0.024f}, light);
        b.alpha = headshot ? 0.90f : 0.80f;
        b.size = (0.045f + 0.035f * fxRand()) * (headshot ? 1.25f : 1.0f);
        b.grow = 0.52f + 0.28f * fxRand();
        b.life = b.maxLife = 0.28f + 0.22f * fxRand();
        b.drag = 3.2f;
        b.gravity = 1.6f;
        b.rot = fxRand() * kTwoPi;
        b.rotVel = (fxRand() - 0.5f) * 3.0f;
        b.tile = TileBlood;
        particles_.emit(b);
    }

    // 2. High-velocity ballistic exit-wound arterial jet: droplets fly under gravity and splatter onto any wall/floor hit!
    const int dropCount = std::max(5, static_cast<int>(std::lround(7.5f * intensity * qm)));
    for (int k = 0; k < dropCount; ++k) {
        const bool isExit = (k * 3) < (dropCount * 2); // 2/3 exit arterial jet, 1/3 entry splashback
        Particle d;
        d.pos = isExit ? exitPos : hit;
        Vec3 coneDir = isExit ? exitDir : entryDir;
        float speed = (isExit ? (3.2f + 4.4f * fxRand()) : (1.2f + 2.0f * fxRand())) * (heavyCal ? 1.25f : 1.0f);
        float spread = isExit ? (headshot ? 0.52f : 0.36f) : 0.75f;
        d.vel = normalize(coneDir + fxRandDir() * spread) * speed + Vec3{0.0f, 0.45f + 0.65f * fxRand(), 0.0f};
        d.color = mulv(isExit ? Vec3{0.34f, 0.010f, 0.012f} : Vec3{0.26f, 0.008f, 0.010f}, light);
        d.size = (0.011f + 0.010f * fxRand()) * (headshot ? 1.18f : 1.0f);
        d.stretch = isExit ? 0.020f : 0.014f;
        d.gravity = 9.81f;
        d.drag = 0.65f;
        d.life = d.maxLife = 0.55f + 0.35f * fxRand();
        d.fadeIn = 0.0f;
        d.rot = fxRand() * kTwoPi;
        d.tile = TileGlow;
        // Every 2nd/3rd droplet paints a real physical blood splatter decal wherever it collides with geometry!
        if ((k % (effectsQuality_ >= 2 ? 2 : 3)) == 0) {
            d.splatOnHit = true;
            d.splatSize = (0.065f + 0.075f * fxRand()) * (headshot || heavyCal ? 1.25f : 1.0f);
        }
        particles_.emit(d);
    }

    // 3. Direct high-velocity exit-wound wall splatter + satellite spray + floor blood directly below the victim.
    static const std::vector<PlayerHitbox> kNone;
    const GameMap& map = getGameMap();
    auto splat = [&](const Vec3& from, const Vec3& dir, float maxDist, float size, float alphaMul = 1.0f) {
        RayHit h = raycastWorld(map, from, dir, maxDist, kNone, -1);
        if (!h.hit) return;
        // Distance attenuation: closer walls get sharper, darker, tighter splatters; farther walls spread slightly wider.
        float df = clampf(h.t / std::max(0.5f, maxDist), 0.0f, 1.0f);
        Particle s;
        s.decal = true;
        s.normal = h.normal;
        s.pos = snapToDetail(h.point, h.normal) + h.normal * 0.012f;
        s.size = size * (0.80f + 0.50f * fxRand()) * (0.85f + 0.45f * df);
        s.rot = fxRand() * kTwoPi;
        s.color = {0.14f + 0.04f * fxRand(), 0.005f, 0.006f};
        s.gloss = 0.84f; // glossy wet arterial sheen
        s.alpha = clampf((0.94f - 0.16f * df) * alphaMul, 0.35f, 0.96f);
        s.life = s.maxLife = 38.0f + effectsQuality_ * 12.0f;
        s.fadeIn = 0.002f;
        s.tile = TileBlood;
        particles_.emit(s);
    };
    const float wallRange = heavyCal ? 4.5f : 3.2f;
    const float wallSize = (headshot ? 0.36f : 0.27f) * (heavyCal ? 1.25f : 1.0f) * (isKill ? 1.20f : 1.0f);
    splat(exitPos, normalize(exitDir + Vec3{0.0f, -0.08f, 0.0f}), wallRange, wallSize, 1.0f);
    // Satellite high-velocity exit spray decals around the main splatter on Medium/High/Ultra.
    const int satCount = (effectsQuality_ >= 3 ? 4 : (effectsQuality_ >= 2 ? 2 : (effectsQuality_ >= 1 ? 1 : 0))) +
                         (headshot || isKill ? 1 : 0);
    for (int k = 0; k < satCount; ++k) {
        Vec3 jitter = fxRandDir() * 0.22f;
        splat(exitPos, normalize(exitDir + jitter + Vec3{0.0f, -0.10f, 0.0f}), wallRange, wallSize * (0.35f + 0.30f * fxRand()), 0.85f);
    }
    // Immediate floor blood droplets under the wounded character.
    splat(hit + Vec3{(fxRand() - 0.5f) * 0.22f, 0.05f, (fxRand() - 0.5f) * 0.22f}, {0.0f, -1.0f, 0.0f}, 3.2f,
          (headshot ? 0.22f : 0.17f) * (isKill ? 1.25f : 1.0f), 0.92f);
}

void Renderer::fxMachineDeath(const Vec3& p) {
    Particle f; // the arc flash
    f.pos = p;
    f.color = {5.0f, 7.0f, 10.0f};
    f.size = 0.9f;
    f.life = f.maxLife = 0.09f;
    f.fadeIn = 0.0f;
    f.additive = true;
    f.tile = TileGlow;
    particles_.emit(f);
    for (int k = 0; k < 26; ++k) { // sparks, mostly upward and out
        Particle s;
        Vec3 d = fxRandDir();
        d.y = std::fabs(d.y) * 0.9f + 0.1f;
        s.pos = p + d * 0.1f;
        s.vel = d * (2.0f + 3.5f * fxRand());
        s.color = k % 5 == 0 ? Vec3{4.0f, 5.5f, 8.0f} : Vec3{6.0f, 3.2f, 1.0f};
        s.size = 0.012f + 0.006f * fxRand();
        s.stretch = 0.03f;
        s.gravity = 9.8f;
        s.drag = 0.6f;
        s.life = s.maxLife = 0.35f + 0.45f * fxRand();
        s.fadeIn = 0.0f;
        s.additive = true;
        s.tile = TileGlow;
        particles_.emit(s);
    }
    const Vec3 light = lightAt(p);
    for (int k = 0; k < 5; ++k) { // a puff of dark smoke
        Particle m;
        Vec3 d = fxRandDir();
        d.y = std::fabs(d.y);
        m.pos = p + d * 0.12f;
        m.vel = d * (0.4f + 0.5f * fxRand()) + Vec3{0.0f, 0.35f, 0.0f};
        m.color = mulv({0.10f, 0.10f, 0.11f}, light);
        m.alpha = 0.5f;
        m.size = 0.14f + 0.08f * fxRand();
        m.grow = 0.45f;
        m.life = m.maxLife = 1.2f + 0.6f * fxRand();
        m.drag = 2.0f;
        m.gravity = -0.25f;
        m.rot = fxRand() * kTwoPi;
        m.rotVel = (fxRand() - 0.5f) * 1.2f;
        m.tile = TileSmoke;
        particles_.emit(m);
    }
}

void Renderer::fxSmoulder(const Vec3& p) {
    const Vec3 light = lightAt(p);
    Particle m;
    m.pos = p + Vec3{(fxRand() - 0.5f) * 0.15f, 0.05f, (fxRand() - 0.5f) * 0.15f};
    m.vel = Vec3{(fxRand() - 0.5f) * 0.15f, 0.35f + 0.25f * fxRand(), (fxRand() - 0.5f) * 0.15f};
    m.color = mulv({0.12f, 0.12f, 0.13f}, light);
    m.alpha = 0.45f;
    m.size = 0.08f + 0.05f * fxRand();
    m.grow = 0.45f;
    m.life = m.maxLife = 1.8f + 0.8f * fxRand();
    m.drag = 1.0f;
    m.gravity = -0.15f;
    m.rot = fxRand() * kTwoPi;
    m.rotVel = (fxRand() - 0.5f) * 0.8f;
    m.tile = TileSmoke;
    particles_.emit(m);
    if (fxRand() < 0.12f) { // a spark popping off
        for (int k = 0; k < 4; ++k) {
            Particle s;
            s.pos = p;
            s.vel = fxRandDir() * (1.0f + 1.5f * fxRand()) + Vec3{0.0f, 1.2f, 0.0f};
            s.color = {6.0f, 3.4f, 1.2f};
            s.size = 0.01f;
            s.stretch = 0.02f;
            s.gravity = 9.8f;
            s.life = s.maxLife = 0.25f + 0.2f * fxRand();
            s.fadeIn = 0.0f;
            s.additive = true;
            s.tile = TileGlow;
            particles_.emit(s);
        }
    }
}

void Renderer::fxMuzzle(const Vec3& p, const Vec3& dir) {
    Particle f;
    f.pos = p + dir * 0.06f;
    f.color = {4.5f, 2.6f, 1.1f};
    f.size = 0.14f + 0.07f * fxRand();
    f.rot = fxRand() * kTwoPi;
    f.life = f.maxLife = 0.04f;
    f.fadeIn = 0.0f;
    f.additive = true;
    f.tile = TileFire;
    particles_.emit(f);
    Particle c = f; // the flame cone forward
    c.pos = p + dir * 0.12f;
    c.vel = dir * 7.0f;
    c.stretch = 0.03f;
    c.size = 0.07f;
    c.color = {3.5f, 2.0f, 0.8f};
    c.life = c.maxLife = 0.035f;
    particles_.emit(c);
    Particle s; // a wisp of smoke
    s.pos = p + dir * 0.08f;
    s.vel = dir * 0.9f + Vec3{0.0f, 0.25f, 0.0f};
    s.color = lightAt(p) * 0.7f;
    s.alpha = 0.22f;
    s.size = 0.04f;
    s.grow = 0.45f;
    s.life = s.maxLife = 0.6f + 0.3f * fxRand();
    s.drag = 3.0f;
    s.gravity = -0.2f;
    s.rot = fxRand() * kTwoPi;
    s.tile = TileSmoke;
    particles_.emit(s);
}

void Renderer::fxExplosion(const Vec3& p, bool big) {
    const float s = big ? 2.2f : 1.0f;
    const Vec3 light = lightAt(p + Vec3{0.0f, 1.0f, 0.0f});
    Particle g; // the flash
    g.pos = p + Vec3{0.0f, 0.5f * s, 0.0f};
    g.color = {12.0f, 9.0f, 6.0f};
    g.size = 3.0f * s;
    g.life = g.maxLife = 0.12f;
    g.fadeIn = 0.0f;
    g.additive = true;
    g.tile = TileGlow;
    particles_.emit(g);
    for (int k = 0; k < 14; ++k) { // volumetric Blender fireball burst
        Particle f;
        Vec3 d = fxRandDir();
        d.y = std::fabs(d.y) * 0.8f + 0.2f;
        f.pos = p + d * (0.3f * s) + Vec3{0.0f, 0.35f * s, 0.0f};
        f.vel = d * (3.0f * s * (0.5f + fxRand()));
        float h = 0.85f + 0.35f * fxRand();
        f.color = {5.2f * h, 3.6f * h, 2.2f * h};
        f.alpha = 0.95f;
        f.size = (0.45f + 0.42f * fxRand()) * s;
        f.grow = 3.2f * s;
        f.life = f.maxLife = 0.42f + 0.28f * fxRand();
        f.drag = 3.8f;
        f.rot = (fxRand() - 0.5f) * 0.8f;
        f.rotVel = (fxRand() - 0.5f) * 1.6f;
        f.fadeIn = 0.04f;
        f.fireFlip = true;
        f.flipGrid = 4;
        f.flipFrame = static_cast<uint8_t>(fxRand() * 4.0f);
        f.flipMirror = fxRand() > 0.5f;
        f.animFlip = true;
        f.tile = TileFire;
        particles_.emit(f);
    }
    for (int k = 0; k < 18; ++k) { // smoke that lingers and rises
        Particle m;
        Vec3 d = fxRandDir();
        d.y = std::fabs(d.y);
        m.pos = p + d * (0.4f * s) + Vec3{0.0f, 0.4f * s, 0.0f};
        m.vel = d * (2.5f * s * fxRand()) + Vec3{0.0f, 1.2f, 0.0f};
        float shade = 0.22f + 0.1f * fxRand();
        m.color = light * shade;
        m.alpha = 0.85f;
        m.size = (0.8f + 0.5f * fxRand()) * s;
        m.grow = 0.9f * s;
        m.life = m.maxLife = (big ? 6.0f : 3.0f) + 3.0f * fxRand();
        m.drag = 1.5f;
        m.gravity = -0.25f;
        m.rot = fxRand() * kTwoPi;
        m.rotVel = (fxRand() - 0.5f) * 0.6f;
        m.fadeIn = 0.08f;
        m.tile = TileSmoke;
        particles_.emit(m);
    }
    const Vec3 sand = mulv(dustColor(static_cast<int>(getGameMap().ground)), light);
    for (int k = 0; k < 10; ++k) { // dust ring along the ground
        Particle r;
        float a = (k + fxRand() * 0.5f) / 10.0f * kTwoPi;
        Vec3 out{std::cos(a), 0.0f, std::sin(a)};
        r.pos = p + out * 0.3f + Vec3{0.0f, 0.25f, 0.0f};
        r.vel = out * (5.0f * s) + Vec3{0.0f, 0.4f, 0.0f};
        r.color = sand;
        r.alpha = 0.6f;
        r.size = 0.6f * s;
        r.grow = 1.2f;
        r.life = r.maxLife = 1.5f + fxRand();
        r.drag = 3.0f;
        r.rot = fxRand() * kTwoPi;
        r.tile = TileSmoke;
        particles_.emit(r);
    }
    for (int k = 0; k < 24; ++k) { // burning fragments
        Particle d;
        Vec3 v = fxRandDir();
        v.y = std::fabs(v.y) * 1.2f + 0.3f;
        d.pos = p + Vec3{0.0f, 0.3f, 0.0f};
        d.vel = v * (5.0f + 6.0f * fxRand()) * s;
        d.color = {4.0f, 2.0f, 0.6f};
        d.size = 0.02f;
        d.stretch = 0.02f;
        d.gravity = 9.8f;
        d.life = d.maxLife = 0.6f + 0.6f * fxRand();
        d.fadeIn = 0.0f;
        d.additive = true;
        d.tile = TileGlow;
        particles_.emit(d);
    }
}

void Renderer::fxFlash(const Vec3& p) {
    Particle g;
    g.pos = p;
    g.color = {14.0f, 14.0f, 14.0f};
    g.size = 2.5f;
    g.life = g.maxLife = 0.18f;
    g.fadeIn = 0.0f;
    g.additive = true;
    g.tile = TileGlow;
    particles_.emit(g);
    g.color = {8.0f, 8.0f, 8.0f};
    g.size = 0.6f;
    g.life = g.maxLife = 0.3f;
    particles_.emit(g);
    const Vec3 light = lightAt(p);
    for (int k = 0; k < 4; ++k) {
        Particle m;
        m.pos = p + fxRandDir() * 0.1f;
        m.vel = fxRandDir() * 0.8f + Vec3{0.0f, 0.3f, 0.0f};
        m.color = light * 0.75f;
        m.alpha = 0.45f;
        m.size = 0.15f;
        m.grow = 0.5f;
        m.life = m.maxLife = 1.6f + fxRand();
        m.drag = 2.0f;
        m.rot = fxRand() * kTwoPi;
        m.tile = TileSmoke;
        particles_.emit(m);
    }
}

void Renderer::fxFire(const Vec3& p) {
    for (int k = 0; k < 12; ++k) {
        Particle f;
        Vec3 d = fxRandDir();
        d.y = std::fabs(d.y) * 0.7f + 0.3f;
        f.pos = p + Vec3{(fxRand() - 0.5f) * 0.4f, 0.28f, (fxRand() - 0.5f) * 0.4f};
        f.vel = d * (1.8f + 2.0f * fxRand());
        f.color = {3.8f, 2.7f, 1.75f};
        f.alpha = 0.94f;
        f.size = 0.34f + 0.26f * fxRand();
        f.aspect = 1.28f;
        f.grow = 1.05f;
        f.life = f.maxLife = 0.45f + 0.32f * fxRand();
        f.drag = 3.0f;
        f.gravity = -1.1f;
        f.rot = (fxRand() - 0.5f) * 0.35f;
        f.fadeIn = 0.05f;
        f.fireFlip = true;
        f.flipGrid = 4;
        f.flipFrame = static_cast<uint8_t>(fxRand() * 6.0f);
        f.flipMirror = (k & 1) != 0;
        f.animFlip = true;
        f.tile = TileFire;
        particles_.emit(f);
    }
}

void Renderer::drawParticles() {
    if (!fxReady()) {
        frameSprites_.clear();
        return;
    }
    Vec3 right{camWorld_.m[0][0], camWorld_.m[0][1], camWorld_.m[0][2]};
    Vec3 up{camWorld_.m[1][0], camWorld_.m[1][1], camWorld_.m[1][2]};
    particles_.build(camPos_, right, up, frameSprites_, partAlphaV_, partAddV_, &partFireV_);
    frameSprites_.clear();
    const UINT alphaN = static_cast<UINT>(partAlphaV_.size());
    const UINT fireN = static_cast<UINT>(partFireV_.size());
    const UINT addN = static_cast<UINT>(partAddV_.size());
    const UINT total = alphaN + fireN + addN;
    if (total == 0) return;
    if (total > partVbCap_) {
        if (partVb_) {
            partVb_->Release();
            partVb_ = nullptr;
        }
        partVbCap_ = total + total / 2 + 600;
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = partVbCap_ * sizeof(ParticleVertex);
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device_->CreateBuffer(&bd, nullptr, &partVb_))) {
            partVbCap_ = 0;
            return;
        }
    }
    D3D11_MAPPED_SUBRESOURCE ms;
    if (FAILED(ctx_->Map(partVb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return;
    auto* dst = static_cast<ParticleVertex*>(ms.pData);
    if (alphaN) std::memcpy(dst, partAlphaV_.data(), alphaN * sizeof(ParticleVertex));
    if (fireN) std::memcpy(dst + alphaN, partFireV_.data(), fireN * sizeof(ParticleVertex));
    if (addN) std::memcpy(dst + alphaN + fireN, partAddV_.data(), addN * sizeof(ParticleVertex));
    ctx_->Unmap(partVb_, 0);
    if (SUCCEEDED(ctx_->Map(partCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        float* c = static_cast<float*>(ms.pData);
        std::memcpy(c, viewProj_.m, 64);
        c[16] = proj_.m[2][2];
        c[17] = proj_.m[3][2];
        c[18] = aoReady_ ? (aoFullRes_ ? 2.0f : 1.0f) : 0.0f;
        c[19] = kSunIntensity;
        c[20] = sunDir_.x;
        c[21] = sunDir_.y;
        c[22] = sunDir_.z;
        c[23] = 0.0f;
        c[24] = ambCube_[2].x;
        c[25] = ambCube_[2].y;
        c[26] = ambCube_[2].z;
        c[27] = 0.0f;
        c[28] = ambCube_[3].x;
        c[29] = ambCube_[3].y;
        c[30] = ambCube_[3].z;
        c[31] = 0.0f;
        c[32] = camPos_.x;
        c[33] = camPos_.y;
        c[34] = camPos_.z;
        c[35] = 0.0f;
        c[36] = partLightPos_.x;
        c[37] = partLightPos_.y;
        c[38] = partLightPos_.z;
        c[39] = partLightRange_ > 0.1f ? (1.0f / partLightRange_) : 0.0f;
        c[40] = partLightCol_.x;
        c[41] = partLightCol_.y;
        c[42] = partLightCol_.z;
        c[43] = 0.0f;
        ctx_->Unmap(partCb_, 0);
    }
    UINT stride = sizeof(ParticleVertex), offset = 0;
    ctx_->IASetInputLayout(layoutPart_);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->IASetVertexBuffers(0, 1, &partVb_, &stride, &offset);
    ctx_->VSSetShader(vsPart_, nullptr, 0);
    ctx_->VSSetConstantBuffers(0, 1, &partCb_);
    ctx_->PSSetConstantBuffers(0, 1, &partCb_);
    if (lightCb_) ctx_->PSSetConstantBuffers(5, 1, &lightCb_);
    ID3D11ShaderResourceView* srvs[3] = {particleAtlas_, aoReady_ ? aoDepthSrv_ : nullptr,
                                         (useShadowMap_ && shadowMapReady_) ? shadowSrv_ : nullptr};
    ctx_->PSSetShaderResources(0, 3, srvs);
    ctx_->PSSetSamplers(0, 1, &linearClamp_);
    if (shadowSampler_) ctx_->PSSetSamplers(1, 1, &shadowSampler_);
    ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
    float bf[4] = {0, 0, 0, 0};
    if (alphaN) {
        ctx_->OMSetBlendState(bsAlpha_, bf, 0xFFFFFFFF);
        ctx_->PSSetShader(psPart_, nullptr, 0);
        ctx_->Draw(alphaN, 0);
    }
    if (fireN) {
        ID3D11ShaderResourceView* fireSrvs[3] = {fireFlipSrv_ ? fireFlipSrv_ : particleAtlas_, aoReady_ ? aoDepthSrv_ : nullptr,
                                                 (useShadowMap_ && shadowMapReady_) ? shadowSrv_ : nullptr};
        ctx_->PSSetShaderResources(0, 3, fireSrvs);
        ctx_->OMSetBlendState(bsPremul_ ? bsPremul_ : bsAdd_, bf, 0xFFFFFFFF);
        ctx_->PSSetShader(psPartAdd_, nullptr, 0);
        ctx_->Draw(fireN, alphaN);
        ctx_->PSSetShaderResources(0, 3, srvs);
    }
    if (addN) {
        ctx_->OMSetBlendState(bsAdd_, bf, 0xFFFFFFFF);
        ctx_->PSSetShader(psPartAdd_, nullptr, 0);
        ctx_->Draw(addN, alphaN + fireN);
    }
    // Back to the main pipeline.
    ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
    ctx_->OMSetDepthStencilState(dssDefault_, 0);
    ctx_->IASetInputLayout(layout_);
    ctx_->VSSetShader(vs_, nullptr, 0);
    ctx_->PSSetShader(ps_, nullptr, 0);
    ctx_->VSSetConstantBuffers(0, 1, &cb_);
    ctx_->PSSetConstantBuffers(0, 1, &cb_);
    ctx_->PSSetSamplers(0, 1, &sampler_);
    ID3D11ShaderResourceView* restore[3] = {textures_[TexWhite], (useShadowMap_ && shadowMapReady_) ? shadowSrv_ : nullptr, nullptr};
    ctx_->PSSetShaderResources(0, 3, restore);
}

void Renderer::emitWeatherParticles(float time) {
    if (weatherMode_ <= 0 || isToonLevel() || effectsQuality_ <= 0) return;
    const GameMap& map = getGameMap();
    const bool isNight = lightingMood_ == 3;

    // Maintain a lightweight 13x13 outdoor roof & floor height cache around the camera (rebuilt only when camera moves > 1m).
    constexpr int kG = 13;
    constexpr float kCell = 2.0f;
    const float halfSpan = (kG - 1) * 0.5f * kCell;
    if (weatherGridMap_ != map.name || std::fabs(camPos_.x - weatherGridX_) > 1.0f || std::fabs(camPos_.z - weatherGridZ_) > 1.0f) {
        weatherGridMap_ = map.name;
        weatherGridX_ = std::floor(camPos_.x);
        weatherGridZ_ = std::floor(camPos_.z);
        for (int gz = 0; gz < kG; ++gz) {
            const float wz = weatherGridZ_ - halfSpan + gz * kCell;
            for (int gx = 0; gx < kG; ++gx) {
                const float wx = weatherGridX_ - halfSpan + gx * kCell;
                float floorY = sampleTerrainY(map, wx, wz);
                float roofY = 1e6f;
                for (const MapBox& b : map.boxes) {
                    if (b.broken || b.prop != 0 || b.mat == SurfaceMat::Glass) continue;
                    if (wx < b.minX || wx > b.maxX || wz < b.minZ || wz > b.maxZ) continue;
                    if (b.maxY <= camPos_.y + 0.5f) {
                        floorY = std::max(floorY, b.maxY);
                    } else if (b.minY > camPos_.y - 0.2f) {
                        roofY = std::min(roofY, b.minY);
                    }
                }
                weatherFloorY_[gz * kG + gx] = floorY;
                weatherRoofY_[gz * kG + gx] = roofY;
            }
        }
    }
    auto queryCell = [&](float wx, float wz, float& floorY, float& roofY) {
        int gx = std::clamp(static_cast<int>(std::floor((wx - (weatherGridX_ - halfSpan)) / kCell + 0.5f)), 0, kG - 1);
        int gz = std::clamp(static_cast<int>(std::floor((wz - (weatherGridZ_ - halfSpan)) / kCell + 0.5f)), 0, kG - 1);
        floorY = weatherFloorY_[gz * kG + gx];
        roofY = weatherRoofY_[gz * kG + gx];
    };
    auto wrap = [](float v, float c, float span) {
        float rel = std::fmod(v - c + span * 0.5f, span);
        if (rel < 0.0f) rel += span;
        return c - span * 0.5f + rel;
    };

    if (weatherMode_ == 1) {
        // Rain & Puddles: crisp 3D wind-slanted raindrop streaks + tiny wet ground impact splashes (strictly outdoors!).
        const int count = effectsQuality_ >= 3 ? 230 : (effectsQuality_ >= 2 ? 170 : 110);
        const Vec3 vel{-1.6f, -16.8f, -0.95f};
        const Vec3 col = isNight ? Vec3{0.26f, 0.34f, 0.48f} : Vec3{0.72f, 0.80f, 0.89f};
        const float spanXZ = 22.0f, spanY = 11.5f;
        for (int k = 0; k < count; ++k) {
            float sx = hashf(k, 11) * spanXZ + vel.x * time;
            float sy = hashf(k, 23) * spanY + vel.y * time;
            float sz = hashf(k, 37) * spanXZ + vel.z * time;
            float wx = wrap(sx, camPos_.x, spanXZ);
            float wy = wrap(sy, camPos_.y + 2.4f, spanY);
            float wz = wrap(sz, camPos_.z, spanXZ);
            float floorY, roofY;
            queryCell(wx, wz, floorY, roofY);
            if (roofY < 1e5f) continue; // skip drops under solid roofs/awnings
            if (wy < floorY + 0.15f) continue;
            float d2 = (wx - camPos_.x) * (wx - camPos_.x) + (wz - camPos_.z) * (wz - camPos_.z);
            if (d2 < 1.1f) continue; // keep drops out of the near clip plane / lens
            float distFade = clampf(1.0f - std::sqrt(d2) / (spanXZ * 0.52f), 0.0f, 1.0f);
            Particle p;
            p.pos = {wx, wy, wz};
            p.vel = vel;
            p.color = col;
            p.size = 0.011f + 0.005f * hashf(k, 53);
            p.stretch = 0.025f;
            p.alpha = (0.28f + 0.14f * hashf(k, 71)) * distFade;
            p.tile = TileGlow;
            frameSprites_.push_back(p);
        }
        // Subtle animated micro-splashes where raindrops strike outdoor pavement & puddles.
        const int splashes = effectsQuality_ >= 2 ? 34 : 18;
        for (int k = 0; k < splashes; ++k) {
            float cyc = std::fmod(time * 3.4f + hashf(k, 101) * 7.0f, 1.0f);
            int epoch = static_cast<int>(std::floor(time * 3.4f + hashf(k, 101) * 7.0f));
            float wx = camPos_.x + (hashf(k + epoch * 17, 131) - 0.5f) * 18.0f;
            float wz = camPos_.z + (hashf(k + epoch * 31, 151) - 0.5f) * 18.0f;
            float floorY, roofY;
            queryCell(wx, wz, floorY, roofY);
            if (roofY < 1e5f) continue;
            Particle sp;
            sp.pos = {wx, floorY + 0.04f + cyc * 0.07f, wz};
            sp.color = col;
            sp.size = 0.05f + cyc * 0.09f;
            sp.alpha = (1.0f - cyc) * 0.22f;
            sp.tile = TileSmoke;
            frameSprites_.push_back(sp);
        }
    } else if (weatherMode_ == 2) {
        // Sandstorm: sweeping golden-ochre dust gusts blowing rapidly across streets and courtyards.
        const int count = effectsQuality_ >= 2 ? 48 : 28;
        const Vec3 vel{8.5f, -0.35f, 3.4f};
        const Vec3 col = isNight ? Vec3{0.18f, 0.14f, 0.10f} : Vec3{0.82f, 0.62f, 0.37f};
        const float spanXZ = 28.0f, spanY = 6.5f;
        for (int k = 0; k < count; ++k) {
            float wx = wrap(hashf(k, 211) * spanXZ + vel.x * time, camPos_.x, spanXZ);
            float wz = wrap(hashf(k, 223) * spanXZ + vel.z * time, camPos_.z, spanXZ);
            float floorY, roofY;
            queryCell(wx, wz, floorY, roofY);
            if (roofY < 1e5f) continue;
            float wy = floorY + 0.6f + hashf(k, 239) * spanY;
            float d2 = (wx - camPos_.x) * (wx - camPos_.x) + (wz - camPos_.z) * (wz - camPos_.z);
            if (d2 < 9.0f) continue; // keep immediate aiming sightline clear
            float distFade = clampf((std::sqrt(d2) - 3.0f) / 4.5f, 0.0f, 1.0f) *
                             clampf(1.0f - std::sqrt(d2) / (spanXZ * 0.52f), 0.0f, 1.0f);
            Particle p;
            p.pos = {wx, wy, wz};
            p.color = col * (0.85f + 0.25f * hashf(k, 251));
            p.size = 1.6f + 1.8f * hashf(k, 263);
            p.rot = hashf(k, 271) * kTwoPi + time * 0.18f;
            p.alpha = (0.14f + 0.09f * hashf(k, 281)) * distFade;
            p.tile = TileSmoke;
            frameSprites_.push_back(p);
        }
    } else if (weatherMode_ == 3) {
        // Mist: slow, low-lying cool silver fog wisps drifting over ground surfaces.
        const int count = effectsQuality_ >= 2 ? 32 : 18;
        const Vec3 vel{0.9f, 0.0f, 0.45f};
        const Vec3 col = isNight ? Vec3{0.12f, 0.15f, 0.22f} : Vec3{0.66f, 0.71f, 0.78f};
        const float spanXZ = 28.0f;
        for (int k = 0; k < count; ++k) {
            float wx = wrap(hashf(k, 311) * spanXZ + vel.x * time, camPos_.x, spanXZ);
            float wz = wrap(hashf(k, 317) * spanXZ + vel.z * time, camPos_.z, spanXZ);
            float floorY, roofY;
            queryCell(wx, wz, floorY, roofY);
            if (roofY < 1e5f) continue;
            float wy = floorY + 0.45f + hashf(k, 331) * 1.9f;
            float d2 = (wx - camPos_.x) * (wx - camPos_.x) + (wz - camPos_.z) * (wz - camPos_.z);
            if (d2 < 10.0f) continue;
            float distFade = clampf((std::sqrt(d2) - 3.2f) / 4.5f, 0.0f, 1.0f) *
                             clampf(1.0f - std::sqrt(d2) / (spanXZ * 0.52f), 0.0f, 1.0f);
            Particle p;
            p.pos = {wx, wy, wz};
            p.color = col;
            p.size = 2.4f + 2.0f * hashf(k, 347);
            p.rot = hashf(k, 353) * kTwoPi + time * 0.04f;
            p.alpha = (0.10f + 0.06f * hashf(k, 359)) * distFade;
            p.tile = TileSmoke;
            frameSprites_.push_back(p);
        }
    }
}

void Renderer::emitAtmosphereParticles(const GameState* s, float time) {
    if (isToonLevel() || effectsQuality_ <= 0) return;
    auto wrap = [](float v, float c, float span) {
        float rel = std::fmod(v - c + span * 0.5f, span);
        if (rel < 0.0f) rel += span;
        return c - span * 0.5f + rel;
    };
    // 1. Drifting 3D dust motes sparkling inside the active tactical flashlight beam cone.
    if (spotActive_) {
        const int moteCount = effectsQuality_ >= 3 ? 72 : (effectsQuality_ >= 2 ? 52 : 32);
        const float spanXZ = 14.0f, spanY = 6.5f;
        const float cosCut = std::cos(23.5f * kPi / 180.0f);
        const float moodBoost = lightingMood_ == 3 ? 1.45f : (lightingMood_ == 2 ? 0.95f : 0.65f);
        const float weatherBoost = weatherMode_ == 2 ? 1.65f : (weatherMode_ == 3 ? 1.45f : (weatherMode_ == 1 ? 1.15f : 1.0f));
        const float gain = moodBoost * weatherBoost;
        for (int k = 0; k < moteCount; ++k) {
            float sx = hashf(k, 401) * spanXZ + (-0.16f + 0.08f * std::sin(time * 0.45f + k)) * time;
            float sy = hashf(k, 419) * spanY + (0.07f + 0.05f * std::cos(time * 0.52f + k * 1.3f)) * time;
            float sz = hashf(k, 433) * spanXZ + (0.12f + 0.07f * std::sin(time * 0.38f + k * 2.1f)) * time;
            Vec3 mp{wrap(sx, camPos_.x + spotDir_.x * 5.2f, spanXZ),
                    wrap(sy, camPos_.y + spotDir_.y * 3.0f, spanY),
                    wrap(sz, camPos_.z + spotDir_.z * 5.2f, spanXZ)};
            Vec3 toM = mp - spotPos_;
            float dist = length(toM);
            if (dist < 0.85f || dist > 14.0f) continue;
            float align = dot(toM / dist, spotDir_);
            if (align <= cosCut) continue;
            float cone = clampf((align - cosCut) / (1.0f - cosCut), 0.0f, 1.0f);
            float distFade = clampf((dist - 0.85f) / 1.2f, 0.0f, 1.0f) * clampf(1.0f - dist / 14.0f, 0.0f, 1.0f);
            float twinkle = 0.55f + 0.45f * std::sin(time * (2.6f + 2.2f * hashf(k, 449)) + k * 4.7f);
            Particle m;
            m.pos = mp;
            m.color = Vec3{1.15f, 1.04f, 0.86f} * (gain * (0.65f + 0.85f * cone * cone) * twinkle);
            m.alpha = (0.34f + 0.36f * cone) * distFade;
            m.size = 0.0085f + 0.0075f * hashf(k, 461);
            m.additive = true;
            m.tile = TileGlow;
            frameSprites_.push_back(m);
        }
    }
    // 2. Soft atmospheric glow halos around unbroken streetlamps & interior light fixtures (vivid in Night Ops / Mist / Rain).
    const float haloBase = lightingMood_ == 3 ? 0.58f : (weatherMode_ == 3 ? 0.34f : (weatherMode_ == 1 || lightingMood_ == 2 ? 0.24f : 0.0f));
    if (haloBase > 0.01f) {
        const GameMap& gm = getGameMap();
        for (size_t li = 0; li < gm.lights.size(); ++li) {
            if (s && li < s->brokenLights.size() && s->brokenLights[li]) continue;
            const MapLight& ml = gm.lights[li];
            float d2 = lengthSq(ml.pos - camPos_);
            if (d2 > 46.0f * 46.0f || d2 < 0.6f) continue;
            float dist = std::sqrt(d2);
            float distFade = clampf(1.0f - dist / 46.0f, 0.0f, 1.0f);
            float flick = 0.94f + 0.06f * std::sin(time * 7.5f + float(li) * 2.3f);
            Particle h;
            h.pos = ml.pos;
            h.color = ml.color * (haloBase * (0.45f + 0.08f * std::min(ml.intensity, 12.0f)) * flick);
            h.alpha = 0.72f * distFade;
            h.size = clampf(0.42f + ml.range * 0.045f, 0.42f, 1.15f) * (weatherMode_ == 3 ? 1.30f : 1.0f);
            h.additive = true;
            h.tile = TileGlow;
            frameSprites_.push_back(h);
        }
    }
}

void Renderer::drawEffects(const GameState& s, float time, float dt) {
    setAmbientAt(camPos_);
    if (fxReady()) {
        // Volumetric smoke clouds: geometry-conforming flood-fill voxels with bullet/HE dispersion and dynamic lighting.
        for (const SmokeCloud& sm : s.smokes) {
            float age = std::max(0.0f, sm.maxTtl - sm.ttl);
            float fade = clampf(sm.ttl / 2.0f, 0.0f, 1.0f);
            int seed = static_cast<int>(sm.center.x * 13.0f + sm.center.z * 7.0f);
            Vec3 baseLight = lightAt(sm.center + Vec3{0.0f, 1.0f, 0.0f});
            if (!sm.voxels.empty()) {
                for (size_t k = 0; k < sm.voxels.size(); ++k) {
                    const SmokeVoxel& v = sm.voxels[k];
                    if (age < v.delay || v.density <= 0.04f) continue;
                    float grow = clampf((age - v.delay) / 0.42f, 0.0f, 1.0f);
                    float smoothGrow = grow * grow * (3.0f - 2.0f * grow);
                    float dens = clampf(v.density / std::max(0.05f, v.maxDensity), 0.0f, 1.0f);
                    if (dens <= 0.04f) continue;
                    Vec3 jitter{(hashf(seed, int(k) + 10) - 0.5f) * 0.24f, (hashf(seed, int(k) + 20) - 0.5f) * 0.18f,
                                (hashf(seed, int(k) + 30) - 0.5f) * 0.24f};
                    Vec3 c = v.pos + jitter;
                    Particle p;
                    p.pos = c;
                    p.size = v.radius * (1.08f + 0.22f * hashf(seed, int(k) + 300)) * smoothGrow * (0.55f + 0.45f * dens) *
                             (1.0f + 0.03f * std::sin(time * 0.75f + float(k)));
                    p.rot = hashf(seed, int(k) + 500) * kTwoPi + time * 0.045f * (hashf(seed, int(k) + 600) > 0.5f ? 1.0f : -1.0f);
                    float hGrad = 0.76f + 0.24f * clampf((c.y - sm.center.y) / std::max(1.0f, sm.radius * 0.7f) + 0.45f, 0.0f, 1.0f);
                    float shade = (0.76f + 0.12f * hashf(seed, int(k) + 400)) * hGrad;
                    p.color = baseLight * shade;
                    p.alpha = 0.92f * fade * smoothGrow * dens;
                    p.tile = TileSmoke;
                    frameSprites_.push_back(p);
                }
            } else {
                float grow = clampf(age / 1.3f, 0.15f, 1.0f);
                for (int k = 0; k < 42; ++k) {
                    float a = hashf(seed, k) * kTwoPi;
                    float r = std::sqrt(hashf(seed, k + 100)) * sm.radius * 0.62f * grow;
                    float y = (hashf(seed, k + 200) - 0.35f) * sm.radius * 0.7f * grow;
                    Vec3 c = sm.center + Vec3{std::cos(a) * r, y, std::sin(a) * r};
                    c.y = std::max(c.y, 0.6f);
                    Particle p;
                    p.pos = c;
                    p.size = sm.radius * (0.55f + 0.25f * hashf(seed, k + 300)) * grow * (1.0f + 0.04f * std::sin(time * 0.7f + k));
                    p.rot = hashf(seed, k + 500) * kTwoPi + time * 0.05f * (hashf(seed, k + 600) > 0.5f ? 1.0f : -1.0f);
                    float shade = (0.74f + 0.1f * hashf(seed, k + 400)) * (0.85f + 0.15f * clampf((c.y - sm.center.y) / sm.radius + 0.5f, 0.0f, 1.0f));
                    p.color = baseLight * shade;
                    p.alpha = 0.9f * fade;
                    p.tile = TileSmoke;
                    frameSprites_.push_back(p);
                }
            }
        }
        // Fires: photorealistic Blender Cycles volumetric flame tongues, scorched earth, rising sparks & soot smoke.
        for (const FireZone& f : s.fires) {
            float fade = clampf(f.ttl / 1.0f, 0.0f, 1.0f);
            int seed = static_cast<int>(f.center.x * 11.0f + f.center.z * 5.0f);
            // Dark charred ground scorch decal, soft warm bounce glow, then layered animated volumetric flames.
            Particle scorch;
            scorch.decal = true;
            scorch.normal = {0.0f, 1.0f, 0.0f};
            scorch.pos = {f.center.x, sampleTerrainY(getGameMap(), f.center.x, f.center.z) + 0.014f, f.center.z};
            scorch.size = f.radius * 1.05f;
            scorch.rot = hashf(seed, 7) * kTwoPi;
            scorch.color = {0.025f, 0.022f, 0.020f};
            scorch.alpha = 0.88f * clampf(f.ttl / 0.5f, 0.0f, 1.0f);
            scorch.tile = TileSmoke;
            frameSprites_.push_back(scorch);

            Particle glow;
            glow.pos = scorch.pos + Vec3{0.0f, 0.42f, 0.0f};
            glow.size = f.radius * 0.92f;
            glow.color = Vec3{1.15f, 0.38f, 0.08f} * (fade * (0.85f + 0.15f * std::sin(time * 12.0f + seed)));
            glow.alpha = 0.48f;
            glow.additive = true;
            glow.tile = TileGlow;
            frameSprites_.push_back(glow);

            // 26 overlapping Blender Cycles 4x4 volumetric flames: 8 wide low firebed flames merging seamlessly into the
            // charred ground + 18 roaring multi-scale curling tongues rising through the center and rim!
            for (int k = 0; k < 26; ++k) {
                const bool isBed = k < 8;
                const float a = hashf(seed, k) * kTwoPi;
                const float rFrac = std::sqrt(hashf(seed, k + 50));
                const float r = rFrac * f.radius * (isBed ? 0.64f : 0.80f);
                Vec3 base = f.center + Vec3{std::cos(a) * r, 0.0f, std::sin(a) * r};
                base.y = sampleTerrainY(getGameMap(), base.x, base.z);
                const float centerWeight = 1.0f - 0.44f * rFrac;
                const float flick = 0.84f + 0.22f * std::sin(time * (10.5f + k * 0.9f) + k * 2.1f);
                const float sz = isBed
                                     ? ((0.70f + 0.28f * hashf(seed, k + 80)) * (0.85f + 0.20f * centerWeight) * fade + 0.05f)
                                     : ((0.46f + 0.44f * hashf(seed, k + 80)) * centerWeight * fade + 0.05f);
                const float asp = isBed ? (0.90f + 0.16f * hashf(seed, k + 70)) : (1.28f + 0.36f * hashf(seed, k + 70));
                const float fps = 13.0f + 5.0f * hashf(seed, k + 101);
                const int phase = static_cast<int>(hashf(seed, k + 123) * 16.0f);
                const int frame = (static_cast<int>(time * fps) + phase) & 15;
                Particle p;
                p.size = sz * (0.94f + 0.08f * flick);
                p.aspect = asp;
                p.pos = base + Vec3{0.0f, p.size * p.aspect * (isBed ? 0.46f : 0.58f), 0.0f};
                p.rot = (hashf(seed, k + 141) - 0.5f) * 0.22f + 0.05f * std::sin(time * 4.8f + k);
                p.color = (isBed ? Vec3{2.80f, 1.92f, 1.22f} : Vec3{3.25f, 2.38f, 1.56f}) * flick;
                p.alpha = 0.92f * fade;
                p.fireFlip = true;
                p.flipGrid = 4;
                p.flipFrame = static_cast<uint8_t>(frame);
                p.flipMirror = (k & 1) != 0;
                p.tile = TileFire;
                frameSprites_.push_back(p);
            }
            // Crackling incandescent embers lifting out of the flames
            if (fxRand() < dt * 16.0f * fade) {
                Particle sp;
                const float a = fxRand() * kTwoPi, r = std::sqrt(fxRand()) * f.radius * 0.68f;
                const Vec3 eb = f.center + Vec3{std::cos(a) * r, 0.0f, std::sin(a) * r};
                sp.pos = {eb.x, sampleTerrainY(getGameMap(), eb.x, eb.z) + 0.25f + fxRand() * 0.45f, eb.z};
                sp.vel = {(fxRand() - 0.5f) * 1.15f, 2.0f + fxRand() * 2.1f, (fxRand() - 0.5f) * 1.15f};
                sp.color = {8.5f, 3.2f, 0.6f};
                sp.alpha = 0.95f * fade;
                sp.size = 0.020f + 0.015f * fxRand();
                sp.stretch = 0.022f;
                sp.drag = 0.95f;
                sp.gravity = -0.35f;
                sp.life = sp.maxLife = 0.55f + 0.6f * fxRand();
                sp.fadeIn = 0.05f;
                sp.additive = true;
                sp.tile = TileGlow;
                particles_.emit(sp);
            }
            // Dark billowing soot smoke rising above the fire
            if (fxRand() < dt * 9.5f * fade) {
                Particle m;
                float a = fxRand() * kTwoPi, r = std::sqrt(fxRand()) * f.radius * 0.62f;
                const Vec3 sb = f.center + Vec3{std::cos(a) * r, 0.0f, std::sin(a) * r};
                m.pos = {sb.x, sampleTerrainY(getGameMap(), sb.x, sb.z) + 0.85f, sb.z};
                m.vel = {(fxRand() - 0.5f) * 0.55f, 1.45f + 0.7f * fxRand(), (fxRand() - 0.5f) * 0.55f};
                m.color = Vec3{0.055f, 0.050f, 0.048f};
                m.alpha = 0.58f * fade;
                m.size = 0.38f + 0.24f * fxRand();
                m.grow = 0.75f;
                m.life = m.maxLife = 2.2f + 0.9f * fxRand();
                m.drag = 0.48f;
                m.gravity = -0.25f;
                m.rot = fxRand() * kTwoPi;
                m.rotVel = (fxRand() - 0.5f) * 1.0f;
                m.tile = TileSmoke;
                particles_.emit(m);
            }
        }
        // Sizzling colored smoke wisps & magnesium sparks rising from active tactical road flares!
        for (const TacticalFlare& fl : s.flares) {
            if (fl.ttl <= 0.0f) continue;
            const float fade = clampf(fl.ttl / 2.2f, 0.0f, 1.0f);
            const Vec3 flareCol = fl.team == Team::CT ? Vec3{0.22f, 1.0f, 0.52f} : Vec3{1.0f, 0.20f, 0.12f};
            Particle glow;
            glow.pos = fl.pos + Vec3{0.0f, 0.14f, 0.0f};
            glow.size = (0.72f + 0.14f * std::sin(time * 43.0f + fl.id)) * fade;
            glow.color = flareCol * (1.85f * fade);
            glow.alpha = 0.85f;
            glow.additive = true;
            glow.tile = TileGlow;
            frameSprites_.push_back(glow);
            if (fxRand() < dt * 16.0f * fade) {
                Particle sm;
                sm.pos = fl.pos + Vec3{(fxRand() - 0.5f) * 0.08f, 0.08f, (fxRand() - 0.5f) * 0.08f};
                sm.vel = {(fxRand() - 0.5f) * 0.35f, 0.95f + 0.55f * fxRand(), (fxRand() - 0.5f) * 0.35f};
                sm.color = flareCol * 0.45f + lightAt(sm.pos) * 0.25f;
                sm.alpha = 0.44f * fade;
                sm.size = 0.11f;
                sm.grow = 0.42f;
                sm.life = sm.maxLife = 1.6f + 0.8f * fxRand();
                sm.drag = 0.7f;
                sm.rot = fxRand() * kTwoPi;
                sm.tile = TileSmoke;
                particles_.emit(sm);
            }
            if (fxRand() < dt * 24.0f * fade) {
                Particle sp;
                sp.pos = fl.pos + Vec3{0.0f, 0.06f, 0.0f};
                sp.vel = {(fxRand() - 0.5f) * 2.4f, 1.4f + 1.8f * fxRand(), (fxRand() - 0.5f) * 2.4f};
                sp.color = flareCol * 3.8f + Vec3{1.4f, 1.2f, 0.8f};
                sp.alpha = 1.0f;
                sp.size = 0.022f;
                sp.stretch = 0.06f;
                sp.life = sp.maxLife = 0.22f + 0.18f * fxRand();
                sp.gravity = 5.5f;
                sp.additive = true;
                sp.tile = TileGlow;
                particles_.emit(sp);
            }
        }
        // Hissing fuel sparks jetting out of ignited red oil drums right before detonation!
        for (const DrumState& d : s.drums) {
            if (d.exploded || !d.explosive || d.fuse <= 0.0f) continue;
            if (fxRand() < dt * 36.0f) {
                Particle sp;
                sp.pos = d.pos + Vec3{(fxRand() - 0.5f) * 0.22f, 0.78f, (fxRand() - 0.5f) * 0.22f};
                sp.vel = {(fxRand() - 0.5f) * 3.2f, 2.2f + 2.6f * fxRand(), (fxRand() - 0.5f) * 3.2f};
                sp.color = {3.8f, 1.6f, 0.35f};
                sp.alpha = 1.0f;
                sp.size = 0.028f;
                sp.stretch = 0.08f;
                sp.life = sp.maxLife = 0.26f + 0.18f * fxRand();
                sp.gravity = 6.5f;
                sp.additive = true;
                sp.tile = TileGlow;
                particles_.emit(sp);
            }
        }
        emitWeatherParticles(time);
        emitAtmosphereParticles(&s, time);
    }
    // Live 3-tier grenade trajectory arc preview: updates in real time for Overhand (LMB), Medium Lob (LMB+RMB),
    // and Underhand (RMB) holds in Practice Mode or while holding a throw button with a grenade equipped.
    if ((s.practice.enabled && s.practice.showTrajectory) || grenadeHoldL_ || grenadeHoldR_) {
        if (const Player* me = humanPlayer(s); me && me->alive && isGrenadeWeapon(me->activeWeapon())) {
            const bool med = grenadeHoldL_ && grenadeHoldR_;
            const bool under = !grenadeHoldL_ && grenadeHoldR_;
            const std::vector<Vec3> arc = predictGrenadeTrajectory(getGameMap(), *me, under, med);
            const Vec3 tierCol = med ? Vec3{0.28f, 0.96f, 0.56f} : (under ? Vec3{1.0f, 0.72f, 0.24f} : Vec3{0.28f, 0.88f, 1.0f});
            for (size_t i = 0; i < arc.size(); ++i) {
                const bool last = (i + 1 == arc.size());
                const Vec3 col = last ? Vec3{1.0f, 0.78f, 0.22f} : tierCol;
                const float r = last ? 0.14f : 0.032f;
                queueAlpha(Mat4::scale(r, r, r) * at(arc[i]), col, last ? 0.86f : 0.64f, true, true, arc[i]);
            }
        }
    }
    // Practice Mode 3D Bullet Impact Markers (sv_showimpacts style): cyan = world/wallbang, crimson = body, gold = headshot.
    if (s.practice.enabled && s.practice.showImpacts && !s.practice.impacts.empty()) {
        for (const PracticeImpact& imp : s.practice.impacts) {
            if (imp.ttl <= 0.0f) continue;
            const float fade = clampf(imp.ttl / 1.2f, 0.0f, 1.0f);
            const Vec3 col = imp.headshot  ? Vec3{1.0f, 0.84f, 0.18f}
                           : imp.hitPlayer ? Vec3{1.0f, 0.24f, 0.20f}
                                           : Vec3{0.24f, 0.88f, 1.0f};
            const float sz = imp.headshot ? 0.072f : (imp.hitPlayer ? 0.058f : 0.044f);
            const Vec3 p = imp.pos + imp.normal * (sz * 0.35f);
            queueAlpha(Mat4::scale(sz, sz, sz) * at(p), col, 0.82f * fade, true, true, p);
        }
    }
    // Smoke clouds
    for (size_t i = 0; i < s.smokes.size() && !fxReady(); ++i) {
        const SmokeCloud& sm = s.smokes[i];
        float age = sm.maxTtl - sm.ttl;
        float grow = clampf(age / 1.3f, 0.15f, 1.0f);
        float fade = clampf(sm.ttl / 2.0f, 0.0f, 1.0f);
        int seed = static_cast<int>(sm.center.x * 13.0f + sm.center.z * 7.0f);
        for (int k = 0; k < 20; ++k) {
            float a = hashf(seed, k) * kTwoPi;
            float r = std::sqrt(hashf(seed, k + 100)) * sm.radius * 0.62f * grow;
            float y = (hashf(seed, k + 200) - 0.35f) * sm.radius * 0.7f * grow;
            Vec3 c = sm.center + Vec3{std::cos(a) * r, y, std::sin(a) * r};
            c.y = std::max(c.y, 0.6f);
            float rad = sm.radius * (0.45f + 0.2f * hashf(seed, k + 300)) * grow;
            rad *= 1.0f + 0.04f * std::sin(time * 0.7f + k);
            float shade = 0.70f + 0.08f * hashf(seed, k + 400);
            queueAlpha(Mat4::scale(rad, rad * 0.85f, rad) * at(c), {shade, shade, shade * 0.98f}, 0.93f * fade, false, true, c);
        }
    }

    // Fires
    for (size_t i = 0; i < s.fires.size() && !fxReady(); ++i) {
        const FireZone& f = s.fires[i];
        float fade = clampf(f.ttl / 1.0f, 0.0f, 1.0f);
        int seed = static_cast<int>(f.center.x * 11.0f + f.center.z * 5.0f);
        for (int k = 0; k < 18; ++k) {
            float a = hashf(seed, k) * kTwoPi;
            float r = std::sqrt(hashf(seed, k + 50)) * f.radius * 0.85f;
            Vec3 base = f.center + Vec3{std::cos(a) * r, 0.0f, std::sin(a) * r};
            base.y = sampleTerrainY(getGameMap(), base.x, base.z);
            float flick = 0.6f + 0.4f * std::sin(time * (9.0f + k) + k * 2.1f);
            float h = (0.35f + 0.45f * hashf(seed, k + 70)) * flick * fade;
            Vec3 c = base + Vec3{0, h * 0.5f, 0};
            Vec3 col = k % 3 == 0 ? Vec3{1.0f, 0.85f, 0.3f} : Vec3{1.0f, 0.45f, 0.08f};
            queueAlpha(Mat4::scale(0.28f * fade + 0.05f, h, 0.28f * fade + 0.05f) * at(c), col, 0.8f, true, true, c);
        }
        cube(Mat4::scale(f.radius * 1.7f, 0.01f, f.radius * 1.7f) * at(f.center + Vec3{0, 0.012f, 0}), {0.08f, 0.07f, 0.06f});
    }

    // Transient effects + persistent floor shell casings
    const GameMap& map = getGameMap();
    const size_t maxSettled = static_cast<size_t>(140 + effectsQuality_ * 90);
    for (auto& v : vfx_) {
        v.ttl -= dt;
        if (v.kind == 5 || v.kind == 7 || v.kind == 8 || v.kind == 9) {
            v.v.y -= (v.kind == 7 ? 6.0f : 9.8f) * dt;
            v.a += v.v * dt;
            if (v.kind == 5 || v.kind == 8 || v.kind == 9) {
                const float r = v.kind == 8 ? 0.022f : (v.kind == 9 ? std::max(0.008f, v.size.y * 0.5f) : 0.006f);
                float floorY = sampleSupportY(map, v.a.x, v.a.z, 0.02f, v.a.y + 0.06f);
                if (v.a.y < floorY + r) {
                    v.a.y = floorY + r;
                    if (v.kind == 5 && v.v.y < -0.58f && pendingShellClinks_.size() < 4 && lengthSq(v.a - camPos_) < 14.0f * 14.0f) {
                        pendingShellClinks_.push_back({v.a, surfaceUnderFeet(map, v.a), v.flag});
                    }
                    if (v.v.y < 0.0f) v.v.y = -v.v.y * (v.kind == 8 ? 0.24f : (v.kind == 9 ? 0.28f : 0.42f));
                    v.v.x *= v.kind == 8 ? 0.45f : (v.kind == 9 ? 0.52f : 0.62f);
                    v.v.z *= v.kind == 8 ? 0.45f : (v.kind == 9 ? 0.52f : 0.62f);
                    v.spin *= v.kind == 8 ? 0.35f : 0.60f;
                    // Promote settled brass casings to the long-lived floor casing ring buffer!
                    if (v.kind == 5 && std::fabs(v.v.y) < 0.22f && (v.v.x * v.v.x + v.v.z * v.v.z) < 0.06f) {
                        if (settledShells_.size() >= maxSettled) settledShells_.erase(settledShells_.begin());
                        settledShells_.push_back({{v.a.x, floorY + 0.006f, v.a.z}, v.spin * 3.0f, 55.0f + effectsQuality_ * 15.0f, v.flag});
                        v.ttl = 0.0f;
                        continue;
                    }
                }
                Vec2 res = resolvePlayerXZ(map, v.a.x, v.a.z, v.a.y, 0.05f, v.kind == 8 ? 0.05f : 0.03f);
                if (std::fabs(res.x - v.a.x) > 0.001f) {
                    v.a.x = res.x;
                    v.v.x = -v.v.x * 0.40f;
                }
                if (std::fabs(res.z - v.a.z) > 0.001f) {
                    v.a.z = res.z;
                    v.v.z = -v.v.z * 0.40f;
                }
            }
        }
    }
    vfx_.erase(std::remove_if(vfx_.begin(), vfx_.end(), [](const TransientVfx& v) { return v.ttl <= 0.0f; }), vfx_.end());
    for (auto& sh : settledShells_) sh.ttl -= dt;
    settledShells_.erase(std::remove_if(settledShells_.begin(), settledShells_.end(), [](const SettledShell& sh) { return sh.ttl <= 0.0f; }),
                         settledShells_.end());
    if (!settledShells_.empty()) {
        setMaterial(matFor(wm::Mt::Brass));
        for (const SettledShell& sh : settledShells_) {
            if (lengthSq(sh.pos - camPos_) > 26.0f * 26.0f) continue;
            Mat4 m = Mat4::scale(0.0105f, 0.0105f, 0.026f) * Mat4::rotationY(sh.yaw) * at(sh.pos);
            drawMesh(cyl_, m, sh.shotgun ? Vec3{0.68f, 0.12f, 0.10f} : Vec3{0.78f, 0.58f, 0.25f}, 1.0f, false, TexWhite, 1.0f);
        }
        resetMaterial();
    }
    // Live physical 3D fractured glass shards (propagating fracture-wave release, 3D tumbling glints, floor bounce & settle).
    const size_t maxSettledShards = static_cast<size_t>(180 + effectsQuality_ * 70);
    for (auto& sh : glassShards_) {
        if (sh.delay > 0.0f) {
            sh.delay -= dt;
            // Subtle shudder outward while fracture lines crack across the pane right before release.
            sh.pos += sh.vel * (dt * 0.04f);
            continue;
        }
        sh.ttl -= dt;
        const float airDrag = std::exp(-0.42f * dt);
        sh.vel.x *= airDrag;
        sh.vel.z *= airDrag;
        sh.vel.y -= 9.81f * dt;
        sh.pos += sh.vel * dt;
        sh.rot += sh.rotVel * dt;

        const float r = std::max(0.005f, sh.size.y * 0.5f);
        const float floorY = sampleSupportY(map, sh.pos.x, sh.pos.z, 0.02f, sh.pos.y + 0.08f);
        if (sh.pos.y < floorY + r) {
            sh.pos.y = floorY + r;
            if (sh.vel.y < 0.0f) sh.vel.y = -sh.vel.y * 0.26f;
            sh.vel.x *= 0.54f;
            sh.vel.z *= 0.54f;
            sh.rotVel = sh.rotVel * 0.45f;
            // Flatten shard naturally toward the floor plane on impact.
            sh.rot.x *= 0.35f;
            sh.rot.z *= 0.35f;
            const float hSpd2 = sh.vel.x * sh.vel.x + sh.vel.z * sh.vel.z;
            if (std::fabs(sh.vel.y) < 0.24f && hSpd2 < 0.14f * 0.14f) {
                if (settledShards_.size() >= maxSettledShards) settledShards_.erase(settledShards_.begin());
                settledShards_.push_back({{sh.pos.x, floorY + 0.005f, sh.pos.z}, sh.size, sh.rot.y,
                                          45.0f + effectsQuality_ * 12.0f, sh.variant});
                sh.ttl = 0.0f;
                continue;
            }
        }
        Vec2 res = resolvePlayerXZ(map, sh.pos.x, sh.pos.z, sh.pos.y, 0.04f, 0.03f);
        if (std::fabs(res.x - sh.pos.x) > 0.001f) {
            sh.pos.x = res.x;
            sh.vel.x = -sh.vel.x * 0.35f;
        }
        if (std::fabs(res.z - sh.pos.z) > 0.001f) {
            sh.pos.z = res.z;
            sh.vel.z = -sh.vel.z * 0.35f;
        }
    }
    glassShards_.erase(std::remove_if(glassShards_.begin(), glassShards_.end(), [](const GlassShardVfx& sh) { return sh.ttl <= 0.0f; }),
                       glassShards_.end());
    for (auto& ss : settledShards_) ss.ttl -= dt;
    settledShards_.erase(std::remove_if(settledShards_.begin(), settledShards_.end(), [](const SettledShard& ss) { return ss.ttl <= 0.0f; }),
                         settledShards_.end());
    if (!depthOnly_ && !shadowPass_ && (!glassShards_.empty() || !settledShards_.empty())) {
        float bf[4] = {0, 0, 0, 0};
        ctx_->OMSetBlendState(bsAlpha_, bf, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
        setMaterial({0.98f, 145.0f, 0.36f, 0.92f});
        for (const SettledShard& ss : settledShards_) {
            if (lengthSq(ss.pos - camPos_) > 34.0f * 34.0f) continue;
            const float fade = clampf(ss.ttl / 3.0f, 0.0f, 1.0f);
            setAmbientAt(ss.pos);
            const float sparkle = 0.82f + 0.42f * std::pow(std::fabs(std::sin(ss.yaw * 2.3f + camPos_.x * 0.7f + camPos_.z * 0.5f)), 6.0f);
            Mat4 m = Mat4::scale(ss.size.x, ss.size.y, ss.size.z) * Mat4::rotationY(ss.yaw) * at(ss.pos);
            drawMesh(glassShard_[ss.variant & 3], m, {0.66f * sparkle, 0.86f * sparkle, 0.95f * sparkle}, 0.44f * fade, false, TexWhite);
        }
        for (const GlassShardVfx& sh : glassShards_) {
            const float fade = clampf(sh.ttl / 0.45f, 0.0f, 1.0f);
            setAmbientAt(sh.pos);
            // Live sun-catching specular flash as each flat glass shard tumbles through the air!
            const float flash = std::pow(std::fabs(std::sin(sh.rot.x * 1.9f + sh.rot.y * 1.4f + sh.glintPhase)), 10.0f);
            const Vec3 col{sh.color.x + flash * 0.70f, sh.color.y + flash * 0.65f, sh.color.z + flash * 0.60f};
            const float alpha = clampf((0.42f + flash * 0.46f) * fade, 0.0f, 0.90f);
            Mat4 m = Mat4::scale(sh.size.x, sh.size.y, sh.size.z) * Mat4::rotationZ(sh.rot.z) *
                     Mat4::rotationX(sh.rot.x) * Mat4::rotationY(sh.rot.y) * at(sh.pos);
            drawMesh(glassShard_[sh.variant & 3], m, col, alpha, false, TexWhite);
        }
        resetMaterial();
        ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dssDefault_, 0);
    }
    for (const auto& v : vfx_) {
        float p = 1.0f - v.ttl / v.maxTtl;
        switch (v.kind) {
        case 0: {
            Vec3 d = v.b - v.a;
            float dist = length(d);
            Vec3 dir = d / std::max(0.001f, dist);
            float headT = std::min(1.0f, p + 0.15f);
            Vec3 head = v.a + d * headT;
            float len = std::min(4.0f, dist * headT);
            Vec3 tail = head - dir * len;
            Vec3 mid = (head + tail) * 0.5f;
            queueAlpha(Mat4::scale(0.012f, 0.012f, len) * orientTo(dir) * at(mid), {1.0f, 0.88f, 0.55f}, 0.75f, true, false, mid);
            break;
        }
        case 1: {
            float r = (v.flag ? 0.10f : 0.07f) + 0.28f * p;
            Vec3 col = v.flag ? Vec3{0.55f, 0.03f, 0.03f} : Vec3{0.72f, 0.66f, 0.54f};
            Vec3 c = v.a + Vec3{0, 0.15f * p, 0};
            queueAlpha(Mat4::scale(r, r, r) * at(c), col, (1.0f - p) * 0.75f, false, true, c);
            break;
        }
        case 2: {
            float big = v.flag ? 9.0f : 3.4f;
            float r = big * (0.25f + 0.75f * std::sqrt(p));
            Vec3 core = p < 0.5f ? Vec3{1.0f, 0.9f, 0.5f} : Vec3{1.0f, 0.5f, 0.15f};
            queueAlpha(Mat4::scale(r, r * 0.8f, r) * at(v.a + Vec3{0, r * 0.3f, 0}), core, (1.0f - p) * 0.85f, true, true, v.a);
            float sr = r * 1.15f;
            queueAlpha(Mat4::scale(sr, sr, sr) * at(v.a + Vec3{0, sr * 0.5f + p * 2.0f, 0}), {0.25f, 0.23f, 0.2f}, (1.0f - p) * 0.5f, false,
                       true, v.a + Vec3{0, 1, 0});
            break;
        }
        case 3: {
            float r = 0.4f + 1.2f * p;
            queueAlpha(Mat4::scale(r, r, r) * at(v.a), {1, 1, 1}, (1.0f - p), true, true, v.a);
            break;
        }
        case 4: {
            float fade = clampf(v.ttl / 2.0f, 0.0f, 1.0f);
            Vec3 n = normalize(v.b);
            Vec3 c = v.a + n * 0.004f;
            drawMesh(cube_, Mat4::scale(0.06f, 0.06f, 0.004f) * orientTo(n) * at(c), {0.10f, 0.09f, 0.08f}, 1.0f, false, TexWhite, fade);
            break;
        }
        case 5: {
            const float freshGlow = clampf(1.0f - p * 3.5f, 0.0f, 1.0f);
            if (v.flag) {
                // Crimson 12-gauge shotgun hull with bright brass base!
                setMaterial(matFor(wm::Mt::Polymer));
                Mat4 m = Mat4::scale(0.0155f, 0.0155f, 0.044f) * Mat4::rotationX(time * v.spin) * Mat4::rotationY(v.spin * 2.5f) * at(v.a);
                drawMesh(cyl_, m, {0.72f, 0.10f, 0.08f}, 1.0f, false, TexWhite, 1.0f);
                setMaterial(matFor(wm::Mt::Brass));
                Mat4 mb = Mat4::scale(0.0160f, 0.0160f, 0.012f) * Mat4::translation(0.0f, 0.0f, -0.018f) *
                          Mat4::rotationX(time * v.spin) * Mat4::rotationY(v.spin * 2.5f) * at(v.a);
                drawMesh(cyl_, mb, {0.92f, 0.72f, 0.30f}, 1.0f, false, TexWhite, 1.0f);
            } else {
                // Hot bouncing brass rifle/pistol casing with metallic specular glint!
                setMaterial(matFor(wm::Mt::Brass));
                Mat4 m = Mat4::scale(0.0110f, 0.0110f, 0.028f) * Mat4::rotationX(time * v.spin) * Mat4::rotationY(v.spin * 3.0f) * at(v.a);
                drawMesh(cyl_, m, {0.88f + freshGlow * 0.25f, 0.68f + freshGlow * 0.18f, 0.28f + freshGlow * 0.12f}, 1.0f, false, TexWhite, 1.0f);
            }
            resetMaterial();
            break;
        }
        case 6: {
            Vec3 dir = normalize(v.b);
            float a = 1.0f - p;
            queueAlpha(Mat4::scale(0.07f, 0.07f, 0.16f) * orientTo(dir) * at(v.a + dir * 0.05f), {1.0f, 0.82f, 0.4f}, 0.9f * a, true, true,
                       v.a);
            queueAlpha(Mat4::scale(0.18f, 0.18f, 0.18f) * at(v.a), {1.0f, 0.7f, 0.3f}, 0.35f * a, true, true, v.a);
            break;
        }
        case 7: {
            float a = 1.0f - p;
            Vec3 col = v.flag ? Vec3{0.5f, 0.02f, 0.02f} : Vec3{1.0f, 0.78f, 0.38f};
            float sz = v.flag ? 0.025f : 0.012f;
            Vec3 dir = length(v.v) > 0.01f ? normalize(v.v) : Vec3{0, 1, 0};
            queueAlpha(Mat4::scale(sz, sz, sz * (v.flag ? 1.0f : 4.0f)) * orientTo(dir) * at(v.a), col, a, !v.flag, false, v.a);
            break;
        }
        case 8: {
            // Dropped empty magazine (matte dark steel/polymer box, tumbling and resting on the floor).
            setMaterial(matFor(wm::Mt::DarkMetal));
            const Vec3 sz = v.flag ? Vec3{0.024f, 0.145f, 0.058f} : Vec3{0.019f, 0.100f, 0.032f};
            Mat4 m = Mat4::scale(sz.x, sz.y, sz.z) * Mat4::rotationX(time * v.spin + 1.1f) * Mat4::rotationY(v.spin * 2.1f) * at(v.a);
            drawMesh(cube_, m, {0.10f, 0.105f, 0.115f}, 1.0f, false, TexWhite, 1.0f);
            resetMaterial();
            break;
        }
        case 9: {
            // Tumbling 3D material debris chunks: concrete/brick chips, wooden planks/splinters, charred rubble, or glinting glass shards.
            const float fade = clampf(v.ttl / 0.45f, 0.0f, 1.0f);
            Mat4 m = Mat4::scale(v.size.x, v.size.y, v.size.z) * Mat4::rotationX(time * v.spin + v.a.x * 5.0f) *
                     Mat4::rotationY(time * v.spin * 0.72f + v.a.z * 5.0f) * at(v.a);
            if (v.flag) {
                queueAlpha(m, v.b, 0.62f * fade, false, false, v.a);
            } else {
                drawMesh(cube_, m, v.b, 1.0f, false, TexWhite, 1.0f);
            }
            break;
        }
        default:
            break;
        }
    }
}

// ---- First-person reloads ------------------------------------------------------------------------------------------
// The support hand's grips (weapon space, see ViewArmsInput::away*) and the choreography of each kind of reload: what the
// hand holds, where the magazine / bolt / shell are, and how the gun turns, at reload phase ph (0..1).
namespace {
struct HandFrame {
    Vec3 at{}, axis{0.0f, 1.0f, 0.0f}, across{0.0f, 1.0f, 0.0f}, palm{1.0f, 0.0f, 0.0f};
    float radius = 0.015f;
};

Vec3 xformDir(const Vec3& v, const Mat4& m) {
    return {v.x * m.m[0][0] + v.y * m.m[1][0] + v.z * m.m[2][0], v.x * m.m[0][1] + v.y * m.m[1][1] + v.z * m.m[2][1],
            v.x * m.m[0][2] + v.y * m.m[1][2] + v.z * m.m[2][2]};
}

HandFrame moved(const HandFrame& f, const Mat4& m) {
    HandFrame r = f;
    r.at = xform(f.at, m);
    r.axis = xformDir(f.axis, m);
    r.across = xformDir(f.across, m);
    r.palm = xformDir(f.palm, m);
    return r;
}

Vec3 blendDir(const Vec3& a, const Vec3& b, float t) {
    Vec3 v = lerpv(a, b, t);
    return length(v) > 1e-3f ? normalize(v) : b;
}

HandFrame blendFrame(const HandFrame& a, const HandFrame& b, float t) {
    HandFrame r;
    r.at = lerpv(a.at, b.at, t);
    r.radius = lerpf(a.radius, b.radius, t);
    r.axis = blendDir(a.axis, dot(a.axis, b.axis) < 0.0f ? b.axis * -1.0f : b.axis, t);
    r.across = blendDir(a.across, b.across, t);
    r.palm = blendDir(a.palm, b.palm, t);
    return r;
}

Vec3 magForward(const wm::Rig& r) {
    Vec3 f = Vec3{0.0f, 0.0f, 1.0f} - r.magAxis * r.magAxis.z;
    return length(f) > 1e-3f ? normalize(f) : Vec3{0.0f, 0.0f, 1.0f};
}

// Clamped on the magazine's left side, the fingers round its front edge and the index finger up by the well (the thumb
// then lies by the release behind it).
HandFrame magClamp(const wm::Rig& r) {
    HandFrame f;
    f.radius = r.magWidth * 0.5f + 0.002f;
    f.at = r.magGrab + magForward(r) * std::max(0.0f, r.magDepth * 0.5f - f.radius);
    f.axis = r.magAxis;
    f.across = r.magAxis;
    f.palm = {1.0f, 0.0f, 0.0f};
    return f;
}

// Holding a magazine by its floor plate: palm under it, fingers up its front (a pistol magazine going in).
HandFrame magBaseHold(const wm::Rig& r) {
    HandFrame f;
    f.radius = std::max(0.012f, r.magDepth * 0.5f);
    f.at = r.magBase + r.magAxis * f.radius;
    f.axis = {1.0f, 0.0f, 0.0f};
    f.across = {-1.0f, 0.0f, 0.0f};
    f.palm = r.magAxis;
    return f;
}

// On the charging handle / bolt / slide: a handle on the left side is hooked by the fingers, one on the right is reached
// from underneath (palm up under the receiver, fingers up its right side), and one on top (or a slide) is taken from
// above, palm on it and fingers down its right side.
HandFrame boltFrame(const wm::Rig& r) {
    HandFrame f;
    if (r.boltSide > 0) {
        f.at = {0.0f, r.boltGrab.y - 0.03f, r.boltGrab.z};
        f.axis = {0.0f, 0.0f, 1.0f};
        f.radius = std::max(0.025f, r.boltGrab.x - 0.005f);
        f.across = {0.0f, 0.0f, 1.0f};
        f.palm = {0.0f, 1.0f, 0.0f};
    } else if (r.boltSide < 0) {
        f.at = r.boltGrab;
        f.axis = {0.0f, 1.0f, 0.0f};
        f.radius = 0.008f;
        f.across = {0.0f, 1.0f, 0.0f};
        f.palm = {1.0f, 0.0f, 0.0f};
    } else {
        f.at = r.boltHold;
        f.axis = {0.0f, 0.0f, 1.0f};
        f.radius = r.boltRadius;
        f.across = {0.0f, 0.0f, -1.0f};
        f.palm = {0.0f, -1.0f, 0.0f};
    }
    return f;
}

// A shotgun shell between the fingers, palm up under the loading port.
HandFrame shellHold(const Vec3& at) {
    HandFrame f;
    f.at = at;
    f.axis = {1.0f, 0.0f, 0.0f};
    f.radius = 0.011f;
    f.across = {-1.0f, 0.0f, 0.0f};
    f.palm = {0.0f, 1.0f, 0.0f};
    return f;
}

struct ReloadAnim {
    WeaponPose parts;
    HandFrame hand;
    float away = 0.0f, open = 0.0f;   // support hand off its hold, fingers opening
    float roll = 0.0f, pitch = 0.0f, yaw = 0.0f;
    Vec3 shift{};
    float tilt = 0.0f; // 0..1, how far into the reload pose (long guns ease back out from the eye to show the work)
};

// The magazine taken `d` out along its axis, rocked by `rock` about its top end (the bottom swinging forward, as a curved
// magazine is rocked out of its well), turned by `spin` and carried by `carry`.
Mat4 magPlace(const wm::Rig& r, float d, float rock, float spin, const Vec3& carry) {
    return at(r.magTop * -1.0f) * Mat4::rotationX(-rock) * Mat4::rotationZ(spin) * at(r.magTop) * at(r.magAxis * -d + carry);
}

// Racking after a magazine goes in: reach to the handle/slide, pull it firmly back by `travel`, release so it slams
// forward into battery (rocking the receiver slightly), then return home.
void rackAfter(const wm::Rig& r, const HandFrame& from, float ph, float t0, float travel, ReloadAnim& a, float preLock = 0.0f) {
    const HandFrame bolt = boltFrame(r);
    const float tReach = t0 + 0.065f, tPull = tReach + 0.065f, tFly = tPull + 0.025f, tHome = tFly + 0.10f;
    a.away = 1.0f;
    if (ph < tReach) {
        float s = smooth01((ph - t0) / (tReach - t0));
        a.parts.boltOff = -preLock;
        a.hand = blendFrame(from, moved(bolt, at({0.0f, 0.0f, -preLock})), s);
        a.open = 0.65f * std::sin(kPi * s);
    } else if (ph < tPull) {
        float s = smooth01((ph - tReach) / (tPull - tReach));
        float off = lerpf(preLock, travel, s);
        a.parts.boltOff = -off;
        a.hand = moved(bolt, at({0.0f, 0.0f, -off}));
        // Resistance pull: receiver settles subtly rearward as the recoil spring compresses.
        a.shift.z -= 0.008f * s;
        a.pitch -= 0.025f * s;
    } else {
        a.hand = moved(bolt, at({0.0f, 0.0f, -travel}));
        float fly = smooth01((ph - tPull) / (tFly - tPull));
        a.parts.boltOff = -travel * (1.0f - fly * fly);
        a.open = 0.45f * fly;
        // Bolt/slide slams into battery: crisp forward jolt + damped recovery.
        if (ph >= tFly) {
            float dtSlam = ph - tFly;
            float slam = std::exp(-dtSlam * 52.0f) * std::sin(dtSlam * 90.0f);
            a.shift.z += 0.011f * std::exp(-dtSlam * 48.0f);
            a.pitch += 0.036f * std::exp(-dtSlam * 44.0f) + 0.012f * slam;
            float s = smooth01((ph - tFly) / (tHome - tFly));
            a.away = 1.0f - s;
            a.open *= 1.0f - s;
        }
    }
}

// AR-style rifles & bolt-hold-open PCCs (VP-9K): bolt stays locked open on dry reload until the hand slaps the
// bolt catch on the receiver's left side, slamming the bolt carrier forward into battery with a crisp physical jolt.
void slapCatch(const wm::Rig& r, const HandFrame& from, float ph, float t0, ReloadAnim& a) {
    HandFrame side;
    side.at = {0.0f, r.magTop.y + 0.03f, r.magTop.z - 0.01f};
    side.axis = {0.0f, 0.0f, 1.0f};
    side.radius = 0.024f;
    side.across = {0.0f, 1.0f, 0.0f};
    side.palm = {1.0f, 0.0f, 0.0f};
    const float tHit = t0 + 0.055f, tSlam = tHit + 0.020f, tHome = tHit + 0.13f;
    a.away = 1.0f;
    if (ph < tHit) {
        float s = smooth01((ph - t0) / (tHit - t0));
        a.parts.boltOff = -0.052f; // bolt held back on empty until slapped
        a.hand = blendFrame(from, moved(side, at({-0.028f * s, 0.0f, 0.0f})), s);
        a.open = 0.65f * s;
    } else {
        float fly = smooth01((ph - tHit) / (tSlam - tHit));
        a.parts.boltOff = -0.052f * (1.0f - fly * fly);
        float dtHit = ph - tHit;
        float k = std::exp(-dtHit * 48.0f); // crisp palm strike + bolt-forward mechanical jolt
        float ring = std::exp(-dtHit * 36.0f) * std::sin(dtHit * 110.0f);
        a.roll += 0.085f * k + 0.022f * ring;
        a.shift.x += 0.010f * k;
        a.shift.z += 0.009f * std::exp(-std::max(0.0f, ph - tSlam) * 45.0f);
        a.pitch += 0.026f * std::exp(-std::max(0.0f, ph - tSlam) * 42.0f);
        float s = smooth01((ph - tHit - 0.015f) / (tHome - tHit - 0.015f));
        a.hand = moved(side, at({-0.022f * (1.0f - k), 0.0f, 0.0f}));
        a.open = 0.65f * (1.0f - s);
        a.away = 1.0f - s;
    }
}

// Rifles and SMGs: hand to the magazine, crisp catch release & weight-shift pull, bring a fresh mag up under the
// flared well, brief alignment beat, decisive upward seat slam with damped spring overshoot, then bolt slap/rack.
ReloadAnim rifleReload(const wm::Rig& r, float ph, bool rack, bool slap) {
    const bool bullpup = r.magTop.z < r.grip.z; // magazine behind the grip, under the cheek: push the gun out to show it
    ReloadAnim a;
    float tilt = ph < 0.11f ? smooth01(ph / 0.11f) : ph < 0.80f ? 1.0f : 1.0f - smooth01((ph - 0.80f) / 0.18f);
    // Rolled onto its right side (magazine toward the support hand at the lower left), lifted and turned in a little so
    // the magazine well faces the eye.
    a.roll = -0.46f * tilt;
    a.pitch = -0.17f * tilt;
    a.yaw = -0.13f * tilt;
    a.shift = {-0.06f * tilt, 0.085f * tilt, -0.01f * tilt};
    a.tilt = tilt;
    if (bullpup) a.shift = a.shift + Vec3{0.02f, 0.03f, 0.13f} * tilt;
    // Bolt-hold-open weapons stay locked visibly open until the bolt catch is slapped!
    if (rack && slap && ph < 0.78f) a.parts.boltOff = -0.052f;
    const float curve = r.magBase.z - r.magTop.z;
    const float rock = 0.22f * clampf((curve - 0.03f) / 0.06f, 0.0f, 1.0f);
    const Vec3 below{-0.13f, -0.26f, -0.10f}; // where the hand carries magazines off screen (below and behind)
    const float out = 0.125f, lined = 0.052f, tSeat = 0.71f;
    const HandFrame clamp = magClamp(r);
    float d = 0.0f, rk = 0.0f, spin = 0.0f;
    Vec3 carry{};
    if (ph < 0.10f) {
        float s = smooth01(ph / 0.10f);
        a.away = s;
        a.open = 0.8f * std::sin(kPi * s);
        a.hand = clamp;
        return a;
    }
    a.away = 1.0f;
    if (ph < 0.17f) {
        // Thumb hits mag release + initial unseat tug (subtle downward micro-jolt).
        float s = smooth01((ph - 0.10f) / 0.07f);
        d = 0.016f * s;
        rk = rock * s;
        float relClick = std::sin(s * kPi);
        a.shift.y -= 0.005f * relClick;
        a.roll -= 0.035f * relClick;
    } else if (ph < 0.30f) {
        // Pull empty mag free: rifle rises subtly as magazine weight clears the magwell.
        float s = (ph - 0.17f) / 0.13f;
        d = 0.016f + (out - 0.016f) * s * s;
        rk = rock;
        carry = {-0.03f * s, 0.0f, 0.0f};
        a.shift.y += 0.006f * smooth01(s);
    } else if (ph < 0.62f) {
        // Away below the screen and back with a full one (slight steady posture while indexing fresh mag).
        float s = ph < 0.40f ? smooth01((ph - 0.30f) / 0.10f) : ph < 0.49f ? 1.0f : 1.0f - smooth01((ph - 0.49f) / 0.13f);
        d = ph < 0.49f ? out : lerpf(out, lined, smooth01((ph - 0.49f) / 0.13f));
        rk = rock;
        carry = lerpv(ph < 0.49f ? Vec3{-0.03f, 0.0f, 0.0f} : Vec3{}, below, s);
        spin = 0.5f * s;
        a.parts.magVisible = !(ph > 0.40f && ph < 0.49f);
        a.shift.y += 0.006f * (1.0f - smooth01((ph - 0.54f) / 0.08f));
    } else if (ph < tSeat) {
        // Brief alignment beat (0.62..0.65) then fast decisive upward drive into the magwell!
        float u = clampf((ph - 0.64f) / (tSeat - 0.64f), 0.0f, 1.0f);
        float s = u * u * (2.0f - u); // sharp terminal velocity on lock-in
        d = lined * (1.0f - s);
        rk = rock * (1.0f - smooth01((u - 0.35f) / 0.65f));
    } else {
        // Tactile magazine seat jolt with damped spring overshoot (you feel the mag catch snap shut!).
        if (ph < tSeat + 0.10f) {
            float dtJ = ph - tSeat;
            float env = std::exp(-dtJ * 38.0f);
            float osc = std::sin(dtJ * 68.0f);
            a.shift.y += 0.014f * env * (0.55f + 0.55f * osc);
            a.pitch -= 0.072f * env * (0.55f + 0.55f * osc);
            a.roll += 0.035f * env * osc;
        }
        if (rack && slap) {
            slapCatch(r, clamp, ph, tSeat + 0.02f, a);
        } else if (rack && r.hasBolt) {
            rackAfter(r, clamp, ph, tSeat + 0.02f, 0.07f, a);
        } else {
            float s = smooth01((ph - tSeat - 0.02f) / 0.16f);
            a.away = 1.0f - s;
            a.hand = clamp;
        }
        return a;
    }
    a.parts.mag = magPlace(r, d, rk, spin, carry);
    a.hand = moved(clamp, a.parts.mag);
    return a;
}

// Pistols: gun turns in, slide stays visibly locked back on empty dry reload, empty mag drops free under gravity,
// fresh mag drives up by palm-heel slap with damped seat jolt, then overhand rack / release slams slide home.
ReloadAnim pistolReload(const wm::Rig& r, float ph, float reloadTime, bool rack) {
    ReloadAnim a;
    float tilt = ph < 0.10f ? smooth01(ph / 0.10f) : ph < 0.80f ? 1.0f : 1.0f - smooth01((ph - 0.80f) / 0.18f);
    a.roll = -0.42f * tilt;
    a.yaw = -0.22f * tilt;
    a.pitch = -0.32f * tilt;
    a.shift = {-0.04f * tilt, 0.10f * tilt, -0.02f * tilt};
    a.tilt = tilt;
    const float slideLock = rack ? 0.036f : 0.0f;
    a.parts.boltOff = -slideLock; // slide stays visibly locked open until racked/released!
    const HandFrame base = magBaseHold(r);
    const Vec3 below{-0.10f, -0.32f, -0.08f};
    const float lined = 0.06f, tSeat = 0.65f;
    Mat4 handAt = at(r.magAxis * -0.12f + Vec3{-0.03f, 0.0f, 0.0f});
    if (ph < 0.41f) {
        // Crisp wrist flick pops the empty mag free under gravity while the support hand sweeps to belt pouch.
        if (ph >= 0.06f) {
            float t = (ph - 0.06f) * reloadTime;
            float d = 0.01f + 5.6f * t * t;
            a.parts.magVisible = d < 0.45f;
            a.parts.mag = magPlace(r, d, 0.0f, 0.35f * t, {});
            if (ph < 0.15f) {
                float flick = std::sin((ph - 0.06f) / 0.09f * kPi);
                a.roll -= 0.09f * flick;
                a.pitch -= 0.04f * flick;
            }
        }
        if (ph < 0.12f) {
            float s = smooth01(ph / 0.12f);
            a.away = s;
            a.open = 0.5f * s;
            a.hand = moved(base, handAt);
        } else {
            float s = smooth01((ph - 0.12f) / 0.23f);
            a.away = 1.0f;
            a.open = 0.5f * (1.0f - s);
            a.hand = moved(base, ph < 0.35f ? at(lerpv(r.magAxis * -0.12f + Vec3{-0.03f, 0.0f, 0.0f}, below, s)) : at(below));
        }
        return a;
    }
    a.away = 1.0f;
    if (ph < tSeat) {
        // Fresh mag brought under grip, quick alignment beat, then decisive palm-heel drive home.
        Mat4 m = ph < 0.57f ? magPlace(r, lined, 0.0f, 0.42f * (1.0f - smooth01((ph - 0.41f) / 0.16f)),
                                       lerpv(below, {}, smooth01((ph - 0.41f) / 0.16f)))
                            : magPlace(r, lined * (1.0f - std::pow(clampf((ph - 0.57f) / (tSeat - 0.57f), 0.0f, 1.0f), 1.4f)),
                                       0.0f, 0.0f, {});
        a.parts.mag = m;
        a.hand = moved(base, m);
        return a;
    }
    if (ph < tSeat + 0.09f) {
        float dtJ = ph - tSeat;
        float env = std::exp(-dtJ * 40.0f);
        float osc = std::sin(dtJ * 72.0f);
        a.shift.y += 0.016f * env * (0.55f + 0.55f * osc);
        a.pitch -= 0.082f * env * (0.55f + 0.55f * osc);
    }
    if (rack && r.hasBolt) {
        rackAfter(r, base, ph, tSeat + 0.015f, 0.042f, a, slideLock);
    } else {
        a.parts.boltOff = 0.0f;
        float s = smooth01((ph - tSeat) / 0.16f);
        a.away = 1.0f - s;
        a.hand = base;
    }
    return a;
}

// Pump shotgun, one shell per cycle: down for a shell, up under the loading port and thumb it in.
ReloadAnim shellReload(const wm::Rig& r, float ph) {
    ReloadAnim a;
    const Vec3 port = r.loadPort;
    const Vec3 dip = port + Vec3{-0.03f, -0.15f, -0.07f}, pre = port + Vec3{0.0f, -0.045f, -0.03f};
    const Vec3 in = port + Vec3{0.0f, -0.008f, 0.02f};
    Vec3 p;
    if (ph < 0.35f) p = lerpv(in, dip, smooth01(ph / 0.35f));
    else if (ph < 0.70f) p = lerpv(dip, pre, smooth01((ph - 0.35f) / 0.35f));
    else if (ph < 0.88f) p = lerpv(pre, in, smooth01((ph - 0.70f) / 0.18f));
    else p = in;
    a.away = 1.0f;
    a.hand = shellHold(p);
    a.open = ph < 0.30f ? 0.5f * std::sin(kPi * ph / 0.30f) : 0.0f;
    if (r.hasShell && ph > 0.30f && ph < 0.86f) {
        a.parts.shellVisible = true;
        a.parts.shell = at(p + Vec3{0.0f, 0.010f, 0.045f} - r.shellAt);
    }
    a.roll = -0.45f;
    a.pitch = -0.10f;
    a.shift = {-0.03f, 0.02f, 0.0f};
    a.tilt = 1.0f;
    return a;
}
struct AttachedOpticLayout {
    bool active = false;
    bool isSmallSight = false; // true for reflex / closed-tube / ACRO / SRO / holo (aligns ADS & collimated dot/ring!)
    bool isHolo = false;
    AttachModelId modelId = AttachModelId::OpticReflex;
    Mat4 localToGun = Mat4::identity();
    Vec3 glassTint{0.10f, 0.26f, 0.38f};
    float glassAlpha = 0.28f;
    Vec3 lensRear{};   // weapon-space rear lens center (for ADS eye alignment & collimated dot)
    Vec3 lensFront{};  // weapon-space front lens center
    float apertureR = 0.010f;
    Vec3 studioDotLocal{}; // optic-local glowing preview dot center on Gunsmith turntable
};

// Computes exact rail placement, tinted AR lens coating, and ADS optical axis for any equipped Gunsmith optic.
static AttachedOpticLayout resolveAttachedOptic(WeaponId w, const WeaponSpec& spec, const wm::Rig& rig,
                                                const WeaponAttachments& att) {
    AttachedOpticLayout out{};
    if (att.optic == 0 || att.optic >= kOpticAttachCount || spec.hasScope || rig.ownScope) return out;
    const bool pistol = spec.category == WeaponCategory::Pistol;
    if (att.optic == 3 && pistol && w != WeaponId::Deagle) return out; // 2.5x magnifier only on rifles/SMGs/Deagle
    if (att.optic != 3 && (rig.dot || rig.holo)) return out; // guns with baked-in permanent dot/holo optics

    const Vec3 railPos = rig.hasRailTop
                             ? rig.railTop
                             : Vec3{0.0f, rig.muzzle.y + (pistol ? 0.014f : 0.030f), rig.sight.z + (pistol ? 0.0f : 0.035f)};
    float scale = 1.0f;
    Vec3 off{0.0f, -0.001f, 0.0f};
    float ly = 0.025f, lzRear = -0.010f, lzFront = 0.010f;

    switch (att.optic) {
    case 1: // Trijicon RMR Micro Reflex — subtle sapphire-cyan AR glass tint
        out.modelId = AttachModelId::OpticReflex;
        out.isSmallSight = true;
        scale = pistol ? 0.84f : 1.0f;
        off.z = pistol ? 0.0f : 0.015f;
        out.glassTint = {0.10f, 0.26f, 0.42f};
        out.glassAlpha = 0.27f;
        ly = 0.0242f; lzRear = 0.008f; lzFront = 0.016f;
        out.apertureR = 0.0096f * scale;
        out.studioDotLocal = {0.0f, 0.0242f, 0.0132f};
        break;
    case 2: // EOTech EXPS3 Holo — cool aqua AR glass tint + holographic ring-dot reticle
        out.modelId = AttachModelId::OpticHolo;
        out.isSmallSight = true;
        out.isHolo = true;
        scale = pistol ? 0.78f : 1.0f;
        off.z = pistol ? 0.004f : 0.020f;
        out.glassTint = {0.09f, 0.28f, 0.34f};
        out.glassAlpha = 0.26f;
        ly = 0.0342f; lzRear = -0.0215f; lzFront = 0.0115f;
        out.apertureR = 0.0112f * scale;
        out.studioDotLocal = {0.0f, 0.0342f, -0.005f};
        break;
    case 3: // EOTech G33 3x Magnifier — crystal-clear multi-coated optical tube aligned dead-center for ADS
        out.modelId = AttachModelId::OpticMag;
        out.isSmallSight = true;
        out.isHolo = rig.holo;
        scale = pistol ? 0.76f : 1.0f;
        off.z = pistol ? -0.005f : -0.018f;
        out.glassTint = {0.06f, 0.16f, 0.32f};
        out.glassAlpha = 0.22f;
        ly = 0.0375f; lzRear = -0.0362f; lzFront = 0.0372f;
        out.apertureR = 0.0126f * scale;
        out.studioDotLocal = {0.0f, 0.0375f, 0.0f};
        if (rig.dot || rig.holo) {
            // Mount coaxially behind a weapon's built-in holo/dot sight so ADS looks cleanly through both!
            off.y = rig.ironRear.y - railPos.y - ly * scale;
            off.z = rig.ironRear.z - railPos.z - 0.048f * scale;
        }
        break;
    case 4: // Aimpoint Micro T-2 on Scalarworks Skeleton Riser — realistic subtle emerald-teal AR tint
        out.modelId = AttachModelId::OpticMicroT2;
        out.isSmallSight = true;
        scale = pistol ? 0.80f : 1.0f;
        off.z = pistol ? 0.0f : 0.014f;
        out.glassTint = {0.08f, 0.32f, 0.28f};
        out.glassAlpha = 0.28f;
        ly = 0.0365f; lzRear = -0.0220f; lzFront = 0.0240f;
        out.apertureR = 0.0100f * scale;
        out.studioDotLocal = {0.0f, 0.0365f, 0.002f};
        break;
    case 5: // Aimpoint ACRO P-2 Armored Enclosed Box Sight — realistic light cool-slate emerald AR tint
        out.modelId = AttachModelId::OpticAcro;
        out.isSmallSight = true;
        scale = pistol ? 0.84f : 1.0f;
        off.z = pistol ? 0.0f : 0.016f;
        out.glassTint = {0.11f, 0.25f, 0.27f};
        out.glassAlpha = 0.28f;
        ly = 0.0255f; lzRear = -0.0180f; lzFront = 0.0180f;
        out.apertureR = 0.0092f * scale;
        out.studioDotLocal = {0.0f, 0.0255f, 0.0f};
        break;
    case 6: // Trijicon SRO Wide-Window Circular Micro Reflex — realistic light sky-violet AR tint
        out.modelId = AttachModelId::OpticSro;
        out.isSmallSight = true;
        scale = pistol ? 0.84f : 1.0f;
        off.z = (pistol || w == WeaponId::Cv9k) ? 0.0f : 0.015f;
        out.glassTint = {0.14f, 0.24f, 0.44f};
        out.glassAlpha = 0.26f;
        ly = 0.0278f; lzRear = 0.008f; lzFront = 0.016f;
        out.apertureR = 0.0114f * scale;
        out.studioDotLocal = {0.0f, 0.0278f, 0.0124f};
        break;
    case 7: // Calder Voss VOSS RD-1 Compact Red Dot — signature ruby-rose multi-coated AR optical glass
        out.modelId = AttachModelId::Cv9kOpticRd1;
        out.isSmallSight = true;
        scale = pistol ? 0.78f : 1.0f;
        off = (w == WeaponId::Cv9k) ? Vec3{0.0f, 0.0f, 0.0f} : Vec3{0.0f, -0.001f, pistol ? 0.0f : 0.014f};
        out.glassTint = {0.34f, 0.14f, 0.17f};
        out.glassAlpha = 0.27f;
        ly = 0.0390f; lzRear = -0.0240f; lzFront = 0.0240f;
        out.apertureR = 0.0142f * scale;
        out.studioDotLocal = {0.0f, 0.0390f, 0.0f};
        break;
    default:
        return out;
    }
    if (w == WeaponId::Cv9k && att.optic != 7) {
        off.y = 0.0f;
        if (att.optic != 3) off.z = 0.0f;
    }

    out.active = true;
    out.localToGun = Mat4::scale(scale, scale, scale) * at(railPos + off);
    out.lensRear = xform(Vec3{0.0f, ly, lzRear}, out.localToGun);
    out.lensFront = xform(Vec3{0.0f, ly, lzFront}, out.localToGun);
    return out;
}
} // namespace

void Renderer::drawViewmodel(const Player& p, const FrameParams& fp, float yaw, float pitch) {
    WeaponId w = p.activeWeapon();
    if (const char* dev = devEnv("US_VM_WEAPON")) { // dev: show this weapon (WeaponId number) in the hands
        int id = std::atoi(dev);
        if (id > 0 && id < static_cast<int>(WeaponId::Count)) w = static_cast<WeaponId>(id);
    }
    if (w == WeaponId::None) return;
    const WeaponSpec& spec = getWeaponSpec(w);
    const wm::Rig& baseRig = weaponRig(w, p.team);
    wm::Rig rig = baseRig;
    const AttachedOpticLayout optLayout = resolveAttachedOptic(w, spec, baseRig, p.activeAttachments());
    if (optLayout.active && optLayout.isSmallSight) {
        // Align first-person ADS dead-center through the equipped small sight's tinted optical lens!
        rig.irons = true;
        rig.dot = true;
        rig.holo = optLayout.isHolo;
        rig.ironRear = optLayout.lensRear;
        rig.ironFront = optLayout.lensFront;
        rig.dotRadius = optLayout.apertureR;
    }
    const float baseVmScale = models_.weapon(w, p.team) ? 1.0f : 0.8f;
    const float aimVmScale = baseVmScale * 0.90f; // shrink gun viewmodel 10% when aiming down sights / using scope
    float dt = fp.dt;

    if (w != lastViewWeapon_ || p.id != lastViewerId_) {
        drawTimer_ = kWeaponSwitchTime; // the raise (as long as the new weapon takes to be ready)
        if (p.id != lastViewerId_) {
            lastCamYaw_ = yaw;
            lastCamPitch_ = pitch;
            swayX_ = swayY_ = 0.0f;
        }
        lastViewWeapon_ = w;
        lastViewerId_ = p.id;
        knifeSwing_ = 0.0f;
        throwAnim_ = 0.0f;
    }
    drawTimer_ = std::max(0.0f, drawTimer_ - dt);
    knifeSwing_ = std::max(0.0f, knifeSwing_ - dt);
    throwAnim_ = std::max(0.0f, throwAnim_ - dt);

    // Sway: the weapon lags behind fast camera turns.
    if (dt > 0.0f) {
        float dyaw = wrapAngle(yaw - lastCamYaw_) / dt;
        float dpitch = (pitch - lastCamPitch_) / dt;
        float tx = clampf(-dyaw * 0.0035f, -0.035f, 0.035f);
        float ty = clampf(-dpitch * 0.0035f, -0.03f, 0.03f);
        float k = 1.0f - std::exp(-dt * 10.0f);
        swayX_ += (tx - swayX_) * k;
        swayY_ += (ty - swayY_) * k;
    }
    lastCamYaw_ = yaw;
    lastCamPitch_ = pitch;
    if (!lastGrounded_ && p.grounded) landKick_ = 1.0f;
    lastGrounded_ = p.grounded;
    landKick_ *= std::exp(-dt * 7.0f);

    float speed = p.grounded ? p.speed : 0.0f;
    bobAmount_ = lerpf(bobAmount_, clampf(speed / 5.5f, 0.0f, 1.0f), 1.0f - std::exp(-dt * 8.0f));
    bobPhase_ += dt * (4.0f + speed * 1.3f);
    // Inside the scope the viewmodel is hidden; the mask and the zoom carry the view. A scope built into the gun (the
    // ACOG) stays in view: its housing frames the eyepiece, through which the zoomed world shows.
    bool ironSights = hasRedDot(spec) && ironSightAim(w, p.team);
    const bool acog = hasRedDot(spec) && !ironSights && rig.ownScope;
    if (canAimDownSights(spec) && !ironSights && !acog && scopeBlend_ > 0.80f) return;

    // `hand` is where the firing hand's grip sits in camera space (x right, y up, z forward). Anchoring on the
    // grip instead of the model origin keeps every weapon at the same height: origins differ by up to 20 cm
    // between weapon files, which floated some guns (M4A4, AWP) up into the middle of the screen.
    // Where aiming puts the grip (camera space) and how far it tips the gun, worked out first: the centred hold rests
    // straight under it, so aiming only lifts the gun.
    float aimLevel = 0.0f;
    if (!spec.hasScope && ironSights) {
        // The rear aperture (or a dot sight's rear lens) at the eye, the gun tipped so the line from it to the front
        // post's tip (or the front lens) is level: that tip sits on screen centre.
        Vec3 aimPt = rig.dot ? rig.ironFront : rig.ironFront - Vec3{0.0f, rig.ironHold, 0.0f};
        aimLevel = std::atan2(aimPt.y - rig.ironRear.y, aimPt.z - rig.ironRear.z);
    }
    auto aimHandForScale = [&](float sc) -> Vec3 {
        if (spec.hasScope) {
            // The scope's own eyepiece where the model marks it (SCAR-20), else the top of the gun (the AWP's scope).
            Vec3 eyepiece = rig.ownScope ? rig.scopeEye + Vec3{0.0f, 0.008f, 0.0f} : rig.sight;
            return Vec3{0.0f, -0.008f, 0.045f} - (eyepiece - rig.grip) * sc;
        }
        if (ironSights) {
            Vec3 rel = xform((rig.ironRear - rig.grip) * sc, Mat4::rotationX(aimLevel));
            const float relief = spec.category == WeaponCategory::Pistol ? 0.44f
                                 : (optLayout.active && optLayout.modelId == AttachModelId::OpticMag) ? 0.068f
                                 : (w == WeaponId::SilverStrike && rig.dot) ? 0.062f
                                 : (rig.dot ? (rig.holo ? 0.12f : 0.105f) : 0.085f);
            return Vec3{0.0f, 0.0f, relief} - rel; // eye relief behind the aperture / rear lens / pistol rear sight
        }
        if (hasRedDot(spec)) {
            // 7 cm eye relief behind a fitted optic; the ACOG's eyepiece closer (4.5 cm), so it fills the middle of the view
            // as it does held to the eye, its housing round it.
            return Vec3{0.0f, 0.0f, acog ? 0.045f : 0.07f} - (opticEyepiece(rig, models_.optic()) - rig.grip) * sc;
        }
        // Guns without sights to aim through (pistols): the top of the gun on the eye line at arm's length.
        return Vec3{0.0f, 0.0f, spec.category == WeaponCategory::Pistol ? 0.30f : 0.12f} - (rig.sight - rig.grip) * sc;
    };
    const Vec3 hipAimHand = aimHandForScale(baseVmScale);
    const Vec3 aimHand = aimHandForScale(aimVmScale);

    // Centred hold (the default): every gun rests in the middle, below the eye like a chest-mounted camera sees it, and
    // aiming lifts it straight up onto the sight line. Knife, grenades and the bomb stay in the right hand.
    // Guns (not grenades, whose table rows carry a "magazine" of one, nor the knife or the bomb).
    const bool firearm = spec.magSize > 0 && spec.category != WeaponCategory::Grenade && spec.category != WeaponCategory::Bomb &&
                         spec.category != WeaponCategory::Melee;
    const bool centred = (fp.settings ? fp.settings->centredGun : true) && !devEnv("US_VM_RIGHT") && firearm;
    const bool pistolGun = spec.category == WeaponCategory::Pistol;
    Vec3 hand;
    float pull = 0.0f; // how much closer to the eye than the reload choreography was made for (long guns)
    float hipPitch = 0.0f; // centred hold: the gun tipped down to point along the hip crosshair (fades as it is raised)
    if (centred) {
        // Lowered under the aim point and forward of it, pointing straight ahead. Long guns: the sight 11 cm
        // under the eye line (scopes 13); pistols extended naturally at combat arm's length so both gloved hands frame cleanly.
        float drop = pistolGun ? 0.105f : spec.hasScope ? 0.13f : 0.11f, fwd = pistolGun ? 0.06f : 0.06f;
#pragma warning(suppress : 4996)
        if (const char* f = devEnv("US_VM_HIP")) std::sscanf(f, "%f,%f", &drop, &fwd); // dev: "drop,forward" in metres
        hand = hipAimHand + Vec3{0.0f, -drop, fwd};
        // Converted guns: tipped down to point along the hip crosshair (Player::hipAimDrop, under the middle) and
        // raised until the top of the gun on screen sits just under the crosshair's lower arm, so sight and gun line
        // up. Every point of the top profile must stay under that line; the lowest allowance sets the height.
        const WeaponAsset* asset = models_.weapon(w, p.team);
        if (asset && !asset->topProfile.empty() && p.hipAimDrop > 0.0f && !pistolGun) {
            float gapDeg = 2.3f;
#pragma warning(suppress : 4996)
            if (const char* g = devEnv("US_VM_HIPGAP")) gapDeg = static_cast<float>(std::atof(g)); // dev: degrees
            const float slope = std::tan(p.hipAimDrop + gapDeg * kPi / 180.0f);
            const Mat4 tip = Mat4::rotationX(aimLevel + p.hipAimDrop);
            float best = 1e9f;
            auto under = [&](const Vec3& q) {
                const Vec3 r = xform((q - rig.grip) * baseVmScale, tip);
                const float z = hand.z + r.z;
                if (z >= 0.06f) best = std::min(best, -slope * z - r.y); // (points behind the near plane do not count)
            };
            for (const Vec3& q : asset->topProfile) under(q);
            if (rig.hasHold) // the support hand's thumb lies along the top of the handguard, pointing forward
                for (float dz : {-0.02f, 0.02f, 0.06f}) under(rig.hold + Vec3{0.0f, rig.holdRadius + 0.04f, dz});
            if (best < 1e8f) hand.y = std::min(best, hipAimHand.y - 0.02f);
            hipPitch = p.hipAimDrop;
        }
    } else {
        switch (spec.category) {
        case WeaponCategory::Pistol: hand = {0.13f, -0.21f, 0.42f}; break;
        case WeaponCategory::Melee: hand = {0.16f, -0.175f, 0.36f}; break;   // the gloved hand and blade low on the right
        case WeaponCategory::Grenade: hand = {0.14f, -0.145f, 0.36f}; break; // the grenade in view, ready to throw
        case WeaponCategory::Bomb: hand = {0.18f, -0.25f, 0.30f}; break;
        default: {
            // Long guns sit close to the eye, low and to the right, so the hands show but the forearms run out of the
            // bottom of the screen. SMGs and bullpups already carry their bulk near the face, so they come in less.
            const bool bullpup = rig.hasMag && rig.magTop.z < rig.grip.z;
            pull = spec.category == WeaponCategory::SMG ? 0.0f : bullpup ? 0.08f : 0.15f;
            hand = {0.18f, -0.265f, 0.33f - pull};
            break;
        }
        }
    }
    const Vec3 restHand = hand; // before sway, bob and aiming
    hand.x += std::sin(bobPhase_) * 0.010f * bobAmount_ + swayX_;
    hand.y += -std::fabs(std::cos(bobPhase_)) * 0.012f * bobAmount_ + std::sin(fp.time * 1.6f) * 0.002f + swayY_;
    hand.y -= 0.035f * landKick_;
    if (!p.grounded) hand.y += 0.012f;
    if (p.crouch) hand.y += 0.01f;
    if (p.isProne) {
        hand.y += 0.016f;
        hand.z += 0.018f;
    }

    float rotX = -swayY_ * 2.0f + (centred ? aimLevel : 0.0f), rotY = swayX_ * 2.5f, rotZ = -swayX_ * 1.2f;
    if (spec.category == WeaponCategory::Melee) {
        // Natural tactical saber grip: blade angled slightly up and inward so the full edge & spine read clearly.
        rotX -= 0.42f;
        rotY -= 0.16f;
    }
    vmHurt_ *= std::exp(-dt * 7.0f);
    hand.y -= 0.03f * vmHurt_;
    hand.z -= 0.02f * vmHurt_;
    rotX += 0.10f * vmHurt_;
    rotZ += 0.12f * vmHurt_ * vmHurtSide_;

    // Stopped and on the ground, the gun settles onto the sight line (the centred hold is on it already).
    if (firearm && p.grounded && !centred) {
        float steady = 1.0f - bobAmount_;
        hand.x -= 0.04f * steady;
        hand.y += 0.008f * steady;
        hand.z += 0.035f * steady;
    }

    // Tall optics (AWP scope, FAMAS handle) would still reach the crosshair and short ones sit low: keep the
    // top of every gun's sight in one band under the crosshair so all weapons rest at the same screen height
    // (7-13 degrees for pistols; 14-20 for long guns, low enough that the support hand sits near the bottom edge).
    // The centred hold measures from each gun's own aim point instead.
    if (firearm && !centred) {
        Vec3 sightCam = hand + (rig.sight - rig.grip) * baseVmScale;
        float z = std::max(0.05f, sightCam.z);
        const bool pistol = spec.category == WeaponCategory::Pistol;
        const float bandHi = pistol ? 7.0f : 14.0f, bandLo = pistol ? 13.0f : 20.0f;
        float hiY = -std::tan(bandHi * kPi / 180.0f) * z, loY = -std::tan(bandLo * kPi / 180.0f) * z;
        if (sightCam.y > hiY) hand.y -= sightCam.y - hiY;
        else if (sightCam.y < loY) hand.y += loY - sightCam.y;
    }

    // Scope-in lifts the optic onto the eye. The mask fades in over the last part of the blend.
    float raise = 0.0f;
    if (spec.hasScope) {
        raise = smooth01(scopeBlend_ / 0.72f);
        hand = lerpv(hand, aimHand, raise);
        rotX *= 1.0f - raise;
        rotY *= 1.0f - raise;
        rotZ *= 1.0f - raise;
    } else if (ironSights) {
        // Aim down the gun's own iron sights (M4A1-S carry handle) or dot sight: aimHand puts the aperture at the eye
        // and aimLevel tips the gun so the post's tip is on screen centre.
        raise = smooth01(scopeBlend_);
        Vec3 adsHand = aimHand;
        adsHand.y += -std::fabs(std::cos(bobPhase_)) * 0.003f * bobAmount_;
        hand = lerpv(hand, adsHand, raise);
        float sway = rotX - (centred ? aimLevel : 0.0f);
        rotX = lerpf(rotX, aimLevel + 0.12f * sway, raise); // recoil still lifts the sights a little
        rotY *= 1.0f - 0.9f * raise;
        rotZ *= 1.0f - 0.9f * raise;
    } else if (hasRedDot(spec)) {
        // Aim down sights: the scope's eyepiece comes up onto the eye line (7 cm eye relief); past that the
        // view switches to the sight picture (HUD overlay with the red dot) and the viewmodel is hidden.
        raise = smooth01(scopeBlend_ / 0.8f);
        Vec3 adsHand = aimHand;
        adsHand.y += -std::fabs(std::cos(bobPhase_)) * 0.003f * bobAmount_; // a little walk bob stays
        hand = lerpv(hand, adsHand, raise);
        rotX *= 1.0f - 0.9f * raise;
        rotY *= 1.0f - 0.9f * raise;
        rotZ *= 1.0f - 0.9f * raise;
    }
    rotX += hipPitch * (1.0f - raise); // pointing along the hip crosshair until the sights come up

    // Sprint & Tactical Sprint: normal sprint carries the gun low across the chest; Tactical Sprint raises long guns
    // into an athletic high-ready muzzle-up burst carry with energetic stride pumping.
    {
        const bool busy = p.reloadLeft > 0.0f || p.inspectTimer > 0.0f;
        float want = p.sprinting && !busy ? 1.0f : 0.0f;
        float wantTac = p.tacSprint && !busy ? 1.0f : 0.0f;
        if (const char* f = devEnv("US_VM_SPRINT")) want = sprintBlend_ = clampf(static_cast<float>(std::atof(f)), 0.0f, 1.0f);
        sprintBlend_ = want > sprintBlend_ ? std::min(want, sprintBlend_ + dt / 0.20f) : std::max(want, sprintBlend_ - dt / kSprintOutTime);
        tacSprintBlend_ = wantTac > tacSprintBlend_ ? std::min(wantTac, tacSprintBlend_ + dt / 0.18f) : std::max(wantTac, tacSprintBlend_ - dt / (kSprintOutTime * 1.45f));
        const float k = smooth01(sprintBlend_) * (1.0f - raise);
        const float tk = smooth01(tacSprintBlend_) * (1.0f - raise);
        if (k > 0.0f) {
            const float sw = std::sin(bobPhase_), up = std::fabs(std::cos(bobPhase_));
            if (firearm) {
                const bool pistol = spec.category == WeaponCategory::Pistol;
                float sp[6] = {0.08f, -0.23f, 0.42f, 0.28f, -0.62f, 0.80f};
                if (pistol) {
                    const float pp[6] = {0.07f, -0.15f, 0.31f, 0.80f, -0.40f, 0.30f};
                    std::copy(pp, pp + 6, sp);
                }
                if (tk > 0.0f) {
                    // Tactical Sprint high-ready muzzle-up carry
                    const float tsp[6] = {0.06f, -0.14f, 0.36f, -0.68f, -0.44f, 0.36f};
                    for (int j = 0; j < 6; ++j) sp[j] = lerpf(sp[j], tsp[j], tk);
                }
#pragma warning(suppress : 4996)
                if (const char* f = devEnv("US_VM_SPRINTPOSE")) std::sscanf(f, "%f,%f,%f,%f,%f,%f", sp, sp + 1, sp + 2, sp + 3, sp + 4, sp + 5);
                hand = lerpv(hand, Vec3{sp[0], sp[1], sp[2]} + (hand - restHand), k);
                rotX += sp[3] * k;
                rotY += sp[4] * k;
                rotZ += sp[5] * k;
            } else { // knife, grenade, bomb: lower, the arm pumping with the stride
                hand = hand + Vec3{0.0f, -0.05f, -0.02f + 0.035f * sw} * k;
                rotX += 0.30f * k;
            }
            const float pumpMul = 1.0f + 0.38f * tk;
            hand.x += sw * 0.022f * pumpMul * k;
            hand.y -= up * 0.028f * pumpMul * k;
            rotZ += sw * 0.07f * pumpMul * k;
            rotY += sw * 0.05f * pumpMul * k;
        }
        // Tactical Slide: cant weapon aggressively for combat mobility while sliding.
        const float wantSlide = p.sliding && !busy ? 1.0f : 0.0f;
        slideBlend_ += (wantSlide - slideBlend_) * (1.0f - std::exp(-dt * 14.0f));
        const float sk = smooth01(slideBlend_);
        if (sk > 0.003f && firearm) {
            hand.x -= 0.042f * sk * (1.0f - raise);
            hand.y -= 0.032f * sk * (1.0f - raise);
            hand.z += 0.022f * sk * (1.0f - raise);
            rotZ -= 0.42f * sk * (1.0f - raise) + 0.14f * sk * raise;
            rotX += 0.07f * sk * (1.0f - raise);
        }
    }

    // Coupled 3-DOF firearm recoil: crisp rearward shoulder/palm impulse + bore-axis muzzle pitch flip + torque roll.
    // Keeps a tactile mechanical rearward buffer-tube kick even when ADS so shots feel alive without obscuring the dot.
    const float adsZScale = 1.0f - 0.48f * raise;
    const float adsPitchScale = 1.0f - 0.72f * raise;
    const float adsRollScale = 1.0f - 0.68f * raise;
    hand.z -= 0.038f * recoilPos_ * adsZScale;
    hand.y += (0.006f * recoilPos_ + 0.005f * recoilPitch_) * adsPitchScale;
    rotX -= (0.045f * recoilPos_ + 0.175f * recoilPitch_) * adsPitchScale;
    rotZ += (recoilRoll_ * 1.15f + recoilPos_ * 0.022f) * adsRollScale;

    // Inertial mouse-look weapon sway & jump/landing vertical weapon momentum (heavily steadied when ADS).
    {
        float swayScale = 1.0f - 0.82f * raise;
        hand.x -= swayYaw_ * 0.014f * swayScale;
        hand.y += (swayPitch_ * 0.012f + vmAirOff_) * swayScale;
        rotY -= swayYaw_ * 0.055f * swayScale;
        rotZ += swayYaw_ * 0.045f * swayScale;
        rotX += (swayPitch_ * 0.045f - vmAirOff_ * 1.4f) * swayScale;
    }

    // Barrel wall-tuck: pull and cant the weapon back when pressed nose-to-wall instead of drawing it over geometry.
    {
        float wantTuck = 0.0f;
        if (firearm && p.reloadLeft <= 0.0f) {
            float barrelProbe = spec.category == WeaponCategory::Sniper ? 0.92f
                              : spec.category == WeaponCategory::Rifle  ? 0.78f
                              : spec.category == WeaponCategory::SMG    ? 0.58f
                                                                        : 0.44f;
            static const std::vector<PlayerHitbox> kNoP;
            Vec3 camFwd = anglesToDir(yaw, pitch);
            RayHit wh = raycastWorld(getGameMap(), camPos_, camFwd, barrelProbe, kNoP, -1, nullptr, true);
            if (wh.hit && wh.t < barrelProbe) {
                wantTuck = clampf((barrelProbe - wh.t) / std::max(0.18f, barrelProbe * 0.45f), 0.0f, 1.0f);
            }
        }
        barrelTuck_ = lerpf(barrelTuck_, wantTuck, 1.0f - std::exp(-dt * 16.0f));
        if (barrelTuck_ > 0.005f) {
            float tk = smooth01(barrelTuck_);
            hand.z -= 0.13f * tk;
            hand.y -= 0.04f * tk;
            rotX -= 0.42f * tk;
            rotY -= 0.34f * tk;
            rotZ += 0.28f * tk;
        }
    }

    if (drawTimer_ > 0.0f) {
        float k = drawTimer_ / kWeaponSwitchTime;
        hand.y -= 0.22f * k * k;
        rotX += 0.9f * k;
    }

    float boltOff = 0.0f;
    // The support hand cups the rear of the handguard, a forearm's comfortable reach ahead of the grip (as in third
    // person), not the far end of it. When a Gunsmith vertical or angled foregrip is mounted, grip the attachment!
    Vec3 foreHold = rig.fore;
    if (rig.hasHold) {
        foreHold = rig.hold;
    } else {
        Vec3 toFore = rig.fore - rig.grip;
        float foreLen = length(toFore);
        if (foreLen > 1e-4f) foreHold = rig.grip + toFore * (std::min(0.72f * foreLen, 0.30f) / foreLen);
    }
    bool attachVertGrip = false;
    Vec3 attachHoldAxis = rig.holdAxis;
    float attachHoldRadius = rig.hasHold ? rig.holdRadius : 0.024f;
    {
        const WeaponAttachments& att = p.activeAttachments();
        if (!pistolGun && firearm && !rig.hasForegrip && att.underbarrel >= 1 && att.underbarrel < kUnderAttachCount) {
            const float rH = rig.hasHold ? std::max(0.018f, rig.holdRadius) : 0.024f;
            if (att.underbarrel == 1 || att.underbarrel == 4) {
                const Vec3 uPos = rig.hasUnderMount ? rig.underMount : (foreHold + Vec3{0.0f, -rH, 0.0f});
                foreHold = uPos + Vec3{0.0f, w == WeaponId::Cv9k ? -0.036f : -0.056f, 0.0f};
                attachVertGrip = true;
                attachHoldAxis = {0.0f, 1.0f, 0.0f};
                attachHoldRadius = (w == WeaponId::Cv9k) ? 0.016f : 0.017f;
            } else if (att.underbarrel == 2) {
                const Vec3 uPos = rig.hasUnderMount ? rig.underMount : (foreHold + Vec3{0.0f, -rH, 0.010f});
                foreHold = uPos + Vec3{0.0f, -0.012f, 0.010f};
                attachHoldRadius = 0.021f;
            }
        }
    }
    Vec3 leftTarget = foreHold;
    bool gun = firearm;

    // Reloads: the support hand works the magazine (or feeds shells) and the bolt, the gun turns to show it.
    ReloadAnim reload;
    {
        wm::Rig R = rig;
        if (!R.hasMag) { // built-in models: a straight magazine under rig.mag
            R.magGrab = rig.mag + Vec3{0.0f, -0.03f, 0.0f};
            R.magTop = rig.mag + Vec3{0.0f, 0.05f, 0.0f};
            R.magBase = rig.mag + Vec3{0.0f, -0.07f, 0.0f};
            R.magAxis = {0.0f, 1.0f, 0.0f};
        }
        float ph = -1.0f;
        const float activeReloadDur = (!p.dryReload && !spec.shellReload) ? (spec.reloadTime * 0.78f) : spec.reloadTime;
        if (gun && p.reloadLeft > 0.0f && activeReloadDur > 0.0f) ph = 1.0f - clampf(p.reloadLeft / activeReloadDur, 0.0f, 1.0f);
        if (const char* f = devEnv("US_VM_RELOAD"); f && gun) ph = clampf(static_cast<float>(std::atof(f)), 0.0f, 1.0f); // dev
        if (w != reloadWeapon_) {
            shellLoad_ = 0.0f;
            reloadWeapon_ = w;
        }
        if (spec.shellReload) {
            // Shell after shell: the hand stays down at the loading port between them and eases back to the pump after.
            shellLoad_ = lerpf(shellLoad_, ph >= 0.0f ? 1.0f : 0.0f, 1.0f - std::exp(-dt * (ph >= 0.0f ? 12.0f : 8.0f)));
            if (devEnv("US_VM_RELOAD")) shellLoad_ = 1.0f;
            if (shellLoad_ > 0.001f) {
                reload = shellReload(R, ph >= 0.0f ? ph : 1.0f);
                if (ph < 0.0f) reload.parts.shellVisible = false;
                reload.away *= shellLoad_;
                reload.roll *= shellLoad_;
                reload.pitch *= shellLoad_;
                reload.shift = reload.shift * shellLoad_;
                reload.tilt *= shellLoad_;
            }
        } else if (ph >= 0.0f) {
            const bool needRack = p.dryReload && !boltAction(spec);
            const bool boltCatchSlap = (spec.category == WeaponCategory::Rifle && R.boltSide == 0) || w == WeaponId::Cv9k;
            reload = spec.category == WeaponCategory::Pistol ? pistolReload(R, ph, activeReloadDur, needRack)
                                                              : rifleReload(R, ph, needRack, boltCatchSlap);
        }
        rotZ += reload.roll;
        rotX += reload.pitch;
        rotY += reload.yaw;
        hand = hand + reload.shift;
        boltOff += reload.parts.boltOff;
    }
    // Long guns rest close to the eye and low; for reloads and bolt work they ease back out and up, to where the
    // choreography shows the hands on the magazine, shells or bolt.
    // The centred hold is too low for that: reloads bring the gun up and a little right, into the same place.
    const bool longGun = gun && spec.category != WeaponCategory::Pistol;
    Vec3 workOut = longGun ? Vec3{-0.03f, 0.045f, pull} : Vec3{};
    if (centred && gun) {
        Vec3 work = longGun ? Vec3{0.11f, -0.25f, 0.43f} : Vec3{0.12f, -0.21f, 0.46f};
#pragma warning(suppress : 4996)
        if (const char* f = devEnv("US_VM_WORK")) std::sscanf(f, "%f,%f,%f", &work.x, &work.y, &work.z); // dev: grip x,y,z
        workOut = work - restHand;
    }
    hand = hand + workOut * reload.tilt;

    float cycleT = gun && p.shootCooldown > 0.0f && spec.cycleTime > 0.0f ? 1.0f - clampf(p.shootCooldown / spec.cycleTime, 0.0f, 1.0f) : -1.0f;
    if (const char* f = devEnv("US_VM_CYCLE"); f && gun) cycleT = clampf(static_cast<float>(std::atof(f)), 0.0f, 1.0f); // dev
    if (cycleT >= 0.0f) {
        float t = cycleT;
        float show = 1.0f - raise;
        if (boltAction(spec) && show > 0.02f) {
            // After the shot the rifle drops and the bolt is worked, then it comes back up.
            float back;
            if (t < 0.18f) back = smooth01(t / 0.18f);
            else if (t < 0.45f) back = 1.0f;
            else if (t < 0.75f) back = 1.0f - smooth01((t - 0.45f) / 0.30f);
            else back = 0.0f;
            boltOff = -0.09f * back * show;
            float down = t < 0.14f ? smooth01(t / 0.14f) : (t < 0.80f ? 1.0f : 1.0f - smooth01((t - 0.80f) / 0.20f));
            down *= show;
            hand = hand + workOut * down;
            hand.y -= 0.03f * down;
            rotX -= 0.15f * down; // muzzle dips
            rotZ += 0.50f * down; // rolled onto its left side: the bolt faces the eye
            // The support hand reaches over and works the bolt.
            if (rig.hasBolt && reload.away <= 0.0f) {
                float reach = (t < 0.12f ? smooth01(t / 0.12f) : t < 0.78f ? 1.0f : 1.0f - smooth01((t - 0.78f) / 0.17f)) * show;
                reload.away = reach;
                reload.hand = moved(boltFrame(rig), at({0.0f, 0.0f, boltOff}));
                reload.open = 0.3f * std::sin(kPi * clampf(t / 0.12f, 0.0f, 1.0f));
            }
        } else if (spec.category == WeaponCategory::Shotgun) {
            float pump = std::sin(clampf((t - 0.25f) / 0.5f, 0.0f, 1.0f) * kPi);
            boltOff -= 0.08f * pump;
            leftTarget.z += boltOff;
            rotX += 0.10f * pump;
        }
    }
    // Reciprocating pistol slide (locks back on empty & stays locked until racked during dry reload!)
    // and rifle/SMG bolt carrier (locks back on bolt-hold-open guns when empty).
    if (spec.category == WeaponCategory::Pistol) {
        if (p.reloadLeft <= 0.0f) {
            const bool emptyLock = p.secondaryMag == 0;
            boltOff -= emptyLock ? 0.036f : (0.038f * slide_);
        }
    } else if ((spec.category == WeaponCategory::Rifle || spec.category == WeaponCategory::SMG) && !boltAction(spec)) {
        if (p.reloadLeft <= 0.0f) {
            const bool bhoGun = (spec.category == WeaponCategory::Rifle && rig.boltSide == 0) || w == WeaponId::Cv9k;
            const bool emptyLock = bhoGun && p.primaryMag == 0;
            boltOff -= emptyLock ? 0.052f : (0.052f * slide_);
        }
    }

    if (p.inspectTimer > 0.0f) {
        // Multi-stage 2.4 s tactical weapon inspection: raise & roll left to inspect receiver/finish,
        // pause smoothly, flip right to examine bolt/ejection port, then settle back to ready.
        float ph = 1.0f - clampf(p.inspectTimer / 2.4f, 0.0f, 1.0f);
        float env = smooth01(ph / 0.14f) * (1.0f - smooth01((ph - 0.86f) / 0.14f));
        float sideFlip = std::sin(clampf((ph - 0.10f) / 0.80f, 0.0f, 1.0f) * kTwoPi); // +1 left view, -1 right view
        float holdBias = 0.35f * env;
        rotY -= (0.72f * env + 0.38f * sideFlip);
        rotZ += (0.28f * holdBias + 0.56f * sideFlip);
        rotX += 0.16f * env - 0.12f * std::fabs(sideFlip);
        hand.x -= 0.065f * env + 0.025f * sideFlip;
        hand.y += 0.035f * env;
        hand.z += 0.055f * env;
    }
    // Dynamic Corner Slice weapon cant (auto-leans gun around corners) + subtle manual-lean tilt and mantle dip.
    float adsSliceRoll = 0.0f;
    {
        float sliceNow = firearm ? clampf(lerpf(p.prevCornerSlice, p.cornerSlice, fp.interp), -1.0f, 1.0f) : 0.0f;
        if (const char* f = devEnv("US_VM_SLICE"); f && firearm)
            sliceNow = clampf(static_cast<float>(std::atof(f)), -1.0f, 1.0f); // dev: preview corner slice (-1..+1)
        const float sliceMask = (1.0f - clampf(reload.tilt, 0.0f, 1.0f)) * (1.0f - smooth01(sprintBlend_)) *
                                (1.0f - smooth01(barrelTuck_)) * (p.inspectTimer > 0.0f ? 0.0f : 1.0f);
        const float slice = sliceNow * sliceMask;
        if (std::fabs(slice) > 0.003f) {
            // Hip-fire: crisp ~23 deg dynamic corner-slice cant + slight lateral tuck into the open lane.
            // ADS: pivot ~16 deg (~9 deg on ACOG) around the camera Z sight-axis after `at(hand)` so optics stay dead-center!
            rotZ -= 0.40f * slice * (1.0f - raise);
            hand.x += 0.026f * slice * (1.0f - raise);
            hand.y -= 0.010f * std::fabs(slice) * (1.0f - raise);
            const float adsCantMax = acog ? 0.16f : 0.28f;
            adsSliceRoll = -adsCantMax * slice * raise;
        }
        // Any remaining manual lean beyond the auto corner-slice adds a subtle wrist cant.
        const float leanNow = clampf(lerpf(p.prevLean, p.lean, fp.interp), -1.0f, 1.0f);
        const float extraLean = clampf(leanNow - slice * 0.56f, -1.0f, 1.0f);
        if (std::fabs(extraLean) > 0.005f) {
            rotZ -= 0.10f * extraLean * (1.0f - 0.55f * raise);
            hand.x += 0.016f * extraLean * (1.0f - 0.65f * raise);
        }
    }
    if (p.mantling) {
        float mt = std::sin(clampf(p.mantleT, 0.0f, 1.0f) * kPi);
        hand.y -= 0.15f * mt;
        hand.z -= 0.05f * mt;
        rotX -= 0.48f * mt;
        rotZ += 0.16f * mt;
    }
    if (knifeSwing_ > 0.0f) {
        if (knifeHeavy_) {
            // Heavy right-click combat stab: crisp pull-back then fast forward lunge/thrust.
            float ph = clampf(1.0f - knifeSwing_ / 0.42f, 0.0f, 1.0f);
            float thrust = ph < 0.22f ? -0.35f * std::sin((ph / 0.22f) * kPi)
                                      : std::sin(clampf((ph - 0.18f) / 0.82f, 0.0f, 1.0f) * kPi);
            hand.z += 0.21f * thrust;
            hand.x -= 0.065f * thrust;
            hand.y += 0.025f * thrust;
            rotX -= 0.22f * thrust;
            rotY -= 0.32f * thrust;
            rotZ += 0.42f * thrust;
        } else {
            // Quick left-click diagonal slash across the screen.
            float ph = clampf(1.0f - knifeSwing_ / 0.32f, 0.0f, 1.0f);
            float a = std::sin(ph * kPi);
            rotY -= 1.35f * a;
            rotX -= 0.38f * a;
            rotZ += 0.52f * a;
            hand.x -= 0.13f * a;
            hand.z += 0.10f * a;
        }
    }
    if (throwAnim_ > 0.0f) {
        float ph = 1.0f - throwAnim_ / 0.45f;
        hand.y += 0.10f * std::sin(ph * kPi) - 0.25f * ph * ph;
        hand.z += 0.15f * std::sin(ph * kPi);
        rotX -= 0.8f * std::sin(ph * kPi);
        grenadePinBlend_ = 0.0f;
    } else if (spec.category == WeaponCategory::Grenade) {
        const bool holdThrow = grenadeHoldL_ || grenadeHoldR_;
        grenadePinBlend_ += ((holdThrow ? 1.0f : 0.0f) - grenadePinBlend_) * (1.0f - std::exp(-dt * 14.0f));
        if (grenadePinBlend_ > 0.01f) {
            const bool under = !grenadeHoldL_ && grenadeHoldR_;
            hand.x += (under ? 0.012f : 0.036f) * grenadePinBlend_;
            hand.y += (under ? -0.055f : 0.052f) * grenadePinBlend_;
            hand.z -= (under ? 0.032f : 0.068f) * grenadePinBlend_;
            rotX += (under ? -0.35f : 0.42f) * grenadePinBlend_;
            rotZ -= 0.18f * grenadePinBlend_;
        }
    } else {
        grenadePinBlend_ = 0.0f;
    }

    // 1st-Person Tactile Gadget Animations: [K] Suppressor twist-on/off, [H] Road Flare strike & toss, [V] Ping hand signal!
    suppAnimT_ = std::max(0.0f, suppAnimT_ - dt);
    flareAnimT_ = std::max(0.0f, flareAnimT_ - dt);
    pingAnimT_ = std::max(0.0f, pingAnimT_ - dt);
    float suppSlide = 0.0f;
    bool drawHeldFlare = false;
    Vec3 heldFlareCam{};
    float heldFlarePitch = 0.0f;
    if (suppAnimT_ > 0.0f && gun && reload.away <= 0.01f) {
        const float ph = clampf(1.0f - suppAnimT_ / 0.52f, 0.0f, 1.0f);
        const float env = std::sin(ph * kPi);
        const float twist = std::sin(ph * 4.0f * kPi) * 0.06f * env;
        rotY -= 0.48f * env;
        rotZ += 0.50f * env + twist;
        rotX += 0.14f * env;
        hand.x -= 0.048f * env;
        hand.y += 0.024f * env;
        hand.z -= 0.025f * env;
        // Suppressor slides along muzzle threads while support hand reaches out to twist it tight!
        const float slideFrac = suppAnimAttach_ ? clampf(1.0f - ph * 1.45f, 0.0f, 1.0f) : clampf((ph - 0.25f) * 1.45f, 0.0f, 1.0f);
        suppSlide = slideFrac * 0.085f;
        reload.away = clampf(env * 1.35f, 0.0f, 1.0f);
        reload.hand.at = rig.muzzle + Vec3{0.0f, -0.01f, 0.06f + suppSlide * 0.6f};
        reload.hand.axis = {0.0f, 0.0f, 1.0f};
        reload.hand.radius = 0.026f;
        reload.hand.across = {1.0f, 0.0f, 0.0f};
        reload.hand.palm = {0.0f, 1.0f, 0.0f};
    } else if (flareAnimT_ > 0.0f && reload.away <= 0.01f) {
        const float ph = clampf(1.0f - flareAnimT_ / 0.55f, 0.0f, 1.0f);
        const float env = std::sin(ph * kPi);
        // Dip & shift weapon right so the left-hand burning road flare strikes cleanly across view!
        hand.x += 0.055f * env;
        hand.y -= 0.045f * env;
        rotZ -= 0.24f * env;
        rotY += 0.14f * env;
        const float swing = smooth01(ph / 0.55f);
        const float toss = smooth01((ph - 0.52f) / 0.42f);
        heldFlareCam = Vec3{lerpf(-0.24f, -0.07f, swing) + 0.04f * toss,
                            lerpf(-0.22f, -0.03f, std::sin(swing * kPi * 0.85f)) + 0.09f * toss,
                            lerpf(0.28f, 0.52f, swing) + 0.26f * toss};
        heldFlarePitch = lerpf(0.75f, -0.35f, swing) - 0.55f * toss;
        drawHeldFlare = (ph < 0.86f);
    } else if (pingAnimT_ > 0.0f && gun && reload.away <= 0.01f) {
        const float ph = clampf(1.0f - pingAnimT_ / 0.38f, 0.0f, 1.0f);
        const float env = std::sin(ph * kPi);
        hand.x += 0.022f * env;
        rotZ -= 0.09f * env;
        reload.away = env * 0.85f;
        reload.hand.at = foreHold + Vec3{-0.09f, 0.08f, 0.10f};
        reload.hand.axis = {0.0f, 0.0f, 1.0f};
        reload.hand.radius = 0.020f;
        reload.hand.across = {1.0f, 0.0f, 0.0f};
        reload.hand.palm = {0.0f, -1.0f, 0.0f};
        reload.open = 0.65f * env;
    }

    // Grip goes to `hand`; recoil, reload tilts and sway pivot at the wrist rather than the model origin.
    // When ADS corner-slicing, roll around the camera Z sight-axis (0, 0, z) so the reticle/eyepiece stays dead-center!
    const float drawScale = lerpf(baseVmScale, aimVmScale, raise) * weaponCalibration(w).scale;
    Mat4 gunM = at(rig.grip * -1.0f) * Mat4::scale(drawScale, drawScale, drawScale) * Mat4::rotationZ(rotZ) * Mat4::rotationX(rotX) *
                Mat4::rotationY(rotY) * at(hand);
    if (std::fabs(adsSliceRoll) > 1e-4f) gunM = gunM * Mat4::rotationZ(adsSliceRoll);
    float sh = useShadowMap_ ? 1.0f : (dynamicShadow(camPos_) * 0.8f + 0.2f);
    Mat4 gunWorld = gunM * camWorld_;
    // Delayed bolt-action sniper casing ejection: pops out of rig.eject when the bolt actually opens!
    if (sniperBoltPending_ && boltAction(spec) && cycleT >= 0.26f) {
        sniperBoltPending_ = false;
        int n = ++fxCounter_;
        Vec3 fwd = anglesToDir(yaw, pitch);
        Vec3 right{std::cos(yaw), 0.0f, -std::sin(yaw)};
        Vec3 up = normalize(cross(fwd, right));
        TransientVfx shell;
        shell.kind = 5;
        shell.a = xform(rig.eject, gunWorld);
        shell.v = right * (1.4f + hashf(n, 1) * 0.7f) + up * (1.3f + hashf(n, 2) * 0.6f) - fwd * 0.25f + p.vel;
        shell.spin = 10.0f + hashf(n, 3) * 12.0f;
        shell.maxTtl = shell.ttl = 2.6f;
        vfx_.push_back(shell);
    }
    WeaponPose wpose = reload.parts;
    wpose.boltOff = boltOff;
    // Aimed through the ACOG: where its eyepiece is on screen (camera space: x right, y up, z forward). The gun draws
    // nothing inside it - the zoomed world shows through - the HUD adds the reticle and the post pass blurs the view
    // outside it.
    bool lensClipOn = false;
    if (acog && scopeBlend_ > 0.5f && lensCb_ && vmFov_ > 0.0f && !devEnv("US_VM_LOOK")) {
        float lr = 0.0f;
        if (const WeaponAsset* a = models_.weapon(w, p.team))
            for (const WeaponAsset::Lens& L : a->lenses)
                if (L.facing < 0.0f) lr = L.r;
        const Vec3 e = xform(rig.scopeEye, gunM);
        if (lr > 0.0f && e.z > 0.005f) {
            const float th = std::tan(vmFov_ * 0.5f), W = float(sceneW_), H = float(sceneH_); // scene pixels (the lens clip)
            lensPx_[0] = W * 0.5f + (e.x / e.z) / (th * W / H) * W * 0.5f;
            lensPx_[1] = H * 0.5f - (e.y / e.z) / th * H * 0.5f;
            lensPx_[2] = 0.94f * lr * drawScale / e.z / th * H * 0.5f; // just inside the glass: its rim stays dark
            lensOn_ = true;
            lensBlur_ = smooth01((scopeBlend_ - 0.55f) / 0.3f);
            const float lc[4] = {lensPx_[0], lensPx_[1], lensPx_[2], 1.0f};
            D3D11_MAPPED_SUBRESOURCE ms;
            if (SUCCEEDED(ctx_->Map(lensCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
                std::memcpy(ms.pData, lc, sizeof(lc));
                ctx_->Unmap(lensCb_, 0);
                ctx_->PSSetConstantBuffers(4, 1, &lensCb_);
                lensClipOn = true;
            }
        }
    }
    drawWeaponModel(w, gunWorld, isToonLevel() ? 0.25f : sh, true, wpose, p.team, p.weaponSkin[static_cast<int>(w)],
                    optLayout.active);
    // Lingering hot-barrel heat/smoke wisps curling lazily upward off the muzzle after sustained fire!
    if (barrelHeat_ > 0.0f) {
        barrelHeat_ = std::max(0.0f, barrelHeat_ - fp.dt * 0.16f);
        barrelSmokeCd_ -= fp.dt;
        if (barrelHeat_ > 0.14f && barrelSmokeCd_ <= 0.0f && fxReady() &&
            (spec.slot == WeaponSlot::Primary || spec.slot == WeaponSlot::Secondary)) {
            barrelSmokeCd_ = lerpf(0.11f, 0.045f, barrelHeat_);
            const Vec3 mWorld = xform(rig.muzzle + Vec3{0.0f, 0.012f, 0.04f}, gunWorld);
            Particle wisp;
            wisp.pos = mWorld;
            wisp.vel = Vec3{(fxRand() - 0.5f) * 0.08f, 0.24f + fxRand() * 0.12f, (fxRand() - 0.5f) * 0.08f} + p.vel * 0.25f;
            wisp.color = {0.72f, 0.76f, 0.82f};
            wisp.alpha = 0.10f + 0.22f * barrelHeat_;
            wisp.size = 0.024f;
            wisp.grow = 0.11f;
            wisp.drag = 1.8f;
            wisp.gravity = -0.22f;
            wisp.rot = fxRand() * kTwoPi;
            wisp.rotVel = (fxRand() - 0.5f) * 1.2f;
            wisp.life = wisp.maxLife = 0.75f + fxRand() * 0.45f;
            wisp.fadeIn = 0.14f;
            wisp.tile = TileSmoke;
            particles_.emit(wisp);
        }
    }
    if (nearMissT_ > 0.0f) nearMissT_ = std::max(0.0f, nearMissT_ - fp.dt);
    (void)lensClipOn; // stays bound for the arms too (render() unbinds it after the viewmodel)

    // Arms: the player's own character - its arms, sleeves, skin and gloves - holding the weapon (hands turned to the
    // grip, fingers closed round it). Without a hand skeleton, simple drawn sleeves and gloves stand in.
    bool twoHanded = rig.twoHanded && spec.category != WeaponCategory::Melee && spec.category != WeaponCategory::Grenade;
    bool armsDrawn = false;
    {
        ViewArmsInput va;
        va.gun = gunM;
        va.gripR = rig.grip;
        // A grenade sits on top of the fist (thumb on the lever); a knife sits squarely in the fist behind the crossguard.
        if (spec.category == WeaponCategory::Grenade) va.gripR = rig.grip + Vec3{0.0f, -0.035f, -0.01f};
        else if (spec.category == WeaponCategory::Melee) va.gripR = rig.grip + Vec3{0.0f, -0.024f, -0.026f};
        const float aimScaleRatio = baseVmScale > 1e-4f ? (drawScale / baseVmScale) : 1.0f;
        va.holdL = leftTarget;
        va.holdRestL = foreHold;
        va.holdRadius = attachHoldRadius * aimScaleRatio;
        va.holdVertical = rig.hasForegrip || attachVertGrip;
        va.holdAxis = attachHoldAxis;
        va.leftOnGun = twoHanded || spec.category == WeaponCategory::Pistol; // pistols are fired with both hands
        va.trigger = gun;
        va.hold = spec.category == WeaponCategory::Pistol    ? ViewArmsInput::Pistol
                  : spec.category == WeaponCategory::SMG     ? ViewArmsInput::Smg
                  : spec.category == WeaponCategory::Sniper  ? ViewArmsInput::Sniper
                  : spec.category == WeaponCategory::Melee   ? ViewArmsInput::Knife
                  : spec.category == WeaponCategory::Grenade ? ViewArmsInput::OneHand
                  : spec.category == WeaponCategory::Bomb    ? ViewArmsInput::Bomb
                                                             : ViewArmsInput::Rifle;
        va.gripRadius = (spec.category == WeaponCategory::Grenade ? 0.030f : spec.category == WeaponCategory::Melee ? 0.019f : 0.016f) * aimScaleRatio;
        va.aim = raise;
        if (reload.away > 0.0f) {
            va.leftAway = reload.away;
            va.awayAt = reload.hand.at;
            va.awayAxis = reload.hand.axis;
            va.awayRadius = reload.hand.radius;
            va.awayAcross = reload.hand.across;
            va.awayPalm = reload.hand.palm;
            va.leftOpen = reload.open;
        }
        // Gloved arms with real fingers (ModelLibrary::addViewArms) when they were built, else the character's own;
        // a robot always shows its own.
        const int vs = viewArmsSlot_[p.team == Team::T ? 0 : 1];
        const bool own = devEnv("US_VM_OWNARMS") || models_.characterOwnViewArms(charSlot(p));
        const int armsSlot = (vs >= 0 && models_.hasCharacter(vs) && !own) ? vs : charSlot(p);
        if (models_.poseViewArms(armsSlot, va, viewArms_)) {
            boneMask_ = viewArms_.mask;
            activeMod_ = frameMod_[p.team == Team::T ? 0 : 1];
            activeModSlot_ = armsSlot;
            setMaterial({0.08f, 12.0f, 0.0f, isToonLevel() ? 0.78f : 1.3f});
            drawModelParts(*viewArms_.parts, viewArms_.toCamera * camWorld_, viewArms_.bones, viewArms_.boneCount,
                           isToonLevel() ? 0.28f : sh, p.team == Team::T ? 0 : 1);
            activeMod_ = nullptr;
            activeModSlot_ = -1;
            boneMask_ = nullptr;
            resetMaterial();
            armsDrawn = true;
            if (devEnv("US_ARMS_DEBUG")) { // dev: red = what each hand holds, blue = wrist, green = knuckles
                ctx_->ClearDepthStencilView(dsv_, D3D11_CLEAR_DEPTH, 1.0f, 0);
                for (int s2 = 0; s2 < 2; ++s2) {
                    drawMesh(sphere_, Mat4::scale(0.008f, 0.008f, 0.008f) * at(viewArms_.hold[s2]) * camWorld_, {1, 0, 0}, 1.0f, true);
                    drawMesh(sphere_, Mat4::scale(0.008f, 0.008f, 0.008f) * at(viewArms_.wrist[s2]) * camWorld_, {0, 0, 1}, 1.0f, true);
                    drawMesh(sphere_, Mat4::scale(0.008f, 0.008f, 0.008f) * at(viewArms_.knuckles[s2]) * camWorld_, {0, 1, 0}, 1.0f, true);
                }
            }
        }
    }
    if (!armsDrawn) {
        Outfit o = outfitFor(p.team);
        Material cloth = matFor(wm::Mt::Cloth);
        cloth.ambient = 1.4f;
        Material glove = matFor(wm::Mt::Rubber);
        glove.ambient = 1.4f;
        glove.spec = 0.08f;
        auto armTo = [&](const Vec3& handPos, const Vec3& elbowOff, bool left) {
            Vec3 elbow = handPos + elbowOff;
            Vec3 shoulder = elbow + Vec3{left ? -0.06f : 0.08f, -0.14f, -0.22f};
            setMaterial(cloth);
            drawMesh(cyl_, segment(shoulder, elbow, 0.10f, 0.10f) * camWorld_, testTint(o.shirt), 1.0f, false, TexWhite, sh);
            drawMesh(sphere_, Mat4::scale(0.05f, 0.05f, 0.05f) * at(elbow) * camWorld_, testTint(o.shirt), 1.0f, false, TexWhite, sh);
            Vec3 wrist = handPos + normalize(elbow - handPos) * 0.06f;
            drawMesh(cyl_, segment(elbow, wrist, 0.088f, 0.088f) * camWorld_, testTint(o.shirt), 1.0f, false, TexWhite, sh);
            drawMesh(cyl_, segment(wrist + normalize(elbow - wrist) * 0.03f, wrist, 0.094f, 0.094f) * camWorld_, testTint(o.accent), 1.0f,
                     false, TexWhite, sh);
            setMaterial(glove);
            Vec3 dir = normalize(handPos - elbow);
            drawMesh(rbox_, Mat4::scale(0.052f, 0.06f, 0.09f) * orientTo(dir) * at(handPos) * camWorld_, testTint(o.gloves), 1.0f, false,
                     TexWhite, sh);
            drawMesh(rbox_, Mat4::scale(0.022f, 0.022f, 0.05f) * orientTo(dir) * at(handPos + Vec3{left ? 0.025f : -0.025f, 0.02f, 0.02f}) * camWorld_,
                     testTint(o.gloves), 1.0f, false, TexWhite, sh);
        };
        Vec3 rHand = xform(rig.grip, gunM);
        armTo(rHand, {0.07f, -0.11f, -0.13f}, false);
        if (twoHanded) {
            Vec3 lHand = xform(lerpv(leftTarget, reload.hand.at, reload.away), gunM);
            armTo(lHand, {-0.10f, -0.12f, -0.14f}, true);
        }
        resetMaterial();
    }

    if (gun) {
        const bool showSupp = p.isSuppressed() || (suppAnimT_ > 0.0f && !suppAnimAttach_);
        drawWeaponAttachments(w, gunWorld, p.activeAttachments(), p.team, showSupp, suppSlide, &wpose, true, false);
    }

    if (drawHeldFlare) {
        // 3D burning crimson Road Flare held in left hand during [H] strike & toss!
        const Mat4 fm = Mat4::rotationZ(0.28f) * Mat4::rotationX(heldFlarePitch) * at(heldFlareCam) * camWorld_;
        setMaterial({0.08f, 10.0f, 0.04f, 1.0f});
        drawMesh(cyl_, Mat4::scale(0.028f, 0.028f, 0.19f) * fm, {0.72f, 0.12f, 0.10f}, 1.0f, false, TexWhite, 1.0f);
        drawMesh(cyl_, Mat4::scale(0.032f, 0.032f, 0.032f) * at({0.0f, 0.0f, -0.08f}) * fm, {0.10f, 0.10f, 0.11f}, 1.0f, false, TexDevMetal, 1.0f);
        resetMaterial();
        float bfF[4] = {0, 0, 0, 0};
        ctx_->OMSetBlendState(bsAdd_, bfF, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
        const float pulse = 0.85f + 0.25f * std::sin(fp.time * 55.0f);
        unlitGain_ = 11.0f * pulse;
        drawMesh(sphere_, Mat4::scale(0.015f, 0.015f, 0.022f) * at({0.0f, 0.0f, 0.100f}) * fm, {1.0f, 0.78f, 0.62f}, 0.98f, true);
        // Starburst magnesium sparks shooting off the flare head (organic flame instead of a hard ball)
        for (int spk = 0; spk < 4; ++spk) {
            const float ang = fp.time * 18.0f + spk * (kPi * 0.25f);
            drawMesh(sphere_,
                     Mat4::scale(0.0045f, 0.036f * pulse, 0.006f) * Mat4::rotationZ(ang) * at({0.0f, 0.0f, 0.104f}) * fm,
                     {1.0f, 0.26f, 0.16f}, 0.72f, true);
        }
        unlitGain_ = 2.6f * pulse;
        drawMesh(sphere_, Mat4::scale(0.034f, 0.034f, 0.034f) * at({0.0f, 0.0f, 0.102f}) * fm, {1.0f, 0.14f, 0.10f}, 0.18f, true);
        unlitGain_ = 1.6f;
        ctx_->OMSetDepthStencilState(dssDefault_, 0);
        ctx_->OMSetBlendState(bsOpaque_, bfF, 0xFFFFFFFF);
    }

    if (muzzleFlash_ > 0.0f && gun && !attachmentHidesFlash(p.activeAttachments()) && !p.isSuppressed()) {
        Vec3 tip = rig.muzzle + Vec3{0, 0, 0.03f};
        float bf[4] = {0, 0, 0, 0};
        ctx_->OMSetBlendState(bsAlpha_, bf, 0xFFFFFFFF);
        float spin = fp.time * 40.0f;
        for (int i = 0; i < 3; ++i) {
            Mat4 petal = Mat4::scale(0.012f, 0.07f, 0.02f) * Mat4::rotationZ(spin + i * kPi / 3.0f) * at(tip) * gunWorld;
            drawMesh(sphere_, petal, {1.0f, 0.8f, 0.4f}, 0.85f, true);
        }
        drawMesh(sphere_, Mat4::scale(0.03f, 0.03f, 0.075f) * at(tip + Vec3{0, 0, 0.03f}) * gunWorld, {1.0f, 0.92f, 0.6f}, 0.95f, true);
        ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
    }
}

void Renderer::drawWeaponAttachments(WeaponId w, const Mat4& gunWorld, const WeaponAttachments& att, Team team,
                                     bool suppressedOverride, float suppSlide, const WeaponPose* pose, bool viewmodel,
                                     bool studioPreview) {
    const WeaponSpec& spec = getWeaponSpec(w);
    if (spec.magSize <= 0 || spec.category == WeaponCategory::Grenade || spec.category == WeaponCategory::Bomb) return;
    const wm::Rig& rig = weaponRig(w, team);
    const bool pistol = spec.category == WeaponCategory::Pistol;
    const bool pbr = psWeapon_ && skinCb_ && charCb_ && psChar_ && !depthOnly_ && !shadowPass_;
    const float wpnAmb = isToonLevel() ? (viewmodel ? 0.34f : 0.42f) : (viewmodel ? 0.96f : 1.0f);
    const Material factory{gunReflections_ ? (viewmodel ? 0.22f : 0.16f) : 0.0f, viewmodel ? 28.0f : 20.0f,
                           gunReflections_ ? 0.03f : 0.0f, wpnAmb};

    auto drawGltfAttach = [&](AttachModelId id, const Mat4& localToGun, const Vec3* glassTint = nullptr,
                              float glassAlpha = -1.0f) -> bool {
        const WeaponAsset* asset = models_.attachment(id);
        if (!asset || !asset->ok) return false;
        const Mat4 m = localToGun * gunWorld;
        setMaterial(factory);
        wrapAsset_ = asset;
        if (!pbr) {
            drawModelParts(asset->parts, m, nullptr, 0, 1.0f);
        } else {
            partPs_ = psWeapon_;
            ctx_->PSSetShader(psWeapon_, nullptr, 0);
            setSkinSpace(m, 0);
            drawModelParts(asset->parts, m, nullptr, 0, 1.0f);
            partPs_ = nullptr;
            ctx_->PSSetShader(ps_, nullptr, 0);
        }
        resetMaterial();
        if (!asset->lenses.empty()) drawLensGlass(*asset, m, 1.0f, viewmodel, glassTint, glassAlpha, studioPreview);
        return true;
    };

    // 1. MUZZLE DEVICE (Compensator / 3-Prong Flash Hider / Quick-Attach Fluted Cordura Suppressor)
    const uint8_t effMuzzle = (suppressedOverride && !spec.silenced) ? 3u : att.muzzle;
    if (effMuzzle >= 1 && effMuzzle <= 3 && !(effMuzzle == 3 && spec.silenced)) {
        const float ms = pistol ? (effMuzzle == 3 ? 0.78f : 0.84f) : 1.0f;
        const Vec3 mPos = rig.muzzle + Vec3{0.0f, 0.0f, effMuzzle == 3 ? suppSlide : 0.0f};
        const Mat4 mXform = Mat4::scale(ms, ms, ms) * at(mPos);
        const AttachModelId aid = effMuzzle == 1 ? (w == WeaponId::Cv9k ? AttachModelId::Cv9kComp : AttachModelId::MuzzleComp)
                                : effMuzzle == 2 ? AttachModelId::MuzzleFlash
                                                 : AttachModelId::MuzzleSupp;
        drawGltfAttach(aid, mXform);
    }

    // 2. UNDERBARREL & TACTICAL RAIL (Vertical Grip / Angled AFG-2 / LUMO-1000 Light or PEQ-15 / Combined Grip + Tactical)
    if (!pistol && att.underbarrel >= 1 && att.underbarrel < kUnderAttachCount) {
        const Vec3 fallbackBase = rig.hasHold ? rig.hold : rig.fore;
        const float rH = rig.hasHold ? std::max(0.018f, rig.holdRadius) : 0.024f;
        if (!rig.hasForegrip && (att.underbarrel == 1 || att.underbarrel == 4)) {
            const Vec3 uPos = rig.hasUnderMount ? rig.underMount : (fallbackBase + Vec3{0.0f, -rH, 0.0f});
            if (w == WeaponId::Cv9k) {
                drawGltfAttach(AttachModelId::Cv9kForegrip, at(uPos));
            } else {
                drawGltfAttach(AttachModelId::UnderVGrip, at(uPos + Vec3{0.0f, 0.002f, 0.0f}));
            }
        } else if (!rig.hasForegrip && att.underbarrel == 2) {
            const Vec3 uPos = rig.hasUnderMount ? rig.underMount : (fallbackBase + Vec3{0.0f, -rH, 0.010f});
            drawGltfAttach(AttachModelId::UnderAfg, at(uPos + Vec3{0.0f, 0.002f, 0.008f}));
        }
        if (att.underbarrel == 3 || att.underbarrel == 4) {
            if (w == WeaponId::Cv9k) {
                // Exact SOCKET_Light (-0.0155 left, +0.0150 up, +0.3060 fwd in D3D11 gun space): mounts LUMO-1000 + top-rail TapeSwitch!
                const Mat4 lLocal = at(Vec3{-0.0155f, 0.0150f, 0.3060f});
                const Vec3 lumoGlassTint{0.78f, 0.88f, 0.98f};
                if (drawGltfAttach(AttachModelId::Cv9kLightLumo, lLocal, &lumoGlassTint, 0.22f)) {
                    const float prevUnlit = unlitGain_;
                    unlitGain_ = 3.2f;
                    drawMesh(sphere_, Mat4::scale(0.0048f, 0.0048f, 0.0024f) * at({-0.0235f, -0.0010f, 0.0425f}) * lLocal * gunWorld,
                             {0.96f, 0.98f, 1.0f}, 1.0f, true);
                    unlitGain_ = prevUnlit;
                }
            } else {
                const Vec3 sPos = rig.hasSideMount ? rig.sideMount : (fallbackBase + Vec3{rH, 0.004f, 0.032f});
                const Mat4 pLocal = at(sPos + Vec3{-0.002f, 0.0f, 0.0f});
                if (drawGltfAttach(AttachModelId::UnderPeq15, pLocal)) {
                    // Crisp subtle glowing emerald visible laser emitter crystal inside PEQ-15 upper lens bezel!
                    const float prevUnlit = unlitGain_;
                    unlitGain_ = 4.2f;
                    drawMesh(sphere_, Mat4::scale(0.0038f, 0.0038f, 0.0026f) * at({0.019f, 0.0065f, 0.0522f}) * pLocal * gunWorld,
                             {0.16f, 1.0f, 0.42f}, 1.0f, true);
                    unlitGain_ = prevUnlit;
                }
            }
        }
    }

    // 3. MAGAZINE ACCESSORY (Ranger Quick-Pull Fast Mag / CNC Extended Magazine Basepad)
    if (att.magazine >= 1 && att.magazine <= 2 && !spec.shellReload && (!pose || pose->magVisible)) {
        const Vec3 mBase = rig.hasMag ? rig.magBase : (rig.mag + Vec3{0.0f, -0.05f, 0.0f});
        const Vec3 upAxis = rig.hasMag && length(rig.magBaseAxis) > 0.1f
                                ? normalize(rig.magBaseAxis)
                                : (rig.hasMag && length(rig.magAxis) > 0.1f ? normalize(rig.magAxis) : Vec3{0.0f, 1.0f, 0.0f});
        // Orthonormal basis where local +Y = upAxis (into mag body), local +X = right, local +Z = forward tangent!
        const Vec3 fwdAxis = normalize(Vec3{0.0f, -upAxis.z, upAxis.y});
        Mat4 rotBasis = Mat4::identity();
        rotBasis.m[0][0] = 1.0f; rotBasis.m[0][1] = 0.0f;      rotBasis.m[0][2] = 0.0f;
        rotBasis.m[1][0] = 0.0f; rotBasis.m[1][1] = upAxis.y;  rotBasis.m[1][2] = upAxis.z;
        rotBasis.m[2][0] = 0.0f; rotBasis.m[2][1] = fwdAxis.y; rotBasis.m[2][2] = fwdAxis.z;
        const float mw = rig.hasMag ? rig.magBaseWidth : (pistol ? 0.025f : 0.026f);
        const float md = rig.hasMag ? rig.magBaseDepth : (pistol ? 0.038f : 0.056f);
        const float sx = clampf(mw / 0.026f, 0.72f, 1.45f);
        const float sz = clampf(md / 0.056f, 0.56f, 1.35f);
        const float sy = pistol ? 0.76f : 1.0f;
        const Mat4 magAnim = pose ? pose->mag : Mat4::identity();
        const Mat4 magXform = Mat4::scale(sx, sy, sz) * rotBasis * at(mBase + upAxis * 0.002f) * magAnim;
        drawGltfAttach(att.magazine == 1 ? AttachModelId::MagFast : AttachModelId::MagExt, magXform);
    }

    // 4. OPTIC / SMALL SIGHTS RAIL ACCESSORY (Micro RMR / Mini T-2 / ACRO P-2 / Compact SRO / Holo EXPS3 / 2.5x Magnifier)
    const AttachedOpticLayout opt = resolveAttachedOptic(w, spec, rig, att);
    if (opt.active) {
        if (drawGltfAttach(opt.modelId, opt.localToGun, &opt.glassTint, opt.glassAlpha) && opt.isSmallSight) {
            const bool redDot = gunUsesRedDot(w);
            if (viewmodel && !studioPreview) {
                // Live first-person parallax-free collimated dot (or EXPS3 holographic ring-dot!) inside the tinted glass
                wm::Rig optRig = rig;
                optRig.dot = true;
                optRig.holo = opt.isHolo;
                optRig.ironRear = opt.lensRear;
                optRig.ironFront = opt.lensFront;
                optRig.dotRadius = opt.apertureR;
                drawGreenDot(optRig, gunWorld, redDot, 0.62f);
            } else if (studioPreview) {
                // Gunsmith turntable preview dot gleaming gently inside the realistic tinted glass lens!
                const Vec3 dotRgb = redDot ? Vec3{1.0f, 0.14f, 0.10f} : Vec3{0.18f, 1.0f, 0.34f};
                const float prevUnlit = unlitGain_;
                unlitGain_ = 4.2f;
                drawMesh(sphere_, Mat4::scale(0.0019f, 0.0019f, 0.0012f) * at(opt.studioDotLocal) * opt.localToGun * gunWorld,
                         dotRgb, 1.0f, true);
                unlitGain_ = prevUnlit;
            }
        }
    }
    resetMaterial();
}

void Renderer::renderShadowMap(const GameState& s, const FrameParams& fp, int viewerId, bool firstPerson) {
    spotShadowReady_ = false;
    if (!shadowMapReady_ || shadowSize_ <= 0 || shadowQuality_ <= 0) return;
    Vec3 fwd = anglesToDir(std::atan2(camWorld_.m[2][0], camWorld_.m[2][2]), 0.0f);
    Vec3 up = std::fabs(sunDir_.y) > 0.95f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};

    auto buildCascade = [&](float ahead, float extent) {
        Vec3 center = camPos_ + fwd * ahead;
        center.y = std::max(0.5f, camPos_.y - 0.5f);
        Mat4 lv = Mat4::lookAtLH(center + sunDir_ * 95.0f, center, up);
        Mat4 lp = Mat4::orthographicLH(extent, extent, 1.0f, 220.0f);
        Mat4 m = lv * lp;
        // Snap to whole texels so shadow edges never crawl as the camera moves.
        Vec3 o = xform({0, 0, 0}, m);
        float texel = 2.0f / static_cast<float>(shadowSize_);
        float ox = std::round(o.x / texel) * texel - o.x;
        float oy = std::round(o.y / texel) * texel - o.y;
        return m * Mat4::translation(ox, oy, 0.0f);
    };

    lightViewProj_ = buildCascade(6.5f, shadowQuality_ >= 3 ? 24.0f : 22.0f);
    lightViewProjFar_ = buildCascade(22.0f, shadowQuality_ >= 3 ? 112.0f : 96.0f);

    Mat4 savedVp = viewProj_;
    useShadowMap_ = false;
    ID3D11ShaderResourceView* nullSrv = nullptr;
    ctx_->PSSetShaderResources(1, 1, &nullSrv);
    ctx_->PSSetShaderResources(12, 1, &nullSrv);
    ctx_->OMSetRenderTargets(0, nullptr, shadowDsv_);
    ctx_->ClearDepthStencilView(shadowDsv_, D3D11_CLEAR_DEPTH, 1.0f, 0);
    ctx_->RSSetState(rsShadow_);
    ctx_->PSSetShader(nullptr, nullptr, 0);

    const Mat4 cascades[2] = {lightViewProj_, lightViewProjFar_};
    for (int c = 0; c < 2; ++c) {
        D3D11_VIEWPORT vp{static_cast<float>(c * shadowSize_), 0.0f, float(shadowSize_), float(shadowSize_), 0.0f, 1.0f};
        ctx_->RSSetViewports(1, &vp);
        viewProj_ = cascades[c];
        // Render static world, props, trees/cars/buildings, doors, all players (including local player shadow!), and entities.
        depthOnly_ = true;
        shadowPass_ = true;
        drawWorld();
        depthOnly_ = false;
        drawPlayers(s, fp, viewerId, false);
        drawEntities(s, fp.time);
        shadowPass_ = false;
        alphaDraws_.clear();
    }

    // Dedicated real-time perspective shadow map for the active tactical weapon flashlight (zero wall/pillar light bleed!).
    if (spotActive_ && spotShadowDsv_ && spotShadowSrv_ && !isToonLevel()) {
        Vec3 sUp = std::fabs(spotDir_.y) > 0.92f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
        Mat4 sv = Mat4::lookAtLH(spotPos_, spotPos_ + spotDir_, sUp);
        Mat4 sp = Mat4::perspectiveLH(54.0f * kPi / 180.0f, 1.0f, 0.22f, 36.0f);
        spotViewProj_ = sv * sp;
        ctx_->OMSetRenderTargets(0, nullptr, spotShadowDsv_);
        ctx_->ClearDepthStencilView(spotShadowDsv_, D3D11_CLEAR_DEPTH, 1.0f, 0);
        D3D11_VIEWPORT svp{0.0f, 0.0f, float(spotShadowSize_), float(spotShadowSize_), 0.0f, 1.0f};
        ctx_->RSSetViewports(1, &svp);
        viewProj_ = spotViewProj_;
        depthOnly_ = true;
        shadowPass_ = true;
        drawWorld();
        depthOnly_ = false;
        drawPlayers(s, fp, viewerId, firstPerson);
        drawEntities(s, fp.time);
        shadowPass_ = false;
        alphaDraws_.clear();
        spotShadowReady_ = true;
    }

    ctx_->PSSetShader(ps_, nullptr, 0);
    ctx_->RSSetState(rs_);
    viewProj_ = savedVp;
}

void Renderer::render(const FrameParams& fp) {
    if (!device_ || !d2dRt_) return;
    lastDrawCalls_ = drawCalls_;
    drawCalls_ = 0;
    if (fp.dt > 0.0f && fp.dt < 0.25f) {
        frameMsHist_[frameMsHead_] = fp.dt * 1000.0f;
        frameMsHead_ = (frameMsHead_ + 1) % kPerfHist;
        if (frameMsCount_ < kPerfHist) ++frameMsCount_;
    }
    clickTargets_.clear();
    frameMod_[0] = fp.modLoadout[0];
    frameMod_[1] = fp.modLoadout[1];
    // The scene's resolution (pause menu: automatic or a fixed percentage; dev US_RENDER_SCALE=<percent>) and vsync.
    static const bool devNoVsync = devEnv("US_NOVSYNC") != nullptr;
    vsync_ = (!fp.settings || fp.settings->vsync) && !devNoVsync;
    if (fp.settings) {
        applyGraphicsSettings(*fp.settings);
        gunReflections_ = fp.settings->gunReflections;
        realismFx_ = fp.settings->realismFx;
        playerContrast_ = fp.settings->playerContrast;
        std::copy(std::begin(fp.settings->dotColor), std::end(fp.settings->dotColor), std::begin(dotColor_));
    }
    {
        float want = autoScale_;
        if (fp.settings && fp.settings->renderScale > 0) want = fp.settings->renderScale / 100.0f;
        if (const char* rs = devEnv("US_RENDER_SCALE")) want = static_cast<float>(std::atof(rs)) / 100.0f;
        applySceneScale(want);
    }
    float dt = fp.dt;
    updateDoors(fp.mode == ScreenMode::Playing ? fp.state : nullptr, dt);
    viewKick_ *= std::exp(-dt * 12.0f);
    muzzleFlash_ = std::max(0.0f, muzzleFlash_ - dt);
    hurtFlash_ = std::max(0.0f, hurtFlash_ - dt * 1.6f);
    postShock_ = std::max(0.0f, postShock_ - dt * 2.4f);
    hitMarkerT_ = std::max(0.0f, hitMarkerT_ - dt);
    killToastT_ = std::max(0.0f, killToastT_ - dt);
    if (!medalQueue_.empty()) {
        medalQueue_.front().ttl -= dt;
        if (medalQueue_.front().ttl <= 0.0f) medalQueue_.erase(medalQueue_.begin());
    }
    pickupToastT_ = std::max(0.0f, pickupToastT_ - dt);
    for (auto& da : dmgArcs_) da.ttl -= dt;
    dmgArcs_.erase(std::remove_if(dmgArcs_.begin(), dmgArcs_.end(), [](const DamageArc& d) { return d.ttl <= 0.0f; }), dmgArcs_.end());
    for (auto& cb : compassBlips_) cb.ttl -= dt;
    compassBlips_.erase(std::remove_if(compassBlips_.begin(), compassBlips_.end(), [](const CompassBlip& b) { return b.ttl <= 0.0f; }), compassBlips_.end());

    ID3D11RenderTargetView* rtv = msaaRtv_ ? msaaRtv_ : hdrRtv_;
    float clear[4] = {0.70f, 0.76f, 0.84f, 1.0f};
    D3D11_VIEWPORT vp{0, 0, float(sceneW_), float(sceneH_), 0, 1};
    ctx_->RSSetState(rs_);
    ctx_->IASetInputLayout(layout_);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(vs_, nullptr, 0);
    ctx_->PSSetShader(ps_, nullptr, 0);
    ctx_->VSSetConstantBuffers(0, 1, &cb_);
    if (boneCb_) ctx_->VSSetConstantBuffers(1, 1, &boneCb_);
    ctx_->PSSetConstantBuffers(0, 1, &cb_);
    ctx_->PSSetSamplers(0, 1, &sampler_);
    if (shadowSampler_) ctx_->PSSetSamplers(1, 1, &shadowSampler_);
    if (linearClamp_) ctx_->PSSetSamplers(2, 1, &linearClamp_);
    float bf[4] = {0, 0, 0, 0};
    ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
    ctx_->OMSetDepthStencilState(dssDefault_, 0);
    taaJitterActive_ = false;
    if (fp.mode == ScreenMode::Editor && fp.editor) {
        renderEditorScene(fp);
        return;
    }
    if (fp.mode == ScreenMode::Characters && fp.creator) {
        renderCreatorScene(fp);
        return;
    }
    if (fp.mode == ScreenMode::Operators && fp.operators) {
        renderOperatorScene(fp);
        return;
    }
    if (fp.mode == ScreenMode::Loadout) {
        renderLoadoutScene(fp);
        return;
    }
    if ((fp.mode == ScreenMode::MainMenu || fp.mode == ScreenMode::Multiplayer) && fp.settings) {
        renderMenuScene(fp);
        return;
    }
    if (fp.mode == ScreenMode::Playing && fp.state && fp.state->phase == Phase::MatchOver && !fp.state->killcam.active) {
        renderPodiumScene(fp, *fp.state);
        return;
    }

    const GameState* s = fp.state;
    GameState replayState;
    ReplayFrame repFrame;
    float repSpeed = 1.0f;
    bool replayActive = false;
    int effViewerId = fp.viewerId;
    if (s && s->killcam.active && sampleKillcamFrame(s->killcam, repFrame, repSpeed)) {
        replayActive = true;
        replayState = *s;
        for (Player& pl : replayState.players) {
            for (const ReplayPlayer& rp : repFrame.players) {
                if (rp.id != pl.id) continue;
                pl.pos = pl.prevPos = rp.pos;
                pl.yaw = pl.prevYaw = rp.yaw;
                pl.pitch = pl.prevPitch = rp.pitch;
                pl.bodyYaw = pl.prevBodyYaw = rp.bodyYaw;
                pl.duck = rp.duck;
                pl.prone = rp.prone;
                pl.lean = pl.prevLean = rp.lean;
                pl.speed = rp.speed;
                pl.alive = rp.alive;
                pl.scopeLevel = rp.scopeLevel;
                pl.suppressorOverride = rp.suppressorOverride;
                pl.human = false; // drive POV camera directly from the recorded killer yaw/pitch!
                if (rp.weapon != WeaponId::None) {
                    const WeaponSpec& ws = getWeaponSpec(rp.weapon);
                    if (ws.slot == WeaponSlot::Primary) { pl.primary = rp.weapon; pl.activeSlot = WeaponSlot::Primary; }
                    else if (ws.slot == WeaponSlot::Secondary) { pl.secondary = rp.weapon; pl.activeSlot = WeaponSlot::Secondary; }
                    else if (ws.slot == WeaponSlot::Knife) pl.activeSlot = WeaponSlot::Knife;
                }
                break;
            }
        }
        s = &replayState;
        effViewerId = replayState.killcam.killerId;
    }
    const Player* viewer = nullptr;
    const Player* local = nullptr;
    grenadeHoldL_ = fp.grenadeHoldL;
    grenadeHoldR_ = fp.grenadeHoldR;
    pipScopes_ = fp.settings && fp.settings->pipScopes;
    pipReady_ = false;
    if (s) {
        viewer = findPlayer(*s, effViewerId);
        local = humanPlayer(*fp.state);
        updateCharacterAnim(*s, replayActive ? (dt * repSpeed) : dt, fp.time, replayActive ? 1.0f : fp.interp);
    }
    bool menu = fp.mode == ScreenMode::MainMenu || !s;

    Vec3 eye;
    float yaw = 0.0f, pitch = 0.0f;
    bool firstPerson = false;
    const bool isSpectating = (fp.watchAi || (local && !local->alive)) && !replayActive && fp.mode == ScreenMode::Playing &&
                              (fp.watchAi || !viewer || viewer->id != local->id);
    if (menu) {
        updateAimPresentation(nullptr, dt);
        // Slow orbit around whichever level is active.
        float t = fp.time * 0.06f;
        const GameMap& gm = getGameMap();
        Vec3 center{gm.width * 0.5f, 0.0f, gm.depth * 0.55f};
        float span = std::max(gm.width, gm.depth);
        eye = center + Vec3{std::cos(t) * span * 0.42f, span * 0.24f, std::sin(t) * span * 0.46f};
        Vec3 d = normalize(center - eye);
        yaw = std::atan2(d.x, d.z);
        pitch = std::asin(d.y);
        viewer = nullptr;
    } else if (isSpectating && fp.spectateCam == SpectateCamMode::FreeCam) {
        updateAimPresentation(nullptr, dt);
        firstPerson = false;
        eye = fp.freeCamPos;
        yaw = fp.freeCamYaw;
        pitch = fp.freeCamPitch;
        camRoll_ *= std::exp(-dt * 10.0f);
        lowHpDesat_ *= std::exp(-dt * 6.0f);
    } else if (viewer && viewer->alive && isSpectating && fp.spectateCam == SpectateCamMode::ThirdPerson) {
        updateAimPresentation(nullptr, dt);
        firstPerson = false;
        const Vec3 pos = viewer->prevPos + (viewer->pos - viewer->prevPos) * fp.interp;
        const Vec3 pivot = pos + Vec3{0.0f, 1.56f - viewer->duck * 0.40f - viewer->prone * 0.90f, 0.0f};
        yaw = fp.camYaw;
        pitch = clampf(fp.camPitch, -1.15f, 0.85f);
        const Vec3 fwd = anglesToDir(yaw, pitch);
        const Vec3 right{std::cos(yaw), 0.0f, -std::sin(yaw)};
        const Vec3 wantEye = pivot - fwd * 3.15f + right * 0.42f + Vec3{0.0f, 0.34f, 0.0f};
        const Vec3 delta = wantEye - pivot;
        const float dLen = length(delta);
        eye = wantEye;
        if (dLen > 0.05f) {
            const RayHit wh = raycastWorld(getGameMap(), pivot, delta / dLen, dLen, {}, -1);
            if (wh.hit) eye = pivot + (delta / dLen) * std::max(0.45f, wh.t - 0.30f);
        }
        eye.y = std::max(eye.y, pos.y + 0.35f);
        camRoll_ *= std::exp(-dt * 10.0f);
        lowHpDesat_ *= std::exp(-dt * 6.0f);
    } else if (viewer && viewer->alive) {
        updateAimPresentation(viewer, dt);
        firstPerson = true;
        Vec3 pos = viewer->prevPos + (viewer->pos - viewer->prevPos) * fp.interp;
        float standCrouchEye = lerpf(MatchConfig::kStandEye, MatchConfig::kCrouchEye, viewer->duck);
        float targetEye = lerpf(standCrouchEye, MatchConfig::kProneEye, viewer->prone);
        if (viewer->id != lastViewerId_) {
            eyeHeight_ = targetEye;
            prevPosY_ = pos.y;
            smoothStepY_ = 0.0f;
            landDip_ = 0.0f;
            landDipVel_ = 0.0f;
            prevGroundedCam_ = viewer->grounded;
        } else {
            // Smooth sudden stair/ledge step-ups so camera glides instead of snapping vertically.
            float dy = pos.y - prevPosY_;
            if (viewer->grounded && prevGroundedCam_ && dy > 0.06f && dy <= MatchConfig::kStepHeight + 0.08f) {
                smoothStepY_ = std::max(-0.35f, smoothStepY_ - dy);
            }
            smoothStepY_ *= std::exp(-dt * 18.0f);
            // Spring-damped landing dip proportional to impact speed.
            if (viewer->grounded && !prevGroundedCam_) {
                float impact = clampf((-viewer->vel.y - 2.0f) / 8.0f, 0.08f, 1.0f);
                landDipVel_ -= 0.75f * impact;
            }
            float acc = -140.0f * landDip_ - 18.0f * landDipVel_;
            landDipVel_ += acc * dt;
            landDip_ = clampf(landDip_ + landDipVel_ * dt, -0.14f, 0.04f);
            prevPosY_ = pos.y;
            prevGroundedCam_ = viewer->grounded;
        }
        eyeHeight_ = lerpf(eyeHeight_, targetEye, 1.0f - std::exp(-dt * 30.0f));
        // Subtle SLIP-synced first-person head bob (completely steadied out when aiming down sights).
        const int vidIdx = std::clamp(viewer->id, 0, kMaxAnim - 1);
        const float aimDamp = 1.0f - smooth01(scopeBlend_);
        const float bobW = (viewer->grounded ? clampf(viewer->speed / 2.2f, 0.0f, 1.0f) : 0.0f) * aimDamp;
        const float runBoost = viewer->sprinting ? 1.55f : 1.0f;
        const float bobY = -std::cos(gaitPhase_[vidIdx] * 2.0f) * 0.015f * runBoost * bobW;
        const float bobX = std::sin(gaitPhase_[vidIdx]) * 0.008f * runBoost * bobW;
        // Smooth camera bank into strafing (~1.5 deg) + Tactical Slide roll (-5.2 deg) + tactical corner lean (~8.3 deg) + hit flinch.
        const float leanNow = lerpf(viewer->prevLean, viewer->lean, fp.interp);
        const float refYaw = viewer->human ? fp.camYaw : viewer->yaw;
        const float syR = std::sin(refYaw), cyR = std::cos(refYaw);
        const float strafeSpd = viewer->vel.x * cyR - viewer->vel.z * syR;
        const float slideRoll = viewer->sliding ? -0.090f : 0.0f;
        const float wantRoll = (-clampf(strafeSpd / 5.5f, -1.0f, 1.0f) * 0.026f * (0.35f + 0.65f * aimDamp)) +
                               slideRoll - (0.145f * leanNow) + (vmHurt_ * vmHurtSide_ * 0.025f);
        camRoll_ += (wantRoll - camRoll_) * (1.0f - std::exp(-dt * 12.0f));
        // Critically damped spring-damper solver for inertial mouse-look weapon sway & jump/landing weapon momentum.
        if (viewer->id != lastViewerId_) {
            camYawPrev_ = fp.camYaw;
            camPitchPrev_ = fp.camPitch;
            swayYaw_ = swayPitch_ = swayYawVel_ = swayPitchVel_ = vmAirOff_ = 0.0f;
        } else if (dt > 1e-4f) {
            float dYaw = clampf(wrapAngle(fp.camYaw - camYawPrev_) / dt, -10.0f, 10.0f);
            float dPitch = clampf((fp.camPitch - camPitchPrev_) / dt, -10.0f, 10.0f);
            const float targetYaw = clampf(dYaw * 0.25f, -1.0f, 1.0f);
            const float targetPitch = clampf(dPitch * 0.25f, -1.0f, 1.0f);
            const float omega = 16.0f;
            const float sdt = std::min(dt, 0.05f) * 0.5f;
            for (int sub = 0; sub < 2; ++sub) {
                float ay = omega * omega * (targetYaw - swayYaw_) - 2.0f * omega * swayYawVel_;
                swayYawVel_ += ay * sdt;
                swayYaw_ = clampf(swayYaw_ + swayYawVel_ * sdt, -1.25f, 1.25f);
                float ap = omega * omega * (targetPitch - swayPitch_) - 2.0f * omega * swayPitchVel_;
                swayPitchVel_ += ap * sdt;
                swayPitch_ = clampf(swayPitch_ + swayPitchVel_ * sdt, -1.25f, 1.25f);
            }
            camYawPrev_ = fp.camYaw;
            camPitchPrev_ = fp.camPitch;
            float wantVmAir = clampf(-viewer->vel.y * 0.0055f, -0.032f, 0.032f) + landDip_ * 0.28f;
            vmAirOff_ += (wantVmAir - vmAirOff_) * (1.0f - std::exp(-dt * 14.0f));
        }
        // Low-health & heavy-suppression peripheral desaturation + subtle combat stress pulse.
        float supAmt = clampf(viewer->suppression, 0.0f, 1.0f);
        float wantDesat = std::max(clampf((35.0f - viewer->health) / 28.0f, 0.0f, 1.0f), supAmt * 0.34f);
        lowHpDesat_ += (wantDesat - lowHpDesat_) * (1.0f - std::exp(-dt * 6.0f));
        if (supAmt > 0.05f) postShock_ = std::max(postShock_, supAmt * 0.42f);
        Vec3 camR{cyR, 0.0f, -syR};
        const float leanDrop = -0.045f * std::fabs(leanNow) - 0.08f * slideBlend_;
        eye = pos + Vec3{0, eyeHeight_ + smoothStepY_ + landDip_ + bobY * (1.0f - slideBlend_) + leanDrop, 0} +
              camR * (bobX * (1.0f - slideBlend_) + 0.34f * leanNow);
        if (viewer->human) {
            yaw = fp.camYaw;
            pitch = fp.camPitch;
        } else if (replayActive) {
            // True Killer POV Replay: lock tightly onto the exact recorded aim without lag!
            specYaw_ = yaw = viewer->yaw;
            specPitch_ = pitch = viewer->pitch;
        } else {
            if (viewer->id != lastViewerId_) {
                specYaw_ = viewer->yaw;
                specPitch_ = viewer->pitch;
            }
            float k = 1.0f - std::exp(-dt * 18.0f);
            specYaw_ = specYaw_ + wrapAngle(viewer->yaw - specYaw_) * k;
            specPitch_ = lerpf(specPitch_, viewer->pitch, k);
            yaw = specYaw_;
            pitch = specPitch_;
        }
        // Sight-aligned camera recoil (steady tracking) + coupled percussion kick + synced breathing sway.
        yaw += viewer->aimPunchYaw * 0.72f + breathYaw_;
        pitch += viewer->aimPunchPitch * 0.72f + recoilCamPitch_ * (1.0f - 0.35f * scopeBlend_) + breathPitch_;
        if (s->screenShake > 0.0f) {
            float a = s->screenShake * 0.025f;
            yaw += std::sin(fp.time * 61.0f) * a;
            pitch += std::sin(fp.time * 53.0f + 1.3f) * a;
        }
    } else {
        updateAimPresentation(nullptr, dt);
        const Player* anchor = viewer ? viewer : local;
        Vec3 pos = anchor ? anchor->pos : Vec3{36, 0, 40};
        float fovOverride = 0.0f;
        // Live Killcam: when the local player was just eliminated, glide smoothly from above their body toward the killer!
        if (local && !local->alive && local->deathReport.valid && local->deathReport.killcamT > 0.0f &&
            (!viewer || viewer->id == local->id)) {
            const Player::DeathReport& dr = local->deathReport;
            const Player* killerLive = (dr.killerId >= 0) ? findPlayer(*s, dr.killerId) : nullptr;
            const Vec3 victimFocus = local->pos + Vec3{0.0f, 1.32f, 0.0f};
            const Vec3 killerFocus = ((killerLive && killerLive->alive) ? killerLive->pos : dr.killerPos) + Vec3{0.0f, 1.38f, 0.0f};
            const float kcFrac = clampf(1.0f - dr.killcamT / std::max(0.1f, dr.killcamMax), 0.0f, 1.0f);
            const float ease = kcFrac * kcFrac * (3.0f - 2.0f * kcFrac);
            Vec3 toK = killerFocus - victimFocus;
            const float distK = length(toK);
            if (dr.killerId >= 0 && distK > 0.6f) {
                const Vec3 dirK = toK / distK;
                const Vec3 rightK = normalize(Vec3{dirK.z, 0.0f, -dirK.x});
                const float advance = clampf(distK - 3.2f, 0.0f, 9.0f) * ease;
                const Vec3 wantEye = victimFocus - dirK * lerpf(1.45f, 0.25f, ease) + dirK * advance +
                                     Vec3{0.0f, lerpf(0.68f, 0.42f, ease), 0.0f} + rightK * (0.45f * std::sin(ease * kPi));
                const Vec3 delta = wantEye - victimFocus;
                const float dLen = length(delta);
                eye = wantEye;
                if (dLen > 0.05f) {
                    const RayHit wh = raycastWorld(getGameMap(), victimFocus, delta / dLen, dLen, {}, -1);
                    if (wh.hit) eye = victimFocus + (delta / dLen) * std::max(0.25f, wh.t - 0.35f);
                }
                eye.y = std::max(eye.y, 0.45f);
                const Vec3 look = killerFocus - eye;
                const float lLen = std::max(0.05f, length(look));
                yaw = std::atan2(look.x, look.z);
                pitch = std::asin(clampf(look.y / lLen, -0.98f, 0.98f));
                fovOverride = lerpf(presentationFov(), presentationFov() * 0.72f, ease);
            } else {
                const float ang = fp.camYaw + ease * 0.9f;
                const Vec3 off{std::sin(ang) * 2.5f, 1.55f, std::cos(ang) * 2.5f};
                const RayHit wh = raycastWorld(getGameMap(), victimFocus, normalize(off), length(off), {}, -1);
                eye = victimFocus + normalize(off) * (wh.hit ? std::max(0.4f, wh.t - 0.35f) : length(off));
                const Vec3 look = victimFocus - eye;
                yaw = std::atan2(look.x, look.z);
                pitch = std::asin(clampf(look.y / std::max(0.05f, length(look)), -0.98f, 0.98f));
            }
        } else {
            yaw = fp.camYaw;
            pitch = fp.camPitch;
            eye = pos + Vec3{0, 2.2f, 0} - anglesToDir(yaw, pitch) * 2.5f;
            eye.y = std::max(eye.y, 0.5f);
        }
        camRoll_ *= std::exp(-dt * 10.0f);
        lowHpDesat_ *= std::exp(-dt * 6.0f);
        viewer = nullptr;
        frameTime_ = fp.time;
    gamepadActive_ = fp.gamepadActive;
    gamepadConnected_ = fp.gamepadConnected;
        aoEnabled_ = !fp.settings || fp.settings->ssao;
        taaJitterActive_ = !menu && !isToonLevel() && realismFx_ && aoEnabled_ && psTaa_ && taaRtv_[0] && taaRtv_[1] && psMotion_;
        setCamera(eye, yaw, pitch, fovOverride > 0.01f ? fovOverride : presentationFov(), 0.05f, 400.0f, 0.0f);
        goto cameraReady;
    }

    frameTime_ = fp.time;
    gamepadActive_ = fp.gamepadActive;
    gamepadConnected_ = fp.gamepadConnected;
    aoEnabled_ = !fp.settings || fp.settings->ssao;
    taaJitterActive_ = !menu && !isToonLevel() && realismFx_ && aoEnabled_ && psTaa_ && taaRtv_[0] && taaRtv_[1] && psMotion_;
    setCamera(eye, yaw, pitch, presentationFov(), 0.05f, 400.0f, firstPerson ? camRoll_ : 0.0f);
cameraReady:
    // Tactical weapon flashlight origin & direction in world space (active in first-person when toggled with T).
    spotActive_ = false;
    if (firstPerson && viewer && viewer->alive && flashlightOn_ && !viewer->mantling) {
        const WeaponSpec& spF = getWeaponSpec(viewer->activeWeapon());
        if (spF.category != WeaponCategory::Melee && spF.category != WeaponCategory::Grenade && spF.category != WeaponCategory::Bomb) {
            Vec3 fDir = anglesToDir(yaw, pitch);
            Vec3 rDir{std::cos(yaw), 0.0f, -std::sin(yaw)};
            spotPos_ = eye + fDir * 0.54f + rDir * 0.05f - Vec3{0, 0.05f, 0};
            spotDir_ = fDir;
            spotActive_ = true;
        }
    }
    setAmbientAt(eye);
    int viewerId = viewer ? viewer->id : -1;
    profBegin();
    if (s) renderShadowMap(*s, fp, viewerId, firstPerson);
    uploadLightCb(s, fp.time, dt);
    profMark("shadow");
    aoEnabled_ = !fp.settings || fp.settings->ssao;
    renderScreenSpaceAo([&] {
        drawWorld();
        if (s) {
            drawPlayers(*s, fp, viewerId, firstPerson);
            drawEntities(*s, fp.time);
        }
    });

    profMark("ao");
    ctx_->ClearRenderTargetView(rtv, clear);
    ctx_->ClearDepthStencilView(dsv_, D3D11_CLEAR_DEPTH, 1.0f, 0);
    ctx_->OMSetRenderTargets(1, &rtv, dsv_);
    ctx_->RSSetViewports(1, &vp);
    if (s && shadowMapReady_ && shadowQuality_ > 0) {
        ctx_->PSSetShaderResources(1, 1, &shadowSrv_);
        useShadowMap_ = true;
    }
    if (spotShadowReady_ && spotShadowSrv_) ctx_->PSSetShaderResources(12, 1, &spotShadowSrv_);
    if (aoReady_) ctx_->PSSetShaderResources(3, 1, &aoSrv_[0]);

    drawSky(eye);

    aoUse_ = true; // the world camera: draws may read the screen-space AO
    drawWorld();
    profMark("world");
    if (s) {
        drawPlayers(*s, fp, viewerId, firstPerson);
        profMark("players");
        drawEntities(*s, fp.time);
        // Visible tactical green laser sight beam + glowing impact dot on world surfaces & enemies (toggle with L).
        if (firstPerson && viewer && viewer->alive && laserOn_ && !viewer->sprinting && !viewer->mantling &&
            viewer->reloadLeft <= 0.0f) {
            const WeaponSpec& spL = getWeaponSpec(viewer->activeWeapon());
            if (spL.category != WeaponCategory::Melee && spL.category != WeaponCategory::Grenade &&
                spL.category != WeaponCategory::Bomb) {
                Vec3 fDir = anglesToDir(yaw, pitch);
                Vec3 rDir{std::cos(yaw), 0.0f, -std::sin(yaw)};
                Vec3 uDir = normalize(cross(fDir, rDir));
                Vec3 orig = eye + fDir * 0.42f + rDir * (0.045f * (1.0f - scopeBlend_)) - uDir * (0.045f * (1.0f - scopeBlend_));
                std::vector<PlayerHitbox> hbs;
                hbs.reserve(s->players.size());
                for (const auto& pl : s->players) {
                    float ph = pl.dog ? StrikeConfig::kDogHeight
                                      : lerpf(lerpf(MatchConfig::kStandHeight, MatchConfig::kCrouchHeight, pl.duck),
                                              MatchConfig::kProneHeight, pl.prone);
                    hbs.push_back({pl.id, pl.team, pl.alive, pl.pos.x, pl.pos.y, pl.pos.z, ph,
                                   pl.dog ? pl.bodyYaw : pl.yaw, pl.dog, pl.lean, pl.prone});
                }
                RayHit lh = raycastWorld(getGameMap(), eye, fDir, 85.0f, hbs, viewer->id, &s->smokes, true);
                Vec3 endPt = lh.hit ? lh.point : (eye + fDir * 85.0f);
                float bfL[4] = {0, 0, 0, 0};
                ctx_->OMSetBlendState(bsAdd_, bfL, 0xFFFFFFFF);
                ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
                unlitGain_ = lightingMood_ == 3 ? 4.8f : 3.2f;
                drawMesh(cyl_, segment(orig, endPt, 0.0042f, 0.0022f), {0.10f, 1.0f, 0.25f}, 0.55f, true);
                if (lh.hit) {
                    Vec3 dotPos = lh.point + lh.normal * 0.012f;
                    float dotR = clampf(0.014f + lh.t * 0.0008f, 0.014f, 0.045f);
                    unlitGain_ = 8.5f;
                    drawMesh(sphere_, Mat4::scale(dotR, dotR, dotR) * at(dotPos), {0.35f, 1.0f, 0.42f}, 0.95f, true);
                }
                unlitGain_ = 1.6f;
                ctx_->OMSetDepthStencilState(dssDefault_, 0);
                ctx_->OMSetBlendState(bsOpaque_, bfL, 0xFFFFFFFF);
            }
        }
        drawEffects(*s, fp.time, dt);
        // True POV Replay Killcam: draw bright slow-motion recorded bullet tracers & trigger killer muzzle flash!
        if (replayActive && !repFrame.shots.empty()) {
            float bfR[4] = {0, 0, 0, 0};
            ctx_->OMSetBlendState(bsAdd_, bfR, 0xFFFFFFFF);
            ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
            unlitGain_ = 6.2f;
            for (const ReplayShot& sh : repFrame.shots) {
                if (sh.shooterId == viewerId && !sh.silenced) muzzleFlash_ = std::max(muzzleFlash_, 0.045f);
                if (!sh.silenced && lengthSq(sh.to - sh.from) > 0.25f) {
                    drawMesh(cyl_, segment(sh.from, sh.to, 0.0085f, 0.0085f), {1.0f, 0.86f, 0.52f}, 0.72f, true);
                }
            }
            unlitGain_ = 1.6f;
            ctx_->OMSetDepthStencilState(dssDefault_, 0);
            ctx_->OMSetBlendState(bsOpaque_, bfR, 0xFFFFFFFF);
        }
        // 3D depth-tested volumetric weapon flashlight beams & directional muzzle flares for bots/teammates in Night Ops!
        if (!isToonLevel() && beamCone_.ib) {
            const GameMap& gm = getGameMap();
            static const std::vector<PlayerHitbox> kNoHbs;
            const float moodHaze = lightingMood_ == 3 ? 1.0f : (lightingMood_ == 2 ? 0.45f : 0.22f);
            const float wBoost = weatherMode_ == 3 ? 1.38f : (weatherMode_ == 2 ? 1.28f : (weatherMode_ == 1 ? 1.18f : 1.0f));
            const float beamGain = moodHaze * wBoost;
            bool startedBeam = false;
            float bfB[4] = {0, 0, 0, 0};
            for (const Player& pl : s->players) {
                if (!pl.alive || !pl.flashlightOn) continue;
                if (firstPerson && pl.id == viewerId) continue;
                Vec3 pPos = pl.prevPos + (pl.pos - pl.prevPos) * fp.interp;
                if (lengthSq(pPos - camPos_) > 58.0f * 58.0f) continue;
                const bool sm = pl.id >= 0 && pl.id < kMaxAnim && dispValid_[pl.id];
                const float py = sm ? dispYaw_[pl.id] : renderYaw(pl, fp.interp);
                const float pp = sm ? dispPitch_[pl.id] : renderPitch(pl, fp.interp);
                const Vec3 fDir = anglesToDir(py, pp);
                const Vec3 rDir{std::cos(py), 0.0f, -std::sin(py)};
                const float eyeH = lerpf(lerpf(MatchConfig::kStandEye, MatchConfig::kCrouchEye, pl.duck), MatchConfig::kProneEye, pl.prone);
                const Vec3 orig = pPos + Vec3{0.0f, eyeH - 0.16f, 0.0f} + fDir * 0.56f + rDir * 0.14f;
                const RayHit bh = raycastWorld(gm, orig, fDir, 12.5f, kNoHbs, -1, &s->smokes, true);
                const float len = std::max(0.40f, bh.hit ? (bh.t + 0.04f) : 12.5f);
                if (!startedBeam) {
                    startedBeam = true;
                    ctx_->OMSetBlendState(bsAdd_, bfB, 0xFFFFFFFF);
                    ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
                }
                const Vec3 col = pl.team == Team::CT ? Vec3{0.78f, 0.90f, 1.05f} : Vec3{1.04f, 0.91f, 0.72f};
                const Mat4 rotPos = orientTo(fDir) * at(orig);
                // Soft 3-shell feathered volumetric beam: subtle HDR emission calibrated for Night Ops auto-exposure.
                const Vec3 toCam = normalize(camPos_ - orig);
                const float sideView = 1.0f - 0.55f * std::fabs(dot(fDir, toCam));
                unlitGain_ = 0.16f * beamGain * sideView;
                const float rCore = 0.05f + len * 0.030f;
                drawMesh(beamCone_, Mat4::scale(rCore, rCore, std::min(len, 8.5f)) * rotPos, col, 0.10f, true);
                unlitGain_ = 0.09f * beamGain * sideView;
                const float rMid = 0.07f + len * 0.055f;
                drawMesh(beamCone_, Mat4::scale(rMid, rMid, std::min(len, 10.5f)) * rotPos, col, 0.075f, true);
                unlitGain_ = 0.045f * beamGain * sideView;
                const float rOut = 0.09f + len * 0.088f;
                drawMesh(beamCone_, Mat4::scale(rOut, rOut, len) * rotPos, col, 0.055f, true);
                // Directional tactical emitter lens flare: ONLY visible from front/side hemisphere (never behind the shooter!).
                const float frontFacing = dot(fDir, toCam);
                if (frontFacing > 0.05f) {
                    const float glare = std::pow(frontFacing, 3.5f);
                    const float flareR = 0.028f + 0.085f * glare;
                    unlitGain_ = (0.65f + 2.4f * glare) * moodHaze;
                    drawMesh(sphere_, Mat4::scale(flareR, flareR, flareR) * at(orig), {1.0f, 0.98f, 0.92f}, 0.45f, true);
                }
            }
            if (startedBeam) {
                unlitGain_ = 1.6f;
                ctx_->OMSetDepthStencilState(dssDefault_, 0);
                ctx_->OMSetBlendState(bsOpaque_, bfB, 0xFFFFFFFF);
            }
        }
        // 3D Volumetric Streetlamp Light Cones & Atmospheric Mist Halos (Night Ops, Overcast, Rain, Mist — skipped on toon maps).
        if (!isToonLevel() && effectsQuality_ >= 1 && (lightingMood_ >= 2 || weatherMode_ >= 1)) {
            const GameMap& gm = getGameMap();
            struct LampCand { const MapLight* ml; float d2; };
            std::vector<LampCand> lamps;
            lamps.reserve(gm.lights.size());
            for (size_t li = 0; li < gm.lights.size(); ++li) {
                if (li < s->brokenLights.size() && s->brokenLights[li]) continue;
                const MapLight& ml = gm.lights[li];
                const float d2 = lengthSq(ml.pos - camPos_);
                if (d2 > 52.0f * 52.0f || d2 < 0.25f) continue;
                lamps.push_back({&ml, d2});
            }
            if (lamps.size() > 16) {
                std::partial_sort(lamps.begin(), lamps.begin() + 16, lamps.end(),
                                  [](const LampCand& a, const LampCand& b) { return a.d2 < b.d2; });
                lamps.resize(16);
            }
            if (!lamps.empty()) {
                float bfL[4] = {0, 0, 0, 0};
                ctx_->OMSetBlendState(bsAdd_, bfL, 0xFFFFFFFF);
                ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
                const float moodStr = lightingMood_ == 3 ? 1.0f : (lightingMood_ == 2 ? 0.45f : 0.28f);
                const float wxBoost = weatherMode_ == 3 ? 1.55f : (weatherMode_ == 1 ? 1.30f : (weatherMode_ == 2 ? 1.15f : 0.80f));
                const float coneGain = moodStr * wxBoost;
                const Vec3 downDir{0.0f, -1.0f, 0.0f};
                for (const LampCand& lc : lamps) {
                    const MapLight& ml = *lc.ml;
                    const float floorY = sampleSupportY(gm, ml.pos.x, ml.pos.z, 0.15f, ml.pos.y - 0.2f);
                    const float hDrop = clampf(ml.pos.y - floorY, 1.8f, 11.5f);
                    const float distFade = clampf(1.0f - std::sqrt(lc.d2) / 52.0f, 0.0f, 1.0f);
                    const float drift = 0.88f + 0.12f * std::sin(fp.time * 0.95f + ml.pos.x * 0.37f + ml.pos.z * 0.29f);
                    const Vec3 toCam = normalize(camPos_ - (ml.pos - Vec3{0.0f, hDrop * 0.45f, 0.0f}));
                    const float sideFade = 1.0f - 0.50f * std::fabs(toCam.y);
                    const float g = coneGain * distFade * drift * sideFade * clampf(ml.intensity * 0.45f, 0.35f, 1.25f);
                    const Mat4 rotPos = orientTo(downDir) * at(ml.pos);
                    unlitGain_ = 0.085f * g;
                    drawMesh(beamCone_, Mat4::scale(hDrop * 0.34f, hDrop * 0.34f, hDrop) * rotPos, ml.color, 0.055f, true);
                    unlitGain_ = 0.038f * g;
                    drawMesh(beamCone_, Mat4::scale(hDrop * 0.58f, hDrop * 0.58f, hDrop * 1.04f) * rotPos, ml.color, 0.032f, true);
                    // Soft bulb mist halo around lamp fixture
                    unlitGain_ = 0.30f * g;
                    drawMesh(sphere_, Mat4::scale(0.28f, 0.28f, 0.28f) * at(ml.pos), ml.color, 0.16f, true);
                }
                unlitGain_ = 1.6f;
                ctx_->OMSetDepthStencilState(dssDefault_, 0);
                ctx_->OMSetBlendState(bsOpaque_, bfL, 0xFFFFFFFF);
            }
        }
    }
    flushAlpha();
    drawParticles();
    profMark("effects");
    aoUse_ = false; // the viewmodel has its own camera and depth

    // Keep world camera matrices intact for post-processing (SSR/TAA depth reconstruction & sun shafts) across viewmodel pass.
    const Mat4 worldView = view_;
    const Mat4 worldProj = proj_;
    const Mat4 worldViewProj = viewProj_;
    const Mat4 worldUnjitProj = unjitProj_;
    const Mat4 worldUnjitViewProj = unjitViewProj_;
    const Mat4 worldCamWorld = camWorld_;
    const Vec3 worldCamPos = camPos_;
    taaJitterActive_ = false;

    lensOn_ = false; // set again by drawViewmodel while aiming through the ACOG
    lensBlur_ = 0.0f;
    if (firstPerson && viewer) {
        WeaponId vw = viewer->activeWeapon();
        bool hideVm = canAimDownSights(getWeaponSpec(vw)) && !ironSightAim(vw, viewer->team) && !acogAim(vw, viewer->team) &&
                      scopeBlend_ > 0.80f;
        if (!hideVm) {
            ctx_->ClearDepthStencilView(dsv_, D3D11_CLEAR_DEPTH, 1.0f, 0);
            float vmFov = 2.0f * std::atan(std::tan(68.0f * kPi / 360.0f) * 0.75f);
            if (const char* f = devEnv("US_VM_FOV")) vmFov = static_cast<float>(std::atof(f)) * kPi / 180.0f; // dev: inspect the arms
            vmFov_ = vmFov;
            setCamera(eye, yaw, pitch, vmFov, 0.01f, 10.0f);
            // Dev: look at the weapon and arms from elsewhere ("dx,dy,dz,yawDeg,pitchDeg" relative to the eye); they stay
            // where the real camera puts them.
            if (const char* look = devEnv("US_VM_LOOK")) {
                float dx = 0, dy = 0, dz = 0, dyaw = 0, dpitch = 0;
#pragma warning(suppress : 4996)
                if (std::sscanf(look, "%f,%f,%f,%f,%f", &dx, &dy, &dz, &dyaw, &dpitch) == 5) {
                    Mat4 keep = camWorld_;
                    Vec3 off = xform(Vec3{dx, dy, dz}, keep) ;
                    setCamera(off, yaw + dyaw * kPi / 180.0f, pitch + dpitch * kPi / 180.0f, vmFov, 0.01f, 10.0f);
                    camWorld_ = keep;
                }
            }
        }
        setAmbientAt(eye);
        holoPx_[2] = 0.0f; // drawGreenDot sets it when a holographic sight is looked through
        drawViewmodel(*viewer, fp, yaw, pitch);
        ID3D11Buffer* noLens = nullptr; // the ACOG eyepiece clip ends with the viewmodel
        ctx_->PSSetConstantBuffers(4, 1, &noLens);
    } else {
        lastViewerId_ = viewer ? viewer->id : -1;
    }
    profMark("viewmodel");
    // Secondary zoomed Picture-in-Picture (PiP) optical scope render pass (0 ms cost when not scoped or PiP OFF).
    if (firstPerson && viewer && s && pipEligible_ && lensOn_ && lensBlur_ > 0.02f && pipRtv_ && pipDsv_ && pipSrv_) {
        ctx_->OMSetRenderTargets(1, &pipRtv_, pipDsv_);
        D3D11_VIEWPORT pvp{0, 0, float(pipW_), float(pipH_), 0, 1};
        ctx_->RSSetViewports(1, &pvp);
        float pclr[4] = {0.02f, 0.03f, 0.05f, 1.0f};
        ctx_->ClearRenderTargetView(pipRtv_, pclr);
        ctx_->ClearDepthStencilView(pipDsv_, D3D11_CLEAR_DEPTH, 1.0f, 0);
        taaJitterActive_ = false;
        aoUse_ = false;
        useShadowMap_ = shadowMapReady_;
        setCamera(worldCamPos, yaw, pitch, pipFov_, 0.12f, 400.0f, 0.0f);
        drawSky(worldCamPos);
        drawWorld();
        drawPlayers(*s, fp, viewerId, firstPerson);
        drawEntities(*s, fp.time);
        flushAlpha();
        // Restore main scene viewport & render target cleanly before post-processing.
        ID3D11RenderTargetView* mainRtv = msaaRtv_ ? msaaRtv_ : hdrRtv_;
        ctx_->OMSetRenderTargets(1, &mainRtv, dsv_);
        D3D11_VIEWPORT mvp{0, 0, float(sceneW_), float(sceneH_), 0, 1};
        ctx_->RSSetViewports(1, &mvp);
        pipReady_ = true;
    }
    view_ = worldView;
    proj_ = worldProj;
    viewProj_ = worldViewProj;
    unjitProj_ = worldUnjitProj;
    unjitViewProj_ = worldUnjitViewProj;
    camWorld_ = worldCamWorld;
    camPos_ = worldCamPos;
    useShadowMap_ = false;
    pencilActive_ = isToonLevel() && fp.settings && fp.settings->comicPencilArt;
    realismWorld_ = !isToonLevel() && realismFx_;
    // Track CS2-style burned-in flashbang afterimage capture & smooth retinal recovery.
    {
        const float curBlind = (firstPerson && viewer && viewer->alive && fp.mode == ScreenMode::Playing)
                                   ? std::max(0.0f, viewer->blindTimer)
                                   : 0.0f;
        if (curBlind > flashPrevBlind_ + 0.15f) {
            flashCapturePending_ = true;
            flashAfterimage_ = 1.0f;
        }
        flashBlind_ = curBlind;
        if (curBlind > 0.001f) {
            flashAfterimage_ = std::max(flashAfterimage_ - dt * 0.25f, clampf(curBlind / 1.85f, 0.0f, 1.0f));
        } else if (fp.mode != ScreenMode::Playing || !viewer || !viewer->alive) {
            flashAfterimage_ = 0.0f;
            flashTexValid_ = false;
            flashCapturePending_ = false;
        } else {
            flashAfterimage_ = std::max(0.0f, flashAfterimage_ - dt * 1.35f);
        }
        flashPrevBlind_ = curBlind;
    }
    postProcess(dt);
    ID3D11Buffer* nullLightCb = nullptr;
    ctx_->PSSetConstantBuffers(5, 1, &nullLightCb);
    profMark("post");

    beginHud();
    drawHud(fp, firstPerson ? viewer : nullptr, local);
    endHud();
    profMark("hud");
    lensOn_ = false;
    lensBlur_ = 0.0f;

    captureIfRequested();
    profEnd();
}

void Renderer::presentFrame() { swapChain_->Present(vsync_ ? 1 : 0, 0); }

void Renderer::profBegin() {
    // Always on (the automatic resolution reads the frame's GPU time); the per-pass log only with US_GPU_PROFILE=1.
    if (profState_ == 0) {
        profState_ = devEnv("US_NO_GPU_TIMERS") ? -1 : 1;
        profLog_ = devEnv("US_GPU_PROFILE") != nullptr;
    }
    if (profState_ < 0) return;
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    profCpuStart_ = t.QuadPart;
    const int f = profFrame_;
    if (!profDisjoint_[f]) {
        D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        if (FAILED(device_->CreateQuery(&qd, &profDisjoint_[f]))) {
            profState_ = -1;
            return;
        }
        qd.Query = D3D11_QUERY_TIMESTAMP;
        for (int k = 0; k < kProfMarks; ++k) device_->CreateQuery(&qd, &profStamp_[f][k]);
    }
    ctx_->Begin(profDisjoint_[f]);
    profCount_[f] = 0;
    profCpuCount_ = 0;
    profMark(nullptr); // the starting stamp
}

void Renderer::profMark(const char* name) {
    if (profState_ <= 0) return;
    const int f = profFrame_;
    if (profCount_[f] >= kProfMarks || !profStamp_[f][profCount_[f]]) return;
    LARGE_INTEGER ct;
    QueryPerformanceCounter(&ct);
    profCpuMark_[profCount_[f]] = ct.QuadPart;
    if (profCount_[f] > 0) {
        LARGE_INTEGER fq;
        QueryPerformanceFrequency(&fq);
        profCpuSec_[profCount_[f]] += double(ct.QuadPart - profCpuMark_[profCount_[f] - 1]) * 1000.0 / double(fq.QuadPart);
    }
    ctx_->End(profStamp_[f][profCount_[f]]);
    profName_[f][profCount_[f]] = name;
    ++profCount_[f];
}

void Renderer::profEnd() {
    if (profState_ <= 0) {
        presentFrame();
        return;
    }
    const int f = profFrame_;
    ctx_->End(profDisjoint_[f]);
    profPending_[f] = true;
    LARGE_INTEGER t0, t1, fq;
    QueryPerformanceCounter(&t0);
    QueryPerformanceFrequency(&fq);
    profCpuSum_ += double(t0.QuadPart - profCpuStart_) / double(fq.QuadPart) * 1000.0;
    presentFrame();
    QueryPerformanceCounter(&t1);
    profPresentSum_ += double(t1.QuadPart - t0.QuadPart) / double(fq.QuadPart) * 1000.0;
    profWall_ += double(t1.QuadPart - profCpuStart_) / double(fq.QuadPart);
    ++profCpuSamples_;
    if (vsync_) updateAutoScale(0.0, 0.0); // every frame: the automatic resolution counts missed refreshes
    profFrame_ = (profFrame_ + 1) % kProfFrames;
    // Read back the oldest frame if the GPU has finished it.
    const int r = profFrame_;
    if (profPending_[r]) {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
        if (ctx_->GetData(profDisjoint_[r], &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) {
            profPending_[r] = false;
            UINT64 st[kProfMarks] = {};
            bool ok = !dj.Disjoint && dj.Frequency > 0;
            for (int k = 0; ok && k < profCount_[r]; ++k)
                ok = ctx_->GetData(profStamp_[r][k], &st[k], sizeof(UINT64), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK;
            if (ok && profCount_[r] > 1 && !vsync_) {
                // The scene's work up to the end of the viewmodel. Post-processing writes the swap chain's buffer, so
                // with vsync its time includes waiting for the display to free one: counted as a fixed allowance.
                int sceneEnd = profCount_[r] - 1;
                for (int k = 1; k < profCount_[r]; ++k)
                    if (profName_[r][k] && std::strcmp(profName_[r][k], "viewmodel") == 0) sceneEnd = k;
                const double postAllowance = sceneEnd < profCount_[r] - 1 ? 1.6 * sceneScale_ * sceneScale_ : 0.0;
                LARGE_INTEGER fq2;
                QueryPerformanceFrequency(&fq2);
                updateAutoScale(double(st[sceneEnd] - st[0]) / double(dj.Frequency) * 1000.0 + postAllowance,
                                double(t1.QuadPart - profCpuStart_) / double(fq2.QuadPart));
            }
            if (ok) {
                for (int k = 1; k < profCount_[r]; ++k) {
                    profSum_[k] += double(st[k] - st[k - 1]) / double(dj.Frequency) * 1000.0;
                    profSumName_[k] = profName_[r][k];
                }
                profSum_[0] += double(st[profCount_[r] - 1] - st[0]) / double(dj.Frequency) * 1000.0;
                ++profSamples_;
            }
        }
    }
    if (profWall_ >= 2.0 && profSamples_ > 0 && !profLog_) {
        for (int k = 0; k < kProfMarks; ++k) profSum_[k] = profCpuSec_[k] = 0.0;
        profSamples_ = profCpuSamples_ = 0;
        profCpuSum_ = profPresentSum_ = profWall_ = 0.0;
    }
    if (profWall_ >= 2.0 && profSamples_ > 0) {
        char msg[512];
        int n = std::snprintf(msg, sizeof(msg), "Vectorpoint gpu: total %.2f ms | (gpu/cpu ms)", profSum_[0] / profSamples_);
        for (int k = 1; k < kProfMarks && n < 440; ++k)
            if (profSumName_[k])
                n += std::snprintf(msg + n, sizeof(msg) - n, " %s %.2f/%.2f", profSumName_[k], profSum_[k] / profSamples_,
                                   profCpuSec_[k] / std::max(1, profCpuSamples_));
        std::snprintf(msg + n, sizeof(msg) - n, " | cpu render %.2f ms, present wait %.2f ms, scene %dx%d of %dx%d msaa %d\n",
                      profCpuSum_ / profCpuSamples_, profPresentSum_ / profCpuSamples_, sceneW_, sceneH_, width_, height_,
                      msaaSamples_);
        OutputDebugStringA(msg);
        for (int k = 0; k < kProfMarks; ++k) profSum_[k] = profCpuSec_[k] = 0.0;
        profSamples_ = profCpuSamples_ = 0;
        profCpuSum_ = profPresentSum_ = profWall_ = 0.0;
    }
}

// Versus, capture the flag: each team's base (a ring of light in its colour round a stand that fills up over 7 seconds
// as a flag carrier holds inside the circle) and its flag - on the stand, lying where its carrier fell, or on the carrier's back.
void Renderer::drawVersusFlags(const GameState& s, float time) {
    static const Vec3 kColour[2] = {{1.0f, 0.55f, 0.12f}, {0.15f, 0.55f, 1.0f}};
    for (int side = 0; side < 2; ++side) {
        const TeamFlag& f = s.versus.flags[side];
        const TeamFlag& incoming = s.versus.flags[1 - side];
        const float capFrac = clampf(incoming.captureProgress / VersusConfig::kCaptureHoldTime, 0.0f, 1.0f);
        const Vec3 colour = kColour[side];
        const Vec3 home = f.home;
        drawMesh(rbox_, Mat4::scale(0.8f, 0.08f, 0.8f) * at(home + Vec3{0.0f, 0.04f, 0.0f}), {0.06f, 0.07f, 0.08f});
        drawMesh(rbox_, Mat4::scale(0.5f, 0.02f, 0.5f) * at(home + Vec3{0.0f, 0.085f, 0.0f}), colour, 1.0f, true);
        const float r = VersusConfig::kBaseRadius;
        const int n = 32;
        const int litSegs = static_cast<int>(std::floor(capFrac * n));
        const Vec3 capCol{0.25f, 1.0f, 0.42f};
        for (int k = 0; k < n; ++k) {
            const float a = (k + 0.5f) * kTwoPi / n;
            const float seg = kTwoPi * r / n * 0.6f;
            const bool filled = capFrac > 0.001f && k < litSegs;
            drawMesh(cube_, Mat4::scale(seg, filled ? 0.055f : 0.025f, filled ? 0.11f : 0.07f) * Mat4::rotationY(a) *
                                at(home + Vec3{std::sin(a) * r, filled ? 0.035f : 0.02f, std::cos(a) * r}),
                     filled ? capCol : (colour * 0.8f), 1.0f, true);
        }
        queueAlpha(Mat4::scale(r, 0.02f, r) * at(home + Vec3{0.0f, 0.03f, 0.0f}),
                   capFrac > 0.001f ? capCol : colour, capFrac > 0.001f ? (0.14f + 0.10f * capFrac) : 0.08f, true, true, home);
        if (capFrac > 0.001f) {
            const float pulse = 0.12f + 0.08f * std::sin(time * 5.0f);
            const float bh = 1.2f + 2.0f * capFrac;
            queueAlpha(Mat4::scale(0.32f, bh, 0.32f) * at(home + Vec3{0.0f, bh * 0.5f, 0.0f}), capCol, pulse, true, true, home);
        }

        const Player* carrier = f.carrier >= 0 ? findPlayer(s, f.carrier) : nullptr;
        Vec3 base = f.pos;
        float yaw = 0.0f, lean = 0.0f, height = 2.2f;
        if (carrier && carrier->alive) {
            base = carrier->pos + anglesToDir(carrier->yaw, 0.0f) * -0.24f + Vec3{0.0f, 0.75f, 0.0f};
            yaw = carrier->yaw;
            lean = -0.18f;
            height = 1.6f;
        } else if (f.dropped) {
            lean = 0.5f;
            height = 1.9f;
        }
        const Mat4 frame = Mat4::rotationX(lean) * Mat4::rotationY(yaw) * at(base);
        setMaterial({0.4f, 48.0f, 0.1f, 1.0f});
        drawMesh(rbox_, Mat4::scale(0.04f, height, 0.04f) * Mat4::translation(0.0f, height * 0.5f, 0.0f) * frame, {0.55f, 0.56f, 0.58f});
        resetMaterial();
        float x = 0.0f, ang = 0.0f;
        for (int k = 0; k < 3; ++k) {
            const float w = 0.22f;
            ang += std::sin(time * 3.0f - k * 0.9f) * 0.22f;
            const Mat4 m = Mat4::translation(w * 0.5f, 0.0f, 0.0f) * Mat4::rotationY(ang) * Mat4::translation(x, 0.0f, 0.0f) *
                           Mat4::translation(0.0f, height - 0.25f, 0.0f) * frame;
            drawMesh(cube_, Mat4::scale(w, 0.42f, 0.015f) * m, colour);
            drawMesh(cube_, Mat4::scale(w, 0.06f, 0.02f) * m, {0.95f, 0.95f, 0.95f});
            x += w * std::cos(ang);
        }
    }
}

} // namespace us
