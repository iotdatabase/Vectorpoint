// Weapons page: everything a player carries on one screen - the primary (pick one of six), the pistol, the knife, an
// HE grenade and a smoke grenade - with the selected item on a studio turntable in the middle, its numbers under it,
// and its finish on the right: a built-in skin or one of the player's own image wraps, made here from any picture
// (the wrap editor: picture, size, turn, position, wear and a gloss / satin / matte coat, previewed on the turntable).
// Opened from the main menu (WEAPONS), and with B during a match (the match waits while it is open).
#include "renderer.h"
#include "skins.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace us {

namespace {
D2D1_COLOR_F rgba(float r, float g, float b, float a = 1.0f) { return D2D1::ColorF(r, g, b, a); }
D2D1_COLOR_F srgb3(const float* c, float a = 1.0f) { return D2D1::ColorF(c[0], c[1], c[2], a); }
const D2D1_COLOR_F kWhite = rgba(0.90f, 0.91f, 0.92f);
const D2D1_COLOR_F kDim = rgba(0.66f, 0.68f, 0.70f);
const D2D1_COLOR_F kFaint = rgba(0.48f, 0.50f, 0.52f);
const D2D1_COLOR_F kAccent = rgba(0.88f, 0.56f, 0.16f);
const D2D1_COLOR_F kPanelBg = rgba(0.015f, 0.017f, 0.019f, 0.90f);
const D2D1_COLOR_F kCard = rgba(0.075f, 0.082f, 0.090f, 0.94f);
const D2D1_COLOR_F kCardHover = rgba(0.13f, 0.14f, 0.16f, 0.98f);
const D2D1_COLOR_F kCardSel = rgba(0.76f, 0.46f, 0.12f, 0.90f);

struct LoadoutLayout {
    float lx, ly, lw, lh; // left: what you carry
    float rx, ry, rw, rh; // right: finishes
};
LoadoutLayout loadoutLayout(float W, float H, float s) {
    LoadoutLayout L;
    L.lx = 28 * s;
    L.ly = 28 * s;
    L.lw = 470 * s;
    L.lh = H - 56 * s;
    L.rw = 470 * s;
    L.rx = W - L.rw - 28 * s;
    L.ry = 28 * s;
    L.rh = H - 56 * s;
    return L;
}

uint32_t cellHash(int a, int b, int c) {
    uint32_t h = static_cast<uint32_t>(a) * 374761393u + static_cast<uint32_t>(b) * 668265263u + static_cast<uint32_t>(c) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
} // namespace

bool loadoutHasFinishes(WeaponId w) { return inArsenal(w); }

// The item shown on a bright armory studio inspection stage: clear contrast behind dark guns & attachments,
// smooth mouse-wheel zoom (0.55x..2.60x), and vertical/horizontal orbit.
void Renderer::renderWeaponStudio(WeaponId w, int skin, float yaw, float freeCentre, Team team, const FrameParams& fp) {
    ID3D11RenderTargetView* rtv = msaaRtv_ ? msaaRtv_ : hdrRtv_;
    D3D11_VIEWPORT vp{0, 0, float(sceneW_), float(sceneH_), 0, 1};
    const wm::Rig& rig = weaponRig(w, team);
    const WeaponSpec& sp = getWeaponSpec(w);
    const bool gun = sp.magSize > 0;
    const bool pistol = sp.category == WeaponCategory::Pistol;
    const WeaponAttachments studioAtt = (fp.settings && loadoutHasFinishes(w)) ? fp.settings->attachments[static_cast<int>(w)] : WeaponAttachments{};
    // The loader puts the muzzle at the front of the model and the sight 40% back from it (as computeWeaponHold).
    const float stockZ = gun ? (rig.sight.z - 0.4f * rig.muzzle.z) / 0.6f : rig.grip.z - 0.12f;
    const float muzzlePad = (gun && studioAtt.muzzle == 3 && !sp.silenced) ? (pistol ? 0.13f : 0.16f)
                          : (gun && studioAtt.muzzle > 0)                 ? 0.05f
                                                                          : 0.0f;
    const float frontZ = gun ? (rig.muzzle.z + muzzlePad) : rig.grip.z + 0.18f;
    const float len = std::max(pistol ? 0.28f : 0.24f, frontZ - stockZ);
    const Vec3 centre{0.0f, gun ? (pistol ? rig.grip.y + 0.028f : rig.grip.y + 0.05f) : rig.grip.y, 0.5f * (stockZ + frontZ)};

    const float zoom = std::clamp(fp.loadoutZoom, 0.55f, 2.60f);
    const float fov = 0.50f;
    const float aspect = float(width_) / std::max(1.0f, float(height_));
    const float freeW = std::max(0.2f, 1.0f - 2.0f * (500.0f * uiScale_) / float(width_)); // share of the screen between panels
    const float horizDist = len / (0.78f * freeW * 2.0f * std::tan(fov * 0.5f) * aspect);
    const float vertSpan = pistol ? 0.28f : (gun ? 0.32f : 0.22f);
    const float vertDist = vertSpan / (0.58f * 2.0f * std::tan(fov * 0.5f));
    const float baseDist = std::max(horizDist, vertDist);
    const float dist = baseDist / zoom;
    const float offsetNdc = (freeCentre / float(width_)) * 2.0f - 1.0f;
    const float side = -offsetNdc * std::tan(fov * 0.5f) * aspect * dist;
    const float liftFrac = lerpf(0.22f, 0.12f, clampf((zoom - 1.0f) / 1.4f, 0.0f, 1.0f));
    const float lift = liftFrac * std::tan(fov * 0.5f) * dist; // keeps weapon centered clear of name & stat bars
    const Vec3 stage{0.0f, 1.2f, 0.0f};
    const Vec3 eye = stage + Vec3{side, 0.05f * dist - lift, -dist};
    const Vec3 look = stage + Vec3{side, -lift, 0.0f} - eye;
    setCamera(eye, std::atan2(look.x, look.z), std::asin(std::clamp(look.y / std::max(1e-4f, length(look)), -1.0f, 1.0f)), fov, 0.01f, 30.0f);

    Vec3 savedSun = sunDir_;
    Vec3 savedAmb[6];
    for (int i = 0; i < 6; ++i) savedAmb[i] = ambCube_[i];
    // Crisp 3-point armory softbox lighting: bright overhead & front-left key + cool back rim so dark barrels & rails read clearly.
    sunDir_ = normalize(Vec3{-0.38f, 0.72f, -0.58f});
    const Vec3 amb[6] = {{0.46f, 0.48f, 0.52f}, {0.54f, 0.52f, 0.49f}, {0.68f, 0.70f, 0.74f},
                         {0.28f, 0.30f, 0.33f}, {0.52f, 0.55f, 0.60f}, {0.56f, 0.57f, 0.60f}};
    for (int i = 0; i < 6; ++i) ambCube_[i] = amb[i];
    useShadowMap_ = false;
    aoUse_ = false;

    // Clean bright-contrast cool-slate armory studio backdrop (replaces dark warzone backdrop in Gunsmith only).
    float clear[4] = {0.32f, 0.36f, 0.42f, 1.0f};
    ctx_->ClearRenderTargetView(rtv, clear);
    ctx_->ClearDepthStencilView(dsv_, D3D11_CLEAR_DEPTH, 1.0f, 0);
    ctx_->OMSetRenderTargets(1, &rtv, dsv_);
    ctx_->RSSetViewports(1, &vp);

    // Seamless 3D Armory Inspection Cyclorama: smooth full-width lit studio sweep & low workbench deck.
    {
        const float wallZ = stage.z + 4.4f;
        const float wallX = stage.x + side;
        // Smooth studio sweep wall lit gently by the key light (no hard box seams behind the weapon!)
        drawMesh(cube_, Mat4::scale(22.0f, 12.0f, 0.10f) * Mat4::translation(wallX, stage.y, wallZ),
                 {0.34f, 0.39f, 0.45f}, 1.0f, true, TexWhite, 1.0f);
        // Subtle recessed architectural studio trim band near top ceiling line
        drawMesh(cube_, Mat4::scale(22.0f, 0.04f, 0.06f) * Mat4::translation(wallX, stage.y + 1.55f, wallZ - 0.08f),
                 {0.23f, 0.27f, 0.32f}, 1.0f, true, TexWhite, 1.0f);
        // Low armorer's bench deck kept cleanly beneath extended magazines
        const float benchY = stage.y - std::max(0.56f, len * 0.56f);
        drawMesh(cube_, Mat4::scale(6.4f, 0.08f, 2.6f) * Mat4::translation(stage.x, benchY, stage.z + 0.35f),
                 {0.13f, 0.15f, 0.18f}, 1.0f, false, TexWhite, 1.0f);
        drawMesh(cube_, Mat4::scale(6.42f, 0.025f, 0.04f) * Mat4::translation(stage.x, benchY + 0.03f, stage.z - 0.95f),
                 {0.38f, 0.43f, 0.50f}, 1.0f, true, TexWhite, 1.0f);
    }

    // Upright, orbitable in yaw & vertical tilt so every rail, muzzle, mag, and optic inspects cleanly.
    const float pitch = std::clamp(fp.loadoutPitch, -0.58f, 0.48f);
    const float calScale = weaponCalibration(w).scale;
    const Mat4 world = Mat4::translation(-centre.x, -centre.y, -centre.z) * Mat4::scale(calScale, calScale, calScale) *
                       Mat4::rotationY(yaw) * Mat4::rotationX(pitch) *
                       Mat4::translation(stage.x, stage.y, stage.z);
    const bool hasStudioOptic = fp.settings && loadoutHasFinishes(w) &&
                                studioAtt.optic > 0 && !sp.hasScope && !rig.ownScope && !rig.dot && !rig.holo;
    drawWeaponModel(w, world, 0.85f, true, {}, team, skin, hasStudioOptic);
    if (fp.settings && loadoutHasFinishes(w)) {
        drawWeaponAttachments(w, world, fp.settings->attachments[static_cast<int>(w)], team, false, 0.0f, nullptr, true, true);
    }
    // Live 3D Calibration Anchor Gizmos (shown in Tab 3: CALIBRATE): Green = Grip, Red = Muzzle + Bore Ray, Cyan = Scope/Sight!
    if (fp.loadoutTab == 3 && loadoutHasFinishes(w)) {
        auto xf = [&](const Vec3& p) -> Vec3 {
            return {p.x * world.m[0][0] + p.y * world.m[1][0] + p.z * world.m[2][0] + world.m[3][0],
                    p.x * world.m[0][1] + p.y * world.m[1][1] + p.z * world.m[2][1] + world.m[3][1],
                    p.x * world.m[0][2] + p.y * world.m[1][2] + p.z * world.m[2][2] + world.m[3][2]};
        };
        const Vec3 gripP = xf(rig.grip);
        const Vec3 muzP = xf(rig.muzzle);
        const Vec3 scopeLocal = rig.ownScope ? rig.scopeEye : (rig.dot || rig.holo || rig.irons ? rig.ironRear : rig.sight);
        const Vec3 scopeP = xf(scopeLocal);
        const float r = 0.015f;
        queueAlpha(Mat4::scale(r, r, r) * Mat4::translation(gripP.x, gripP.y, gripP.z), {0.22f, 0.98f, 0.42f}, 0.92f, true, true, gripP);
        queueAlpha(Mat4::scale(r, r, r) * Mat4::translation(muzP.x, muzP.y, muzP.z), {1.00f, 0.24f, 0.18f}, 0.92f, true, true, muzP);
        queueAlpha(Mat4::scale(r, r, r) * Mat4::translation(scopeP.x, scopeP.y, scopeP.z), {0.22f, 0.88f, 1.00f}, 0.92f, true, true, scopeP);
        // Subtle red bore-axis dots projecting forward from the calibrated muzzle point.
        for (int bi = 1; bi <= 5; ++bi) {
            const Vec3 bp = xf(rig.muzzle + Vec3{0.0f, 0.0f, 0.055f * static_cast<float>(bi)});
            const float br = 0.0055f * (1.15f - 0.12f * static_cast<float>(bi));
            queueAlpha(Mat4::scale(br, br, br) * Mat4::translation(bp.x, bp.y, bp.z), {1.0f, 0.26f, 0.20f}, 0.80f, true, true, bp);
        }
    }
    flushAlpha();

    sunDir_ = savedSun;
    for (int i = 0; i < 6; ++i) ambCube_[i] = savedAmb[i];
    fixedExposure_ = 0.88f;
    postProcess(fp.dt);
    fixedExposure_ = 0.0f;
}

void Renderer::renderLoadoutScene(const FrameParams& fp) {
    const LoadoutLayout L = loadoutLayout(float(width_), float(height_), uiScale_);
    const WeaponId w = static_cast<WeaponId>(fp.loadoutView);
    if (fp.settings) {
        gunReflections_ = fp.settings->gunReflections;
        std::copy(std::begin(fp.settings->dotColor), std::end(fp.settings->dotColor), std::begin(dotColor_));
    }
    int skin = (fp.settings && loadoutHasFinishes(w)) ? fp.settings->skins[static_cast<int>(w)] : 0;
    if (fp.wrapEdit && loadoutHasFinishes(w)) skin = kWrapEditSkin; // the wrap being edited, live
    renderWeaponStudio(w, skin, fp.loadoutYaw, (L.lx + L.lw + L.rx) * 0.5f, fp.loadoutTeam, fp);
    beginHud();
    drawLoadoutUi(fp);
    endHud();
    captureIfRequested();
    presentFrame();
}

// A small picture of a finish: its colours laid out the way the pattern uses them.
void Renderer::drawSkinSwatch(int skin, float x, float y, float w, float h) {
    const WeaponSkin& k = kWeaponSkins[clampSkin(skin)];
    switch (k.pattern) {
    case 0: // the gun's own finish: black anodising with a worn edge
        fillRect(x, y, w, h, rgba(0.10f, 0.10f, 0.11f));
        fillRect(x, y + h * 0.30f, w, h * 0.12f, rgba(0.20f, 0.20f, 0.21f));
        break;
    case 1: // solid paint
        fillRect(x, y, w, h, srgb3(k.c[0]));
        break;
    case 2:
    case 3: { // camo: cells of the four colours (finer for digital)
        const int cols = k.pattern == 3 ? 10 : 5, rows = k.pattern == 3 ? 7 : 4;
        const float cw = w / cols, ch = h / rows;
        for (int r = 0; r < rows; ++r)
            for (int c = 0; c < cols; ++c) {
                uint32_t hsh = cellHash(c / (k.pattern == 3 ? 1 : 1), r, skin * 31 + 7) % 10;
                int ci = hsh < 4 ? 0 : hsh < 6 ? 1 : hsh < 8 ? 2 : 3;
                fillRect(x + c * cw, y + r * ch, cw + 0.5f, ch + 0.5f, srgb3(k.c[ci]));
            }
        break;
    }
    case 4: { // stripes
        fillRect(x, y, w, h, srgb3(k.c[0]));
        const float widths[] = {0.10f, 0.06f, 0.12f, 0.05f, 0.09f};
        float sx = x + w * 0.06f;
        for (int i = 0; i < 5 && sx < x + w; ++i) {
            fillRect(sx, y, w * widths[i], h, srgb3(k.c[1]));
            fillRect(sx + w * widths[i], y, w * 0.025f, h, srgb3(k.c[2]));
            sx += w * (widths[i] + 0.10f);
        }
        break;
    }
    default: { // polished metal: a bright band across
        fillRect(x, y, w, h, srgb3(k.c[0]));
        const float lightBand[3] = {std::min(1.0f, k.c[0][0] * 1.25f + 0.1f), std::min(1.0f, k.c[0][1] * 1.25f + 0.1f),
                                    std::min(1.0f, k.c[0][2] * 1.25f + 0.1f)};
        fillRect(x, y + h * 0.28f, w, h * 0.16f, srgb3(lightBand));
        fillRect(x, y + h * 0.70f, w, h * 0.08f, rgba(0, 0, 0, 0.18f));
        break;
    }
    }
    strokeRect(x, y, w, h, rgba(0, 0, 0, 0.6f));
}

void Renderer::drawLoadoutUi(const FrameParams& fp) {
    const POINT mouse = fp.mouse;
    const float W = float(width_), H = float(height_);
    const LoadoutLayout L = loadoutLayout(W, H, uiScale_);
    const UiSettings* st = fp.settings;
    const WeaponId shown = static_cast<WeaponId>(fp.loadoutView);
    const WeaponId primary = st ? st->primaryPick : WeaponId::M4A1S;
    const WeaponId secondary = st ? st->secondaryPick : WeaponId::UspS;
    char buf[160];

    // The turntable between the panels: drag to turn (added first so the panels' own controls win).
    clickTargets_.push_back({L.lx + L.lw, 0, L.rx - (L.lx + L.lw), H, {UiAction::LoPreview, 0}});
    clickTargets_.push_back({L.lx, L.ly, L.lw, L.lh, {UiAction::LoPanel, 0}});
    clickTargets_.push_back({L.rx, L.ry, L.rw, L.rh, {UiAction::LoPanel, 0}});

    // ---- Left: everything carried ----
    fillRect(L.lx, L.ly, L.lw, L.lh, kPanelBg);
    float x = L.lx + sc(22), w = L.lw - sc(44), y = L.ly + sc(16);
    text("WEAPONS", x, y, w, sc(46), tfLarge_, kWhite);
    y += sc(46);
    text("1 chosen rifle, 1 chosen handgun, knife & grenades", x, y, w, sc(30), tfSmall_, kDim);
    y += sc(34);

    auto card = [&](WeaponId id, float h, const char* line, bool equipped) {
        const bool sel = id == shown;
        const bool hover = mouse.x >= x && mouse.x <= x + w && mouse.y >= y && mouse.y <= y + h;
        fillRect(x, y, w, h, sel ? kCardSel : hover ? kCardHover : kCard);
        if (sel) strokeRect(x, y, w, h, kWhite, 2.0f);
        text(getWeaponSpec(id).name, x + sc(14), y + sc(3), w - sc(142), sc(24), tfBody_, kWhite);
        // The description shares its row with the finish's name: drop its last parts until it fits beside it.
        const bool finishShown = st && loadoutHasFinishes(id) && st->skins[static_cast<int>(id)] > 0;
        const float labelW = finishShown ? std::min(sc(156), textWidth(finishLabel(st->skins[static_cast<int>(id)], st->wraps), tfSmall_)) : 0.0f;
        const float room = w - sc(28) - (finishShown ? labelW + sc(36 + 22) : 0.0f);
        std::string desc = line;
        static const std::string sep = "  \xC2\xB7  ";
        while (textWidth(desc, tfSmall_) > room && desc.rfind(sep) != std::string::npos) desc.resize(desc.rfind(sep));
        text(desc, x + sc(14), y + h - sc(22), w - sc(28), sc(20), tfSmall_, sel ? kWhite : kDim);
        if (equipped) {
            fillRect(x + w - sc(112), y + sc(5), sc(100), sc(19), rgba(0.2f, 0.6f, 0.25f, 0.95f));
            text("EQUIPPED", x + w - sc(112), y + sc(5), sc(100), sc(19), tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (st && loadoutHasFinishes(id) && st->skins[static_cast<int>(id)] > 0) {
            const int sk = st->skins[static_cast<int>(id)];
            if (isWrapSkin(sk)) {
                if (ID2D1Bitmap* b = wrapThumb(sk)) drawPicture(b, x + w - sc(34), y + h - sc(22), sc(20), sc(16), true);
            } else {
                drawSkinSwatch(sk, x + w - sc(34), y + h - sc(22), sc(20), sc(16));
            }
            text(finishLabel(sk, st->wraps), x + w - sc(196), y + h - sc(23), sc(156), sc(20), tfSmall_, sel ? kWhite : kFaint,
                 DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        clickTargets_.push_back({x, y, w, h, {UiAction::LoView, static_cast<int>(id)}});
        y += h + sc(5);
    };
    auto smallCard = [&](WeaponId id, float cx, float cy, float cw, float ch, const char* line, bool equipped) {
        const bool sel = id == shown;
        const bool hover = mouse.x >= cx && mouse.x <= cx + cw && mouse.y >= cy && mouse.y <= cy + ch;
        fillRect(cx, cy, cw, ch, sel ? kCardSel : hover ? kCardHover : kCard);
        if (sel) strokeRect(cx, cy, cw, ch, kWhite, 2.0f);
        text(getWeaponSpec(id).name, cx + sc(10), cy + sc(4), cw - sc(92), sc(28), tfBody_, kWhite);
        if (equipped) {
            fillRect(cx + cw - sc(82), cy + sc(6), sc(74), sc(20), rgba(0.2f, 0.6f, 0.25f, 0.95f));
            text("EQUIPPED", cx + cw - sc(82), cy + sc(6), sc(74), sc(20), tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        text(line, cx + sc(10), cy + ch - sc(24), cw - sc(40), sc(20), tfSmall_, sel ? kWhite : kDim);
        if (st && loadoutHasFinishes(id) && st->skins[static_cast<int>(id)] > 0) {
            const int sk = st->skins[static_cast<int>(id)];
            if (isWrapSkin(sk)) {
                if (ID2D1Bitmap* b = wrapThumb(sk)) drawPicture(b, cx + cw - sc(28), cy + ch - sc(24), sc(20), sc(16), true);
            } else {
                drawSkinSwatch(sk, cx + cw - sc(28), cy + ch - sc(24), sc(20), sc(16));
            }
        }
        clickTargets_.push_back({cx, cy, cw, ch, {UiAction::LoView, static_cast<int>(id)}});
    };
    auto header = [&](const char* t) {
        text(t, x, y, w, sc(26), tfSmall_, kAccent);
        y += sc(26);
    };
    auto gunLine = [&](WeaponId id) {
        const WeaponSpec& s = getWeaponSpec(id);
        const char* kind = s.category == WeaponCategory::Sniper   ? "Sniper rifle"
                           : s.category == WeaponCategory::Pistol ? "Pistol"
                           : s.category == WeaponCategory::SMG    ? "Submachine gun"
                                                                  : "Assault rifle";
        const wm::Rig& rg = weaponRig(id, fp.loadoutTeam);
        const WeaponAttachments wa = (st && loadoutHasFinishes(id)) ? st->attachments[static_cast<int>(id)] : WeaponAttachments{};
        const char* sights = s.hasScope                          ? "scope, 2 zoom levels"
                             : id == WeaponId::SilverStrike      ? "tactical scope"
                             : rg.holo                           ? "holo sight"
                             : rg.ownScope                       ? "4x ACOG"
                             : (wa.optic > 0 && wa.optic < kOpticAttachCount && !rg.dot)
                                                                 ? kOpticAttachNames[wa.optic]
                             : ironSightAim(id, fp.loadoutTeam)  ? (rg.dot ? "dot sight" : "modular rail")
                             : hasRedDot(s)                      ? "red dot"
                                                                 : "open sights";
        const bool isSupp = s.silenced || wa.muzzle == 3;
        std::snprintf(buf, sizeof(buf), "%s  \xC2\xB7  %s%s", kind, sights, isSupp ? "  \xC2\xB7  suppressed" : "");
        return std::string(buf);
    };
    header("PRIMARY RIFLE  (click to equip  \xC2\xB7  key 1)");
    for (WeaponId id : kArsenalGuns)
        if (getWeaponSpec(id).slot == WeaponSlot::Primary) card(id, sc(44), gunLine(id).c_str(), id == primary);
    y += sc(6);
    header("HANDGUN  (click to equip  \xC2\xB7  key 2)");
    {
        std::vector<WeaponId> pistols;
        for (WeaponId id : kArsenalGuns)
            if (getWeaponSpec(id).slot == WeaponSlot::Secondary) pistols.push_back(id);
        const float gap = sc(8), cw = (w - gap) * 0.5f, ch = sc(56);
        for (size_t i = 0; i < pistols.size(); ++i) {
            const WeaponId id = pistols[i];
            const WeaponSpec& s = getWeaponSpec(id);
            std::snprintf(buf, sizeof(buf), "%d rds%s", s.magSize,
                          id == WeaponId::UspS ? "  \xC2\xB7  tactical"
                                               : (s.silenced ? "  \xC2\xB7  silenced" : (s.damage >= 50.0f ? "  \xC2\xB7  heavy .50" : "")));
            const float cx = x + (i % 2) * (cw + gap);
            const float cy = y + (i / 2) * (ch + sc(6));
            smallCard(id, cx, cy, cw, ch, buf, id == secondary);
        }
        y += ((pistols.size() + 1) / 2) * (ch + sc(6));
    }
    y += sc(6);
    header("MELEE  (key 3)");
    card(WeaponId::Knife, sc(54), "Quick slash, heavy stab", true);
    y += sc(6);
    header("GRENADES  (key 4 to cycle)");
    {
        const float gap = sc(8), cw = (w - gap) * 0.5f, ch = sc(52);
        smallCard(WeaponId::HeGrenade, x, y, cw, ch, "Frag blast", true);
        smallCard(WeaponId::Flashbang, x + cw + gap, y, cw, ch, "Blinds enemies", true);
        smallCard(WeaponId::SmokeGrenade, x, y + ch + sc(6), w, ch, "Blocks sight", true);
        y += 2 * (ch + sc(6));
    }

    // ---- Middle: top zoom toolbar + bottom weapon name & stat card ----
    {
        const float mx = L.lx + L.lw + sc(30), mw = L.rx - (L.lx + L.lw) - sc(60);
        // Compact inspection zoom bar centered at the top of the studio viewport
        {
            const float barW = sc(292), barH = sc(34);
            const float bx = mx + (mw - barW) * 0.5f, by = L.ly;
            fillRound(bx, by, barW, barH, sc(7), rgba(0.03f, 0.04f, 0.055f, 0.78f));
            strokeRound(bx + 0.5f, by + 0.5f, barW - 1, barH - 1, sc(7), rgba(1, 1, 1, 0.16f));
            const float btnH = sc(24), btnY = by + sc(5);
            button(bx + sc(6), btnY, sc(32), btnH, "-", {UiAction::LoZoom, -1}, mouse, false, true, tfSmall_);
            std::snprintf(buf, sizeof(buf), "ZOOM %.1fx", std::clamp(fp.loadoutZoom, 0.55f, 2.60f));
            text(buf, bx + sc(42), btnY, sc(102), btnH, tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
            button(bx + sc(148), btnY, sc(32), btnH, "+", {UiAction::LoZoom, 1}, mouse, false, true, tfSmall_);
            button(bx + sc(188), btnY, sc(98), btnH, "RESET VIEW", {UiAction::LoZoom, 0}, mouse, false, true, tfTiny_ ? tfTiny_ : tfSmall_);
        }

        const WeaponSpec& s = getWeaponSpec(shown);
        const float colW = std::min(sc(580), mw);
        const float cardX = mx + (mw - colW) * 0.5f - sc(16);
        const float cardW = colW + sc(32);
        const float cardH = s.magSize > 0 ? sc(222) : sc(140);
        const float cardY = H - cardH - sc(24);
        fillRound(cardX, cardY, cardW, cardH, sc(10), rgba(0.025f, 0.032f, 0.045f, 0.80f));
        strokeRound(cardX + 0.5f, cardY + 0.5f, cardW - 1, cardH - 1, sc(10), rgba(1, 1, 1, 0.14f));
        float my = cardY + sc(8);
        textS(s.name, mx, my, mw, sc(46), tfLarge_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
        my += sc(48);
        if (s.magSize > 0) {
            const WeaponAttachments att = (st && loadoutHasFinishes(shown)) ? st->attachments[static_cast<int>(shown)] : WeaponAttachments{};
            struct Stat {
                const char* name;
                float base;
                float mod;
            };
            const float rpm = s.cycleTime > 0.0f ? 60.0f / s.cycleTime : 0.0f;
            const int effMag = attachmentMagSize(s, att);
            const float baseCtrl = std::clamp(1.0f - (s.recoilScale - 0.55f) / 1.4f, 0.12f, 0.92f);
            const float modCtrl = std::clamp(1.0f - (s.recoilScale * attachmentRecoilMul(att) - 0.55f) / 1.4f, 0.12f, 1.0f);
            const float baseAcc = std::clamp(1.0f - s.standSpread / 0.006f, 0.10f, 0.92f);
            const float modAcc = std::clamp(1.0f - (s.standSpread * attachmentSpreadMul(att, true)) / 0.006f, 0.10f, 1.0f);
            const float baseAds = std::clamp(0.62f + (s.runSpeed - 5.4f) * 0.16f, 0.25f, 0.85f);
            const float modAds = std::clamp(baseAds * attachmentAdsSpeedMul(att), 0.20f, 1.0f);
            const float baseRel = std::clamp(1.0f - (s.reloadTime - 1.2f) / 3.2f, 0.15f, 0.88f);
            const float modRel = std::clamp(1.0f - (s.reloadTime * attachmentReloadMul(att) - 1.2f) / 3.2f, 0.12f, 1.0f);
            const float baseRng = std::clamp(s.range / 180.0f, 0.10f, 0.90f);
            const float modRng = std::clamp((s.range * attachmentRangeMul(att)) / 180.0f, 0.10f, 1.0f);
            const Stat stats[] = {
                {"DAMAGE",   std::clamp(s.damage / 90.0f, 0.08f, 1.0f), std::clamp(s.damage / 90.0f, 0.08f, 1.0f)},
                {"CONTROL",  baseCtrl, modCtrl},
                {"ACCURACY", baseAcc,  modAcc},
                {"ADS SPEED",baseAds,  modAds},
                {"RELOAD",   baseRel,  modRel},
                {"RANGE",    baseRng,  modRng},
            };
            const float sx = mx + (mw - colW) * 0.5f;
            for (const Stat& stt : stats) {
                text(stt.name, sx, my, sc(126), sc(20), tfSmall_, kDim);
                const float bx = sx + sc(134), bw = colW - sc(134);
                fillRect(bx, my + sc(6), bw, sc(7), rgba(1, 1, 1, 0.16f));
                const float lo = std::min(stt.base, stt.mod);
                fillRect(bx, my + sc(6), bw * lo, sc(7), kAccent);
                if (stt.mod > stt.base + 0.005f) {
                    fillRect(bx + bw * stt.base, my + sc(6), bw * (stt.mod - stt.base), sc(7), rgba(0.28f, 0.92f, 0.42f));
                } else if (stt.mod < stt.base - 0.005f) {
                    fillRect(bx + bw * stt.mod, my + sc(6), bw * (stt.base - stt.mod), sc(7), rgba(0.95f, 0.30f, 0.24f));
                }
                my += sc(22);
            }
            const bool stealth = s.silenced || att.muzzle == 3;
            std::snprintf(buf, sizeof(buf), "%s  \xC2\xB7  %d rds%s  \xC2\xB7  %.0f rpm%s  \xC2\xB7  Drag to orbit  \xC2\xB7  Scroll to zoom",
                          s.automatic ? "Automatic" : "Semi-auto", effMag,
                          effMag > s.magSize ? " (EXT)" : "", rpm, stealth ? "  \xC2\xB7  SUPPRESSED" : "");
            text(buf, mx, my + sc(4), mw, sc(22), tfSmall_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            const char* about = shown == WeaponId::Knife       ? "Left mouse: quick slash  \xC2\xB7  right mouse: heavy stab"
                                : shown == WeaponId::HeGrenade ? "Thrown frag grenade: heavy damage close to the blast"
                                : shown == WeaponId::Flashbang ? "Thrown flashbang: temporarily blinds anyone looking toward it"
                                                               : "Thrown smoke grenade: a thick cloud that blocks sight for about 18 s";
            text(about, mx, my, mw, sc(28), tfBody_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
            text("Drag to orbit  \xC2\xB7  Scroll wheel to zoom", mx, my + sc(34), mw, sc(24), tfSmall_, kDim,
                 DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    // ---- Right: the shown gun's finish - built-in skins, the player's wraps, or the wrap editor ----
    fillRect(L.rx, L.ry, L.rw, L.rh, kPanelBg);
    x = L.rx + sc(22);
    w = L.rw - sc(44);
    y = L.ry + sc(16);
    if (fp.wrapEdit) {
        drawWrapEditor(fp, x, y, w, L.ry + L.rh);
        return;
    }
    text("GUNSMITH & FINISH", x, y, w, sc(46), tfLarge_, kWhite);
    y += sc(46);
    if (!loadoutHasFinishes(shown)) {
        text("Gunsmith & finishes are for firearms:", x, y, w, sc(28), tfSmall_, kDim);
        text("pick a rifle or handgun on the left.", x, y + sc(26), w, sc(28), tfSmall_, kDim);
    } else {
        const int cur = st ? st->skins[static_cast<int>(shown)] : 0;
        const bool isRedDot = st && st->dotColor[static_cast<int>(shown)] == 1;
        const WeaponSpec& sp = getWeaponSpec(shown);
        const WeaponAttachments att = st ? st->attachments[static_cast<int>(shown)] : WeaponAttachments{};
        std::snprintf(buf, sizeof(buf), "%s  \xC2\xB7  %s", sp.name, st ? finishLabel(cur, st->wraps).c_str() : "Factory");
        text(buf, x, y, fp.profile ? std::max(sc(140), w - sc(168)) : w, sc(26), tfBody_, kAccent);
        if (fp.profile) {
            const WeaponMastery& wm = fp.profile->weapons[static_cast<int>(shown)];
            const int tier = weaponMasteryTier(wm.kills);
            const D2D1_COLOR_F tCols[5] = {
                rgba(0.62f, 0.66f, 0.72f), // Standard
                rgba(0.84f, 0.56f, 0.34f), // Bronze
                rgba(0.82f, 0.87f, 0.94f), // Silver
                rgba(1.00f, 0.80f, 0.24f), // Gold
                rgba(0.76f, 0.52f, 1.00f), // Obsidian
            };
            char mbuf[64];
            std::snprintf(mbuf, sizeof(mbuf), "%s  \xC2\xB7  %d KILLS", weaponMasteryName(tier), wm.kills);
            text(mbuf, x, y + sc(2), w, sc(22), tfSmall_, tCols[tier], DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        y += sc(30);
        // 4 tabs: GUNSMITH (0) | SKINS (1) | WRAPS (2) | 3D CAL (3) — crisp compact small-font tabs with zero text overlap.
        const float tabGap = sc(5), tabW = (w - tabGap * 3.0f) / 4.0f, tabH = sc(34);
        auto smallTabBtn = [&](float bx, float by, float bw, float bh, const char* lbl, UiAction act, bool sel) {
            const bool hov = mouse.x >= bx && mouse.x <= bx + bw && mouse.y >= by && mouse.y <= by + bh;
            fillRect(bx, by, bw, bh, sel ? kCardSel : hov ? kCardHover : kCard);
            strokeRect(bx, by, bw, bh, sel ? kAccent : rgba(1, 1, 1, 0.14f), sel ? 1.8f : 1.0f);
            text(lbl, bx + sc(2), by, bw - sc(4), bh, tfSmall_, sel ? kWhite : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({bx, by, bw, bh, act});
        };
        smallTabBtn(x, y, tabW, tabH, "GUNSMITH", {UiAction::LoTab, 0}, fp.loadoutTab == 0);
        smallTabBtn(x + (tabW + tabGap), y, tabW, tabH, "SKINS", {UiAction::LoTab, 1}, fp.loadoutTab == 1);
        smallTabBtn(x + (tabW + tabGap) * 2.0f, y, tabW, tabH, "WRAPS", {UiAction::LoTab, 2}, fp.loadoutTab == 2);
        smallTabBtn(x + (tabW + tabGap) * 3.0f, y, tabW, tabH, "3D CAL", {UiAction::LoTab, 3}, fp.loadoutTab == 3);
        y += sc(42);

        if (fp.loadoutTab == 0) {
            // Modular 3D Gunsmith: MUZZLE, UNDERBARREL, MAGAZINE, OPTIC RAIL + Sight Dot Color!
            const bool isPistol = sp.category == WeaponCategory::Pistol;
            const bool isSniper = sp.hasScope || weaponRig(shown, fp.loadoutTeam).ownScope;
            auto drawSlotRow = [&](const char* title, int slotId, int count, const char* const* names,
                                   const char* const* descs, uint8_t curVal, bool enabled) {
                text(title, x, y, w, sc(20), tfSmall_, enabled ? kAccent : kFaint);
                if (!enabled) text("N/A ON THIS WEAPON", x, y, w, sc(20), tfSmall_, kFaint, DWRITE_TEXT_ALIGNMENT_TRAILING);
                else text(descs[std::min<int>(curVal, count - 1)], x, y, w, sc(20), tfSmall_, rgba(0.32f, 0.90f, 0.48f),
                          DWRITE_TEXT_ALIGNMENT_TRAILING);
                y += sc(22);
                const float g = sc(6);
                const float cw = (w - g * float(count - 1)) / float(count);
                const float ch = sc(44);
                for (int i = 0; i < count; ++i) {
                    const float bx = x + i * (cw + g);
                    const bool sel = enabled && curVal == i;
                    const bool hov = enabled && mouse.x >= bx && mouse.x <= bx + cw && mouse.y >= y && mouse.y <= y + ch;
                    fillRect(bx, y, cw, ch, !enabled ? rgba(0.05f, 0.055f, 0.06f, 0.7f) : sel ? kCardSel : hov ? kCardHover : kCard);
                    strokeRect(bx, y, cw, ch, sel ? kWhite : rgba(1, 1, 1, enabled ? 0.14f : 0.05f), sel ? 1.8f : 1.0f);
                    text(names[i], bx + sc(3), y + sc(4), cw - sc(6), sc(36), tfTiny_ ? tfTiny_ : tfSmall_,
                         !enabled ? kFaint : sel ? kWhite : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
                    if (enabled) clickTargets_.push_back({bx, y, cw, ch, {UiAction::LoAttach, slotId * 8 + i}});
                }
                y += ch + sc(12);
            };
            const wm::Rig& curRig = weaponRig(shown, fp.loadoutTeam);
            drawSlotRow("MUZZLE DEVICE", 0, 4, kMuzzleAttachNames, kMuzzleAttachDesc, att.muzzle, !sp.silenced);
            drawSlotRow("UNDERBARREL RAIL", 1, kUnderAttachCount,
                        shown == WeaponId::Cv9k ? kUnderAttachNamesCv9k : kUnderAttachNames,
                        kUnderAttachDesc, att.underbarrel, !isPistol && !curRig.hasForegrip);
            drawSlotRow("MAGAZINE", 2, 3, kMagAttachNames, kMagAttachDesc, att.magazine, !sp.shellReload);

            // OPTIC / SMALL SIGHTS (2x4 symmetric grid: Iron Sights + 6 tinted-lens small sights + 2.5x Magnifier!)
            {
                const bool opticEnabled = !isSniper && !curRig.dot && !curRig.holo;
                const uint8_t curOpt = std::min<uint8_t>(att.optic, static_cast<uint8_t>(kOpticAttachCount - 1));
                text("OPTICS & SIGHTS", x, y, w, sc(20), tfSmall_, opticEnabled ? kAccent : kFaint);
                if (!opticEnabled)
                    text("BUILT-IN OPTIC", x, y, w, sc(20), tfSmall_, kFaint, DWRITE_TEXT_ALIGNMENT_TRAILING);
                else
                    text(kOpticAttachDesc[curOpt], x, y, w, sc(20), tfSmall_, rgba(0.32f, 0.90f, 0.48f),
                         DWRITE_TEXT_ALIGNMENT_TRAILING);
                y += sc(22);
                const float g = sc(6);
                const float ch = sc(40);
                const float cw4 = (w - g * 3.0f) / 4.0f;
                // Row 1: Iron Sights + VOSS RD-1 + Micro RMR + Mini T-2
                const int row1[4] = {0, 7, 1, 4};
                for (int k = 0; k < 4; ++k) {
                    const int oi = row1[k];
                    const float bx = x + k * (cw4 + g);
                    const bool sel = opticEnabled && att.optic == oi;
                    const bool hov = opticEnabled && mouse.x >= bx && mouse.x <= bx + cw4 && mouse.y >= y && mouse.y <= y + ch;
                    fillRect(bx, y, cw4, ch, !opticEnabled ? rgba(0.05f, 0.055f, 0.06f, 0.7f) : sel ? kCardSel : hov ? kCardHover : kCard);
                    strokeRect(bx, y, cw4, ch, sel ? kWhite : rgba(1, 1, 1, opticEnabled ? 0.14f : 0.05f), sel ? 1.8f : 1.0f);
                    text(kOpticAttachNames[oi], bx + sc(3), y + sc(4), cw4 - sc(6), sc(32), tfTiny_ ? tfTiny_ : tfSmall_,
                         !opticEnabled ? kFaint : sel ? kWhite : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
                    if (opticEnabled) clickTargets_.push_back({bx, y, cw4, ch, {UiAction::LoAttach, 3 * 8 + oi}});
                }
                y += ch + sc(6);
                // Row 2: ACRO P-2 + Compact SRO + Holo EXPS3 + 2.5x Magnifier
                const int row2[4] = {5, 6, 2, 3};
                for (int k = 0; k < 4; ++k) {
                    const int oi = row2[k];
                    const bool btnEn = opticEnabled && !(oi == 3 && isPistol && shown != WeaponId::Deagle);
                    const float bx = x + k * (cw4 + g);
                    const bool sel = btnEn && att.optic == oi;
                    const bool hov = btnEn && mouse.x >= bx && mouse.x <= bx + cw4 && mouse.y >= y && mouse.y <= y + ch;
                    fillRect(bx, y, cw4, ch, !btnEn ? rgba(0.05f, 0.055f, 0.06f, 0.7f) : sel ? kCardSel : hov ? kCardHover : kCard);
                    strokeRect(bx, y, cw4, ch, sel ? kWhite : rgba(1, 1, 1, btnEn ? 0.14f : 0.05f), sel ? 1.8f : 1.0f);
                    text(kOpticAttachNames[oi], bx + sc(3), y + sc(4), cw4 - sc(6), sc(32), tfTiny_ ? tfTiny_ : tfSmall_,
                         !btnEn ? kFaint : sel ? kWhite : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
                    if (btnEn) clickTargets_.push_back({bx, y, cw4, ch, {UiAction::LoAttach, 3 * 8 + oi}});
                }
                y += ch + sc(12);
            }

            // Sight Dot Color selector tucked cleanly at the bottom of Gunsmith!
            text("SIGHT RETICLE DOT", x, y, w, sc(20), tfSmall_, kAccent);
            y += sc(22);
            const float bw = (w - sc(8)) * 0.5f, bh = sc(38);
            auto dotBtn = [&](float bx, const char* lbl, bool sel, bool red, int param) {
                const bool hov = mouse.x >= bx && mouse.x <= bx + bw && mouse.y >= y && mouse.y <= y + bh;
                const D2D1_COLOR_F accent = red ? rgba(1.0f, 0.22f, 0.14f) : rgba(0.22f, 0.96f, 0.36f);
                const D2D1_COLOR_F bg = sel ? (red ? rgba(0.45f, 0.10f, 0.08f, 0.92f) : rgba(0.08f, 0.38f, 0.16f, 0.92f))
                                      : hov ? kCardHover
                                            : kCard;
                fillRect(bx, y, bw, bh, bg);
                strokeRect(bx, y, bw, bh, sel ? accent : rgba(1, 1, 1, 0.16f), sel ? 2.0f : 1.0f);
                fillCircle(bx + sc(22), y + bh * 0.5f, sc(8.5f), rgba(accent.r, accent.g, accent.b, 0.26f));
                fillCircle(bx + sc(22), y + bh * 0.5f, sc(4.5f), accent);
                text(lbl, bx + sc(36), y, bw - sc(40), bh, tfSmall_, sel ? kWhite : kDim);
                clickTargets_.push_back({bx, y, bw, bh, {UiAction::LoDot, param}});
            };
            dotBtn(x, "GREEN DOT", !isRedDot, false, 0);
            dotBtn(x + bw + sc(8), "RED DOT", isRedDot, true, 1);
            y += bh + sc(10);
            text("Attachments update recoil, reload, ADS & mag live.", x, y, w, sc(24), tfSmall_, kFaint);
        } else if (fp.loadoutTab == 3) {
            // In-Game .glb 3D Weapon Calibration Tool: tune Scale, Grip, Muzzle & Scope/Sight anchors in real time!
            const WeaponCalibration& cal = weaponCalibration(shown);
            // Color-coded legend matching the live 3D gizmo spheres drawn directly on the model.
            const float legW = w / 3.0f;
            fillCircle(x + sc(8), y + sc(10), sc(5), rgba(0.22f, 0.98f, 0.42f));
            text("GRIP", x + sc(18), y, legW - sc(18), sc(20), tfSmall_, rgba(0.65f, 1.0f, 0.72f));
            fillCircle(x + legW + sc(8), y + sc(10), sc(5), rgba(1.00f, 0.24f, 0.18f));
            text("MUZZLE", x + legW + sc(18), y, legW - sc(18), sc(20), tfSmall_, rgba(1.0f, 0.65f, 0.60f));
            fillCircle(x + legW * 2.0f + sc(8), y + sc(10), sc(5), rgba(0.22f, 0.88f, 1.00f));
            text("SCOPE", x + legW * 2.0f + sc(18), y, legW - sc(18), sc(20), tfSmall_, rgba(0.65f, 0.94f, 1.0f));
            y += sc(28);

            const float rowH = sc(30), rowGap = sc(4), btnSz = sc(28);
            auto calRow = [&](const char* label, const char* valStr, D2D1_COLOR_F tagCol, int fieldIdx) {
                fillRect(x, y, w, rowH, kCard);
                fillRect(x, y + sc(4), sc(3), rowH - sc(8), tagCol);
                text(label, x + sc(12), y, w - sc(150), rowH, tfSmall_, kWhite);
                const float px = x + w - btnSz - sc(4);
                const float mx = px - btnSz - sc(74);
                const float vx = mx + btnSz + sc(4);
                button(mx, y + sc(1), btnSz, btnSz, "\xE2\x88\x92", {UiAction::LoCalStep, fieldIdx * 2 + 0}, mouse, false);
                text(valStr, vx, y, sc(66), rowH, tfSmall_, kAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
                button(px, y + sc(1), btnSz, btnSz, "+", {UiAction::LoCalStep, fieldIdx * 2 + 1}, mouse, false);
                y += rowH + rowGap;
            };
            auto fmtMm = [&](char* dst, size_t n, float m) { std::snprintf(dst, n, "%+.0f mm", m * 1000.0f); };
            char vbuf[32];
            std::snprintf(vbuf, sizeof(vbuf), "%.0f%%", cal.scale * 100.0f);
            calRow("MODEL SCALE", vbuf, kAccent, 0);
            fmtMm(vbuf, sizeof(vbuf), cal.gripOff.x); calRow("GRIP X (LEFT/RIGHT)", vbuf, rgba(0.22f, 0.98f, 0.42f), 1);
            fmtMm(vbuf, sizeof(vbuf), cal.gripOff.y); calRow("GRIP Y (UP/DOWN)", vbuf, rgba(0.22f, 0.98f, 0.42f), 2);
            fmtMm(vbuf, sizeof(vbuf), cal.gripOff.z); calRow("GRIP Z (FWD/BACK)", vbuf, rgba(0.22f, 0.98f, 0.42f), 3);
            fmtMm(vbuf, sizeof(vbuf), cal.muzzleOff.x); calRow("MUZZLE X (LEFT/RIGHT)", vbuf, rgba(1.0f, 0.24f, 0.18f), 4);
            fmtMm(vbuf, sizeof(vbuf), cal.muzzleOff.y); calRow("MUZZLE Y (UP/DOWN)", vbuf, rgba(1.0f, 0.24f, 0.18f), 5);
            fmtMm(vbuf, sizeof(vbuf), cal.muzzleOff.z); calRow("MUZZLE Z (BORE LEN)", vbuf, rgba(1.0f, 0.24f, 0.18f), 6);
            fmtMm(vbuf, sizeof(vbuf), cal.scopeOff.x); calRow("SCOPE X (WINDAGE)", vbuf, rgba(0.22f, 0.88f, 1.0f), 7);
            fmtMm(vbuf, sizeof(vbuf), cal.scopeOff.y); calRow("SCOPE Y (ELEVATION)", vbuf, rgba(0.22f, 0.88f, 1.0f), 8);
            fmtMm(vbuf, sizeof(vbuf), cal.scopeOff.z); calRow("SCOPE Z (EYE RELIEF)", vbuf, rgba(0.22f, 0.88f, 1.0f), 9);

            y += sc(6);
            const float halfW = (w - sc(8)) * 0.5f;
            smallTabBtn(x, y, halfW, sc(36), "SAVE CALIBRATION", {UiAction::LoCalSave, 0}, true);
            smallTabBtn(x + halfW + sc(8), y, halfW, sc(36), "RESET FACTORY", {UiAction::LoCalReset, 0}, false);
            y += sc(42);
            const char* stLine = !fp.calStatus.empty() ? fp.calStatus.c_str()
                                                       : (cal.active ? "CUSTOM CALIBRATION ACTIVE (UNSAVED/LIVE)" : "FACTORY ALIGNMENT DEFAULTS");
            text(stLine, x, y, w, sc(24), tfSmall_, cal.active ? rgba(0.32f, 0.94f, 0.56f) : kFaint, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
        const int cols = 3;
        const float gap = sc(12);
        const float tw = (w - gap * (cols - 1)) / cols;
        const float sh = tw * 0.58f, th = sh + sc(30);
        if (fp.loadoutTab == 1) {
            for (int i = 0; i < kSkinCount; ++i) {
                const float tx = x + float(i % cols) * (tw + gap), ty = y + float(i / cols) * (th + gap);
                const bool sel = i == cur;
                const bool hover = mouse.x >= tx && mouse.x <= tx + tw && mouse.y >= ty && mouse.y <= ty + th;
                fillRect(tx, ty, tw, th, sel ? kCardSel : hover ? kCardHover : kCard);
                drawSkinSwatch(i, tx + sc(6), ty + sc(6), tw - sc(12), sh - sc(6));
                text(kWeaponSkins[i].name, tx, ty + sh + sc(2), tw, sc(26), tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
                if (sel) strokeRect(tx, ty, tw, th, kWhite, 2.0f);
                clickTargets_.push_back({tx, ty, tw, th, {UiAction::LoSkin, i}});
            }
            const int rows = (kSkinCount + cols - 1) / cols;
            y += rows * (th + gap) + sc(6);
            text("Shows in first and third person.", x, y, w, sc(28), tfSmall_, kFaint);
        } else {
            // The player's wraps: a new-wrap tile first, then one per wrap (its picture); clicking one puts it on the gun.
            const int nw = st ? static_cast<int>(st->wraps.size()) : 0;
            const float maxY = L.ry + L.rh - sc(200);
            int shownTiles = 0;
            for (int i = -1; i < nw; ++i) {
                const int slot = i + 1;
                const float tx = x + float(slot % cols) * (tw + gap), ty = y + float(slot / cols) * (th + gap);
                if (ty + th > maxY) break;
                ++shownTiles;
                const bool hover = mouse.x >= tx && mouse.x <= tx + tw && mouse.y >= ty && mouse.y <= ty + th;
                if (i < 0) {
                    fillRect(tx, ty, tw, th, hover ? kCardHover : kCard);
                    strokeRect(tx + sc(6), ty + sc(6), tw - sc(12), sh - sc(6), rgba(1, 1, 1, 0.25f), 1.5f);
                    text("+", tx, ty + sc(6), tw, sh - sc(6), tfLarge_, kAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
                    text("NEW WRAP", tx, ty + sh + sc(2), tw, sc(26), tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
                    clickTargets_.push_back({tx, ty, tw, th, {UiAction::LoWrapNew, 0}});
                    continue;
                }
                const int sk = kWrapSkinBase + i;
                const bool sel = cur == sk;
                fillRect(tx, ty, tw, th, sel ? kCardSel : hover ? kCardHover : kCard);
                if (ID2D1Bitmap* bmp = wrapThumb(sk)) {
                    drawPicture(bmp, tx + sc(6), ty + sc(6), tw - sc(12), sh - sc(6), true);
                } else {
                    fillRect(tx + sc(6), ty + sc(6), tw - sc(12), sh - sc(6), rgba(0.08f, 0.08f, 0.09f));
                    text("picture missing", tx, ty + sc(6), tw, sh - sc(6), tfSmall_, kFaint, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
                strokeRect(tx + sc(6), ty + sc(6), tw - sc(12), sh - sc(6), rgba(0, 0, 0, 0.6f));
                text(st->wraps[i].name, tx + sc(4), ty + sh + sc(2), tw - sc(8), sc(26), tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
                if (sel) strokeRect(tx, ty, tw, th, kWhite, 2.0f);
                clickTargets_.push_back({tx, ty, tw, th, {UiAction::LoWrap, i}});
            }
            const int rows = (shownTiles + cols - 1) / cols;
            y += rows * (th + gap) + sc(4);
            if (isWrapSkin(cur)) {
                const float bw = (w - sc(8)) * 0.5f;
                button(x, y, bw, sc(44), "EDIT THIS WRAP", {UiAction::LoWrapEdit, cur - kWrapSkinBase}, mouse);
                button(x + bw + sc(8), y, bw, sc(44), "FACTORY FINISH", {UiAction::LoSkin, 0}, mouse);
                y += sc(54);
            }
            text("Turn any picture into a wrap: it is printed on the", x, y, w, sc(24), tfSmall_, kFaint);
            text("receiver, handguard, stock, grip and magazine.", x, y + sc(22), w, sc(24), tfSmall_, kFaint);
        }
        }
    }
    const float by = L.ry + L.rh - sc(72);
    if (fp.loadoutInGame) {
        const char* backLbl = (fp.state && fp.state->firingRange) ? "BACK TO FIRING RANGE" : "BACK TO THE MATCH";
        button(x, by, w, sc(54), backLbl, {UiAction::LoDone, 0}, mouse, true);
    } else {
        const float gap = sc(8), bw = (w - gap) * 0.5f;
        button(x, by, bw, sc(54), "TEST IN RANGE", {UiAction::LoTestRange, 0}, mouse, false);
        button(x + bw + gap, by, bw, sc(54), "DONE", {UiAction::LoDone, 0}, mouse, true);
    }
    text("Esc / B: close  \xC2\xB7  Scroll: zoom gun", x, by + sc(56), w, sc(16), tfSmall_, kFaint, DWRITE_TEXT_ALIGNMENT_CENTER);
}

// A picture in a box: cover crops it to the box's shape, otherwise it fits inside (letterboxed).
void Renderer::drawPicture(ID2D1Bitmap* bmp, float x, float y, float w, float h, bool cover) {
    const D2D1_SIZE_U px = bmp->GetPixelSize();
    const D2D1_SIZE_F sz = bmp->GetSize();
    if (px.width == 0 || px.height == 0) return;
    const float ia = float(px.width) / float(px.height), ta = w / std::max(1.0f, h);
    D2D1_RECT_F src = D2D1::RectF(0, 0, sz.width, sz.height), dst = D2D1::RectF(x, y, x + w, y + h);
    if (cover) {
        if (ia > ta) {
            const float cw = sz.height * ta;
            src = D2D1::RectF((sz.width - cw) * 0.5f, 0, (sz.width + cw) * 0.5f, sz.height);
        } else {
            const float ch = sz.width / ta;
            src = D2D1::RectF(0, (sz.height - ch) * 0.5f, sz.width, (sz.height + ch) * 0.5f);
        }
    } else if (ia > ta) {
        const float dh = w / ia;
        dst = D2D1::RectF(x, y + (h - dh) * 0.5f, x + w, y + (h + dh) * 0.5f);
    } else {
        const float dw = h * ia;
        dst = D2D1::RectF(x + (w - dw) * 0.5f, y, x + (w + dw) * 0.5f, y + h);
    }
    d2dRt_->DrawBitmap(bmp, dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, src);
}

void Renderer::loSlider(float x, float y, float w, float h, float pos, int param, POINT mouse) {
    pos = std::clamp(pos, 0.0f, 1.0f);
    const bool hover = mouse.x >= x - 8 && mouse.x <= x + w + 8 && mouse.y >= y && mouse.y <= y + h;
    const float cy = y + h * 0.5f;
    fillRect(x, cy - sc(2), w, sc(4), rgba(0.30f, 0.32f, 0.36f, 0.95f));
    fillRect(x, cy - sc(2), w * pos, sc(4), rgba(0.85f, 0.52f, 0.12f, 0.95f));
    fillCircle(x + w * pos, cy, sc(hover ? 9.0f : 7.5f), hover ? rgba(1.0f, 0.75f, 0.35f) : kAccent);
    clickTargets_.push_back({x - sc(10), y, w + sc(20), h, {UiAction::WrSlider, param}});
}

// The wrap editor (right panel): the picture, how it sits on the gun, its wear and coat. The turntable shows the
// result as it changes; Save puts it on the shown gun.
void Renderer::drawWrapEditor(const FrameParams& fp, float x, float y, float w, float bottom) {
    const WeaponWrap& e = *fp.wrapEdit;
    const POINT mouse = fp.mouse;
    char buf[96];
    text(fp.wrapEditIndex < 0 ? "NEW WRAP" : "EDIT WRAP", x, y, w, sc(52), tfLarge_, kWhite);
    y += sc(52);
    const float ph = sc(122);
    fillRect(x, y, w, ph, kCard);
    if (ID2D1Bitmap* b = wrapThumb(kWrapEditSkin)) drawPicture(b, x + sc(6), y + sc(6), w - sc(12), ph - sc(12), false);
    else text(e.file.empty() ? "No picture yet" : "The picture could not be read", x, y, w, ph, tfBody_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
    y += ph + sc(8);
    button(x, y, w, sc(42), e.file.empty() ? "CHOOSE A PICTURE..." : "CHANGE PICTURE...", {UiAction::WrPick, 0}, mouse, e.file.empty());
    y += sc(48);
    text(!fp.wrapStatus.empty() ? fp.wrapStatus : e.name, x, y, w, sc(24), tfSmall_, !fp.wrapStatus.empty() ? rgba(1.0f, 0.45f, 0.35f) : kAccent);
    y += sc(28);
    struct Row {
        const char* label;
        float pos;
        std::string value;
    };
    std::snprintf(buf, sizeof(buf), "%.2fx", e.size);
    const std::string vSize = buf;
    std::snprintf(buf, sizeof(buf), "%.0f\xC2\xB0", e.rotate);
    const std::string vTurn = buf;
    std::snprintf(buf, sizeof(buf), "%+.0f%%", e.moveX * 100.0f);
    const std::string vAlong = buf;
    std::snprintf(buf, sizeof(buf), "%+.0f%%", e.moveY * 100.0f);
    const std::string vUp = buf;
    std::snprintf(buf, sizeof(buf), "%.0f%%", e.wear * 100.0f);
    const std::string vWear = buf;
    std::snprintf(buf, sizeof(buf), "%.0f%%", e.brightness * 100.0f);
    const std::string vBright = buf;
    const Row rows[] = {{"SIZE", std::log(std::max(e.size, 0.25f) / 0.25f) / std::log(16.0f), vSize},
                        {"TURN", (e.rotate + 180.0f) / 360.0f, vTurn},
                        {"MOVE ALONG THE GUN", e.moveX + 0.5f, vAlong},
                        {"MOVE UP / DOWN", e.moveY + 0.5f, vUp},
                        {"WEAR", e.wear, vWear},
                        {"BRIGHTNESS", std::clamp((e.brightness - 0.20f) / 1.30f, 0.0f, 1.0f), vBright}};
    for (int i = 0; i < 6; ++i) {
        text(rows[i].label, x, y, w, sc(20), tfSmall_, kDim);
        text(rows[i].value, x, y, w, sc(20), tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_TRAILING);
        y += sc(20);
        loSlider(x + sc(8), y, w - sc(16), sc(26), rows[i].pos, i, mouse);
        y += sc(30);
    }
    text("COAT", x, y, w, sc(22), tfSmall_, kDim);
    y += sc(24);
    const float fw = (w - sc(16)) / 3.0f;
    for (int k = 0; k < 3; ++k) {
        std::string up = kWrapFinishNames[k];
        for (char& c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        button(x + k * (fw + sc(8)), y, fw, sc(42), up.c_str(), {UiAction::WrFinish, k}, mouse, e.finish == k);
    }
    y += sc(50);
    const float by = bottom - sc(72);
    const float bw = (w - sc(8)) * 0.5f;
    if (fp.wrapEditIndex >= 0) button(x, by - sc(52), w, sc(44), "DELETE THIS WRAP", {UiAction::WrDelete, 0}, mouse);
    button(x, by, bw, sc(54), "SAVE & APPLY", {UiAction::WrSave, 0}, mouse, true, !e.file.empty() && wrapPictureOk(kWrapEditSkin));
    button(x + bw + sc(8), by, bw, sc(54), "CANCEL", {UiAction::WrCancel, 0}, mouse);
    text("Esc: cancel", x, by + sc(56), w, sc(16), tfSmall_, kFaint, DWRITE_TEXT_ALIGNMENT_CENTER);
}

} // namespace us
