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
const D2D1_COLOR_F kWhite = rgba(1, 1, 1);
const D2D1_COLOR_F kDim = rgba(0.72f, 0.74f, 0.77f);
const D2D1_COLOR_F kFaint = rgba(0.55f, 0.57f, 0.60f);
const D2D1_COLOR_F kAccent = rgba(0.95f, 0.62f, 0.15f);
const D2D1_COLOR_F kPanelBg = rgba(0.03f, 0.04f, 0.05f, 0.82f);
const D2D1_COLOR_F kCard = rgba(0.15f, 0.17f, 0.20f, 0.95f);
const D2D1_COLOR_F kCardHover = rgba(0.24f, 0.27f, 0.31f, 1.0f);
const D2D1_COLOR_F kCardSel = rgba(0.85f, 0.52f, 0.12f, 0.92f);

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

// The item shown on a turntable: lit like the operator studio, the gun's middle at the centre of the free space
// between the panels, its length filling about half of it.
void Renderer::renderWeaponStudio(WeaponId w, int skin, float yaw, float freeCentre, Team team, const FrameParams& fp) {
    ID3D11RenderTargetView* rtv = msaaRtv_ ? msaaRtv_ : hdrRtv_;
    D3D11_VIEWPORT vp{0, 0, float(sceneW_), float(sceneH_), 0, 1};
    const wm::Rig& rig = weaponRig(w, team);
    const bool gun = getWeaponSpec(w).magSize > 0;
    // The loader puts the muzzle at the front of the model and the sight 40% back from it (as computeWeaponHold).
    const float stockZ = gun ? (rig.sight.z - 0.4f * rig.muzzle.z) / 0.6f : rig.grip.z - 0.12f;
    const float frontZ = gun ? rig.muzzle.z : rig.grip.z + 0.18f;
    const float len = std::max(0.2f, frontZ - stockZ);
    const Vec3 centre{0.0f, gun ? rig.grip.y + 0.05f : rig.grip.y, 0.5f * (stockZ + frontZ)};

    const float fov = 0.50f;
    const float aspect = float(width_) / std::max(1.0f, float(height_));
    const float freeW = std::max(0.2f, 1.0f - 2.0f * (500.0f * uiScale_) / float(width_)); // share of the screen between panels
    const float dist = len / (0.80f * freeW * 2.0f * std::tan(fov * 0.5f) * aspect);
    const float offsetNdc = (freeCentre / float(width_)) * 2.0f - 1.0f;
    const float side = -offsetNdc * std::tan(fov * 0.5f) * aspect * dist;
    const float lift = 0.22f * std::tan(fov * 0.5f) * dist; // the item sits above the middle, clear of its name and numbers
    const Vec3 stage{0.0f, 1.2f, 0.0f};
    const Vec3 eye = stage + Vec3{side, 0.06f * dist - lift, -dist};
    const Vec3 look = stage + Vec3{side, -lift, 0.0f} - eye;
    setCamera(eye, std::atan2(look.x, look.z), std::asin(std::clamp(look.y / std::max(1e-4f, length(look)), -1.0f, 1.0f)), fov, 0.02f, 30.0f);

    Vec3 savedSun = sunDir_;
    Vec3 savedAmb[6];
    for (int i = 0; i < 6; ++i) savedAmb[i] = ambCube_[i];
    sunDir_ = normalize(Vec3{-0.45f, 0.75f, -0.55f});
    const Vec3 amb[6] = {{0.34f, 0.35f, 0.38f}, {0.30f, 0.31f, 0.34f}, {0.50f, 0.51f, 0.54f},
                         {0.14f, 0.14f, 0.15f}, {0.30f, 0.32f, 0.38f}, {0.38f, 0.38f, 0.40f}};
    for (int i = 0; i < 6; ++i) ambCube_[i] = amb[i];
    useShadowMap_ = false;
    aoUse_ = false;

    float clear[4] = {0.045f, 0.050f, 0.060f, 1.0f};
    ctx_->ClearRenderTargetView(rtv, clear);
    ctx_->ClearDepthStencilView(dsv_, D3D11_CLEAR_DEPTH, 1.0f, 0);
    ctx_->OMSetRenderTargets(1, &rtv, dsv_);
    ctx_->RSSetViewports(1, &vp);

    // Upright, turning slowly, tipped a little toward the camera so the top shows.
    const Mat4 world = Mat4::translation(-centre.x, -centre.y, -centre.z) * Mat4::rotationY(yaw) * Mat4::rotationX(-0.10f) *
                       Mat4::translation(stage.x, stage.y, stage.z);
    drawWeaponModel(w, world, 1.0f, true, {}, team, skin);
    // Live laser sight preview on the turntable when enabled for this gun.
    if (loadoutHasFinishes(w) && gunLaserOn(w)) {
        const bool redLaser = gunUsesRedDot(w);
        const Vec3 beamCol = redLaser ? Vec3{1.0f, 0.14f, 0.08f} : Vec3{0.10f, 1.0f, 0.25f};
        const Vec3 dotCol = redLaser ? Vec3{1.0f, 0.36f, 0.24f} : Vec3{0.35f, 1.0f, 0.45f};
        const float lz = frontZ - 0.015f;
        const float ly = (getWeaponSpec(w).category == WeaponCategory::Pistol) ? (rig.muzzle.y - 0.022f) : (rig.muzzle.y - 0.015f);
        const float beamLen = 0.55f;
        const Mat4 beamM = Mat4::scale(0.0028f, beamLen, 0.0028f) * Mat4::rotationX(kPi * 0.5f) *
                           Mat4::translation(0.0f, ly, lz + beamLen * 0.5f) * world;
        const Mat4 emitM = Mat4::scale(0.0055f, 0.0055f, 0.0055f) * Mat4::translation(0.0f, ly, lz) * world;
        float bfL[4] = {0, 0, 0, 0};
        ctx_->OMSetBlendState(bsAdd_, bfL, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dssNoWrite_, 0);
        unlitGain_ = 3.6f;
        drawMesh(cyl_, beamM, beamCol, 0.65f, true);
        unlitGain_ = 7.0f;
        drawMesh(sphere_, emitM, dotCol, 0.95f, true);
        unlitGain_ = 1.6f;
        ctx_->OMSetDepthStencilState(dssDefault_, 0);
        ctx_->OMSetBlendState(bsOpaque_, bfL, 0xFFFFFFFF);
    }
    flushAlpha();

    sunDir_ = savedSun;
    for (int i = 0; i < 6; ++i) ambCube_[i] = savedAmb[i];
    fixedExposure_ = 1.0f;
    postProcess(fp.dt);
    fixedExposure_ = 0.0f;
}

