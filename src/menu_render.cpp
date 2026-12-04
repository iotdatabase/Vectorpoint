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
const D2D1_COLOR_F kWhite = rgba(0.90f, 0.91f, 0.92f);
const D2D1_COLOR_F kDim = rgba(0.64f, 0.67f, 0.69f);
const D2D1_COLOR_F kFaint = rgba(0.46f, 0.49f, 0.51f);
const D2D1_COLOR_F kAmber = rgba(0.88f, 0.54f, 0.14f);
const D2D1_COLOR_F kGold = rgba(0.92f, 0.70f, 0.28f);
const D2D1_COLOR_F kCyan = rgba(0.28f, 0.74f, 0.88f);
const D2D1_COLOR_F kRed = rgba(0.84f, 0.26f, 0.22f);
const D2D1_COLOR_F kGlass = rgba(0.022f, 0.025f, 0.028f, 0.88f);
const D2D1_COLOR_F kGlassDeep = rgba(0.014f, 0.016f, 0.019f, 0.92f);
const D2D1_COLOR_F kEdge = rgba(1, 1, 1, 0.08f);

std::string upperStr(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// Two-operator tactical stack framed compactly on the right side (camera looks down -Z, so -X is screen right).
const Vec3 kStandHeroAt{-0.60f, 0.02f, -0.38f};
const float kStandHeroYaw = 1.24f;
const Vec3 kCrouchHeroAt{-0.08f, 0.00f, 0.42f};
const float kCrouchHeroYaw = -0.58f;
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

// A rounded matte charcoal panel (the menu's, pause menu's and HUD's boxes); alpha sets how see-through it is.
void Renderer::glass(float x, float y, float w, float h, float r, float alpha) {
    fillRound(x, y, w, h, r, rgba(0.018f, 0.020f, 0.023f, alpha));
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
// Blurred Battlefield Map Backdrop (shared by Main Menu, Operators, Loadout & Multiplayer)
// ---------------------------------------------------------------------------------------------------------------

void Renderer::drawMenuBackdrop(float fov, float brightness, const UiSettings* settings) {
    const std::string wantPath = (settings && !settings->menuBgPath.empty()) ? settings->menuBgPath : std::string();
    const int wantBlur = settings ? static_cast<int>(std::lround(clampf(settings->menuBgBlur, 0.0f, 1.0f) * 24.0f)) : 0;
    const float darkMul = settings ? clampf(1.22f - clampf(settings->menuBgDarkness, 0.0f, 0.90f) * 1.15f, 0.12f, 1.35f) : 1.0f;

    if (!menuBgTried_ || wantPath != menuBgLoadedPath_ || wantBlur != menuBgLoadedBlur_) {
        menuBgTried_ = true;
        menuBgLoadedPath_ = wantPath;
        menuBgLoadedBlur_ = wantBlur;
        if (menuBg_.srv) {
            menuBg_.srv->Release();
            menuBg_ = {};
        }
        const unsigned maxDim = wantBlur > 0 ? 1280u : 1920u;
        bool ok = false;
        if (!wantPath.empty()) ok = loadImageFile(device_, wantPath, maxDim, 0, menuBg_, wantBlur);
        if (!ok) {
            if (!loadImageFile(device_, "textures\\menu_bg.png", maxDim, 0, menuBg_, wantBlur))
                loadImageFile(device_, "..\\textures\\menu_bg.png", maxDim, 0, menuBg_, wantBlur);
        }
    }
    if (!menuBg_.srv || !backdropQuad_.vb || !backdropQuad_.ib) return;

    const float dist = 14.0f;
    const float aspect = float(width_) / std::max(1.0f, float(height_));
    const float imgAspect = (menuBg_.w > 0 && menuBg_.h > 0) ? float(menuBg_.w) / float(menuBg_.h) : (16.0f / 9.0f);
    float halfH = dist * std::tan(fov * 0.5f) * 1.04f;
    float halfW = halfH * aspect;
    // Cover-fit: preserve the backdrop's 16:9 aspect without stretching on ultrawide or 4:3 viewports.
    if (aspect > imgAspect) halfH = halfW / imgAspect;
    else halfW = halfH * imgAspect;

    const Mat4 world = Mat4::scale(halfW * 2.0f, halfH * 2.0f, 1.0f) * Mat4::translation(0.0f, 0.0f, dist) * camWorld_;
    ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
    const float prevUnlit = unlitGain_;
    unlitGain_ = brightness * darkMul;
    uploadDrawTex(world, {1.0f, 1.0f, 1.0f}, 1.0f, true, menuBg_.srv, 1.0f, true);
    UINT stride = sizeof(Vertex), off = 0;
    ctx_->IASetInputLayout(layout_);
    ctx_->VSSetShader(vs_, nullptr, 0);
    ctx_->PSSetShader(ps_, nullptr, 0);
    ctx_->IASetVertexBuffers(0, 1, &backdropQuad_.vb, &stride, &off);
    ctx_->IASetIndexBuffer(backdropQuad_.ib, DXGI_FORMAT_R32_UINT, 0);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->DrawIndexed(backdropQuad_.indexCount, 0, 0);
    unlitGain_ = prevUnlit;
    ctx_->OMSetDepthStencilState(dssDefault_, 0);
}

// ---------------------------------------------------------------------------------------------------------------
// The 3D Matte Tactical Battlefield Menu Stage
// ---------------------------------------------------------------------------------------------------------------

void Renderer::renderMenuScene(const FrameParams& fp) {
    ID3D11RenderTargetView* rtv = msaaRtv_ ? msaaRtv_ : hdrRtv_;
    D3D11_VIEWPORT vp{0, 0, float(sceneW_), float(sceneH_), 0, 1};
    const float t = fp.time;

    // Pulled-back tactical showcase camera: characters sit smaller & cleanly framed on the right without cropping.
    const float fov = 0.45f;
    const Vec3 eye{0.42f, 1.24f, 3.85f};
    const Vec3 target{0.36f, 1.04f, -0.25f};
    const Vec3 look = target - eye;
    setCamera(eye, std::atan2(look.x, look.z), std::asin(std::clamp(look.y / std::max(1e-4f, length(look)), -1.0f, 1.0f)), fov,
              0.05f, 80.0f);

    // Balanced neutral studio/overcast tactical lighting so human skin reads naturally with zero red color cast.
    const Vec3 savedSun = sunDir_;
    Vec3 savedAmb[6];
    for (int i = 0; i < 6; ++i) savedAmb[i] = ambCube_[i];
    sunDir_ = normalize(Vec3{0.26f, 0.72f, 0.64f});
    const Vec3 amb[6] = {
        {0.18f, 0.175f, 0.165f}, // +X (neutral warm daylight fill — avoids reddening the front operator's face)
        {0.11f, 0.125f, 0.145f}, // -X (cool twilight steel edge rim on right)
        {0.24f, 0.255f, 0.275f}, // +Y (overcast sky fill)
        {0.055f, 0.058f, 0.056f}, // -Y (matte dark asphalt bounce)
        {0.185f, 0.185f, 0.19f}, // +Z (clean balanced front fill)
        {0.09f, 0.10f, 0.11f},   // -Z (subtle background edge separation)
    };
    for (int i = 0; i < 6; ++i) ambCube_[i] = amb[i];
    useShadowMap_ = false;
    aoUse_ = false;

    float clear[4] = {0.014f, 0.016f, 0.017f, 1.0f};
    ctx_->ClearRenderTargetView(rtv, clear);
    ctx_->ClearDepthStencilView(dsv_, D3D11_CLEAR_DEPTH, 1.0f, 0);
    ctx_->OMSetRenderTargets(1, &rtv, dsv_);
    ctx_->RSSetViewports(1, &vp);

    // Blurred battlefield map backdrop (supports live custom background, blur & darkness from Settings -> Menu Design).
    drawMenuBackdrop(fov, 0.92f, fp.settings);

    // Two-operator tactical stack driven exclusively by Menu Design settings (decoupled from gameplay character/loadout).
    gunReflections_ = fp.settings ? fp.settings->gunReflections : false;
    menuTag_[0].ok = menuTag_[1].ok = false;
    const WeaponId rearGun = fp.settings->menuRearWeapon;
    const WeaponId frontGun = fp.settings->menuFrontWeapon;
    const int rearSkin = std::max(0, fp.settings->menuRearSkin);
    const int frontSkin = std::max(0, fp.settings->menuFrontSkin);
    const int rearPose = std::clamp(fp.settings->menuRearPose, 0, 3);
    const int frontPose = std::clamp(fp.settings->menuFrontPose, 0, 3);
    const float rearYaw = kStandHeroYaw + static_cast<float>(fp.settings->menuRearYaw) * kPi / 180.0f;
    const float frontYaw = kCrouchHeroYaw + static_cast<float>(fp.settings->menuFrontYaw) * kPi / 180.0f;
    auto poseHero = [&](int slot, const Vec3& at, float yaw, int poseMode, float pitch, Team side, int tag, WeaponId w, int skin) {
        if (poseMode == 3 || slot < 0 || !models_.hasCharacter(slot)) return; // 3 = Hidden
        CharacterAnim anim;
        anim.time = 0.0f; // completely still menu showcase pose (no breathing or idle sway)
        const float duck = (poseMode == 1) ? 1.0f : (poseMode == 2 ? (tag == 1 ? 0.85f : 0.0f) : 0.0f);
        const float aim = (poseMode == 2) ? 0.92f : 0.0f;
        anim.duck = duck;
        anim.aim = aim;
        const int teamIdx = sideIndex(side);
        bool armed = w != WeaponId::None && models_.weapon(w, side);
        anim.armed = armed;
        Mat4 gunLocal = Mat4::identity();
        if (armed) {
            anim.pitch = pitch;
            const CharacterMotion motion = computeCharacterMotion(anim);
            const WeaponHold hold =
                computeWeaponHold(weaponRig(w, side), getWeaponSpec(w).category, motion, anim.pitch, aim, 0.0f, 0.0f, 0.0f);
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
        }
        Mat4 bones[kMaxSkinBones];
        int boneCount = 0;
        if (!models_.poseCharacter(slot, anim, bones, boneCount)) return;
        const float scl = models_.characterScale(slot);
        const float lift = -std::min(0.0f, models_.characterFoot(slot));
        const Mat4 world = Mat4::translation(0, lift, 0) * Mat4::scale(scl, scl, scl) * Mat4::rotationY(yaw) * Mat4::translation(at.x, at.y, at.z);
        // Natural matte tactical lighting with balanced key shadow (0.58) so skin never picks up a red shadow-terminator cast.
        setMaterial({0.02f, 5.0f, 0.02f, 0.66f});
        activeMod_ = fp.modLoadout[teamIdx];
        activeModSlot_ = slot;
        drawModelParts(models_.characterParts(slot), world, bones, boneCount, 0.58f, teamIdx);
        activeMod_ = nullptr;
        activeModSlot_ = -1;
        resetMaterial();
        if (armed) drawWeaponModel(w, gunLocal * world, 0.55f, false, {}, side, skin);
        float sx, sy;
        const float chestY = (poseMode == 1) ? 0.72f : 1.05f;
        if (worldToScreen(at + Vec3{0.0f, chestY, 0.0f}, sx, sy)) menuTag_[tag] = {sx, sy, true};
    };
    const Vec3 rearAt = kStandHeroAt + Vec3{-fp.settings->menuRearPosX, fp.settings->menuRearPosY, fp.settings->menuRearPosZ};
    const Vec3 frontAt = kCrouchHeroAt + Vec3{-fp.settings->menuFrontPosX, fp.settings->menuFrontPosY, fp.settings->menuFrontPosZ};
    // Standing upper-right operator slot
    poseHero(fp.menuHero[0], rearAt, rearYaw, rearPose, 0.04f, fp.menuHeroTeam[0], 0, rearGun, rearSkin);
    // Foreground lower-right operator slot
    poseHero(fp.menuHero[1], frontAt, frontYaw, frontPose, 0.16f, fp.menuHeroTeam[1], 1, frontGun, frontSkin);

    flushAlpha();

    sunDir_ = savedSun;
    for (int i = 0; i < 6; ++i) ambCube_[i] = savedAmb[i];
    fixedExposure_ = 0.68f;
    postProcess(fp.dt);
    fixedExposure_ = 0.0f;

    beginHud();
    if (fp.mode == ScreenMode::Multiplayer && fp.net) drawMultiplayer(fp);
    else if (fp.menuSettingsOpen && fp.settings)
        drawPauseMenu(*fp.settings, fp.muted, false, fp.mouse, false, fp.settingsTab, true, fp.rebindAction, fp.keybindScroll,
                      fp.levelName, fp.botBrainSummary);
    else drawMainMenu(fp);
    endHud();
    captureIfRequested();
    presentFrame();
}

void Renderer::renderPodiumScene(const FrameParams& fp, const GameState& s) {
    ID3D11RenderTargetView* rtv = msaaRtv_ ? msaaRtv_ : hdrRtv_;
    D3D11_VIEWPORT vp{0, 0, float(sceneW_), float(sceneH_), 0, 1};
    const float t = fp.time;

    // Cinematic wide low-angle victory stage camera with gentle breathing parallax.
    const float fov = 0.48f;
    const Vec3 eye{std::sin(t * 0.35f) * 0.12f, 1.24f, 5.55f};
    const Vec3 target{0.0f, 0.84f, 0.0f};
    const Vec3 look = target - eye;
    setCamera(eye, std::atan2(look.x, look.z), std::asin(std::clamp(look.y / std::max(1e-4f, length(look)), -1.0f, 1.0f)), fov,
              0.05f, 80.0f);

    const Vec3 savedSun = sunDir_;
    Vec3 savedAmb[6];
    for (int i = 0; i < 6; ++i) savedAmb[i] = ambCube_[i];
    const bool winCT = !s.matchDraw && s.matchWinner == Team::CT;
    const Vec3 rimCol = s.matchDraw ? Vec3{0.24f, 0.22f, 0.18f}
                        : (winCT ? Vec3{0.14f, 0.22f, 0.32f} : Vec3{0.28f, 0.19f, 0.10f});
    sunDir_ = normalize(Vec3{0.28f, 0.72f, 0.64f});
    const Vec3 amb[6] = {
        {0.20f, 0.195f, 0.185f},
        rimCol,
        {0.25f, 0.27f, 0.29f},
        {0.05f, 0.055f, 0.06f},
        {0.20f, 0.20f, 0.21f},
        {0.11f, 0.12f, 0.14f},
    };
    for (int i = 0; i < 6; ++i) ambCube_[i] = amb[i];
    useShadowMap_ = false;
    aoUse_ = false;
    realismWorld_ = false;
    pencilActive_ = false;

    float clear[4] = {0.012f, 0.014f, 0.018f, 1.0f};
    ctx_->ClearRenderTargetView(rtv, clear);
    ctx_->ClearDepthStencilView(dsv_, D3D11_CLEAR_DEPTH, 1.0f, 0);
    ctx_->OMSetRenderTargets(1, &rtv, dsv_);
    ctx_->RSSetViewports(1, &vp);

    drawMenuBackdrop(fov, 0.66f, fp.settings);

    // 3-tier dark gunmetal tactical podium risers with subtle gold / silver / bronze trim strips.
    struct StepSpec {
        Vec3 pos;
        float w, h, d;
        float yaw;
        Vec3 trim;
    };
    // Camera looks down -Z, so +X is screen-left (#2) and -X is screen-right (#3).
    const StepSpec steps[3] = {
        {{0.00f, 0.20f, 0.34f},  1.08f, 0.24f, 0.96f,  0.46f, {0.98f, 0.76f, 0.22f}}, // #1 MVP center front (Gold, 3/4 rifle profile)
        {{1.30f, 0.10f, -0.22f}, 0.94f, 0.20f, 0.88f, -0.44f, {0.78f, 0.84f, 0.92f}}, // #2 Left wing (Silver)
        {{-1.30f, 0.05f, -0.26f}, 0.94f, 0.16f, 0.88f, 0.54f, {0.84f, 0.56f, 0.34f}}, // #3 Right wing (Bronze)
    };
    const std::vector<PodiumEntry> entries = rankMatchPodium(s);
    for (int k = 0; k < 3; ++k) podiumTags_[k] = {};

    // Wide dark base apron + individual tier risers
    setMaterial({0.14f, 24.0f, 0.06f, 0.72f});
    drawMesh(rbox_, Mat4::scale(4.6f, 0.10f, 2.6f) * Mat4::translation(0.0f, -0.10f, -0.05f),
             {0.055f, 0.060f, 0.068f}, 1.0f, false, TexDevMetal, 0.65f);
    for (size_t k = 0; k < entries.size() && k < 3; ++k) {
        const StepSpec& st = steps[k];
        drawMesh(rbox_, Mat4::scale(st.w, st.h, st.d) * Mat4::translation(st.pos.x, st.pos.y - st.h * 0.5f, st.pos.z),
                 {0.085f, 0.092f, 0.104f}, 1.0f, false, TexDevMetal, 0.75f);
        // Subtle illuminated front accent edge strip (gold/silver/bronze)
        const float prevUnlit = unlitGain_;
        unlitGain_ = 2.2f;
        drawMesh(rbox_,
                 Mat4::scale(st.w * 0.92f, 0.018f, 0.024f) *
                     Mat4::translation(st.pos.x, st.pos.y - 0.022f, st.pos.z + st.d * 0.5f + 0.004f),
                 st.trim, 1.0f, true);
        unlitGain_ = prevUnlit;
    }
    resetMaterial();

    gunReflections_ = fp.settings ? fp.settings->gunReflections : false;
    for (size_t k = 0; k < entries.size() && k < 3; ++k) {
        const Player* p = findPlayer(s, entries[k].playerId);
        if (!p) continue;
        const StepSpec& st = steps[k];
        int slot = charSlot(*p);
        if (slot < 0 || !models_.hasCharacter(slot)) slot = sideIndex(p->team);
        if (slot < 0 || !models_.hasCharacter(slot)) continue;

        CharacterAnim anim;
        anim.time = t + static_cast<float>(k) * 1.15f;
        anim.duck = 0.0f;
        anim.aim = (k == 0) ? 0.18f : 0.0f;
        const Team side = p->team;
        const int teamIdx = sideIndex(side);
        WeaponId w = p->primary != WeaponId::None ? p->primary : (p->secondary != WeaponId::None ? p->secondary : WeaponId::M4A4);
        bool armed = w != WeaponId::None && models_.weapon(w, side);
        anim.armed = armed;
        Mat4 gunLocal = Mat4::identity();
        if (armed) {
            anim.pitch = (k == 0) ? 0.03f : -0.02f;
            const CharacterMotion motion = computeCharacterMotion(anim);
            const WeaponHold hold =
                computeWeaponHold(weaponRig(w, side), getWeaponSpec(w).category, motion, anim.pitch, anim.aim, 0.0f, 0.0f, 0.0f);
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
        }
        Mat4 bones[kMaxSkinBones];
        int boneCount = 0;
        if (!models_.poseCharacter(slot, anim, bones, boneCount)) continue;
        const float scl = models_.characterScale(slot);
        const float lift = -std::min(0.0f, models_.characterFoot(slot));
        const Mat4 world = Mat4::translation(0, lift, 0) * Mat4::scale(scl, scl, scl) * Mat4::rotationY(st.yaw) *
                           Mat4::translation(st.pos.x, st.pos.y, st.pos.z);
        setMaterial({0.02f, 5.0f, 0.04f, 0.68f});
        activeMod_ = fp.modLoadout[teamIdx];
        activeModSlot_ = slot;
        drawModelParts(models_.characterParts(slot), world, bones, boneCount, 0.62f, teamIdx);
        activeMod_ = nullptr;
        activeModSlot_ = -1;
        resetMaterial();
        const int sk = p->weaponSkin[static_cast<int>(w)];
        if (armed) drawWeaponModel(w, gunLocal * world, 0.58f, false, {}, side, sk);

        float sx = 0.0f, sy = 0.0f;
        if (worldToScreen(Vec3{st.pos.x, st.pos.y - st.h * 0.85f, st.pos.z + st.d * 0.55f}, sx, sy)) {
            podiumTags_[k] = {sx, sy, p->id, entries[k].rank, entries[k].award, true};
        }
    }

    flushAlpha();

    sunDir_ = savedSun;
    for (int i = 0; i < 6; ++i) ambCube_[i] = savedAmb[i];
    fixedExposure_ = 0.70f;
    postProcess(fp.dt);
    fixedExposure_ = 0.0f;

    beginHud();
    drawMatchPodiumHud(s, fp.mouse, fp.scoreboardOpen, fp.profile, fp.matchXp);
    if (fp.settings && fp.settings->showFps) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.0f FPS", fp.fps);
        text(buf, float(width_) - sc(110), sc(2), sc(104), sc(20), tfSmall_, rgba(0.85f, 0.85f, 0.85f, 0.7f),
             DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
    endHud();
    captureIfRequested();
    presentFrame();
}

int Renderer::pickMenuHero(float sx, float sy) const {
    int best = -1;
    float bestD2 = 1e30f;
    // Prefer the front hero (1) slightly on ties since it stands closer to the camera.
    for (int i = 1; i >= 0; --i) {
        if (!menuTag_[i].ok) continue;
        const float dx = sx - menuTag_[i].x;
        const float dy = (sy - menuTag_[i].y) * 0.65f; // characters are taller vertically than wide
        const float d2 = dx * dx + dy * dy;
        if (d2 < bestD2) {
            bestD2 = d2;
            best = i;
        }
    }
    return best;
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

        // ---- Right side: One-Click LAN Auto-Discovery Browser!
        const float px = std::max(x + w + sc(54), W * 0.44f);
        const float pw = W - px - sc(56);
        const float top = std::max(sc(48), H * 0.5f - sc(350));
        const float ph = std::min(H - top - sc(92), sc(620));
        if (pw >= sc(340)) {
            fillRound(px, top, pw, ph, sc(12), rgba(0.025f, 0.032f, 0.045f, 0.84f));
            strokeRound(px + 0.5f, top + 0.5f, pw - 1, ph - 1, sc(12), rgba(0.28f, 0.86f, 1.0f, 0.30f));
            fillRound(px, top + sc(16), sc(4), sc(30), sc(2), kCyan);
            text("LAN SERVER BROWSER", px + sc(18), top + sc(12), pw - sc(180), sc(30), tfMed_, kWhite);
            const float pulse = 0.55f + 0.45f * std::sin(fp.time * 4.2f);
            fillRound(px + pw - sc(138), top + sc(21), sc(8), sc(8), sc(4), rgba(0.26f, 0.94f, 0.62f, pulse));
            text("UDP 27961", px + pw - sc(124), top + sc(15), sc(110), sc(22), tfSmall_, kCyan, DWRITE_TEXT_ALIGNMENT_TRAILING);
            text("Auto-discovers hosted rooms on your local network — click JOIN for instant connect.",
                 px + sc(18), top + sc(44), pw - sc(36), sc(22), tfSmall_, kDim);
            fillRect(px + sc(16), top + sc(72), pw - sc(32), sc(1), kEdge);

            static const char* kLanModes[5] = {"CTF", "BOMB", "POINTS", "DOMINATION", "GUN GAME"};
            float ry = top + sc(86);
            if (n.lanServers.empty()) {
                const float ey = top + ph * 0.45f;
                text("SCANNING LOCAL NETWORK...", px + sc(24), ey, pw - sc(48), sc(28), tfMed_, rgba(0.55f, 0.78f, 0.88f, 0.55f + 0.35f * pulse), DWRITE_TEXT_ALIGNMENT_CENTER);
                text("Start a room with HOST on another PC on the same Wi-Fi/LAN to see it appear here automatically.",
                     px + sc(40), ey + sc(34), pw - sc(80), sc(42), tfSmall_, kFaint, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else {
                const float rowH = sc(78);
                for (size_t i = 0; i < n.lanServers.size() && ry + rowH <= top + ph - sc(14); ++i) {
                    const NetLanRow& srv = n.lanServers[i];
                    const bool hov = mouse.x >= px + sc(16) && mouse.x <= px + pw - sc(16) && mouse.y >= ry && mouse.y <= ry + rowH - sc(6);
                    fillRound(px + sc(16), ry, pw - sc(32), rowH - sc(6), sc(8),
                              hov ? rgba(0.11f, 0.14f, 0.19f, 0.94f) : rgba(0.06f, 0.075f, 0.10f, 0.86f));
                    strokeRound(px + sc(16.5f), ry + 0.5f, pw - sc(33), rowH - sc(7), sc(8),
                                hov ? rgba(0.98f, 0.68f, 0.18f, 0.75f) : kEdge);
                    const int oi = std::clamp(srv.objective, 0, 4);
                    text(srv.hostName + "'s Room", px + sc(30), ry + sc(8), pw - sc(250), sc(26), tfMed_, kWhite);
                    const char* stLbl = srv.inMatch ? "IN MATCH" : "LOBBY";
                    const D2D1_COLOR_F stCol = srv.inMatch ? kAmber : rgba(0.28f, 0.92f, 0.56f);
                    const float pillW = sc(76);
                    fillRound(px + pw - sc(218), ry + sc(10), pillW, sc(22), sc(4), rgba(stCol.r * 0.2f, stCol.g * 0.2f, stCol.b * 0.2f, 0.9f));
                    text(stLbl, px + pw - sc(218), ry + sc(10), pillW, sc(22), tfTiny_, stCol, DWRITE_TEXT_ALIGNMENT_CENTER);
                    char meta[160];
                    std::snprintf(meta, sizeof(meta), "%s  \xC2\xB7  %s  \xC2\xB7  %d/%d Players  \xC2\xB7  %s",
                                  kLanModes[oi], srv.level.c_str(), srv.players, srv.maxPlayers, srv.address.c_str());
                    text(meta, px + sc(30), ry + sc(40), pw - sc(170), sc(22), tfSmall_, kDim);
                    menuButton(px + pw - sc(130), ry + sc(15), sc(102), sc(42), "JOIN", {UiAction::NetLanJoin, static_cast<int>(i)}, mouse, 1, tfBody_);
                    ry += rowH;
                }
            }
        }

        menuButton(x, H - sc(76), sc(170), sc(46), "BACK", {UiAction::NetBack, 0}, mouse, 0, tfBody_);
        return;
    }

    // ---- the lobby: match settings on the left
    static const char* kModes[5] = {"CTF", "BOMB", "POINTS", "DOMINATION", "GUN GAME"};
    const int pick = std::clamp(n.objective, 0, 4);
    text("OBJECTIVE", x, y, w, sc(22), tfSmall_, kFaint);
    y += sc(24);
    if (n.isHost && !n.matchRunning) {
        const float mh = sc(44);
        const float mSeg = w / 5.0f;
        fillRound(x, y, w, mh, sc(8), kGlass);
        for (int i = 0; i < 5; ++i) {
            const float bx = x + i * mSeg;
            const bool sel = pick == i, hov = mouse.x >= bx && mouse.x <= bx + mSeg && mouse.y >= y && mouse.y <= y + mh;
            if (sel) fillRound(bx + sc(3), y + sc(4), mSeg - sc(6), mh - sc(8), sc(6), kAmber);
            else if (hov) fillRound(bx + sc(3), y + sc(4), mSeg - sc(6), mh - sc(8), sc(6), rgba(1, 1, 1, 0.08f));
            text(kModes[i], bx, y, mSeg, mh, tfSmall_, sel ? rgba(0.08f, 0.06f, 0.03f) : (hov ? kWhite : kDim), DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({bx, y, mSeg, mh, {UiAction::SelectObjective, i}});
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
// Minimalist Tactical Main Menu (Floating Typography, Glowing Gold Rail, Optional Match Setup Flyout)
// ---------------------------------------------------------------------------------------------------------------

void Renderer::drawMainMenu(const FrameParams& fp) {
    const UiSettings& settings = *fp.settings;
    const POINT mouse = fp.mouse;
    const float W = float(width_), H = float(height_);

    // Soft matte atmospheric scrim so left text stays effortlessly legible while the blurred battlefield,
    // burning jeep embers, and ruined skyline remain rich and visible behind the matte foreground operators.
    fillRect(0, 0, W * 0.06f, H, rgba(0.012f, 0.014f, 0.015f, 0.72f));
    fillGradient(W * 0.06f, 0, W * 0.34f, H, rgba(0.012f, 0.014f, 0.015f, 0.72f), rgba(0.012f, 0.014f, 0.015f, 0.0f), false);
    fillGradient(0, 0, W, H * 0.16f, rgba(0.010f, 0.012f, 0.013f, 0.56f), rgba(0.010f, 0.012f, 0.013f, 0.0f), true);
    fillGradient(0, H * 0.78f, W, H * 0.22f, rgba(0.010f, 0.012f, 0.013f, 0.0f), rgba(0.010f, 0.012f, 0.013f, 0.72f), true);

    const D2D1_COLOR_F kGoldMute = rgba(0.80f, 0.60f, 0.28f, 0.88f);
    const D2D1_COLOR_F kSilver = rgba(0.78f, 0.80f, 0.82f, 0.90f);
    const D2D1_COLOR_F kStatus = rgba(0.64f, 0.67f, 0.66f, 0.68f);

    // Helper: tiny crisp D2D vector icons for minimalist menu items
    auto drawIcon = [&](int kind, float cx, float cy, float r, D2D1_COLOR_F col) {
        brush_->SetColor(col);
        const float sw = std::max(1.2f, sc(1.45f));
        auto line = [&](float x0, float y0, float x1, float y1) {
            d2dRt_->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), brush_, sw);
        };
        auto circle = [&](float x, float y, float rad) {
            d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), rad, rad), brush_, sw);
        };
        switch (kind) {
        case 0: // Reticle / Play
            circle(cx, cy, r * 0.78f);
            line(cx - r * 1.15f, cy, cx - r * 0.45f, cy);
            line(cx + r * 0.45f, cy, cx + r * 1.15f, cy);
            line(cx, cy - r * 1.15f, cx, cy - r * 0.45f);
            line(cx, cy + r * 0.45f, cx, cy + r * 1.15f);
            break;
        case 1: // Create Match (card / sliders)
            d2dRt_->DrawRectangle(D2D1::RectF(cx - r * 0.75f, cy - r * 0.85f, cx + r * 0.75f, cy + r * 0.85f), brush_, sw);
            line(cx - r * 0.35f, cy - r * 0.25f, cx + r * 0.35f, cy - r * 0.25f);
            line(cx - r * 0.35f, cy + r * 0.25f, cx + r * 0.35f, cy + r * 0.25f);
            break;
        case 2: // Multiplayer (globe)
            circle(cx, cy, r * 0.85f);
            line(cx - r * 0.85f, cy, cx + r * 0.85f, cy);
            d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.40f, r * 0.85f), brush_, sw);
            break;
        case 3: // Loadout (rifle/crate)
            d2dRt_->DrawRectangle(D2D1::RectF(cx - r * 0.90f, cy - r * 0.45f, cx + r * 0.90f, cy + r * 0.55f), brush_, sw);
            line(cx - r * 0.45f, cy - r * 0.45f, cx - r * 0.45f, cy - r * 0.82f);
            line(cx + r * 0.45f, cy - r * 0.45f, cx + r * 0.45f, cy - r * 0.82f);
            line(cx - r * 0.45f, cy - r * 0.82f, cx + r * 0.45f, cy - r * 0.82f);
            break;
        case 4: // Operators (helmet / operator silhouette)
            circle(cx, cy - r * 0.32f, r * 0.44f);
            line(cx - r * 0.80f, cy + r * 0.82f, cx - r * 0.55f, cy + r * 0.25f);
            line(cx - r * 0.55f, cy + r * 0.25f, cx + r * 0.55f, cy + r * 0.25f);
            line(cx + r * 0.55f, cy + r * 0.25f, cx + r * 0.80f, cy + r * 0.82f);
            break;
        case 5: // Map Builder (grid)
            d2dRt_->DrawRectangle(D2D1::RectF(cx - r * 0.80f, cy - r * 0.80f, cx + r * 0.80f, cy + r * 0.80f), brush_, sw);
            line(cx, cy - r * 0.80f, cx, cy + r * 0.80f);
            line(cx - r * 0.80f, cy, cx + r * 0.80f, cy);
            break;
        case 6: // Options (gear)
            circle(cx, cy, r * 0.42f);
            for (int k = 0; k < 8; ++k) {
                const float a = k * (kTwoPi / 8.0f);
                line(cx + std::cos(a) * r * 0.58f, cy + std::sin(a) * r * 0.58f,
                     cx + std::cos(a) * r * 0.95f, cy + std::sin(a) * r * 0.95f);
            }
            break;
        case 7: // Practice (target)
            circle(cx, cy, r * 0.85f);
            circle(cx, cy, r * 0.36f);
            break;
        case 8: // Quit (power)
            circle(cx, cy + r * 0.08f, r * 0.72f);
            line(cx, cy - r * 0.95f, cx, cy + r * 0.05f);
            break;
        case 9: // Watch AI (broadcast eye / monitor)
            d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.98f, r * 0.56f), brush_, sw);
            circle(cx, cy, r * 0.30f);
            break;
        }
    };

    // 1. Top-Left Subtle Operation Status (matching "◎ OPÉRATION EN COURS · STAND BY")
    {
        static const char* kModeTag[5] = {"CAPTURE FLAG", "BOMB", "100 POINTS", "DOMINATION", "GUN GAME"};
        const int pick = std::clamp(settings.objective, 0, 4);
        const int n = std::clamp(settings.teamSize, 1, VersusConfig::kMaxTeam);
        const float sx = sc(44), sy = sc(32);
        drawIcon(0, sx + sc(8), sy + sc(10), sc(8), kStatus);
        text("OPERATION ACTIVE  \xC2\xB7  STANDBY", sx + sc(26), sy, sc(380), sc(20), tfSmall_, kStatus);
        char cfg[128];
        std::snprintf(cfg, sizeof(cfg), "%s  \xC2\xB7  %s  \xC2\xB7  %dV%d", upperStr(fp.levelName).c_str(), kModeTag[pick], n, n);
        text(cfg, sx + sc(26), sy + sc(21), sc(420), sc(18), tfSmall_, rgba(0.56f, 0.59f, 0.56f, 0.55f));
    }

    // 2. Top-Right Bold Metallic Tactical Game Logo (matching "COUNTER-STRIKE / SOURCE")
    {
        const float padR = sc(46), topY = sc(24);
        const float lw = sc(520);
        const float lx = W - padR - lw;
        // Subtle drop shadow + metallic silver-white wordmark
        text("VECTORPOINT", lx + sc(2), topY + sc(2), lw, sc(56), tfHuge_, rgba(0, 0, 0, 0.72f), DWRITE_TEXT_ALIGNMENT_TRAILING);
        text("VECTORPOINT", lx, topY, lw, sc(56), tfHuge_, kSilver, DWRITE_TEXT_ALIGNMENT_TRAILING);
        // Subtle gold tactical accent hairline + right-aligned subtitle
        const float subW = sc(210);
        fillGradient(W - padR - subW, topY + sc(56), subW, sc(1.5f),
                     rgba(0.86f, 0.64f, 0.26f, 0.0f), rgba(0.86f, 0.64f, 0.26f, 0.65f), false);
        text("T A C T I C A L   O P S", lx, topY + sc(60), lw, sc(24), tfSmall_, rgba(0.76f, 0.79f, 0.80f, 0.78f),
             DWRITE_TEXT_ALIGNMENT_TRAILING);
    }

    // 3. Left-Middle Minimalist Floating Vertical Menu with Glowing Amber Accent Rail
    const float railX = sc(44);
    const float menuX = sc(62);
    const float menuW = sc(230);
    const float itemH = sc(38);
    const float gapDiv = sc(22);

    struct MenuItem { const char* label; int icon; UiAction action; bool active; bool dividerBefore; };
    const MenuItem items[] = {
        {"PLAY",          0, {UiAction::StartMatch, 0},       false,                  false},
        {"CREATE MATCH",  1, {UiAction::ToggleMatchSetup, 0}, fp.menuMatchSetupOpen,  false},
        {"MULTIPLAYER",   2, {UiAction::OpenMultiplayer, 0},  false,                  false},
        {"WEAPONS",       3, {UiAction::OpenLoadout, 0},      false,                  false},
        {"OPERATORS",     4, {UiAction::OpenCharacters, 0},   false,                  false},
        {"MAP BUILDER",   5, {UiAction::OpenEditor, 0},       false,                  false},
        {"OPTIONS",       6, {UiAction::OpenSettings, 0},     false,                  false},
        {"PRACTICE",      7, {UiAction::StartTestPlay, 0},    false,                  true},
        {"WATCH AI",      9, {UiAction::StartWatchAi, 0},     false,                  false},
        {"QUIT",          8, {UiAction::QuitGame, 0},         false,                  false},
    };
    const int itemCount = static_cast<int>(std::size(items));
    const float listH = itemCount * itemH + gapDiv;
    const float listTop = std::max(sc(140), H * 0.50f - listH * 0.44f);

    // Tracked gold header above the rail ("MAIN MENU")
    text("M A I N   M E N U", menuX, listTop - sc(32), menuW, sc(22), tfSmall_, kGoldMute);

    // Vertical glowing gold rail fading cleanly at top and bottom (exact reference signature!)
    const float railTop = listTop - sc(4), railH = listH + sc(16), railMid = railH * 0.5f;
    fillGradient(railX, railTop, sc(2), railMid, rgba(0.92f, 0.62f, 0.18f, 0.0f), rgba(0.92f, 0.62f, 0.18f, 0.85f), true);
    fillGradient(railX, railTop + railMid, sc(2), railMid, rgba(0.92f, 0.62f, 0.18f, 0.85f), rgba(0.92f, 0.62f, 0.18f, 0.0f), true);
    // Soft warm ambient halo on the rail
    fillGradient(railX - sc(3), railTop + sc(24), sc(8), railH - sc(48),
                 rgba(0.92f, 0.62f, 0.18f, 0.08f), rgba(0.92f, 0.62f, 0.18f, 0.0f), false);

    float iy = listTop;
    for (const MenuItem& it : items) {
        if (it.dividerBefore) {
            fillGradient(menuX, iy + gapDiv * 0.48f, menuW * 0.72f, sc(1),
                         rgba(1, 1, 1, 0.14f), rgba(1, 1, 1, 0.0f), false);
            iy += gapDiv;
        }
        const bool hov = mouse.x >= railX && mouse.x <= menuX + menuW && mouse.y >= iy && mouse.y <= iy + itemH;
        const bool lit = hov || it.active;
        if (lit) {
            // Soft horizontal warm fade highlight on hover / active
            fillGradient(railX + sc(2), iy + sc(3), menuW + sc(16), itemH - sc(6),
                         rgba(0.92f, 0.62f, 0.18f, it.active ? 0.16f : 0.10f), rgba(0.92f, 0.62f, 0.18f, 0.0f), false);
            fillRect(railX, iy + sc(6), sc(2.5f), itemH - sc(12), kAmber);
        }
        const D2D1_COLOR_F iconCol = lit ? kGold : rgba(0.70f, 0.72f, 0.70f, 0.78f);
        const D2D1_COLOR_F txtCol = lit ? kWhite : rgba(0.84f, 0.86f, 0.85f, 0.90f);
        drawIcon(it.icon, menuX + sc(10), iy + itemH * 0.5f, sc(7.5f), iconCol);
        text(it.label, menuX + sc(28), iy, menuW - sc(28), itemH, tfBody_, txtCol);
        clickTargets_.push_back({railX, iy, menuW + sc(20), itemH, it.action});
        iy += itemH;
    }

    // 4. Optional Clean Translucent "CREATE MATCH" Flyout (opens smoothly beside the menu when clicked)
    if (fp.menuMatchSetupOpen) {
        const float px = menuX + menuW + sc(24);
        const float pw = sc(390);
        const float ph = sc(556);
        const float py = std::clamp(listTop - sc(10), sc(70), H - ph - sc(40));
        fillRound(px, py, pw, ph, sc(6), rgba(0.014f, 0.017f, 0.015f, 0.90f));
        strokeRound(px + 0.5f, py + 0.5f, pw - 1, ph - 1, sc(6), rgba(1, 1, 1, 0.10f));
        fillGradient(px + sc(1), py, pw - sc(2), sc(2), kAmber, rgba(0.92f, 0.62f, 0.18f, 0.05f), false);

        const float ix = px + sc(20), iw = pw - sc(40);
        float cy = py + sc(18);
        text("MATCH SETUP", ix, cy, iw, sc(20), tfSmall_, kGoldMute);
        cy += sc(28);

        // Mode (5 modes: CTF / Bomb / 100 Pts on row 1, Domination / Gun Game on row 2)
        {
            static const char* kModes[5] = {"CAPTURE FLAG", "BOMB", "100 POINTS", "DOMINATION", "GUN GAME"};
            const int pick = std::clamp(settings.objective, 0, 4);
            text("MODE", ix, cy, sc(120), sc(18), tfSmall_, kFaint);
            cy += sc(20);
            const float mh = sc(32);
            // Row 1: 3 modes
            fillRound(ix, cy, iw, mh, sc(5), rgba(1, 1, 1, 0.04f));
            strokeRound(ix + 0.5f, cy + 0.5f, iw - 1, mh - 1, sc(5), kEdge);
            const float widths[3] = {iw * 0.40f, iw * 0.25f, iw * 0.35f};
            float bx = ix;
            for (int i = 0; i < 3; ++i) {
                const float seg = widths[i];
                const bool sel = pick == i;
                const bool hov = mouse.x >= bx && mouse.x <= bx + seg && mouse.y >= cy && mouse.y <= cy + mh;
                if (sel) fillRound(bx + sc(3), cy + sc(3), seg - sc(6), mh - sc(6), sc(4), kAmber);
                else if (hov) fillRound(bx + sc(3), cy + sc(3), seg - sc(6), mh - sc(6), sc(4), rgba(1, 1, 1, 0.08f));
                text(kModes[i], bx, cy, seg, mh, tfSmall_, sel ? rgba(0.06f, 0.05f, 0.03f) : (hov ? kWhite : kDim),
                     DWRITE_TEXT_ALIGNMENT_CENTER);
                clickTargets_.push_back({bx, cy, seg, mh, {UiAction::SelectObjective, i}});
                bx += seg;
            }
            cy += mh + sc(4);
            // Row 2: Domination & Gun Game
            fillRound(ix, cy, iw, mh, sc(5), rgba(1, 1, 1, 0.04f));
            strokeRound(ix + 0.5f, cy + 0.5f, iw - 1, mh - 1, sc(5), kEdge);
            const float hw2 = iw * 0.5f;
            for (int i = 3; i < 5; ++i) {
                const float bx2 = ix + (i - 3) * hw2;
                const bool sel = pick == i;
                const bool hov = mouse.x >= bx2 && mouse.x <= bx2 + hw2 && mouse.y >= cy && mouse.y <= cy + mh;
                if (sel) fillRound(bx2 + sc(3), cy + sc(3), hw2 - sc(6), mh - sc(6), sc(4), kAmber);
                else if (hov) fillRound(bx2 + sc(3), cy + sc(3), hw2 - sc(6), mh - sc(6), sc(4), rgba(1, 1, 1, 0.08f));
                text(kModes[i], bx2, cy, hw2, mh, tfSmall_, sel ? rgba(0.06f, 0.05f, 0.03f) : (hov ? kWhite : kDim),
                     DWRITE_TEXT_ALIGNMENT_CENTER);
                clickTargets_.push_back({bx2, cy, hw2, mh, {UiAction::SelectObjective, i}});
            }
            cy += mh + sc(12);
        }

        // Map & Lighting Mood (or Pencil Art toggle when the Comic Mall map is selected)
        {
            text("MAP", ix, cy, sc(120), sc(18), tfSmall_, kFaint);
            const bool isComicMap = upperStr(fp.levelName).find("COMIC") != std::string::npos;
            if (isComicMap) {
                const std::string pStr = settings.comicPencilArt ? "PENCIL ART: ON" : "PENCIL ART: OFF";
                const float pw2 = textWidth(pStr, tfSmall_) + sc(18), ph2 = sc(19);
                const float px2 = ix + iw - pw2, py2 = cy - sc(1);
                const bool pHov = mouse.x >= px2 && mouse.x <= px2 + pw2 && mouse.y >= py2 && mouse.y <= py2 + ph2;
                const bool on = settings.comicPencilArt;
                fillRound(px2, py2, pw2, ph2, sc(4),
                          on ? rgba(0.92f, 0.60f, 0.16f, pHov ? 0.34f : 0.24f)
                             : (pHov ? rgba(1, 1, 1, 0.12f) : rgba(1, 1, 1, 0.045f)));
                strokeRound(px2 + 0.5f, py2 + 0.5f, pw2 - 1, ph2 - 1, sc(4),
                            on ? kAmber : (pHov ? rgba(1, 1, 1, 0.30f) : kEdge));
                text(pStr, px2, py2, pw2, ph2, tfSmall_, on ? kGold : (pHov ? kWhite : kDim), DWRITE_TEXT_ALIGNMENT_CENTER);
                clickTargets_.push_back({px2, py2, pw2, ph2, {UiAction::ToggleComicPencilArt, 0}});
            } else {
                static const char* kMoodNames[] = {"DAYLIGHT", "GOLDEN", "OVERCAST", "NIGHT"};
                const int mIdx = std::clamp(settings.lightingMood, 0, 3);
                const std::string moodStr = kMoodNames[mIdx];
                const float mw = textWidth(moodStr, tfSmall_) + sc(16), mh = sc(19);
                const float mx = ix + iw - mw, my = cy - sc(1);
                const bool mHov = mouse.x >= mx && mouse.x <= mx + mw && mouse.y >= my && mouse.y <= my + mh;
                fillRound(mx, my, mw, mh, sc(4), mHov ? rgba(1, 1, 1, 0.12f) : rgba(1, 1, 1, 0.045f));
                strokeRound(mx + 0.5f, my + 0.5f, mw - 1, mh - 1, sc(4), mHov ? rgba(1, 1, 1, 0.30f) : kEdge);
                text(moodStr, mx, my, mw, mh, tfSmall_, mHov ? kWhite : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
                clickTargets_.push_back({mx, my, mw, mh, {UiAction::CycleLightingMood, 0}});
            }
            cy += sc(20);

            const float bh = sc(38);
            fillRound(ix, cy, iw, bh, sc(5), rgba(1, 1, 1, 0.04f));
            strokeRound(ix + 0.5f, cy + 0.5f, iw - 1, bh - 1, sc(5), kEdge);
            text(upperStr(fp.levelName), ix + sc(40), cy, iw - sc(80), bh, tfBody_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
            auto arrow = [&](float ax, const char* s, UiAction a) {
                const bool hov = mouse.x >= ax && mouse.x <= ax + sc(38) && mouse.y >= cy && mouse.y <= cy + bh;
                if (hov) fillRound(ax + sc(3), cy + sc(3), sc(32), bh - sc(6), sc(4), rgba(1, 1, 1, 0.08f));
                text(s, ax, cy - sc(2), sc(38), bh, tfMed_, hov ? kAmber : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
                clickTargets_.push_back({ax, cy, sc(38), bh, a});
            };
            arrow(ix + sc(2), "\xE2\x80\xB9", {UiAction::LevelPrev, 0});
            arrow(ix + iw - sc(40), "\xE2\x80\xBA", {UiAction::LevelNext, 0});
            cy += bh + sc(8);
            menuButton(ix, cy, iw, sc(32), "IMPORT VPK MAP...", {UiAction::ImportVpk, 0}, mouse, 0, tfSmall_);
            cy += sc(32) + sc(14);
        }

        // Bots / Team Size
        {
            const int n = std::clamp(settings.teamSize, 1, VersusConfig::kMaxTeam);
            const int bots = std::max(0, n * 2 - 1);
            char lineBuf[64];
            std::snprintf(lineBuf, sizeof(lineBuf), "%d vs %d  (%d bots)", n, n, bots);
            text("BOTS / TEAM SIZE", ix, cy, sc(170), sc(18), tfSmall_, kFaint);
            text(lineBuf, ix, cy, iw, sc(18), tfSmall_, kDim, DWRITE_TEXT_ALIGNMENT_TRAILING);
            cy += sc(20);
            const float bh = sc(34);
            const float seg = iw / static_cast<float>(VersusConfig::kMaxTeam);
            fillRound(ix, cy, iw, bh, sc(5), rgba(1, 1, 1, 0.04f));
            strokeRound(ix + 0.5f, cy + 0.5f, iw - 1, bh - 1, sc(5), kEdge);
            for (int i = 0; i < VersusConfig::kMaxTeam; ++i) {
                const float bx = ix + i * seg;
                const bool sel = n == i + 1;
                const bool hov = mouse.x >= bx && mouse.x <= bx + seg && mouse.y >= cy && mouse.y <= cy + bh;
                if (sel) fillRound(bx + sc(2), cy + sc(3), seg - sc(4), bh - sc(6), sc(4), kAmber);
                else if (hov) fillRound(bx + sc(2), cy + sc(3), seg - sc(4), bh - sc(6), sc(4), rgba(1, 1, 1, 0.08f));
                text(std::to_string(i + 1), bx, cy, seg, bh, tfSmall_, sel ? rgba(0.06f, 0.05f, 0.03f) : (hov ? kWhite : kDim),
                     DWRITE_TEXT_ALIGNMENT_CENTER);
                clickTargets_.push_back({bx, cy, seg, bh, {UiAction::SelectTeamSize, i + 1}});
            }
            cy += bh + sc(12);
        }

        // Bot Difficulty selector (4 CS2-style tiers directly accessible from Match Setup!)
        {
            static const char* kBotTiers[4] = {"RECRUIT", "VETERAN", "ELITE", "SPEC OPS"};
            const int sk = std::clamp(settings.botSkill, 0, 3);
            text("BOT DIFFICULTY", ix, cy, sc(170), sc(18), tfSmall_, kFaint);
            text(kBotTiers[sk], ix, cy, iw, sc(18), tfSmall_, kGold, DWRITE_TEXT_ALIGNMENT_TRAILING);
            cy += sc(20);
            const float bh = sc(32);
            const float seg = iw * 0.25f;
            fillRound(ix, cy, iw, bh, sc(5), rgba(1, 1, 1, 0.04f));
            strokeRound(ix + 0.5f, cy + 0.5f, iw - 1, bh - 1, sc(5), kEdge);
            for (int i = 0; i < 4; ++i) {
                const float bx = ix + i * seg;
                const bool sel = (sk == i);
                const bool hov = mouse.x >= bx && mouse.x <= bx + seg && mouse.y >= cy && mouse.y <= cy + bh;
                if (sel) fillRound(bx + sc(3), cy + sc(3), seg - sc(6), bh - sc(6), sc(4), kAmber);
                else if (hov) fillRound(bx + sc(3), cy + sc(3), seg - sc(6), bh - sc(6), sc(4), rgba(1, 1, 1, 0.08f));
                text(kBotTiers[i], bx, cy, seg, bh, tfTiny_ ? tfTiny_ : tfSmall_,
                     sel ? rgba(0.06f, 0.05f, 0.03f) : (hov ? kWhite : kDim), DWRITE_TEXT_ALIGNMENT_CENTER);
                clickTargets_.push_back({bx, cy, seg, bh, {UiAction::CycleBotSkill, i + 1}});
            }
            cy += bh + sc(14);
        }

        // Active Loadout summary row
        {
            const float bh = sc(44);
            const bool hov = mouse.x >= ix && mouse.x <= ix + iw && mouse.y >= cy && mouse.y <= cy + bh;
            fillRound(ix, cy, iw, bh, sc(5), hov ? rgba(1, 1, 1, 0.08f) : rgba(1, 1, 1, 0.035f));
            strokeRound(ix + 0.5f, cy + 0.5f, iw - 1, bh - 1, sc(5), hov ? rgba(1, 1, 1, 0.24f) : kEdge);
            const std::string loLabel = std::string(getWeaponSpec(settings.primaryPick).name) + "  \xC2\xB7  " +
                                        getWeaponSpec(settings.secondaryPick).name;
            text("WEAPONS", ix + sc(12), cy + sc(4), sc(100), sc(15), tfSmall_, kFaint);
            text(loLabel, ix + sc(12), cy + sc(19), iw - sc(40), sc(20), tfSmall_, kWhite);
            text("\xE2\x80\xBA", ix + iw - sc(28), cy, sc(20), bh, tfMed_, hov ? kAmber : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({ix, cy, iw, bh, {UiAction::OpenLoadout, 0}});
            cy += bh + sc(18);
        }

        // Launch buttons
        const float gap = sc(10), bw = (iw - gap) * 0.5f;
        menuButton(ix, cy, bw, sc(44), "START MATCH", {UiAction::StartMatch, 0}, mouse, 1, tfBody_);
        menuButton(ix + bw + gap, cy, bw, sc(44), "PRACTICE", {UiAction::StartTestPlay, 0}, mouse, 0, tfBody_);
        cy += sc(44) + sc(10);
        menuButton(ix, cy, iw, sc(38), "WATCH AI  (SPECTATE BOTS)", {UiAction::StartWatchAi, 0}, mouse, 0, tfSmall_);
    }

    // 5. Always-Visible Minimalist Bottom-Left Match Bar (Map, Bots, Mode, Import VPK)
    {
        const float barY = H - sc(74);
        const float bh = sc(38);
        const float gap = sc(12);
        float bx = railX;

        // MAP selector (< DE_DUST2 >)
        {
            const float mw = sc(240);
            text("MAP", bx + sc(2), barY - sc(20), mw, sc(16), tfSmall_, kFaint);
            fillRound(bx, barY, mw, bh, sc(5), rgba(0.018f, 0.020f, 0.023f, 0.86f));
            strokeRound(bx + 0.5f, barY + 0.5f, mw - 1, bh - 1, sc(5), kEdge);
            text(upperStr(fp.levelName), bx + sc(34), barY, mw - sc(68), bh, tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
            auto arrow = [&](float ax, const char* s, UiAction a) {
                const bool hov = mouse.x >= ax && mouse.x <= ax + sc(34) && mouse.y >= barY && mouse.y <= barY + bh;
                if (hov) fillRound(ax + sc(2), barY + sc(3), sc(30), bh - sc(6), sc(4), rgba(1, 1, 1, 0.08f));
                text(s, ax, barY - sc(2), sc(34), bh, tfMed_, hov ? kAmber : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
                clickTargets_.push_back({ax, barY, sc(34), bh, a});
            };
            arrow(bx + sc(2), "\xE2\x80\xB9", {UiAction::LevelPrev, 0});
            arrow(bx + mw - sc(36), "\xE2\x80\xBA", {UiAction::LevelNext, 0});
            bx += mw + gap;
        }

        // BOTS / TEAM SIZE selector (- 5v5 · 9 BOTS +)
        {
            const float bw = sc(196);
            const int n = std::clamp(settings.teamSize, 1, VersusConfig::kMaxTeam);
            const int bots = std::max(0, n * 2 - 1);
            char bbuf[48];
            std::snprintf(bbuf, sizeof(bbuf), "%dv%d  \xC2\xB7  %d BOTS", n, n, bots);
            text("BOTS", bx + sc(2), barY - sc(20), bw, sc(16), tfSmall_, kFaint);
            fillRound(bx, barY, bw, bh, sc(5), rgba(0.018f, 0.020f, 0.023f, 0.86f));
            strokeRound(bx + 0.5f, barY + 0.5f, bw - 1, bh - 1, sc(5), kEdge);
            text(bbuf, bx + sc(32), barY, bw - sc(64), bh, tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
            auto stepBtn = [&](float ax, const char* s, int nextVal, bool enabled) {
                const bool hov = enabled && mouse.x >= ax && mouse.x <= ax + sc(32) && mouse.y >= barY && mouse.y <= barY + bh;
                if (hov) fillRound(ax + sc(2), barY + sc(3), sc(28), bh - sc(6), sc(4), rgba(1, 1, 1, 0.08f));
                text(s, ax, barY - sc(1), sc(32), bh, tfBody_, !enabled ? kFaint : (hov ? kAmber : kDim),
                     DWRITE_TEXT_ALIGNMENT_CENTER);
                if (enabled) clickTargets_.push_back({ax, barY, sc(32), bh, {UiAction::SelectTeamSize, nextVal}});
            };
            stepBtn(bx + sc(2), "\xE2\x88\x92", std::max(1, n - 1), n > 1);
            stepBtn(bx + bw - sc(34), "+", std::min(VersusConfig::kMaxTeam, n + 1), n < VersusConfig::kMaxTeam);
            bx += bw + gap;
        }

        // MODE quick toggle
        {
            static const char* kModes[5] = {"CAPTURE FLAG", "BOMB", "100 POINTS", "DOMINATION", "GUN GAME"};
            const int pick = std::clamp(settings.objective, 0, 4);
            const float mw = sc(142);
            text("MODE", bx + sc(2), barY - sc(20), mw, sc(16), tfSmall_, kFaint);
            const bool hov = mouse.x >= bx && mouse.x <= bx + mw && mouse.y >= barY && mouse.y <= barY + bh;
            fillRound(bx, barY, mw, bh, sc(5), hov ? rgba(0.08f, 0.09f, 0.10f, 0.92f) : rgba(0.018f, 0.020f, 0.023f, 0.86f));
            strokeRound(bx + 0.5f, barY + 0.5f, mw - 1, bh - 1, sc(5), hov ? rgba(0.88f, 0.54f, 0.14f, 0.60f) : kEdge);
            text(kModes[pick], bx, barY, mw, bh, tfSmall_, hov ? kWhite : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({bx, barY, mw, bh, {UiAction::SelectObjective, (pick + 1) % 5}});
            bx += mw + gap;
        }

        // STYLE quick toggle (shown right on the main menu bar when the Comic Mall map is selected)
        if (upperStr(fp.levelName).find("COMIC") != std::string::npos) {
            const float sw = sc(136);
            const bool on = settings.comicPencilArt;
            text("COMIC STYLE", bx + sc(2), barY - sc(20), sw, sc(16), tfSmall_, kFaint);
            const bool hov = mouse.x >= bx && mouse.x <= bx + sw && mouse.y >= barY && mouse.y <= barY + bh;
            fillRound(bx, barY, sw, bh, sc(5),
                      on ? rgba(0.92f, 0.60f, 0.16f, hov ? 0.30f : 0.22f)
                         : (hov ? rgba(0.08f, 0.09f, 0.10f, 0.92f) : rgba(0.018f, 0.020f, 0.023f, 0.86f)));
            strokeRound(bx + 0.5f, barY + 0.5f, sw - 1, bh - 1, sc(5),
                        on ? kAmber : (hov ? rgba(0.88f, 0.54f, 0.14f, 0.60f) : kEdge));
            text(on ? "PENCIL ART" : "COLOR", bx, barY, sw, bh, tfSmall_, on ? kGold : (hov ? kWhite : kDim),
                 DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({bx, barY, sw, bh, {UiAction::ToggleComicPencilArt, 0}});
            bx += sw + gap;
        }

        // IMPORT VPK quick action
        {
            const float iw = sc(124);
            const bool hov = mouse.x >= bx && mouse.x <= bx + iw && mouse.y >= barY && mouse.y <= barY + bh;
            fillRound(bx, barY, iw, bh, sc(5), hov ? rgba(0.08f, 0.09f, 0.10f, 0.92f) : rgba(0.018f, 0.020f, 0.023f, 0.86f));
            strokeRound(bx + 0.5f, barY + 0.5f, iw - 1, bh - 1, sc(5), hov ? rgba(0.88f, 0.54f, 0.14f, 0.60f) : kEdge);
            text("IMPORT VPK", bx, barY, iw, bh, tfSmall_, hov ? kGold : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({bx, barY, iw, bh, {UiAction::ImportVpk, 0}});
        }
    }
}

void Renderer::renderLoadingScreen(const char* title, const char* stage, float progress) {
    if (!device_ || !ctx_ || !backRtv_ || !d2dRt_ || !swapChain_) return;
    const float p = clampf(progress, 0.0f, 1.0f);
    const float W = static_cast<float>(width_);
    const float H = static_cast<float>(height_);

    // Clear back buffer to deep matte tactical charcoal
    const float clearCol[4] = {0.024f, 0.027f, 0.031f, 1.0f};
    ctx_->OMSetRenderTargets(1, &backRtv_, nullptr);
    ctx_->ClearRenderTargetView(backRtv_, clearCol);
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);

    beginHud();
    // Subtle dark gradient atmosphere + top-right warm radial glow
    fillGradient(0, 0, W, H, rgba(0.035f, 0.039f, 0.045f, 1.0f), rgba(0.015f, 0.017f, 0.020f, 1.0f), true);
    fillGradient(0, H * 0.55f, W, H * 0.45f, rgba(0.0f, 0.0f, 0.0f, 0.0f), rgba(0.0f, 0.0f, 0.0f, 0.55f), true);

    // Top-left branding & status
    text("VECTORPOINT  \xC2\xB7  DEPLOYMENT", sc(48), sc(36), sc(420), sc(22), tfSmall_, rgba(0.88f, 0.62f, 0.22f, 0.85f));
    text("VECTORPOINT", W - sc(468), sc(26), sc(420), sc(48), tfHuge_, rgba(0.86f, 0.88f, 0.90f, 0.22f),
         DWRITE_TEXT_ALIGNMENT_TRAILING);

    // Centered sleek glass deployment progress card
    const float cardW = std::min(W - sc(96), sc(680));
    const float cardH = sc(164);
    const float cx = (W - cardW) * 0.5f;
    const float cy = H * 0.50f - cardH * 0.5f;
    fillRound(cx, cy, cardW, cardH, sc(8), rgba(0.020f, 0.023f, 0.027f, 0.94f));
    strokeRound(cx + 0.5f, cy + 0.5f, cardW - 1.0f, cardH - 1.0f, sc(8), rgba(1, 1, 1, 0.09f));
    // Left amber accent rail on the card
    fillGradient(cx, cy + sc(16), sc(3), cardH - sc(32), rgba(0.92f, 0.60f, 0.16f, 0.95f),
                 rgba(0.92f, 0.60f, 0.16f, 0.25f), true);

    const std::string mapHeading = std::string("LOADING  ") + upperStr(title ? title : "MAP");
    text(mapHeading, cx + sc(28), cy + sc(24), cardW - sc(130), sc(36), tfLarge_, kWhite);

    char pctBuf[16];
    std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", static_cast<int>(std::round(p * 100.0f)));
    text(pctBuf, cx + cardW - sc(116), cy + sc(26), sc(88), sc(34), tfLarge_, kGold, DWRITE_TEXT_ALIGNMENT_TRAILING);

    // Progress bar track + glowing amber fill
    const float barX = cx + sc(28);
    const float barY = cy + sc(82);
    const float barW = cardW - sc(56);
    const float barH = sc(12);
    fillRound(barX, barY, barW, barH, sc(6), rgba(1.0f, 1.0f, 1.0f, 0.07f));
    strokeRound(barX + 0.5f, barY + 0.5f, barW - 1.0f, barH - 1.0f, sc(6), rgba(1.0f, 1.0f, 1.0f, 0.08f));
    const float fillW = std::max(p > 0.005f ? sc(12) : 0.0f, barW * p);
    if (fillW > 0.0f) {
        fillGradient(barX, barY, fillW, barH, kAmber, kGold, false);
        fillRect(barX, barY, fillW, sc(2), rgba(1.0f, 0.95f, 0.80f, 0.45f));
    }

    // Live stage description
    text(stage && *stage ? stage : "Preparing match...", barX, barY + sc(24), barW, sc(24), tfSmall_, kDim);
    endHud();

    swapChain_->Present(0, 0);
}

} // namespace us
