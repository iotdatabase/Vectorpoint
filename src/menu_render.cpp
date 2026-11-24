// Vectorpoint Main Menu: AAA tactical hangar staging bay with live 3D operators, mouse-parallax camera,
// architectural rim lighting, volumetric light beams, top navigation bar, unified deployment card, and live key dock.
#include "operators.h"
#include "renderer.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace us {

namespace {
D2D1_COLOR_F rgba(float r, float g, float b, float a = 1.0f) { return D2D1::ColorF(r, g, b, a); }
const D2D1_COLOR_F kWhite = rgba(1, 1, 1);
const D2D1_COLOR_F kDim = rgba(0.72f, 0.75f, 0.80f);
const D2D1_COLOR_F kFaint = rgba(0.50f, 0.54f, 0.60f);
const D2D1_COLOR_F kAmber = rgba(0.98f, 0.64f, 0.16f);
const D2D1_COLOR_F kGold = rgba(1.0f, 0.78f, 0.30f);
const D2D1_COLOR_F kCyan = rgba(0.28f, 0.84f, 1.0f);
const D2D1_COLOR_F kRed = rgba(0.94f, 0.28f, 0.24f);
const D2D1_COLOR_F kGlass = rgba(0.055f, 0.065f, 0.088f, 0.78f);
const D2D1_COLOR_F kGlassDeep = rgba(0.032f, 0.038f, 0.052f, 0.88f);
const D2D1_COLOR_F kEdge = rgba(1, 1, 1, 0.11f);

std::string upperStr(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// Where the two operators stand on the hangar dais, and which way they face (yaw 0 faces the camera).
// (The camera looks down -Z, so +X is screen left: the player's operator stands slightly forward-left of the rival.)
const Vec3 kSoldierAt{0.82f, 0.0f, 0.22f};
const Vec3 kRobotAt{-0.88f, 0.0f, -0.42f};
// The operator's rifle at the low ready: muzzle tipped down (radians, as Player::pitch: + looks up).
const float kMenuGunPitch = -0.34f;
// Half-turned toward the rival so the rifle shows heroically three-quarter side-on.
const float kSoldierYaw = -0.72f;
} // namespace

// ---------------------------------------------------------------------------------------------------------------
// 2D helpers the menu uses: rounded boxes, gradients, and tactical emblems
// ---------------------------------------------------------------------------------------------------------------

void Renderer::fillRound(float x, float y, float w, float h, float r, D2D1_COLOR_F c) {
    brush_->SetColor(c);
    d2dRt_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), brush_);
}

void Renderer::strokeRound(float x, float y, float w, float h, float r, D2D1_COLOR_F c, float width) {
    brush_->SetColor(c);
    d2dRt_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), brush_, width);
}

void Renderer::fillGradient(float x, float y, float w, float h, D2D1_COLOR_F from, D2D1_COLOR_F to, bool vertical) {
    D2D1_GRADIENT_STOP stops[2] = {{0.0f, from}, {1.0f, to}};
    ID2D1GradientStopCollection* coll = nullptr;
    if (FAILED(d2dRt_->CreateGradientStopCollection(stops, 2, &coll)) || !coll) return;
    ID2D1LinearGradientBrush* g = nullptr;
    const D2D1_POINT_2F a = D2D1::Point2F(x, y), b = vertical ? D2D1::Point2F(x, y + h) : D2D1::Point2F(x + w, y);
    if (SUCCEEDED(d2dRt_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(a, b), coll, &g)) && g) {
        d2dRt_->FillRectangle(D2D1::RectF(x, y, x + w, y + h), g);
        g->Release();
    }
    coll->Release();
}