void Renderer::renderLoadoutScene(const FrameParams& fp) {
    const LoadoutLayout L = loadoutLayout(float(width_), float(height_), uiScale_);
    const WeaponId w = static_cast<WeaponId>(fp.loadoutView);
    if (fp.settings) {
        gunReflections_ = fp.settings->gunReflections;
        std::copy(std::begin(fp.settings->dotColor), std::end(fp.settings->dotColor), std::begin(dotColor_));
        std::copy(std::begin(fp.settings->laserEnabled), std::end(fp.settings->laserEnabled), std::begin(laserEnabled_));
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
    const WeaponId primary = st ? st->primaryPick : WeaponId::M4A4;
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
        text(getWeaponSpec(id).name, x + sc(14), y + sc(4), w - sc(150), sc(32), tfMed_, kWhite);
        // The description shares its row with the finish's name: drop its last parts until it fits beside it.
        const bool finishShown = st && loadoutHasFinishes(id) && st->skins[static_cast<int>(id)] > 0;
        const float labelW = finishShown ? std::min(sc(156), textWidth(finishLabel(st->skins[static_cast<int>(id)], st->wraps), tfSmall_)) : 0.0f;
        const float room = w - sc(28) - (finishShown ? labelW + sc(36 + 22) : 0.0f);
        std::string desc = line;
        static const std::string sep = "  \xC2\xB7  ";
        while (textWidth(desc, tfSmall_) > room && desc.rfind(sep) != std::string::npos) desc.resize(desc.rfind(sep));
        text(desc, x + sc(14), y + h - sc(28), w - sc(28), sc(24), tfSmall_, sel ? kWhite : kDim);
        if (equipped) {
            fillRect(x + w - sc(118), y + sc(8), sc(104), sc(22), rgba(0.2f, 0.6f, 0.25f, 0.95f));
            text("EQUIPPED", x + w - sc(118), y + sc(8), sc(104), sc(22), tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (st && loadoutHasFinishes(id) && st->skins[static_cast<int>(id)] > 0) {
            const int sk = st->skins[static_cast<int>(id)];
            if (isWrapSkin(sk)) {
                if (ID2D1Bitmap* b = wrapThumb(sk)) drawPicture(b, x + w - sc(36), y + h - sc(28), sc(22), sc(18), true);
            } else {
                drawSkinSwatch(sk, x + w - sc(36), y + h - sc(28), sc(22), sc(18));
            }
            text(finishLabel(sk, st->wraps), x + w - sc(200), y + h - sc(30), sc(156), sc(24), tfSmall_, sel ? kWhite : kFaint,
                 DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        clickTargets_.push_back({x, y, w, h, {UiAction::LoView, static_cast<int>(id)}});
        y += h + sc(6);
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
        const char* sights = s.hasScope                          ? "scope, 2 zoom levels"
                             : rg.holo                           ? "holo sight"
                             : ironSightAim(id, fp.loadoutTeam)  ? (rg.dot ? "dot sight" : "iron sights")
                             : rg.ownScope                       ? "4x ACOG"
                             : hasRedDot(s)                      ? "red dot"
                                                                 : "open sights";
        std::snprintf(buf, sizeof(buf), "%s  \xC2\xB7  %s%s", kind, sights, s.silenced ? "  \xC2\xB7  silenced" : "");
        return std::string(buf);
    };
    header("PRIMARY RIFLE  (click to equip  \xC2\xB7  key 1)");
    for (WeaponId id : kArsenalGuns)
        if (getWeaponSpec(id).slot == WeaponSlot::Primary) card(id, sc(58), gunLine(id).c_str(), id == primary);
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
                          id == WeaponId::UspS ? "  \xC2\xB7  dot & laser"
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
        const WeaponId fireNade = fp.loadoutTeam == Team::T ? WeaponId::Molotov : WeaponId::Incendiary;
        const std::pair<WeaponId, const char*> nades[4] = {
            {WeaponId::HeGrenade, "Frag blast"},
            {WeaponId::Flashbang, "Blinds enemies"},
            {WeaponId::SmokeGrenade, "Blocks sight"},
            {fireNade, "Area fire"},
        };
        for (int i = 0; i < 4; ++i) {
            const float cx = x + (i % 2) * (cw + gap);
            const float cy = y + (i / 2) * (ch + sc(6));
            smallCard(nades[i].first, cx, cy, cw, ch, nades[i].second, true);
        }
        y += 2 * (ch + sc(6));
    }

    // ---- Middle: the item's name and numbers under the turntable ----
    {
        const float mx = L.lx + L.lw + sc(30), mw = L.rx - (L.lx + L.lw) - sc(60);
        const WeaponSpec& s = getWeaponSpec(shown);
        float my = H - sc(236);
        textS(s.name, mx, my, mw, sc(52), tfLarge_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
        my += sc(58);
        if (s.magSize > 0) {
            struct Stat {
                const char* name;
                float v;
            };
            const float rpm = s.cycleTime > 0.0f ? 60.0f / s.cycleTime : 0.0f;
            const Stat stats[] = {{"DAMAGE", std::clamp(s.damage / 90.0f, 0.05f, 1.0f)},
                                  {"FIRE RATE", std::clamp(rpm / 900.0f, 0.05f, 1.0f)},
                                  {"RANGE", std::clamp(s.range / 180.0f, 0.05f, 1.0f)},
                                  {"ACCURACY", std::clamp(1.0f - s.standSpread / 0.006f, 0.05f, 1.0f)},
                                  {"MOBILITY", std::clamp((s.runSpeed - 5.0f) / 1.8f, 0.05f, 1.0f)}};
            const float colW = std::min(sc(560), mw);
            const float sx = mx + (mw - colW) * 0.5f;
            for (const Stat& stt : stats) {
                text(stt.name, sx, my, sc(130), sc(24), tfSmall_, kDim);
                const float bx = sx + sc(140), bw = colW - sc(140);
                fillRect(bx, my + sc(8), bw, sc(8), rgba(1, 1, 1, 0.14f));
                fillRect(bx, my + sc(8), bw * stt.v, sc(8), kAccent);
                my += sc(26);
            }
            std::snprintf(buf, sizeof(buf), "%s  \xC2\xB7  %d rounds  \xC2\xB7  %.0f rpm  \xC2\xB7  drag to turn",
                          s.automatic ? "Automatic" : "Semi-automatic", s.magSize, rpm);
            text(buf, mx, my + sc(4), mw, sc(26), tfSmall_, kFaint, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            const char* about = shown == WeaponId::Knife       ? "Left mouse: quick slash  \xC2\xB7  right mouse: heavy stab"
                                : shown == WeaponId::HeGrenade ? "Thrown frag grenade: heavy damage close to the blast"
                                : shown == WeaponId::Flashbang ? "Thrown flashbang: temporarily blinds anyone looking toward it"
                                : shown == WeaponId::Molotov || shown == WeaponId::Incendiary
                                                               ? "Thrown fire bomb: spreads flames across the floor to deny areas"
                                                               : "Thrown smoke grenade: a thick cloud that blocks sight for about 18 s";
            text(about, mx, my, mw, sc(28), tfBody_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
            text("Left mouse throws overhand, right mouse lobs underhand", mx, my + sc(34), mw, sc(26), tfSmall_, kFaint,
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
    text("FINISH", x, y, w, sc(52), tfLarge_, kWhite);
    y += sc(52);
    if (!loadoutHasFinishes(shown)) {
        text("Skins and wraps are for the guns:", x, y, w, sc(28), tfSmall_, kDim);
        text("pick a gun or the pistol on the left.", x, y + sc(26), w, sc(28), tfSmall_, kDim);
    } else {
        const int cur = st ? st->skins[static_cast<int>(shown)] : 0;
        const bool isRedDot = st && st->dotColor[static_cast<int>(shown)] == 1;
        const bool isLaserOn = st && st->laserEnabled[static_cast<int>(shown)] != 0;
        std::snprintf(buf, sizeof(buf), "%s  \xC2\xB7  %s", getWeaponSpec(shown).name, st ? finishLabel(cur, st->wraps).c_str() : "Factory");
        text(buf, x, y, w, sc(28), tfBody_, kAccent);
        y += sc(32);
        // Per-gun Sight Dot Colour (Green / Red) & Tactical Laser Sight (Off / On), persisted in settings.txt.
        {
            text("SIGHT DOT", x, y, w, sc(18), tfSmall_, kDim);
            y += sc(20);
            const float bw = (w - sc(8)) * 0.5f, bh = sc(34);
            auto dotBtn = [&](float bx, const char* lbl, bool sel, bool red, int param) {
                const bool hov = mouse.x >= bx && mouse.x <= bx + bw && mouse.y >= y && mouse.y <= y + bh;
                const D2D1_COLOR_F accent = red ? rgba(1.0f, 0.22f, 0.14f) : rgba(0.22f, 0.96f, 0.36f);
                const D2D1_COLOR_F bg = sel ? (red ? rgba(0.45f, 0.10f, 0.08f, 0.92f) : rgba(0.08f, 0.38f, 0.16f, 0.92f))
                                      : hov ? kCardHover
                                            : kCard;
                fillRect(bx, y, bw, bh, bg);
                strokeRect(bx, y, bw, bh, sel ? accent : rgba(1, 1, 1, 0.16f), sel ? 2.0f : 1.0f);
                fillCircle(bx + sc(20), y + bh * 0.5f, sc(7.5f), rgba(accent.r, accent.g, accent.b, 0.26f));
                fillCircle(bx + sc(20), y + bh * 0.5f, sc(4.0f), accent);
                text(lbl, bx + sc(34), y, bw - sc(38), bh, tfSmall_, sel ? kWhite : kDim);
                clickTargets_.push_back({bx, y, bw, bh, {UiAction::LoDot, param}});
            };
            dotBtn(x, "GREEN DOT", !isRedDot, false, 0);
            dotBtn(x + bw + sc(8), "RED DOT", isRedDot, true, 1);
            y += bh + sc(8);

            text("LASER SIGHT  (L IN-GAME)", x, y, w, sc(18), tfSmall_, kDim);
            y += sc(20);
            const D2D1_COLOR_F lAccent = isRedDot ? rgba(1.0f, 0.22f, 0.14f) : rgba(0.22f, 0.96f, 0.36f);
            auto laserBtn = [&](float bx, const char* lbl, bool sel, bool activeStyle, int param) {
                const bool hov = mouse.x >= bx && mouse.x <= bx + bw && mouse.y >= y && mouse.y <= y + bh;
                const D2D1_COLOR_F bg = sel ? (activeStyle ? (isRedDot ? rgba(0.45f, 0.10f, 0.08f, 0.92f) : rgba(0.08f, 0.38f, 0.16f, 0.92f))
                                                           : kCardSel)
                                      : hov ? kCardHover
                                            : kCard;
                fillRect(bx, y, bw, bh, bg);
                strokeRect(bx, y, bw, bh, sel ? (activeStyle ? lAccent : kWhite) : rgba(1, 1, 1, 0.16f), sel ? 2.0f : 1.0f);
                text(lbl, bx, y, bw, bh, tfSmall_, sel ? kWhite : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
                clickTargets_.push_back({bx, y, bw, bh, {UiAction::LoLaser, param}});
            };
            laserBtn(x, "LASER OFF", !isLaserOn, false, 0);
            laserBtn(x + bw + sc(8), isRedDot ? "RED LASER ON" : "GREEN LASER ON", isLaserOn, true, 1);
            y += bh + sc(10);
        }
        const float tabW = (w - sc(8)) * 0.5f;
        button(x, y, tabW, sc(40), "SKINS", {UiAction::LoTab, 0}, mouse, fp.loadoutTab == 0);
        button(x + tabW + sc(8), y, tabW, sc(40), "CUSTOM WRAPS", {UiAction::LoTab, 1}, mouse, fp.loadoutTab == 1);
        y += sc(50);
        const int cols = 3;
        const float gap = sc(12);
        const float tw = (w - gap * (cols - 1)) / cols;
        const float sh = tw * 0.58f, th = sh + sc(30);
        if (fp.loadoutTab == 0) {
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
    const float by = L.ry + L.rh - sc(72);
    button(x, by, w, sc(54), fp.loadoutInGame ? "BACK TO THE MATCH" : "DONE", {UiAction::LoDone, 0}, mouse, true);
    text("Esc / B: close", x, by + sc(56), w, sc(16), tfSmall_, kFaint, DWRITE_TEXT_ALIGNMENT_CENTER);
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
    const float ph = sc(150);
    fillRect(x, y, w, ph, kCard);
    if (ID2D1Bitmap* b = wrapThumb(kWrapEditSkin)) drawPicture(b, x + sc(6), y + sc(6), w - sc(12), ph - sc(12), false);
    else text(e.file.empty() ? "No picture yet" : "The picture could not be read", x, y, w, ph, tfBody_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
    y += ph + sc(8);
    button(x, y, w, sc(44), e.file.empty() ? "CHOOSE A PICTURE..." : "CHANGE PICTURE...", {UiAction::WrPick, 0}, mouse, e.file.empty());
    y += sc(50);
    text(!fp.wrapStatus.empty() ? fp.wrapStatus : e.name, x, y, w, sc(26), tfSmall_, !fp.wrapStatus.empty() ? rgba(1.0f, 0.45f, 0.35f) : kAccent);
    y += sc(32);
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
    const Row rows[] = {{"SIZE", std::log(std::max(e.size, 0.25f) / 0.25f) / std::log(16.0f), vSize},
                        {"TURN", (e.rotate + 180.0f) / 360.0f, vTurn},
                        {"MOVE ALONG THE GUN", e.moveX + 0.5f, vAlong},
                        {"MOVE UP / DOWN", e.moveY + 0.5f, vUp},
                        {"WEAR", e.wear, vWear}};
    for (int i = 0; i < 5; ++i) {
        text(rows[i].label, x, y, w, sc(22), tfSmall_, kDim);
        text(rows[i].value, x, y, w, sc(22), tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_TRAILING);
        y += sc(22);
        loSlider(x + sc(8), y, w - sc(16), sc(28), rows[i].pos, i, mouse);
        y += sc(34);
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
