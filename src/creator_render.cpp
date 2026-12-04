// Character creator screen: a studio turntable of the character being edited, the character list on the left and
// the slider / choice tabs on the right.
#include "creator.h"
#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace us {

namespace {
D2D1_COLOR_F rgba(float r, float g, float b, float a = 1.0f) { return D2D1::ColorF(r, g, b, a); }
const D2D1_COLOR_F kWhite = rgba(0.90f, 0.91f, 0.92f);
const D2D1_COLOR_F kDim = rgba(0.66f, 0.68f, 0.70f);
const D2D1_COLOR_F kFaint = rgba(0.48f, 0.50f, 0.52f);
const D2D1_COLOR_F kAccent = rgba(0.88f, 0.56f, 0.16f);
const D2D1_COLOR_F kPanelBg = rgba(0.016f, 0.018f, 0.020f, 0.88f);
const D2D1_COLOR_F kTColor = rgba(0.92f, 0.70f, 0.30f);
const D2D1_COLOR_F kCTColor = rgba(0.42f, 0.62f, 0.95f);

float smooth(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

const char* kTabNames[] = {"BODY", "BUILD", "FACE", "FEATURES", "LOOKS"};
const char* kChoiceNames[] = {"Skin", "Eyes", "Eyebrows", "Hair", "Outfit", "Shoes"};
} // namespace

// Where the creator's panels sit (shared by drawing and the preview's click area).
struct CreatorLayout {
    float lx, ly, lw, lh; // left panel
    float rx, ry, rw, rh; // right panel
};

static CreatorLayout creatorLayout(float W, float H, float s) {
    CreatorLayout L;
    L.lx = 28 * s;
    L.ly = 28 * s;
    L.lw = 430 * s;
    L.lh = H - 56 * s;
    L.rw = 560 * s;
    L.rx = W - L.rw - 28 * s;
    L.ry = 28 * s;
    L.rh = H - 56 * s;
    return L;
}

void Renderer::crSlider(float x, float y, float w, float h, float pos, int param, POINT mouse) {
    bool hover = mouse.x >= x - 8 && mouse.x <= x + w + 8 && mouse.y >= y && mouse.y <= y + h;
    float cy = y + h * 0.5f;
    fillRect(x, cy - sc(2), w, sc(4), rgba(0.30f, 0.32f, 0.36f, 0.95f));
    // Fill from the neutral point (middle for two-sided sliders reads the same as from the left here).
    fillRect(x, cy - sc(2), w * pos, sc(4), rgba(0.85f, 0.52f, 0.12f, 0.95f));
    fillRect(x + w * 0.5f - sc(1), cy - sc(6), sc(2), sc(12), rgba(1, 1, 1, 0.18f));
    fillCircle(x + w * pos, cy, sc(hover ? 9.0f : 7.5f), hover ? rgba(1.0f, 0.75f, 0.35f) : kAccent);
    clickTargets_.push_back({x - sc(10), y, w + sc(20), h, {UiAction::CrSlider, param}});
}

void Renderer::renderCreatorScene(const FrameParams& fp) {
    const CharacterCreator& cr = *fp.creator;
    CreatorLayout lay = creatorLayout(float(width_), float(height_), uiScale_);
    renderStudio(fp.creatorSlot, cr.yaw, cr.zoom, (lay.lx + lay.lw + lay.rx) * 0.5f, cr.previewTeam, fp);
    beginHud();
    drawCreatorUi(fp);
    endHud();
    captureIfRequested();
    presentFrame();
}

void Renderer::renderStudio(int slot, float charYaw, float zoom, float freeCentre, int team, const FrameParams& fp) {
    ID3D11RenderTargetView* rtv = msaaRtv_ ? msaaRtv_ : hdrRtv_;
    D3D11_VIEWPORT vp{0, 0, float(sceneW_), float(sceneH_), 0, 1};

    // Camera: fixed in front, the character turns; zoom moves from the whole body to the face. The view is nudged
    // so the character stands in the space between the panels.
    float z = smooth(zoom);
    float tall = slot >= 0 ? models_.characterShownHeight(slot) : MatchConfig::kStandHeight;
    Vec3 target{0.0f, tall * (0.50f + (0.925f - 0.50f) * z), 0.0f};
    float dist = 4.6f + (1.25f - 4.6f) * z;
    float fov = 0.62f;
    float offsetNdc = (freeCentre / float(width_)) * 2.0f - 1.0f;   // where that is on screen
    float aspect = float(width_) / std::max(1.0f, float(height_));
    float side = -offsetNdc * std::tan(fov * 0.5f) * aspect * dist; // slide the camera so the target lands there
    Vec3 eye = target + Vec3{side, 0.10f * (1.0f - z), dist};
    Vec3 look = target + Vec3{side, 0.0f, 0.0f} - eye;
    float yaw = std::atan2(look.x, look.z);
    float pitch = std::asin(std::clamp(look.y / std::max(1e-4f, length(look)), -1.0f, 1.0f));
    setCamera(eye, yaw, pitch, fov, 0.05f, 60.0f);

    // Clean, high-clarity 3-point tactical studio lighting: bright overcast key + warm side fill + crisp rim.
    Vec3 savedSun = sunDir_;
    Vec3 savedAmb[6];
    for (int i = 0; i < 6; ++i) savedAmb[i] = ambCube_[i];
    sunDir_ = normalize(Vec3{-0.42f, 0.74f, 0.56f});
    const Vec3 amb[6] = {{0.42f, 0.43f, 0.45f}, {0.34f, 0.38f, 0.44f}, {0.58f, 0.60f, 0.64f},
                         {0.20f, 0.22f, 0.25f}, {0.46f, 0.48f, 0.52f}, {0.38f, 0.42f, 0.48f}};
    for (int i = 0; i < 6; ++i) ambCube_[i] = amb[i];
    useShadowMap_ = false;
    aoUse_ = false;

    // Bright architectural cool-slate Operator Showcase studio (clear separation for both dark camo and light uniforms).
    float clear[4] = {0.26f, 0.30f, 0.36f, 1.0f};
    ctx_->ClearRenderTargetView(rtv, clear);
    ctx_->ClearDepthStencilView(dsv_, D3D11_CLEAR_DEPTH, 1.0f, 0);
    ctx_->OMSetRenderTargets(1, &rtv, dsv_);
    ctx_->RSSetViewports(1, &vp);

    // 3D Tactical Briefing Studio Cyclorama: seamless slate wall with soft studio key vignette, architectural steel
    // bay pilasters with team LED strips, bright matte concrete floor, and a brushed gunmetal turntable plinth.
    const bool isT = fp.operators ? (fp.operators->side == Team::T) : (team == 0);
    const Vec3 teamLed = isT ? Vec3{0.96f, 0.62f, 0.16f} : Vec3{0.22f, 0.74f, 1.0f};
    {
        const float wallZ = -4.2f;
        const float cx = side;
        // Seamless cool-slate cyclorama wall + architectural lower dado + soft overhead diffuser strip
        drawMesh(cube_, Mat4::scale(24.0f, 14.0f, 0.12f) * Mat4::translation(cx, 3.0f, wallZ),
                 {0.29f, 0.34f, 0.41f}, 1.0f, true, TexWhite, 1.0f);
        drawMesh(cube_, Mat4::scale(24.0f, 1.05f, 0.08f) * Mat4::translation(cx, 0.50f, wallZ + 0.07f),
                 {0.22f, 0.26f, 0.32f}, 1.0f, true, TexWhite, 1.0f);
        drawMesh(cube_, Mat4::scale(24.0f, 0.04f, 0.09f) * Mat4::translation(cx, 1.03f, wallZ + 0.09f),
                 {0.42f, 0.48f, 0.56f}, 1.0f, true, TexWhite, 1.0f);
        drawMesh(cube_, Mat4::scale(24.0f, 0.06f, 0.10f) * Mat4::translation(cx, 2.75f, wallZ + 0.10f),
                 {0.52f, 0.58f, 0.66f}, 1.0f, true, TexWhite, 1.0f);
        // Subtle radial studio backdrop key glow centered behind the operator silhouette for AAA portrait separation
        queueAlpha(Mat4::scale(3.6f, 3.6f, 0.05f) * Mat4::translation(0.0f, 1.15f, wallZ + 0.14f),
                   {0.58f, 0.66f, 0.78f}, 0.24f, true, true, {0.0f, 1.15f, wallZ + 0.14f});
        // Flanking architectural brushed-steel bay columns with vertical team-colored LED accents
        setMaterial({0.14f, 22.0f, 0.25f, 0.72f});
        for (float px : {-2.25f, 2.25f}) {
            drawMesh(cube_, Mat4::scale(0.22f, 8.5f, 0.28f) * Mat4::translation(px, 2.4f, wallZ + 0.20f),
                     {0.42f, 0.47f, 0.54f}, 1.0f, false, TexConcrete, 0.80f);
            drawMesh(cube_, Mat4::scale(0.032f, 2.45f, 0.04f) * Mat4::translation(px + (px < 0 ? 0.12f : -0.12f), 1.48f, wallZ + 0.35f),
                     teamLed * 0.90f, 1.0f, true, TexWhite, 1.0f);
        }
        // Bright matte concrete studio floor extending cleanly back to the cyclorama wall
        setMaterial({0.06f, 12.0f, 0.0f, 0.88f});
        drawMesh(cube_, Mat4::scale(24.0f, 0.10f, 12.0f) * Mat4::translation(cx, -0.075f, 0.8f),
                 {0.44f, 0.48f, 0.54f}, 1.0f, false, TexConcrete, 0.72f);
        // Brushed gunmetal steel turntable plinth with recessed center deck and crisp team-colored perimeter LED accent
        setMaterial({0.18f, 26.0f, 0.22f, 0.65f});
        const Mat4 up = Mat4::rotationX(kPi * 0.5f);
        drawMesh(cyl_, Mat4::scale(2.12f, 2.12f, 0.045f) * up * Mat4::translation(0.0f, -0.022f, 0.0f),
                 {0.34f, 0.38f, 0.44f}, 1.0f, false, TexConcrete, 0.75f);
        drawMesh(cyl_, Mat4::scale(2.04f, 2.04f, 0.014f) * up * Mat4::translation(0.0f, -0.005f, 0.0f),
                 teamLed * 0.82f, 1.0f, true, TexWhite, 1.0f);
        drawMesh(cyl_, Mat4::scale(1.94f, 1.94f, 0.020f) * up * Mat4::translation(0.0f, -0.003f, 0.0f),
                 {0.46f, 0.50f, 0.56f}, 1.0f, false, TexConcrete, 0.85f);
        drawMesh(cyl_, Mat4::scale(1.52f, 1.52f, 0.022f) * up * Mat4::translation(0.0f, -0.002f, 0.0f),
                 {0.36f, 0.40f, 0.46f}, 1.0f, false, TexConcrete, 0.80f);
        resetMaterial();
    }

    if (slot >= 0 && models_.hasCharacter(slot)) {
        CharacterAnim anim;
        anim.time = fp.time;
        anim.armed = false; // empty-handed: the relaxed standing idle
        Mat4 bones[kMaxSkinBones];
        int boneCount = 0;
        if (models_.poseCharacter(slot, anim, bones, boneCount)) {
            float scl = models_.characterScale(slot);
            float lift = -std::min(0.0f, models_.characterFoot(slot));
            Mat4 world = Mat4::translation(0, lift, 0) * Mat4::scale(scl, scl, scl) * Mat4::rotationY(charYaw);
            setMaterial({0.03f, 8.0f, 0.05f, 0.96f});
            activeMod_ = fp.operators ? fp.modLoadout[sideIndex(fp.operators->side)] : nullptr;
            activeModSlot_ = slot;
            drawModelParts(models_.characterParts(slot), world, bones, boneCount, 0.78f, team);
            activeMod_ = nullptr;
            activeModSlot_ = -1;
            resetMaterial();
        }
        queueAlpha(Mat4::scale(0.68f, 0.004f, 0.54f) * Mat4::translation(0.0f, 0.008f, 0.0f), {0, 0, 0}, 0.42f, true, true, {0, 0, 0});
    }
    flushAlpha();

    sunDir_ = savedSun;
    for (int i = 0; i < 6; ++i) ambCube_[i] = savedAmb[i];

    fixedExposure_ = 0.86f;
    postProcess(fp.dt);
    fixedExposure_ = 0.0f;
}

void Renderer::drawCreatorUi(const FrameParams& fp) {
    const CharacterCreator& cr = *fp.creator;
    const POINT mouse = fp.mouse;
    float W = float(width_), H = float(height_);
    CreatorLayout L = creatorLayout(W, H, uiScale_);

    // The 3D view between the panels: drag to turn the character (added first so panel controls win).
    clickTargets_.push_back({L.lx + L.lw, 0, L.rx - (L.lx + L.lw), H, {UiAction::CrPreview, 0}});
    clickTargets_.push_back({L.lx, L.ly, L.lw, L.lh, {UiAction::CrPanel, 0}});
    clickTargets_.push_back({L.rx, L.ry, L.rw, L.rh, {UiAction::CrPanel, 0}});

    // ---- Left: characters ----
    fillRect(L.lx, L.ly, L.lw, L.lh, kPanelBg);
    float x = L.lx + sc(22), w = L.lw - sc(44), y = L.ly + sc(18);
    text("CHARACTERS", x, y, w, sc(52), tfLarge_, kWhite);
    y += sc(60);
    for (int i = 0; i < cr.count(); ++i) {
        bool sel = i == cr.current();
        bool hover = mouse.x >= x && mouse.x <= x + w && mouse.y >= y && mouse.y <= y + sc(44);
        fillRect(x, y, w, sc(44), sel ? rgba(0.85f, 0.52f, 0.12f, 0.92f) : (hover ? rgba(0.27f, 0.30f, 0.34f, 0.95f) : rgba(0.16f, 0.18f, 0.21f, 0.88f)));
        std::string name = cr.profile(i).name;
        if (sel && cr.renaming()) {
            name = cr.renameText();
            if (static_cast<int>(fp.time * 2.0f) % 2 == 0) name += "_";
            strokeRect(x, y, w, sc(44), kWhite, 2.0f);
        }
        text(name, x + sc(14), y, w - sc(120), sc(44), tfMed_, kWhite);
        float bx = x + w - sc(12);
        if (cr.teamProfile(Team::CT) == i) {
            bx -= sc(44);
            fillRect(bx, y + sc(10), sc(40), sc(24), rgba(0.10f, 0.14f, 0.22f, 0.95f));
            text("CT", bx, y + sc(10), sc(40), sc(24), tfSmall_, kCTColor, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (cr.teamProfile(Team::T) == i) {
            bx -= sc(36);
            fillRect(bx, y + sc(10), sc(32), sc(24), rgba(0.22f, 0.15f, 0.06f, 0.95f));
            text("T", bx, y + sc(10), sc(32), sc(24), tfSmall_, kTColor, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        clickTargets_.push_back({x, y, w, sc(44), {UiAction::CrProfile, i}});
        y += sc(50);
    }
    y += sc(6);
    float bw3 = (w - sc(16)) / 3.0f;
    button(x, y, bw3, sc(46), "NEW", {UiAction::CrNew, 0}, mouse, false, cr.count() < CharacterCreator::kMaxProfiles);
    button(x + bw3 + sc(8), y, bw3, sc(46), "COPY", {UiAction::CrCopy, 0}, mouse, false,
           cr.count() < CharacterCreator::kMaxProfiles);
    button(x + 2 * (bw3 + sc(8)), y, bw3, sc(46), "DELETE", {UiAction::CrDelete, 0}, mouse, false, cr.count() > 1);
    y += sc(54);
    button(x, y, w, sc(46), cr.renaming() ? "TYPE A NAME, ENTER TO KEEP" : "RENAME", {UiAction::CrRename, 0}, mouse, cr.renaming());

    float by = L.ly + L.lh - sc(330);
    text("PLAYS ON", x, by, w, sc(28), tfSmall_, kDim);
    by += sc(30);
    float bw2 = (w - sc(10)) * 0.5f;
    bool isT = cr.teamProfile(Team::T) == cr.current(), isCT = cr.teamProfile(Team::CT) == cr.current();
    button(x, by, bw2, sc(48), "T SIDE", {UiAction::CrTeam, 0}, mouse, isT);
    button(x + bw2 + sc(10), by, bw2, sc(48), "CT SIDE", {UiAction::CrTeam, 1}, mouse, isCT);
    by += sc(64);
    text("IN MATCHES", x, by, w, sc(28), tfSmall_, kDim);
    by += sc(30);
    button(x, by, bw2, sc(48), "MY CHARACTERS", {UiAction::CrCustom, 1}, mouse, cr.useCustom(), true, tfBody_);
    button(x + bw2 + sc(10), by, bw2, sc(48), "STOCK SOLDIERS", {UiAction::CrCustom, 0}, mouse, !cr.useCustom(), true, tfBody_);
    by += sc(54);
    text(cr.useCustom() ? "You play as your character; bots are random people." : "Everyone wears the standard team soldier.",
         x, by, w, sc(26), tfSmall_, kFaint);
    by += sc(42);
    button(x, by, w, sc(64), "DONE", {UiAction::CrDone, 0}, mouse, true, true, tfLarge_);

    // ---- Right: tabs ----
    fillRect(L.rx, L.ry, L.rw, L.rh, kPanelBg);
    float rx = L.rx + sc(20), rw = L.rw - sc(40), ry = L.ry + sc(18);
    int tabs = static_cast<int>(CrTab::Count);
    float tw = (rw - sc(6) * (tabs - 1)) / tabs;
    for (int t = 0; t < tabs; ++t)
        button(rx + t * (tw + sc(6)), ry, tw, sc(46), kTabNames[t], {UiAction::CrTab, t}, mouse, static_cast<int>(cr.tab()) == t,
               true, tfBody_);
    ry += sc(64);
    const std::string& name = cr.profile(cr.current()).name;
    text(name, rx, ry, rw, sc(40), tfMed_, kAccent);
    ry += sc(48);

    CrTab tab = cr.tab();
    if (tab == CrTab::Looks) {
        for (int c = 0; c < static_cast<int>(CrChoice::Count); ++c) {
            text(kChoiceNames[c], rx, ry, sc(130), sc(50), tfBody_, kDim);
            float cx = rx + sc(130), cw = rw - sc(130);
            button(cx, ry + sc(3), sc(44), sc(44), "<", {UiAction::CrChoice, c * 2}, mouse);
            fillRect(cx + sc(50), ry + sc(3), cw - sc(100), sc(44), rgba(0.16f, 0.18f, 0.21f, 0.88f));
            text(cr.choiceText(static_cast<CrChoice>(c)), cx + sc(50), ry + sc(3), cw - sc(100), sc(44), tfBody_, kWhite,
                 DWRITE_TEXT_ALIGNMENT_CENTER);
            button(cx + cw - sc(44), ry + sc(3), sc(44), sc(44), ">", {UiAction::CrChoice, c * 2 + 1}, mouse);
            ry += sc(60);
        }
        ry += sc(8);
        text("TEAM GEAR", rx, ry, rw, sc(30), tfSmall_, kDim);
        ry += sc(32);
        for (int team = 0; team < 2; ++team) {
            text(team == 0 ? "T SIDE" : "CT SIDE", rx, ry, sc(90), sc(44), tfBody_, team == 0 ? kTColor : kCTColor);
            float gx0 = rx + sc(92), gw = (rw - sc(92) - sc(6) * (CharacterCreator::kGearItems - 1)) / CharacterCreator::kGearItems;
            for (int item = 0; item < CharacterCreator::kGearItems; ++item)
                button(gx0 + item * (gw + sc(6)), ry, gw, sc(44), CharacterCreator::gearItemName(item),
                       {UiAction::CrGear, team * 8 + item}, mouse, cr.gearOn(team, item), true, tfSmall_);
            ry += sc(52);
        }
        ry += sc(6);
        text("PREVIEW", rx, ry, sc(90), sc(44), tfBody_, kDim);
        float pw = (rw - sc(92) - sc(6)) * 0.5f;
        button(rx + sc(92), ry, pw, sc(44), "T SIDE GEAR", {UiAction::CrPreviewTeam, 0}, mouse, cr.previewTeam == 0, true, tfBody_);
        button(rx + sc(92) + pw + sc(6), ry, pw, sc(44), "CT SIDE GEAR", {UiAction::CrPreviewTeam, 1}, mouse, cr.previewTeam == 1,
               true, tfBody_);
    } else {
        const auto& defs = CharacterCreator::sliders(tab);
        float rowH = std::min(sc(40), (L.ry + L.rh - sc(92) - ry) / std::max<size_t>(1, defs.size()));
        for (size_t i = 0; i < defs.size(); ++i) {
            int idx = static_cast<int>(i);
            text(defs[i].label, rx, ry, sc(150), rowH, tfBody_, kDim);
            crSlider(rx + sc(160), ry, rw - sc(160) - sc(110), rowH, cr.sliderPos(tab, idx), static_cast<int>(tab) * 100 + idx, mouse);
            text(cr.sliderText(tab, idx), rx + rw - sc(100), ry, sc(100), rowH, tfBody_, kWhite, DWRITE_TEXT_ALIGNMENT_TRAILING);
            ry += rowH;
        }
    }
    float rby = L.ry + L.rh - sc(70);
    float bh = (rw - sc(10)) * 0.5f;
    button(rx, rby, bh, sc(52), "RANDOMIZE", {UiAction::CrRandom, 0}, mouse);
    button(rx + bh + sc(10), rby, bh, sc(52), "RESET SHAPE", {UiAction::CrReset, 0}, mouse);

    // ---- Under the preview: view buttons and a hint ----
    float gx = L.lx + L.lw, gw = L.rx - gx;
    float vbw = sc(130);
    float vx = gx + gw * 0.5f - vbw - sc(5), vy = H - sc(96);
    button(vx, vy, vbw, sc(44), "WHOLE BODY", {UiAction::CrView, 0}, mouse, cr.zoomTarget < 0.5f, true, tfBody_);
    button(vx + vbw + sc(10), vy, vbw, sc(44), "FACE", {UiAction::CrView, 1}, mouse, cr.zoomTarget >= 0.5f, true, tfBody_);
    text("Drag to turn  \xC2\xB7  wheel to zoom", gx, vy + sc(50), gw, sc(28), tfSmall_, kFaint, DWRITE_TEXT_ALIGNMENT_CENTER);
}

} // namespace us