// A menu button in the rounded AAA style: primary (amber gradient + specular rim), selected (amber outline), or glass.
bool Renderer::menuButton(float x, float y, float w, float h, const char* label, UiAction action, POINT mouse, int style,
                          IDWriteTextFormat* fmt, bool enabled) {
    const bool hover = enabled && mouse.x >= x && mouse.x <= x + w && mouse.y >= y && mouse.y <= y + h;
    const float r = sc(7);
    D2D1_COLOR_F fill = hover ? rgba(0.14f, 0.17f, 0.22f, 0.94f) : kGlass, edge = hover ? rgba(1, 1, 1, 0.34f) : kEdge,
                 ink = enabled ? kWhite : kFaint;
    if (style == 1) { // primary CTA
        fill = hover ? rgba(1.0f, 0.72f, 0.24f) : kAmber;
        edge = rgba(1.0f, 0.88f, 0.58f, hover ? 0.95f : 0.60f);
        ink = rgba(0.06f, 0.05f, 0.03f);
    } else if (style == 2) { // active selection
        fill = rgba(0.98f, 0.64f, 0.16f, hover ? 0.32f : 0.22f);
        edge = kAmber;
        ink = rgba(1.0f, 0.88f, 0.64f);
    }
    fillRound(x, y, w, h, r, fill);
    if (style == 1) {
        // Subtle top bevel highlight for a tactile metallic-gold AAA button finish.
        fillRound(x + sc(2), y + sc(1.5f), w - sc(4), sc(2.5f), sc(1.5f), rgba(1.0f, 0.95f, 0.78f, hover ? 0.55f : 0.35f));
    } else if (hover) {
        fillRound(x + sc(2), y + sc(1.5f), w - sc(4), sc(2.0f), sc(1.0f), rgba(1, 1, 1, 0.12f));
    }
    strokeRound(x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, r, edge, style == 2 ? 1.5f : 1.0f);
    text(label, x, y, w, h, fmt ? fmt : tfMed_, ink, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (enabled) clickTargets_.push_back({x, y, w, h, action});
    return hover;
}

// A rounded glass panel (the menu's, pause menu's and HUD's boxes); alpha sets how see-through it is.
void Renderer::glass(float x, float y, float w, float h, float r, float alpha) {
    fillRound(x, y, w, h, r, rgba(0.045f, 0.055f, 0.075f, alpha));
    strokeRound(x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, r, kEdge);
}

float Renderer::pill(float cx, float cy, const std::string& s, IDWriteTextFormat* fmt, D2D1_COLOR_F c, float tint) {
    const float h = sc(26), w = textWidth(s, fmt) + sc(20);
    fillRound(cx - w * 0.5f, cy - h * 0.5f, w, h, h * 0.5f, rgba(c.r, c.g, c.b, tint));
    text(s, cx - w * 0.5f, cy - h * 0.5f, w, h, fmt, c, DWRITE_TEXT_ALIGNMENT_CENTER);
    return w;
}

// A key cap with its label (e.g. "E"), left edge at x, vertically centred on cy; returns its width.
float Renderer::keyCap(float x, float cy, const std::string& key, IDWriteTextFormat* fmt) {
    const float h = sc(26), w = std::max(h, textWidth(key, fmt) + sc(14));
    fillRound(x, cy - h * 0.5f, w, h, sc(5), rgba(1, 1, 1, 0.10f));
    strokeRound(x + 0.5f, cy - h * 0.5f + 0.5f, w - 1.0f, h - 1.0f, sc(5), rgba(1, 1, 1, 0.45f));
    text(key, x, cy - h * 0.5f, w, h, fmt, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
    return w;
}

// ---------------------------------------------------------------------------------------------------------------
// The 3D Tactical Hangar Staging Bay
// ---------------------------------------------------------------------------------------------------------------

void Renderer::renderMenuScene(const FrameParams& fp) {
    ID3D11RenderTargetView* rtv = msaaRtv_ ? msaaRtv_ : hdrRtv_;
    D3D11_VIEWPORT vp{0, 0, float(sceneW_), float(sceneH_), 0, 1};
    const float t = fp.time;
    const float dt = clampf(fp.dt > 0.0f ? fp.dt : 0.016f, 0.001f, 0.05f);

    // Smooth damped mouse-parallax layered onto slow cinematic breathing & dolly.
    const float nx = clampf(float(fp.mouse.x) / std::max(1.0f, float(width_)) - 0.5f, -0.5f, 0.5f);
    const float ny = clampf(float(fp.mouse.y) / std::max(1.0f, float(height_)) - 0.5f, -0.5f, 0.5f);
    const float kPar = 1.0f - std::exp(-dt * 4.5f);
    menuCamX_ += (nx * 0.32f - menuCamX_) * kPar;
    menuCamY_ += (-ny * 0.14f - menuCamY_) * kPar;

    // Frame the two operators cleanly on the right two-thirds of the viewport beside the command card.
    const float fov = 0.48f;
    const Vec3 target{0.08f, 1.04f, -0.18f};
    const float dist = 6.25f;
    const float freeCentre = float(width_) * 0.665f;
    const float offsetNdc = (freeCentre / float(width_)) * 2.0f - 1.0f;
    const float aspect = float(width_) / std::max(1.0f, float(height_));
    const float side = offsetNdc * std::tan(fov * 0.5f) * aspect * dist;
    const float drift = std::sin(t * 0.12f) * 0.36f + menuCamX_;
    const float breathe = 0.06f * std::sin(t * 0.18f) + 0.025f * std::cos(t * 0.35f) + menuCamY_;
    const float dolly = std::sin(t * 0.08f) * 0.20f;
    const Vec3 eye = target + Vec3{side + drift, 0.06f + breathe, dist + dolly};
    const Vec3 look = target + Vec3{side, 0.0f, 0.0f} - eye;
    setCamera(eye, std::atan2(look.x, look.z), std::asin(std::clamp(look.y / std::max(1e-4f, length(look)), -1.0f, 1.0f)), fov,
              0.05f, 80.0f);

    // Rich studio 3-point lighting: warm tungsten-amber key from left, tactical ice-cyan rim from right, crisp overhead fill.
    const Vec3 savedSun = sunDir_;
    Vec3 savedAmb[6];
    for (int i = 0; i < 6; ++i) savedAmb[i] = ambCube_[i];
    sunDir_ = normalize(Vec3{-0.52f, 0.66f, 0.54f});
    const Vec3 amb[6] = {{0.10f, 0.28f, 0.42f}, {0.42f, 0.25f, 0.10f}, {0.34f, 0.36f, 0.40f},
                         {0.04f, 0.05f, 0.07f}, {0.26f, 0.28f, 0.33f}, {0.10f, 0.18f, 0.30f}};
    for (int i = 0; i < 6; ++i) ambCube_[i] = amb[i];
    useShadowMap_ = false;
    aoUse_ = false;

    float clear[4] = {0.012f, 0.016f, 0.025f, 1.0f};
    ctx_->ClearRenderTargetView(rtv, clear);
    ctx_->ClearDepthStencilView(dsv_, D3D11_CLEAR_DEPTH, 1.0f, 0);
    ctx_->OMSetRenderTargets(1, &rtv, dsv_);
    ctx_->RSSetViewports(1, &vp);

    // Hangar floor deck + stepped two-tier tactical briefing dais.
    const Mat4 up = Mat4::rotationX(kPi * 0.5f);
    setMaterial({0.36f, 48.0f, 0.05f, 1.0f});
    drawMesh(cyl_, Mat4::scale(34.0f, 34.0f, 0.02f) * up * Mat4::translation(0.0f, -0.07f, 0.0f), {0.026f, 0.030f, 0.038f});
    // Outer metallic plinth lip + inner brushed tactical pad.
    drawMesh(cyl_, Mat4::scale(6.8f, 6.8f, 0.04f) * up * Mat4::translation(0.0f, -0.04f, -0.25f), {0.052f, 0.058f, 0.070f});
    drawMesh(cyl_, Mat4::scale(5.6f, 5.6f, 0.045f) * up * Mat4::translation(0.0f, -0.022f, -0.25f), {0.078f, 0.085f, 0.100f});
    resetMaterial();

    // Split glowing perimeter trim around the staging dais (amber on player's side, cyan on rival's side).
    {
        const int segs = 56;
        const float r = 2.84f;
        for (int k = 0; k < segs; ++k) {
            const float a = (k + 0.5f) * kTwoPi / segs;
            const float sx = std::sin(a) * r, sz = -0.25f + std::cos(a) * r;
            const float mix = clampf(0.5f - sx * 0.25f, 0.0f, 1.0f);
            const Vec3 col{lerpf(1.0f, 0.22f, mix), lerpf(0.60f, 0.80f, mix), lerpf(0.14f, 1.0f, mix)};
            const float segL = kTwoPi * r / segs * 0.72f;
            drawMesh(cube_, Mat4::scale(segL, 0.012f, 0.024f) * Mat4::rotationY(a) * Mat4::translation(sx, 0.002f, sz), col * 0.42f, 1.0f, true);
        }
    }

    // Subtle floor tactical alignment strips leading toward the dais.
    for (int sideSign : {-1, 1}) {
        const Vec3 stripCol = sideSign > 0 ? Vec3{1.0f, 0.58f, 0.14f} * 0.26f : Vec3{0.22f, 0.78f, 1.0f} * 0.26f;
        drawMesh(cube_, Mat4::scale(0.022f, 0.006f, 5.2f) * Mat4::translation(sideSign * 3.15f, -0.052f, -1.6f), stripCol, 1.0f, true);
    }

    // Architectural hangar rear bay wall + vertical structural steel buttresses + overhead gantry truss.
    setMaterial({0.14f, 18.0f, 0.03f, 1.0f});
    drawMesh(cube_, Mat4::scale(44.0f, 15.0f, 0.3f) * Mat4::translation(0.0f, 6.2f, -6.6f), {0.024f, 0.028f, 0.036f});
    for (int p = -2; p <= 2; ++p) {
        const float px = p * 2.45f;
        drawMesh(cube_, Mat4::scale(0.36f, 7.6f, 0.55f) * Mat4::translation(px, 3.6f, -6.22f), {0.044f, 0.050f, 0.062f});
        drawMesh(cube_, Mat4::scale(0.46f, 0.28f, 0.72f) * Mat4::translation(px, 0.14f, -6.14f), {0.058f, 0.064f, 0.078f});
    }
    // Overhead lighting gantry beam spanning the bay.
    drawMesh(cube_, Mat4::scale(16.0f, 0.24f, 0.36f) * Mat4::translation(0.0f, 3.85f, -4.6f), {0.040f, 0.046f, 0.058f});
    drawMesh(cube_, Mat4::scale(16.0f, 0.12f, 0.22f) * Mat4::translation(0.0f, 4.35f, -4.6f), {0.034f, 0.040f, 0.050f});
    // Low-profile armored equipment monoliths flanking the mid-background for strong 3D depth parallax.
    drawMesh(cube_, Mat4::scale(1.15f, 0.85f, 0.65f) * Mat4::rotationY(0.32f) * Mat4::translation(2.85f, 0.40f, -2.95f), {0.048f, 0.052f, 0.060f});
    drawMesh(cube_, Mat4::scale(0.75f, 0.55f, 0.55f) * Mat4::rotationY(0.22f) * Mat4::translation(3.55f, 0.25f, -2.25f), {0.042f, 0.046f, 0.054f});
    drawMesh(cube_, Mat4::scale(1.20f, 0.90f, 0.70f) * Mat4::rotationY(-0.38f) * Mat4::translation(-2.95f, 0.42f, -3.15f), {0.045f, 0.052f, 0.064f});
    drawMesh(cube_, Mat4::scale(0.72f, 0.52f, 0.55f) * Mat4::rotationY(-0.24f) * Mat4::translation(-3.65f, 0.24f, -2.40f), {0.038f, 0.044f, 0.056f});
    resetMaterial();

    // Emissive architectural light strips: dual-tone vertical blades, overhead gantry fixtures, and crisp horizon bar.
    for (int k = 0; k < 7; ++k) {
        const float sx = 0.75f + k * 0.92f;
        const float hgt = 3.55f - (k % 3) * 0.68f;
        const float b = (0.58f + 0.22f * std::sin(t * 0.85f + k * 1.25f)) * (1.0f - k * 0.095f);
        drawMesh(cube_, Mat4::scale(0.045f, hgt, 0.02f) * Mat4::translation(sx, 0.42f + hgt * 0.5f, -6.38f), Vec3{1.0f, 0.58f, 0.14f} * b, 1.0f, true);
        drawMesh(cube_, Mat4::scale(0.045f, hgt, 0.02f) * Mat4::translation(-sx, 0.42f + hgt * 0.5f, -6.38f), Vec3{0.20f, 0.76f, 1.0f} * b, 1.0f, true);
    }
    // Overhead gantry light bars (amber left, cyan right).
    drawMesh(cube_, Mat4::scale(1.6f, 0.04f, 0.10f) * Mat4::translation(1.3f, 3.71f, -4.55f), Vec3{1.0f, 0.74f, 0.38f} * 0.95f, 1.0f, true);
    drawMesh(cube_, Mat4::scale(1.6f, 0.04f, 0.10f) * Mat4::translation(-1.3f, 3.71f, -4.55f), Vec3{0.35f, 0.85f, 1.0f} * 0.95f, 1.0f, true);
    drawMesh(cube_, Mat4::scale(15.0f, 0.025f, 0.02f) * Mat4::translation(0.0f, 0.28f, -6.38f), Vec3{0.55f, 0.60f, 0.68f} * 0.38f, 1.0f, true);

    // Double concentric counter-rotating Vectorpoint floor reticles under both operators.
    auto ring = [&](const Vec3& c, float r, const Vec3& col, float strength, int n, float fillFrac, float rot) {
        for (int k = 0; k < n; ++k) {
            const float a = rot + (k + 0.5f) * kTwoPi / n;
            const float seg = kTwoPi * r / n * fillFrac;
            drawMesh(cube_, Mat4::scale(seg, 0.011f, 0.028f) * Mat4::rotationY(a) * Mat4::translation(c.x + std::sin(a) * r, 0.006f, c.z + std::cos(a) * r),
                     col * strength, 1.0f, true);
        }
    };
    const float pulse = 0.5f + 0.5f * std::sin(t * 1.6f);
    ring(kSoldierAt, 0.54f, {1.0f, 0.64f, 0.18f}, 0.65f + 0.22f * pulse, 36, 0.65f, t * 0.08f);
    ring(kSoldierAt, 0.70f, {1.0f, 0.64f, 0.18f}, 0.28f + 0.10f * pulse, 12, 0.26f, -t * 0.14f);
    ring(kRobotAt, 0.58f, {0.26f, 0.84f, 1.0f}, 0.65f + 0.22f * (1.0f - pulse), 36, 0.65f, -t * 0.08f);
    ring(kRobotAt, 0.74f, {0.26f, 0.84f, 1.0f}, 0.28f + 0.10f * (1.0f - pulse), 12, 0.26f, t * 0.14f);

    // The two live 3D operators idling at the low ready: your operator with your equipped rifle & custom skin/wrap,
    // and the OPFOR rival holding a contrasting factory-finish rifle so your custom loadout stands out as the centerpiece.
    menuTag_[0].ok = menuTag_[1].ok = false;
    const WeaponId myGun = fp.settings->primaryPick;
    const int mySkin = fp.settings->skins[static_cast<int>(myGun)];
    const WeaponId rivalGun = (myGun == WeaponId::M4A4) ? WeaponId::M4A1S : WeaponId::M4A4;
    auto stand = [&](int slot, const Vec3& at, float yaw, int team, int tag, WeaponId w, int skin) {
        if (slot < 0 || !models_.hasCharacter(slot)) return;
        CharacterAnim anim;
        anim.time = t + tag * 1.7f;
        const Team side = team == 0 ? Team::T : Team::CT;
        bool armed = w != WeaponId::None && models_.weapon(w, side);
        anim.armed = armed;
        Mat4 gunLocal = Mat4::identity();
        if (armed) {
            anim.pitch = kMenuGunPitch;
            const CharacterMotion motion = computeCharacterMotion(anim);
            const WeaponHold hold =
                computeWeaponHold(weaponRig(w, side), getWeaponSpec(w).category, motion, anim.pitch, 0.0f, 0.0f, 0.0f, 0.0f);
            gunLocal = hold.gun;
            anim.ikRight = true;
            anim.handR = hold.handR;
            anim.handL = hold.handL;
            anim.ikLeft = hold.ikLeft;
            anim.aimTwist = hold.twist;
        }
        Mat4 bones[kMaxSkinBones];
        int boneCount = 0;
        if (!models_.poseCharacter(slot, anim, bones, boneCount)) return;
        const float scl = models_.characterScale(slot);
        const float lift = -std::min(0.0f, models_.characterFoot(slot));
        const Mat4 world = Mat4::translation(0, lift, 0) * Mat4::scale(scl, scl, scl) * Mat4::rotationY(yaw) * Mat4::translation(at.x, at.y, at.z);
        setMaterial({0.10f, 16.0f, 0.08f, 1.08f});
        drawModelParts(models_.characterParts(slot), world, bones, boneCount, 1.0f, team);
        resetMaterial();
        if (armed) drawWeaponModel(w, gunLocal * world, 1.0f, false, {}, side, skin);
        queueAlpha(Mat4::scale(0.64f, 0.004f, 0.50f) * Mat4::translation(at.x, 0.004f, at.z), {0, 0, 0}, 0.55f, true, true, at);
        float sx, sy;
        if (worldToScreen(at + Vec3{0.0f, -0.06f, 0.52f}, sx, sy)) menuTag_[tag] = {sx, sy, true};
    };
    stand(fp.menuHero[0], kSoldierAt, kSoldierYaw, 0, 0, myGun, mySkin);
    stand(fp.menuHero[1], kRobotAt, -0.42f, 1, 1, rivalGun, 0);

    // Soft feathered studio backlight halos behind each operator (layered ultra-low-alpha spheres -> smooth volumetric falloff, zero hard edges).
    for (int layer = 0; layer < 5; ++layer) {
        const float r = 1.05f + layer * 0.42f;
        const float a = 0.011f / (1.0f + layer * 0.25f);
        queueAlpha(Mat4::scale(r * 0.95f, r * 1.45f, r * 0.5f) * Mat4::translation(0.95f, 1.65f, -3.4f),
                   {1.0f, 0.62f, 0.18f}, a, true, true, {0.95f, 1.65f, -3.4f - layer * 0.05f});
        queueAlpha(Mat4::scale(r * 0.95f, r * 1.45f, r * 0.5f) * Mat4::translation(-1.05f, 1.65f, -3.6f),
                   {0.22f, 0.80f, 1.0f}, a, true, true, {-1.05f, 1.65f, -3.6f - layer * 0.05f});
    }

    // Floating atmospheric light-shaft dust motes tinted warm amber on the operator side and cool cyan on the rival side.
    auto menuHash = [](int a, int b) -> float {
        uint32_t h = static_cast<uint32_t>(a) * 747796405u + static_cast<uint32_t>(b) * 2891336453u + 277803737u;
        h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
        h ^= h >> 22u;
        return float(h & 0xFFFFu) / 65535.0f;
    };
    for (int i = 0; i < 52; ++i) {
        const float s0 = menuHash(i, 71);
        const float s1 = menuHash(i, 137);
        const float s2 = menuHash(i, 211);
        const float px = (s0 - 0.5f) * 8.0f + std::sin(t * (0.26f + 0.20f * s1) + i * 1.7f) * 0.45f;
        const float py = 0.20f + std::fmod(s1 * 3.4f + t * (0.048f + 0.042f * s2), 3.4f);
        const float pz = -4.6f + s2 * 6.8f + std::cos(t * (0.20f + 0.16f * s0) + i * 2.1f) * 0.35f;
        const float sz = 0.012f + 0.015f * menuHash(i, 313);
        const float tw = 0.18f + 0.26f * (0.5f + 0.5f * std::sin(t * (1.0f + s2 * 1.4f) + i * 2.7f));
        const float sideMix = clampf(0.5f - px * 0.22f, 0.0f, 1.0f);
        const Vec3 col = Vec3{lerpf(1.0f, 0.30f, sideMix), lerpf(0.68f, 0.85f, sideMix), lerpf(0.24f, 1.0f, sideMix)} * 1.40f;
        queueAlpha(Mat4::scale(sz, sz, sz) * Mat4::translation(px, py, pz), col, tw, true, true, {px, py, pz});
    }

    flushAlpha();

    sunDir_ = savedSun;
    for (int i = 0; i < 6; ++i) ambCube_[i] = savedAmb[i];
    fixedExposure_ = 1.0f;
    postProcess(fp.dt);
    fixedExposure_ = 0.0f;

    beginHud();
    if (fp.mode == ScreenMode::Multiplayer && fp.net) drawMultiplayer(fp);
    else if (fp.menuSettingsOpen && fp.settings)
        drawPauseMenu(*fp.settings, fp.muted, false, fp.mouse, false, fp.settingsTab, true, fp.rebindAction, fp.keybindScroll);
    else drawMainMenu(fp);
    endHud();
    captureIfRequested();
    presentFrame();
}

// ---------------------------------------------------------------------------------------------------------------
// Multiplayer Lobby
// ---------------------------------------------------------------------------------------------------------------

void Renderer::drawMultiplayer(const FrameParams& fp) {
    const NetScreen& n = *fp.net;
    const POINT mouse = fp.mouse;
    const float W = float(width_), H = float(height_);
    fillRect(0, 0, W, H, rgba(0.01f, 0.012f, 0.018f, n.inSession ? 0.72f : 0.35f));
    fillRect(0, 0, W * 0.22f, H, rgba(0.01f, 0.012f, 0.018f, 0.86f));
    fillGradient(W * 0.22f, 0, W * 0.36f, H, rgba(0.01f, 0.012f, 0.018f, 0.86f), rgba(0.01f, 0.012f, 0.018f, 0.0f), false);

    const float x = sc(80), w = sc(520);
    float y = std::max(sc(40), H * 0.5f - sc(390));
    fillRect(x, y, sc(56), sc(4), kAmber);
    fillRect(x + sc(62), y, sc(18), sc(4), kCyan);
    y += sc(10);
    textS("MULTIPLAYER", x - sc(2), y, sc(760), sc(80), tfHuge_, kWhite);
    y += sc(84);

    auto field = [&](const char* label, const std::string& value, int id, const char* hint) {
        text(label, x, y, w, sc(22), tfSmall_, kFaint);
        y += sc(24);
        const float fh = sc(46);
        const bool on = n.focus == id;
        const bool hov = mouse.x >= x && mouse.x <= x + w && mouse.y >= y && mouse.y <= y + fh;
        fillRound(x, y, w, fh, sc(8), hov || on ? rgba(0.14f, 0.16f, 0.20f, 0.92f) : kGlass);
        strokeRound(x + 0.5f, y + 0.5f, w - 1, fh - 1, sc(8), on ? kAmber : kEdge);
        if (value.empty() && !on) text(hint, x + sc(14), y, w - sc(28), fh, tfBody_, kFaint);
        else text(value + (on && std::fmod(fp.time, 1.0f) < 0.55f ? "|" : ""), x + sc(14), y, w - sc(28), fh, tfMed_, kWhite);
        clickTargets_.push_back({x, y, w, fh, {UiAction::NetField, id}});
        y += fh + sc(14);
    };
    auto statusLine = [&](float at) {
        if (!n.status.empty()) text(n.status, x, at, w, sc(48), tfSmall_, n.connecting ? kAmber : rgba(1.0f, 0.45f, 0.4f));
    };

    if (!n.inSession || n.connecting) {
        field("YOUR NAME", n.name, 1, "Player");
        fillRect(x, y + sc(2), w, sc(1), kEdge);
        y += sc(14);
        text("HOST A GAME", x, y, w, sc(26), tfMed_, kWhite);
        y += sc(28);
        text("Uses the objective, map and team size from the main menu.", x, y, w, sc(22), tfSmall_, kDim);
        y += sc(28);
        menuButton(x, y, w, sc(54), "HOST", {UiAction::NetHost, 0}, mouse, 1, tfMed_);
        y += sc(54) + sc(18);
        fillRect(x, y, w, sc(1), kEdge);
        y += sc(12);
        text("JOIN A GAME", x, y, w, sc(26), tfMed_, kWhite);
        y += sc(32);
        field("HOST'S ADDRESS", n.address, 2, "e.g. 192.168.1.20 or 203.0.113.7:27960");
        field("ROOM CODE", n.code, 3, "The 6 characters the host sees");
        menuButton(x, y, w, sc(54), n.connecting ? "CONNECTING..." : "JOIN", {n.connecting ? UiAction::NetLeave : UiAction::NetJoin, 0}, mouse, 1, tfMed_);
        y += sc(54) + sc(10);
        statusLine(y);
        menuButton(x, H - sc(76), sc(170), sc(46), "BACK", {UiAction::NetBack, 0}, mouse, 0, tfBody_);
        return;
    }

    // ---- the lobby: match settings on the left
    static const char* kModes[3] = {"CAPTURE THE FLAG", "BOMB", "100 POINTS"};
    const int pick = std::clamp(n.objective, 0, 2);
    text("OBJECTIVE", x, y, w, sc(22), tfSmall_, kFaint);
    y += sc(24);
    if (n.isHost && !n.matchRunning) {
        const float mh = sc(46);
        const float widths[3] = {w * 0.44f, w * 0.24f, w * 0.32f};
        fillRound(x, y, w, mh, sc(8), kGlass);
        float bx = x;
        for (int i = 0; i < 3; ++i) {
            const bool sel = pick == i, hov = mouse.x >= bx && mouse.x <= bx + widths[i] && mouse.y >= y && mouse.y <= y + mh;
            if (sel) fillRound(bx + sc(4), y + sc(4), widths[i] - sc(8), mh - sc(8), sc(6), kAmber);
            else if (hov) fillRound(bx + sc(4), y + sc(4), widths[i] - sc(8), mh - sc(8), sc(6), rgba(1, 1, 1, 0.08f));
            text(kModes[i], bx, y, widths[i], mh, tfBody_, sel ? rgba(0.08f, 0.06f, 0.03f) : (hov ? kWhite : kDim), DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({bx, y, widths[i], mh, {UiAction::SelectObjective, i}});
            bx += widths[i];
        }
        y += mh + sc(14);
        text("MAP", x, y, w, sc(22), tfSmall_, kFaint);
        y += sc(24);
        fillRound(x, y, w, mh, sc(8), kGlass);
        text(n.level, x + sc(50), y, w - sc(100), mh, tfMed_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
        for (int side = 0; side < 2; ++side) {
            const float ax = side == 0 ? x + sc(2) : x + w - sc(52);
            const bool hov = mouse.x >= ax && mouse.x <= ax + sc(50) && mouse.y >= y && mouse.y <= y + mh;
            text(side == 0 ? "\xE2\x80\xB9" : "\xE2\x80\xBA", ax, y - sc(3), sc(50), mh, tfLarge_, hov ? kAmber : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({ax, y, sc(50), mh, {side == 0 ? UiAction::LevelPrev : UiAction::LevelNext, 0}});
        }
        y += mh + sc(14);
        text("PLAYERS PER TEAM (AI SOLDIERS FILL THE REST)", x, y, w, sc(22), tfSmall_, kFaint);
        y += sc(24);
        const float seg = w / static_cast<float>(VersusConfig::kMaxTeam);
        fillRound(x, y, w, mh, sc(8), kGlass);
        for (int i = 0; i < VersusConfig::kMaxTeam; ++i) {
            const float sx = x + i * seg;
            const bool sel = n.teamSize == i + 1, hov = mouse.x >= sx && mouse.x <= sx + seg && mouse.y >= y && mouse.y <= y + mh;
            if (sel) fillRound(sx + sc(3), y + sc(4), seg - sc(6), mh - sc(8), sc(6), kAmber);
            else if (hov) fillRound(sx + sc(3), y + sc(4), seg - sc(6), mh - sc(8), sc(6), rgba(1, 1, 1, 0.08f));
            text(std::to_string(i + 1), sx, y, seg, mh, tfBody_, sel ? rgba(0.08f, 0.06f, 0.03f) : (hov ? kWhite : kDim), DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({sx, y, seg, mh, {UiAction::SelectTeamSize, i + 1}});
        }
        y += mh + sc(18);
    } else {
        char line[128];
        std::snprintf(line, sizeof(line), "%s  \xC2\xB7  %s  \xC2\xB7  %d vs %d", kModes[pick], n.level.c_str(), n.teamSize, n.teamSize);
        text(line, x, y, w, sc(30), tfMed_, kWhite);
        y += sc(44);
    }

    if (n.isHost) { // how to get people in
        const float ch = sc(170);
        fillRound(x, y, w, ch, sc(10), kGlass);
        strokeRound(x + 0.5f, y + 0.5f, w - 1, ch - 1, sc(10), kEdge);
        text("ROOM CODE", x + sc(18), y + sc(10), w, sc(20), tfSmall_, kFaint);
        text(n.roomCode, x + sc(18), y + sc(28), w, sc(44), tfLarge_, kAmber);
        char line[160];
        std::snprintf(line, sizeof(line), "Same network: join %s:%d", n.lanAddress.empty() ? "this PC's address" : n.lanAddress.c_str(), n.port);
        text(line, x + sc(18), y + sc(80), w - sc(36), sc(22), tfSmall_, kWhite);
        std::snprintf(line, sizeof(line), "Internet: forward UDP port %d on your router to this PC,", n.port);
        text(line, x + sc(18), y + sc(106), w - sc(36), sc(22), tfSmall_, kDim);
        text("then give friends your public IP address and the code.", x + sc(18), y + sc(130), w - sc(36), sc(22), tfSmall_, kDim);
        y += ch + sc(12);
    }
    statusLine(y);

    // ---- the two teams on the right
    const float px = std::max(x + w + sc(50), W * 0.42f), pw = W - px - sc(50), colGap = sc(18), colW = (pw - colGap) * 0.5f;
    const float top = std::max(sc(40), H * 0.5f - sc(390)), rowH = sc(36);
    for (int side = 0; side < 2; ++side) {
        const Team team = side == 0 ? Team::T : Team::CT;
        const D2D1_COLOR_F tc = side == 0 ? kAmber : kCyan;
        const float cx = px + side * (colW + colGap);
        const float ch = sc(64) + rowH * VersusConfig::kMaxTeam + sc(66);
        fillRound(cx, top, colW, ch, sc(12), kGlass);
        strokeRound(cx + 0.5f, top + 0.5f, colW - 1, ch - 1, sc(12), kEdge);
        fillRound(cx, top + sc(14), sc(4), sc(30), sc(2), tc);
        text(side == 0 ? "Team A" : "Team B", cx + sc(18), top + sc(10), colW - sc(30), sc(38), tfMed_, tc);
        float ry = top + sc(58);
        int count = 0;
        for (const NetScreenPlayer& p : n.players) {
            if (p.team != team) continue;
            ++count;
            if (p.me) fillRound(cx + sc(8), ry, colW - sc(16), rowH - sc(2), sc(6), rgba(0.98f, 0.64f, 0.16f, 0.14f));
            text(p.name, cx + sc(18), ry, colW - sc(130), rowH, tfBody_, kWhite);
            const std::string tag = p.host ? "HOST" : std::to_string(p.ping) + " ms";
            text(tag, cx, ry, colW - sc(18), rowH, tfSmall_, p.host ? kAmber : kDim, DWRITE_TEXT_ALIGNMENT_TRAILING);
            ry += rowH;
        }
        for (int i = count; i < n.teamSize && i < VersusConfig::kMaxTeam; ++i) {
            text("AI soldier", cx + sc(18), ry, colW - sc(40), rowH, tfBody_, kFaint);
            ry += rowH;
        }
        if (!n.matchRunning)
            menuButton(cx + sc(10), top + ch - sc(56), colW - sc(20), sc(46), "JOIN THIS TEAM", {UiAction::NetTeam, side}, mouse, 0, tfBody_);
    }

    const float by = H - sc(84);
    menuButton(x, by, sc(170), sc(52), "LEAVE", {UiAction::NetLeave, 0}, mouse, 0, tfMed_);
    if (n.isHost) {
        if (n.canStart) menuButton(x + sc(186), by, w - sc(186), sc(52), "START MATCH", {UiAction::NetStart, 0}, mouse, 1, tfMed_);
    } else {
        text(n.matchRunning ? "A match is running: you join the next one" : "Waiting for the host to start...", x + sc(190), by, w - sc(190), sc(52), tfBody_, kDim);
    }
}

// ---------------------------------------------------------------------------------------------------------------
// AAA Vectorpoint Main Menu
// ---------------------------------------------------------------------------------------------------------------

void Renderer::drawMainMenu(const FrameParams& fp) {
    const UiSettings& settings = *fp.settings;
    const POINT mouse = fp.mouse;
    const float W = float(width_), H = float(height_);

    // Cinematic edge vignettes: smooth left command backdrop, subtle right vignette, top & bottom framing.
    fillRect(0, 0, W * 0.19f, H, rgba(0.010f, 0.013f, 0.020f, 0.88f));
    fillGradient(W * 0.19f, 0, W * 0.36f, H, rgba(0.010f, 0.013f, 0.020f, 0.88f), rgba(0.010f, 0.013f, 0.020f, 0.0f), false);
    fillGradient(W * 0.84f, 0, W * 0.16f, H, rgba(0.010f, 0.013f, 0.020f, 0.0f), rgba(0.010f, 0.013f, 0.020f, 0.42f), false);
    fillGradient(0, H - sc(120), W, sc(120), rgba(0.0f, 0.0f, 0.0f, 0.0f), rgba(0.008f, 0.010f, 0.016f, 0.82f), true);

    // -------------------------------------------------------------------------
    // 1. AAA Full-Width Top Navigation Bar (PLAY | LOADOUT | OPERATORS | MAP BUILDER | SETTINGS)
    // -------------------------------------------------------------------------
    const float navH = sc(66);
    fillRect(0, 0, W, navH, rgba(0.024f, 0.029f, 0.042f, 0.88f));
    fillRect(0, navH - 1.0f, W, 1.0f, rgba(1, 1, 1, 0.12f));

    // Geometric Vectorpoint emblem (precision angled chevron converging on a cyan vector dot) + header wordmark.
    {
        const float ex = sc(34), ey = navH * 0.5f;
        const float r = sc(11);
        // Angled tactical chevron '>' pointing to the precision target dot.
        line(ex, ey - r, ex + sc(12), ey, kAmber, sc(3.0f));
        line(ex, ey + r, ex + sc(12), ey, kAmber, sc(3.0f));
        line(ex - sc(5), ey - r * 0.55f, ex + sc(2), ey, rgba(0.98f, 0.64f, 0.16f, 0.45f), sc(2.0f));
        line(ex - sc(5), ey + r * 0.55f, ex + sc(2), ey, rgba(0.98f, 0.64f, 0.16f, 0.45f), sc(2.0f));
        fillCircle(ex + sc(19), ey, sc(3.6f), kCyan);
        strokeRound(ex + sc(13), ey - sc(6), sc(12), sc(12), sc(6), rgba(0.28f, 0.84f, 1.0f, 0.35f), sc(1.2f));

        const float wx = ex + sc(34);
        const float vw = textWidth("VECTOR", tfMed_);
        text("VECTOR", wx, 0, vw + sc(6), navH, tfMed_, kWhite);
        text("POINT", wx + vw - sc(1), 0, sc(120), navH, tfMed_, kAmber);
    }

    // Center-left primary navigation tabs.
    {
        struct NavItem { const char* label; UiAction action; bool active; };
        const NavItem nav[] = {
            {"PLAY",        {UiAction::None, 0},           true},
            {"LOADOUT",     {UiAction::OpenLoadout, 0},    false},
            {"OPERATORS",   {UiAction::OpenCharacters, 0}, false},
            {"MAP BUILDER", {UiAction::OpenEditor, 0},     false},
            {"SETTINGS",    {UiAction::OpenSettings, 0},   false},
        };
        float nx = sc(310);
        for (const NavItem& it : nav) {
            const float tw = std::max(sc(104), textWidth(it.label, tfBody_) + sc(42));
            const bool hov = mouse.x >= nx && mouse.x <= nx + tw && mouse.y >= 0 && mouse.y <= navH;
            if (it.active) {
                fillGradient(nx, 0, tw, navH, rgba(0.98f, 0.64f, 0.16f, 0.16f), rgba(0.98f, 0.64f, 0.16f, 0.03f), true);
                fillRect(nx + sc(10), navH - sc(3), tw - sc(20), sc(3), kAmber);
            } else if (hov) {
                fillRect(nx, 0, tw, navH, rgba(1, 1, 1, 0.055f));
                fillRect(nx + sc(14), navH - sc(2), tw - sc(28), sc(2), rgba(1, 1, 1, 0.45f));
            }
            text(it.label, nx, 0, tw, navH, tfBody_, it.active ? kWhite : (hov ? kWhite : kDim), DWRITE_TEXT_ALIGNMENT_CENTER);
            if (!it.active) clickTargets_.push_back({nx, 0, tw, navH, it.action});
            nx += tw + sc(4);
        }
    }

    // Right side of top bar: Quit button + Callsign & Graphics Tier badge.
    {
        const float qW = sc(84), qH = sc(34), qX = W - sc(28) - qW, qY = (navH - qH) * 0.5f;
        const bool qHov = mouse.x >= qX && mouse.x <= qX + qW && mouse.y >= qY && mouse.y <= qY + qH;
        fillRound(qX, qY, qW, qH, sc(6), qHov ? rgba(0.92f, 0.24f, 0.20f, 0.26f) : rgba(1, 1, 1, 0.05f));
        strokeRound(qX + 0.5f, qY + 0.5f, qW - 1, qH - 1, sc(6), qHov ? kRed : rgba(1, 1, 1, 0.16f));
        text("QUIT", qX, qY, qW, qH, tfSmall_, qHov ? rgba(1.0f, 0.72f, 0.70f) : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({qX, qY, qW, qH, {UiAction::QuitGame, 0}});

        static const char* kPresets[] = {"LOW", "MED", "HIGH", "ULTRA"};
        const char* pTxt = (settings.graphicsPreset >= 0 && settings.graphicsPreset <= 3) ? kPresets[settings.graphicsPreset] : "CUSTOM";
        const std::string callsign = upperStr(settings.netName.empty() ? "OPERATOR" : settings.netName);
        const std::string badge = callsign + "   \xC2\xB7   " + pTxt + " DX11";
        const float bW = textWidth(badge, tfSmall_) + sc(40);
        const float bX = qX - sc(12) - bW;
        const bool bHov = mouse.x >= bX && mouse.x <= bX + bW && mouse.y >= qY && mouse.y <= qY + qH;
        fillRound(bX, qY, bW, qH, sc(6), bHov ? rgba(1, 1, 1, 0.09f) : rgba(1, 1, 1, 0.045f));
        strokeRound(bX + 0.5f, qY + 0.5f, bW - 1, qH - 1, sc(6), bHov ? kCyan : kEdge);
        fillCircle(bX + sc(15), navH * 0.5f, sc(3.5f), kCyan);
        text(badge, bX + sc(22), qY, bW - sc(30), qH, tfSmall_, kWhite);
        clickTargets_.push_back({bX, qY, bW, qH, {UiAction::OpenSettings, 0}});
    }

    // -------------------------------------------------------------------------
    // 2. Left Tactical Deployment Column
    // -------------------------------------------------------------------------
    const float x = sc(54), w = sc(476);
    const float footH = sc(46);
    const float availH = H - navH - footH;
    const float contentH = sc(730);
    float y = navH + std::max(sc(22), (availH - contentH) * 0.46f);

    // Hero Brand Lockup: micro-kicker + monumental two-tone VECTORPOINT wordmark.
    {
        fillRect(x, y + sc(7), sc(36), sc(3.5f), kAmber);
        fillRect(x + sc(41), y + sc(7), sc(10), sc(3.5f), kCyan);
        text("TACTICAL OPERATIONS  \xC2\xB7  SECTOR BRIEFING", x + sc(60), y - sc(1), sc(420), sc(20), tfSmall_, kDim);
        y += sc(20);
        const float vw = textWidth("VECTOR", tfTitle_);
        textS("VECTOR", x - sc(4), y, vw + sc(16), sc(104), tfTitle_, kWhite);
        textS("POINT", x - sc(4) + vw - sc(2), y, sc(340), sc(104), tfTitle_, kAmber);
        y += sc(106);
        // Thin glowing horizontal accent divider under the hero lockup.
        fillRect(x, y, sc(84), sc(2.5f), kAmber);
        fillRect(x + sc(88), y, sc(18), sc(2.5f), kCyan);
        fillRect(x + sc(112), y + sc(0.5f), w - sc(112), sc(1.0f), rgba(1, 1, 1, 0.12f));
        y += sc(16);
    }

    // Unified Frosted Glass Deployment Card with crisp tactical corner brackets.
    {
        const float cardY = y;
        const float cardH = sc(420);
        fillRound(x, cardY, w, cardH, sc(12), kGlassDeep);
        strokeRound(x + 0.5f, cardY + 0.5f, w - 1, cardH - 1, sc(12), rgba(1, 1, 1, 0.11f));
        // Subtle glowing corner L-brackets (modern AAA tactical frame signature).
        const float bl = sc(16), bt = sc(2.2f);
        fillRect(x, cardY, bl, bt, kAmber);
        fillRect(x, cardY, bt, bl, kAmber);
        fillRect(x + w - bl, cardY, bl, bt, kCyan);
        fillRect(x + w - bt, cardY, bt, bl, kCyan);
        fillRect(x, cardY + cardH - bt, bl, bt, rgba(0.98f, 0.64f, 0.16f, 0.45f));
        fillRect(x, cardY + cardH - bl, bt, bl, rgba(0.98f, 0.64f, 0.16f, 0.45f));
        fillRect(x + w - bl, cardY + cardH - bt, bl, bt, rgba(0.28f, 0.84f, 1.0f, 0.45f));
        fillRect(x + w - bt, cardY + cardH - bl, bt, bl, rgba(0.28f, 0.84f, 1.0f, 0.45f));

        const float ix = x + sc(18), iw = w - sc(36);
        float iy = cardY + sc(16);

        // ---- Section A: Game Mode / Objective
        {
            static const char* kModes[3] = {"CAPTURE THE FLAG", "BOMB", "100 POINTS"};
            static const char* kMeans[3] = {"Seize the enemy flag & hold your base circle for 7s. First to 3.",
                                            "Plant or defuse at Sites A & B. First to 3 rounds.",
                                            "High-tempo elimination combat. First squad to 100."};
            const int pick = std::clamp(settings.objective, 0, 2);
            text("GAME MODE", ix, iy, sc(200), sc(20), tfSmall_, kFaint);
            iy += sc(22);
            const float mh = sc(44);
            fillRound(ix, iy, iw, mh, sc(7), rgba(1, 1, 1, 0.04f));
            strokeRound(ix + 0.5f, iy + 0.5f, iw - 1, mh - 1, sc(7), kEdge);
            const float widths[3] = {iw * 0.44f, iw * 0.24f, iw * 0.32f};
            float bx = ix;
            for (int i = 0; i < 3; ++i) {
                const float seg = widths[i];
                const bool sel = pick == i;
                const bool hov = mouse.x >= bx && mouse.x <= bx + seg && mouse.y >= iy && mouse.y <= iy + mh;
                if (sel) fillRound(bx + sc(3), iy + sc(3), seg - sc(6), mh - sc(6), sc(5), kAmber);
                else if (hov) fillRound(bx + sc(3), iy + sc(3), seg - sc(6), mh - sc(6), sc(5), rgba(1, 1, 1, 0.08f));
                text(kModes[i], bx, iy, seg, mh, tfBody_, sel ? rgba(0.07f, 0.05f, 0.03f) : (hov ? kWhite : kDim),
                     DWRITE_TEXT_ALIGNMENT_CENTER);
                clickTargets_.push_back({bx, iy, seg, mh, {UiAction::SelectObjective, i}});
                bx += seg;
            }
            iy += mh + sc(5);
            text(kMeans[pick], ix + sc(2), iy, iw, sc(20), tfSmall_, kDim);
            iy += sc(28);
        }

        fillRect(ix, iy, iw, 1.0f, rgba(1, 1, 1, 0.07f));
        iy += sc(12);

        // ---- Section B: Deployment Sector (Map) + Live Lighting Mood Chip
        {
            text("DEPLOYMENT MAP", ix, iy, sc(200), sc(20), tfSmall_, kFaint);
            static const char* kMoodNames[] = {"DAYLIGHT", "GOLDEN HOUR", "OVERCAST", "NIGHT OPS"};
            const int mIdx = std::clamp(settings.lightingMood, 0, 3);
            const std::string moodStr = std::string("MOOD: ") + kMoodNames[mIdx];
            const float mw = textWidth(moodStr, tfSmall_) + sc(20), mh = sc(22);
            const float mx = ix + iw - mw, my = iy - sc(1);
            const bool mHov = mouse.x >= mx && mouse.x <= mx + mw && mouse.y >= my && mouse.y <= my + mh;
            fillRound(mx, my, mw, mh, sc(11), mHov ? rgba(0.28f, 0.84f, 1.0f, 0.24f) : rgba(0.28f, 0.84f, 1.0f, 0.11f));
            strokeRound(mx + 0.5f, my + 0.5f, mw - 1, mh - 1, sc(11), mHov ? kCyan : rgba(0.28f, 0.84f, 1.0f, 0.35f));
            text(moodStr, mx, my, mw, mh, tfSmall_, kCyan, DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({mx, my, mw, mh, {UiAction::CycleLightingMood, 0}});
            iy += sc(24);

            const float bh = sc(44);
            fillRound(ix, iy, iw, bh, sc(7), rgba(1, 1, 1, 0.04f));
            strokeRound(ix + 0.5f, iy + 0.5f, iw - 1, bh - 1, sc(7), kEdge);
            text(upperStr(fp.levelName), ix + sc(48), iy, iw - sc(96), bh, tfMed_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
            auto arrow = [&](float ax, const char* s, UiAction a) {
                const bool hov = mouse.x >= ax && mouse.x <= ax + sc(46) && mouse.y >= iy && mouse.y <= iy + bh;
                if (hov) fillRound(ax + sc(3), iy + sc(3), sc(40), bh - sc(6), sc(5), rgba(1, 1, 1, 0.08f));
                text(s, ax, iy - sc(3), sc(46), bh, tfLarge_, hov ? kAmber : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
                clickTargets_.push_back({ax, iy, sc(46), bh, a});
            };
            arrow(ix + sc(2), "\xE2\x80\xB9", {UiAction::LevelPrev, 0});
            arrow(ix + iw - sc(48), "\xE2\x80\xBA", {UiAction::LevelNext, 0});
            iy += bh + sc(14);
        }

        fillRect(ix, iy, iw, 1.0f, rgba(1, 1, 1, 0.07f));
        iy += sc(12);

        // ---- Section C: Squad Size (1..12 per side)
        {
            const int n = std::clamp(settings.teamSize, 1, VersusConfig::kMaxTeam);
            char lineBuf[96];
            std::snprintf(lineBuf, sizeof(lineBuf), "%dv%d  \xC2\xB7  2 RESPAWNS EACH", n, n);
            text("SQUAD SIZE", ix, iy, sc(180), sc(20), tfSmall_, kFaint);
            text(lineBuf, ix, iy, iw, sc(20), tfSmall_, kAmber, DWRITE_TEXT_ALIGNMENT_TRAILING);
            iy += sc(24);
            const float bh = sc(40);
            const float seg = iw / static_cast<float>(VersusConfig::kMaxTeam);
            fillRound(ix, iy, iw, bh, sc(7), rgba(1, 1, 1, 0.04f));
            strokeRound(ix + 0.5f, iy + 0.5f, iw - 1, bh - 1, sc(7), kEdge);
            for (int i = 0; i < VersusConfig::kMaxTeam; ++i) {
                const float bx = ix + i * seg;
                const bool sel = n == i + 1;
                const bool hov = mouse.x >= bx && mouse.x <= bx + seg && mouse.y >= iy && mouse.y <= iy + bh;
                if (sel) fillRound(bx + sc(2.5f), iy + sc(3), seg - sc(5), bh - sc(6), sc(5), kAmber);
                else if (hov) fillRound(bx + sc(2.5f), iy + sc(3), seg - sc(5), bh - sc(6), sc(5), rgba(1, 1, 1, 0.08f));
                text(std::to_string(i + 1), bx, iy, seg, bh, tfBody_, sel ? rgba(0.07f, 0.05f, 0.03f) : (hov ? kWhite : kDim),
                     DWRITE_TEXT_ALIGNMENT_CENTER);
                clickTargets_.push_back({bx, iy, seg, bh, {UiAction::SelectTeamSize, i + 1}});
            }
            iy += bh + sc(14);
        }

        fillRect(ix, iy, iw, 1.0f, rgba(1, 1, 1, 0.07f));
        iy += sc(12);

        // ---- Section D: Equipped Loadout Quick Card
        {
            const float bh = sc(60);
            const bool hov = mouse.x >= ix && mouse.x <= ix + iw && mouse.y >= iy && mouse.y <= iy + bh;
            fillRound(ix, iy, iw, bh, sc(8), hov ? rgba(0.13f, 0.16f, 0.21f, 0.92f) : rgba(1, 1, 1, 0.045f));
            strokeRound(ix + 0.5f, iy + 0.5f, iw - 1, bh - 1, sc(8), hov ? rgba(0.98f, 0.64f, 0.16f, 0.65f) : kEdge);
            fillRound(ix, iy + sc(10), sc(3), bh - sc(20), sc(1.5f), kAmber);
            text("ACTIVE LOADOUT", ix + sc(14), iy + sc(7), sc(180), sc(18), tfSmall_, kFaint);
            const std::string loLabel = std::string(getWeaponSpec(settings.primaryPick).name) + "  \xC2\xB7  " +
                                        getWeaponSpec(settings.secondaryPick).name;
            text(loLabel, ix + sc(14), iy + sc(25), iw - sc(72), sc(28), tfMed_, kWhite);
            const int sk = settings.skins[static_cast<int>(settings.primaryPick)];
            if (sk > 0) {
                const std::string fin = finishLabel(sk, settings.wraps);
                const float fw = textWidth(fin, tfSmall_) + sc(18);
                fillRound(ix + iw - sc(46) - fw, iy + sc(18), fw, sc(24), sc(12), rgba(0.98f, 0.64f, 0.16f, 0.16f));
                text(fin, ix + iw - sc(46) - fw, iy + sc(18), fw, sc(24), tfSmall_, kAmber, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            text("\xE2\x80\xBA", ix + iw - sc(38), iy, sc(28), bh, tfLarge_, hov ? kAmber : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({ix, iy, iw, bh, {UiAction::OpenLoadout, 0}});
        }

        y = cardY + cardH + sc(18);
    }

    // -------------------------------------------------------------------------
    // 3. Hero DEPLOY Action Cluster
    // -------------------------------------------------------------------------
    {
        const float bh = sc(70);
        const bool hov = mouse.x >= x && mouse.x <= x + w && mouse.y >= y && mouse.y <= y + bh;
        const float glow = 0.5f + 0.5f * std::sin(fp.time * 2.5f);
        for (int k = 3; k >= 1; --k)
            strokeRound(x - sc(2.2f * k), y - sc(2.2f * k), w + sc(4.4f * k), bh + sc(4.4f * k), sc(10.0f + 2.0f * k),
                        rgba(0.98f, 0.64f, 0.16f, (0.11f + 0.10f * glow) / k), sc(2));
        fillRound(x, y, w, bh, sc(9), hov ? kGold : kAmber);
        fillRound(x + sc(2), y + sc(2), w - sc(4), sc(3), sc(1.5f), rgba(1.0f, 0.96f, 0.82f, hov ? 0.62f : 0.42f));
        strokeRound(x + 0.5f, y + 0.5f, w - 1, bh - 1, sc(9), rgba(1.0f, 0.90f, 0.64f, hov ? 0.95f : 0.65f), sc(1.5f));
        text("DEPLOY", x, y + sc(4), w, sc(42), tfLarge_, rgba(0.06f, 0.05f, 0.03f), DWRITE_TEXT_ALIGNMENT_CENTER);
        char sub[64];
        std::snprintf(sub, sizeof(sub), "LAUNCH %d VS %d MATCH", settings.teamSize, settings.teamSize);
        text(sub, x, y + sc(44), w, sc(20), tfSmall_, rgba(0.14f, 0.10f, 0.04f, 0.85f), DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({x, y, w, bh, {UiAction::StartMatch, 0}});
        y += bh + sc(12);
    }
    // Secondary match modes: MULTIPLAYER & TEST PLAY.
    {
        const float bh = sc(46), gap = sc(10), bw = (w - gap) * 0.5f;
        const bool mpHov = menuButton(x, y, bw, bh, "MULTIPLAYER", {UiAction::OpenMultiplayer, 0}, mouse, 0, tfMed_);
        fillCircle(x + sc(22), y + bh * 0.5f, sc(4.0f), mpHov ? kCyan : rgba(0.28f, 0.84f, 1.0f, 0.72f));
        menuButton(x + bw + gap, y, bw, bh, "TEST PLAY", {UiAction::StartTestPlay, 0}, mouse, 0, tfMed_);
    }

    // -------------------------------------------------------------------------
    // 4. Right-Side Live 3D Stage Framing & Operator Dossier Plaques
    // -------------------------------------------------------------------------
    {
        // Minimalist top-right tactical telemetry readout.
        const float tx = W - sc(282), ty = navH + sc(20), tw = sc(248);
        fillRect(tx + tw - sc(26), ty, sc(26), sc(2), rgba(0.28f, 0.84f, 1.0f, 0.55f));
        fillRect(tx + tw - sc(2), ty, sc(2), sc(26), rgba(0.28f, 0.84f, 1.0f, 0.55f));
        text("HANGAR BAY 04  \xC2\xB7  LIVE FEED", tx, ty + sc(6), tw - sc(12), sc(18), tfSmall_, kFaint, DWRITE_TEXT_ALIGNMENT_TRAILING);
        if (!gpuName_.empty()) {
            char gbuf[64];
            std::snprintf(gbuf, sizeof(gbuf), "%ux MSAA  \xC2\xB7  %dx%d", msaaSamples_, sceneW_, sceneH_);
            text(gbuf, tx, ty + sc(24), tw - sc(12), sc(18), tfSmall_, rgba(0.28f, 0.84f, 1.0f, 0.72f), DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
    }

    auto operatorCard = [&](int i, const char* kicker, const std::string& name, const std::string& sub, D2D1_COLOR_F c, bool clickable) {
        if (!menuTag_[i].ok || name.empty()) return;
        const float cw = std::max(sc(196), std::max(textWidth(name, tfMed_), textWidth(sub, tfSmall_)) + sc(48));
        const float ch = sub.empty() ? sc(54) : sc(72);
        const float cx = clampf(menuTag_[i].x - cw * 0.5f, x + w + sc(24), W - cw - sc(24));
        const float cy = std::min(menuTag_[i].y + sc(6), H - footH - ch - sc(14));
        const bool hov = clickable && mouse.x >= cx && mouse.x <= cx + cw && mouse.y >= cy && mouse.y <= cy + ch;
        fillRound(cx, cy, cw, ch, sc(8), hov ? rgba(0.10f, 0.12f, 0.16f, 0.92f) : rgba(0.032f, 0.039f, 0.055f, 0.86f));
        strokeRound(cx + 0.5f, cy + 0.5f, cw - 1, ch - 1, sc(8), hov ? c : rgba(c.r, c.g, c.b, 0.36f));
        fillRound(cx, cy + sc(8), sc(3.5f), ch - sc(16), sc(2), c);
        text(kicker, cx + sc(14), cy + sc(7), cw - sc(20), sc(16), tfSmall_, c);
        textS(name, cx + sc(14), cy + sc(23), cw - sc(20), sc(28), tfMed_, kWhite);
        if (!sub.empty()) text(sub, cx + sc(14), cy + sc(49), cw - sc(20), sc(16), tfSmall_, kDim);
        if (clickable) clickTargets_.push_back({cx, cy, cw, ch, {UiAction::OpenCharacters, 0}});
    };
    operatorCard(0, "YOUR OPERATOR", fp.menuHeroName[0], getWeaponSpec(settings.primaryPick).name, kAmber, true);
    operatorCard(1, "OPFOR RIVAL", fp.menuHeroName[1], "SQUAD LEADER", kCyan, false);

    // -------------------------------------------------------------------------
    // 5. Edge-to-Edge Frosted Bottom Key-Hint Dock (live custom keybindings)
    // -------------------------------------------------------------------------
    {
        const float fy = H - footH;
        fillRect(0, fy, W, footH, rgba(0.020f, 0.024f, 0.034f, 0.84f));
        fillRect(0, fy, W, 1.0f, rgba(1, 1, 1, 0.10f));

        const KeyBinds defBinds;
        const KeyBinds& kb = fp.settings ? fp.settings->binds : defBinds;
        const std::string moveKeys = keyName(kb.key(BindAction::MoveForward)) + keyName(kb.key(BindAction::MoveLeft)) +
                                     keyName(kb.key(BindAction::MoveBack)) + keyName(kb.key(BindAction::MoveRight));
        const std::string leanKeys = keyName(kb.key(BindAction::LeanLeft)) + "/" + keyName(kb.key(BindAction::LeanRight));
        const std::string gearKeys = keyName(kb.key(BindAction::Flashlight)) + "/" + keyName(kb.key(BindAction::Laser)) + "/" +
                                     keyName(kb.key(BindAction::NightVision));
        const std::pair<std::string, const char*> kKeys[] = {
            {moveKeys, "Move"},
            {keyName(kb.key(BindAction::Sprint)), "Sprint"},
            {keyName(kb.key(BindAction::Prone)), "Prone"},
            {keyName(kb.key(BindAction::Jump)), "Jump / Mantle"},
            {leanKeys, "Lean"},
            {keyName(kb.key(BindAction::Use)), "Use"},
            {keyName(kb.key(BindAction::Aim)), "Scope"},
            {keyName(kb.key(BindAction::Reload)), "Reload"},
            {keyName(kb.key(BindAction::Inspect)), "Inspect"},
            {gearKeys, "Gear"},
            {keyName(kb.key(BindAction::Ping)), "Ping"},
            {keyName(kb.key(BindAction::Loadout)), "Loadout"},
            {keyName(kb.key(BindAction::Scoreboard)), "Scores"},
        };
        const float kh = sc(24), ky = fy + (footH - kh) * 0.5f;
        float kx = sc(34);
        const float fsW = sc(122);
        const float right = W - sc(34) - fsW;
        for (const auto& k : kKeys) {
            const float capW = std::max(kh, textWidth(k.first, tfSmall_) + sc(12));
            const float lw = textWidth(k.second, tfSmall_);
            if (kx + capW + sc(7) + lw > right) break;
            fillRound(kx, ky, capW, kh, sc(4), rgba(1, 1, 1, 0.08f));
            strokeRound(kx + 0.5f, ky + 0.5f, capW - 1, kh - 1, sc(4), rgba(1, 1, 1, 0.26f));
            text(k.first, kx, ky, capW, kh, tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
            text(k.second, kx + capW + sc(7), ky, lw + sc(4), kh, tfSmall_, kDim);
            kx += capW + sc(7) + lw + sc(20);
        }
        // Right-aligned F11 Fullscreen pill.
        const float fx = W - sc(28) - fsW;
        const float fcW = textWidth("F11", tfSmall_) + sc(12);
        fillRound(fx, ky, fcW, kh, sc(4), rgba(1, 1, 1, 0.08f));
        strokeRound(fx + 0.5f, ky + 0.5f, fcW - 1, kh - 1, sc(4), rgba(1, 1, 1, 0.26f));
        text("F11", fx, ky, fcW, kh, tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
        text("Fullscreen", fx + fcW + sc(7), ky, fsW - fcW, kh, tfSmall_, kFaint);
    }
}

} // namespace us
