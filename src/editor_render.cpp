// Level editor view: 3D scene with overlays, and the editor's panels.
#include "editor.h"
#include "props.h"
#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace us {

namespace {

D2D1_COLOR_F col(float r, float g, float b, float a = 1.0f) { return D2D1::ColorF(r, g, b, a); }
const D2D1_COLOR_F kEdPanel = col(0.05f, 0.06f, 0.07f, 0.86f);
const D2D1_COLOR_F kEdText = col(0.92f, 0.92f, 0.92f);
const D2D1_COLOR_F kEdDim = col(0.62f, 0.64f, 0.66f);
const D2D1_COLOR_F kEdAccent = col(0.96f, 0.56f, 0.12f);
const D2D1_COLOR_F kEdGood = col(0.45f, 0.85f, 0.35f);
const D2D1_COLOR_F kEdBad = col(0.95f, 0.35f, 0.28f);

Vec3 matSwatch(SurfaceMat m) {
    switch (m) {
    case SurfaceMat::DevOrange: return {0.46f, 0.47f, 0.49f};
    case SurfaceMat::DevGrey: return {0.55f, 0.56f, 0.57f};
    case SurfaceMat::DevFloor: return {0.31f, 0.32f, 0.33f};
    case SurfaceMat::DevDark: return {0.17f, 0.165f, 0.16f};
    case SurfaceMat::DevWhite: return {0.88f, 0.88f, 0.87f};
    case SurfaceMat::DevWood: return {0.40f, 0.25f, 0.14f};
    case SurfaceMat::DevMetal: return {0.36f, 0.37f, 0.39f};
    case SurfaceMat::DevLight: return {1.0f, 0.97f, 0.88f};
    case SurfaceMat::Sandstone: return {0.84f, 0.72f, 0.53f};
    case SurfaceMat::Concrete: return {0.64f, 0.63f, 0.60f};
    case SurfaceMat::WoodCrate: return {0.62f, 0.45f, 0.27f};
    case SurfaceMat::MetalDoor: return {0.30f, 0.42f, 0.46f};
    case SurfaceMat::DarkTrim: return {0.33f, 0.25f, 0.18f};
    case SurfaceMat::FloorTile: return {0.74f, 0.62f, 0.48f};
    case SurfaceMat::SandGround: return {0.80f, 0.70f, 0.53f};
    case SurfaceMat::Asphalt: return {0.30f, 0.30f, 0.31f};
    case SurfaceMat::Sidewalk: return {0.62f, 0.58f, 0.52f};
    case SurfaceMat::Brick: return {0.58f, 0.31f, 0.25f};
    case SurfaceMat::Plaster: return {0.76f, 0.69f, 0.58f};
    case SurfaceMat::Roof: return {0.45f, 0.47f, 0.48f};
    case SurfaceMat::Grass: return {0.42f, 0.55f, 0.25f};
    case SurfaceMat::Gravel: return {0.46f, 0.45f, 0.43f};
    case SurfaceMat::LineWhite: return {0.95f, 0.95f, 0.95f};
    case SurfaceMat::LineYellow: return {0.95f, 0.76f, 0.22f};
    case SurfaceMat::Glass: return {0.55f, 0.78f, 0.88f};
    default: return {1, 0, 1};
    }
}

// Roughly what a prop looks like, for its ghost and the paint swatch.
Vec3 propSwatch(const MapProp& p) {
    if (p.type == PropType::Model) return {0.80f, 0.80f, 0.82f};
    if (p.type == PropType::PalletStack) return {0.62f, 0.50f, 0.36f};
    if (p.type == PropType::Sandbags) return {0.66f, 0.58f, 0.43f};
    static const Vec3 paints[] = {{0.30f, 0.34f, 0.20f}, {0.14f, 0.27f, 0.50f}, {0.56f, 0.12f, 0.09f},
                                  {0.82f, 0.62f, 0.10f}, {0.08f, 0.08f, 0.09f}, {0.46f, 0.26f, 0.14f}};
    return paints[std::clamp(p.variant, 0, 5)];
}

// The solids a brush becomes, for ghosts: stairs as their steps, ramps as thin slices of the slope.
std::vector<MapBox> ghostSolids(const Brush& b) {
    if (b.type == BrushType::Box) return {{b.mn.x, b.mx.x, b.mn.y, b.mx.y, b.mn.z, b.mx.z, b.kind, b.mat}};
    LevelData tmp;
    tmp.width = tmp.depth = 1000.0f;
    Brush s = b;
    if (b.type == BrushType::Ramp) s.type = BrushType::Stairs; // a fine staircase reads as the slope
    tmp.brushes.push_back(s);
    return buildGameMap(tmp).boxes;
}

} // namespace

bool Renderer::worldToScreen(const Vec3& p, float& sx, float& sy) const {
    const Mat4& m = viewProj_;
    float x = p.x * m.m[0][0] + p.y * m.m[1][0] + p.z * m.m[2][0] + m.m[3][0];
    float y = p.x * m.m[0][1] + p.y * m.m[1][1] + p.z * m.m[2][1] + m.m[3][1];
    float w = p.x * m.m[0][3] + p.y * m.m[1][3] + p.z * m.m[2][3] + m.m[3][3];
    if (w <= 0.05f) return false;
    sx = (x / w * 0.5f + 0.5f) * width_;
    sy = (0.5f - y / w * 0.5f) * height_;
    return true;
}

void Renderer::edgeBox(const Vec3& mn, const Vec3& mx, const Vec3& c, float th) {
    Vec3 s = mx - mn;
    auto bar = [&](Vec3 a, Vec3 size) {
        drawMesh(cube_, Mat4::scale(size.x, size.y, size.z) * Mat4::translation(a.x, a.y, a.z), c, 1.0f, true);
    };
    for (int i = 0; i < 4; ++i) {
        float y = (i & 1) ? mx.y : mn.y, z = (i & 2) ? mx.z : mn.z, x = (i & 2) ? mx.x : mn.x;
        bar({(mn.x + mx.x) * 0.5f, y, z}, {s.x + th, th, th});
        bar({x, y, (mn.z + mx.z) * 0.5f}, {th, th, s.z + th});
        float xx = (i & 1) ? mx.x : mn.x, zz = (i & 2) ? mx.z : mn.z;
        bar({xx, (mn.y + mx.y) * 0.5f, zz}, {th, s.y + th, th});
    }
}

void Renderer::renderEditorScene(const FrameParams& fp) {
    const LevelEditor& ed = *fp.editor;
    const LevelData& L = ed.level();
    // A level drawn from a model shows that model, as in play (the boxes it is played on are outlined over it below),
    // unless the boxes view is chosen; then the boxes are drawn solid instead.
    const bool modelView = ed.showModel && !L.model.empty();
    levelModelHidden_ = !modelView;
    struct Unhide {
        bool& f;
        ~Unhide() { f = false; }
    } unhide{levelModelHidden_};
    ID3D11RenderTargetView* rtv = msaaRtv_ ? msaaRtv_ : hdrRtv_;
    float clear[4] = {0.70f, 0.76f, 0.84f, 1.0f};
    D3D11_VIEWPORT vp{0, 0, float(sceneW_), float(sceneH_), 0, 1};

    setCamera(ed.camPos, ed.camYaw, ed.camPitch, ed.fovY, 0.05f, 800.0f);
    setAmbientAt(ed.camPos);
    aoEnabled_ = !fp.settings || fp.settings->ssao;
    renderScreenSpaceAo([&] { drawWorld(); });
    ctx_->ClearRenderTargetView(rtv, clear);
    ctx_->ClearDepthStencilView(dsv_, D3D11_CLEAR_DEPTH, 1.0f, 0);
    ctx_->OMSetRenderTargets(1, &rtv, dsv_);
    ctx_->RSSetViewports(1, &vp);
    useShadowMap_ = false;

    drawSky(ed.camPos);
    if (aoReady_) ctx_->PSSetShaderResources(3, 1, &aoSrv_[0]);
    aoUse_ = true;
    drawWorld();
    aoUse_ = false;

    // Level bounds.
    const Vec3 boundsCol{1.0f, 0.82f, 0.25f};
    auto bar = [&](float x0, float z0, float x1, float z1) {
        drawMesh(cube_, Mat4::scale(std::max(0.08f, x1 - x0), 0.06f, std::max(0.08f, z1 - z0)) *
                            Mat4::translation((x0 + x1) * 0.5f, 0.03f, (z0 + z1) * 0.5f),
                 boundsCol, 1.0f, true);
    };
    bar(0, 0, L.width, 0);
    bar(0, L.depth, L.width, L.depth);
    bar(0, 0, 0, L.depth);
    bar(L.width, 0, L.width, L.depth);

    // Spawns and bombsites.
    auto spawnMarker = [&](const SpawnPoint& s, Vec3 c, float alpha) {
        Mat4 body = Mat4::scale(0.6f, 0.6f, 1.75f) * Mat4::rotationX(kPi * 0.5f) * Mat4::translation(s.x, s.y + 0.88f, s.z);
        Vec3 f{std::sin(s.yaw), 0.0f, std::cos(s.yaw)};
        Mat4 arrow = Mat4::scale(0.18f, 0.18f, 0.7f) * Mat4::rotationY(s.yaw) * Mat4::translation(s.x + f.x * 0.55f, s.y + 1.3f, s.z + f.z * 0.55f);
        if (alpha >= 1.0f) {
            drawMesh(cyl_, body, c);
            drawMesh(cube_, arrow, c * 1.15f, 1.0f, true);
        } else {
            queueAlpha(Mat4::scale(0.6f, 1.75f, 0.6f) * Mat4::translation(s.x, s.y + 0.88f, s.z), c, alpha, true, false, {s.x, s.y, s.z});
        }
    };
    const Vec3 tCol{0.95f, 0.72f, 0.18f}, ctCol{0.28f, 0.52f, 0.96f}, siteCol{0.92f, 0.22f, 0.15f};
    for (const SpawnPoint& s : L.spawnsT) spawnMarker(s, tCol, 1.0f);
    for (const SpawnPoint& s : L.spawnsCT) spawnMarker(s, ctCol, 1.0f);
    auto siteMarker = [&](const BombSite& s, float alpha) {
        drawMesh(cube_, Mat4::scale(0.14f, 2.4f, 0.14f) * Mat4::translation(s.x, s.y + 1.2f, s.z), siteCol, 1.0f, true);
        drawMesh(sphere_, Mat4::scale(0.35f, 0.35f, 0.35f) * Mat4::translation(s.x, s.y + 2.5f, s.z), siteCol, 1.0f, true);
        queueAlpha(Mat4::scale(s.radius, 0.03f, s.radius) * Mat4::translation(s.x, s.y + 0.04f, s.z), siteCol, alpha, true, true,
                   {s.x, s.y, s.z});
    };
    for (int i = 0; i < 2; ++i)
        if (L.hasSite[i]) siteMarker(L.sites[i], 0.28f);
    // Sounds: a small speaker box in the sound's colour, and its reach when selected.
    static const Vec3 kSoundCol[] = {{0.95f, 0.75f, 0.2f}, {0.35f, 0.9f, 0.4f}, {0.75f, 0.85f, 1.0f}, {0.9f, 0.4f, 0.3f}, {0.9f, 0.9f, 0.5f}};
    for (size_t i = 0; i < L.sounds.size(); ++i) {
        const MapSound& s = L.sounds[i];
        const Vec3 c = kSoundCol[std::clamp(static_cast<int>(s.kind), 0, 4)];
        drawMesh(cube_, Mat4::scale(0.4f, 0.4f, 0.4f) * Mat4::translation(s.pos.x, s.pos.y, s.pos.z), c, 1.0f, true);
        if (ed.selection().kind == EdSelKind::Sound && ed.selection().index == static_cast<int>(i))
            queueAlpha(Mat4::scale(s.radius, s.radius, s.radius) * Mat4::translation(s.pos.x, s.pos.y, s.pos.z), c, 0.05f, true, true, s.pos);
    }
    // Lights: a glowing bulb in the light's colour, a thin drop line to the floor, and the reach when selected.
    for (size_t i = 0; i < L.lights.size(); ++i) {
        const MapLight& l = L.lights[i];
        drawMesh(sphere_, Mat4::scale(0.22f, 0.22f, 0.22f) * Mat4::translation(l.pos.x, l.pos.y, l.pos.z), l.color * 1.6f, 1.0f, true);
        float floorY = sampleTerrainY(getGameMap(), l.pos.x, l.pos.z);
        float hgt = std::max(0.05f, l.pos.y - floorY);
        drawMesh(cube_, Mat4::scale(0.03f, hgt, 0.03f) * Mat4::translation(l.pos.x, floorY + hgt * 0.5f, l.pos.z), l.color * 0.8f, 1.0f, true);
        if (ed.selection().kind == EdSelKind::Light && ed.selection().index == static_cast<int>(i))
            queueAlpha(Mat4::scale(l.range, l.range, l.range) * Mat4::translation(l.pos.x, l.pos.y, l.pos.z), l.color, 0.06f, true, true, l.pos);
    }

    // Over a model: thin outlines of the model's own boxes, the ones played on (they are what gets selected and
    // edited). Boxes added in the editor are drawn solid, as in play.
    if (modelView)
        for (const Brush& b : L.brushes)
            if (b.inModel) edgeBox(b.mn, b.mx, {0.30f, 0.85f, 1.0f}, 0.012f);

    // Hover and selection outlines + interactive corner/elevation gizmo handles.
    Vec3 mn, mx;
    if (ed.hover().valid() && !(ed.hover() == ed.selection()) && ed.selectionBounds(ed.hover(), mn, mx))
        edgeBox(mn, mx, {0.95f, 0.95f, 0.95f}, 0.03f);
    if (ed.activeBounds(mn, mx)) {
        edgeBox(mn, mx, {1.0f, 0.85f, 0.1f}, 0.06f);
        if (ed.selection().kind == EdSelKind::Brush) {
            const Brush& b = L.brushes[ed.selection().index];
            if (b.type != BrushType::Box) { // arrow showing which way it climbs
                Vec3 c = (mn + mx) * 0.5f;
                Vec3 d = b.dir == RiseDir::PosZ ? Vec3{0, 0, 1} : b.dir == RiseDir::NegZ ? Vec3{0, 0, -1} : b.dir == RiseDir::PosX ? Vec3{1, 0, 0} : Vec3{-1, 0, 0};
                float len = std::fabs(d.x) > 0 ? mx.x - mn.x : mx.z - mn.z;
                Vec3 p = c + Vec3{0, (mx.y - mn.y) * 0.5f + 0.4f, 0};
                Vec3 sz = std::fabs(d.x) > 0 ? Vec3{len * 0.8f, 0.08f, 0.08f} : Vec3{0.08f, 0.08f, len * 0.8f};
                drawMesh(cube_, Mat4::scale(sz.x, sz.y, sz.z) * Mat4::translation(p.x, p.y, p.z), {1.0f, 0.85f, 0.1f}, 1.0f, true);
                Vec3 tip = p + d * (len * 0.42f);
                drawMesh(sphere_, Mat4::scale(0.18f, 0.18f, 0.18f) * Mat4::translation(tip.x, tip.y, tip.z), {1.0f, 0.85f, 0.1f}, 1.0f, true);
            }
        }
        std::vector<std::pair<EdHandle, Vec3>> handles;
        if (ed.selectionHandles(handles)) {
            for (const auto& [h, hp] : handles) {
                const bool active = h == ed.activeHandle();
                const bool hovered = h == ed.hoverHandle();
                const float dist = std::max(1.0f, length(hp - camPos_));
                const float baseSz = clampf(dist * 0.022f, 0.10f, 0.45f);
                const float s = baseSz * (active ? 1.40f : hovered ? 1.25f : 1.0f);
                if (h == EdHandle::ElevateY) {
                    const float stemH = std::max(0.05f, hp.y - mx.y);
                    const Vec3 stemCol = active ? Vec3{0.8f, 1.0f, 1.0f} : hovered ? Vec3{0.35f, 1.0f, 1.0f} : Vec3{0.22f, 0.92f, 0.62f};
                    drawMesh(cube_, Mat4::scale(baseSz * 0.28f, stemH, baseSz * 0.28f) * Mat4::translation(hp.x, mx.y + stemH * 0.5f, hp.z),
                             stemCol, 1.0f, true);
                    drawMesh(sphere_, Mat4::scale(s * 0.72f, s * 0.72f, s * 0.72f) * Mat4::translation(hp.x, hp.y, hp.z), stemCol, 1.0f, true);
                } else {
                    const int bits = static_cast<int>(h) - static_cast<int>(EdHandle::Corner000);
                    const bool top = (bits & 2) != 0;
                    const Vec3 c = active ? Vec3{0.85f, 1.0f, 1.0f}
                                          : hovered ? Vec3{0.30f, 0.95f, 1.0f}
                                                    : top ? Vec3{1.0f, 0.62f, 0.12f} : Vec3{1.0f, 0.92f, 0.22f};
                    drawMesh(cube_, Mat4::scale(s, s, s) * Mat4::translation(hp.x, hp.y, hp.z), c, 1.0f, true);
                }
            }
        }
    }

    // Active working-plane storey reference grid (visible in Top-Down / 3/4 Wall views or on upper floors).
    if (ed.workY() > 0.01f || ed.camPreset() == EdCamPreset::TopFloor || ed.camPreset() == EdCamPreset::Wall34) {
        const float wy = ed.workY();
        const float major = std::max(2.0f, ed.grid() * 4.0f);
        const Vec3 gridCol = wy > 0.01f ? Vec3{0.22f, 0.85f, 1.0f} : Vec3{0.85f, 0.88f, 0.95f};
        const float a = wy > 0.01f ? 0.24f : 0.11f;
        for (float gx = 0.0f; gx <= L.width + 0.01f; gx += major)
            queueAlpha(Mat4::scale(0.03f, 0.01f, L.depth) * Mat4::translation(gx, wy + 0.012f, L.depth * 0.5f), gridCol, a, true, false,
                       {gx, wy, L.depth * 0.5f});
        for (float gz = 0.0f; gz <= L.depth + 0.01f; gz += major)
            queueAlpha(Mat4::scale(L.width, 0.01f, 0.03f) * Mat4::translation(L.width * 0.5f, wy + 0.012f, gz), gridCol, a, true, false,
                       {L.width * 0.5f, wy, gz});
    }

    // Placement grid on the working plane around the cursor.
    bool brushTool = ed.tool() >= EdTool::Wall && ed.tool() <= EdTool::Rail;
    if (ed.cursorValid() && (brushTool || ed.tool() >= EdTool::SpawnT || ed.dragging())) {
        Vec3 c = ed.cursor();
        float step = std::max(ed.grid(), 0.5f);
        int n = 12;
        float half = step * n;
        float gx = std::round(c.x / step) * step, gz = std::round(c.z / step) * step;
        for (int i = -n; i <= n; ++i) {
            float a = 0.20f * (1.0f - std::fabs(static_cast<float>(i)) / (n + 1));
            queueAlpha(Mat4::scale(half * 2.0f, 0.012f, 0.02f) * Mat4::translation(gx, c.y + 0.015f, gz + i * step), {1, 1, 1}, a, true,
                       false, {gx, c.y, gz + i * step});
            queueAlpha(Mat4::scale(0.02f, 0.012f, half * 2.0f) * Mat4::translation(gx + i * step, c.y + 0.015f, gz), {1, 1, 1}, a, true,
                       false, {gx + i * step, c.y, gz});
        }
        drawMesh(sphere_, Mat4::scale(0.08f, 0.08f, 0.08f) * Mat4::translation(c.x, c.y + 0.05f, c.z), {1.0f, 0.85f, 0.1f}, 1.0f, true);
    }

    // Ghosts of what the current click / drag would build.
    for (const Brush& b : ed.previewBrushes()) {
        Vec3 tint = matSwatch(b.mat);
        for (const MapBox& s : ghostSolids(b)) {
            Vec3 cc{(s.minX + s.maxX) * 0.5f, (s.minY + s.maxY) * 0.5f, (s.minZ + s.maxZ) * 0.5f};
            queueAlpha(Mat4::scale(s.maxX - s.minX, s.maxY - s.minY, s.maxZ - s.minZ) * Mat4::translation(cc.x, cc.y, cc.z),
                       tint * 1.1f, ed.dragging() ? 0.55f : 0.32f, false, false, cc);
        }
        edgeBox(b.mn, b.mx, {1.0f, 1.0f, 1.0f}, 0.025f);
    }
    EdSelKind pk;
    Vec3 pp;
    if (ed.previewPoint(pk, pp)) {
        if (pk == EdSelKind::Site) {
            const float sr = ed.previewSiteRadius() > 0.0f
                                 ? ed.previewSiteRadius()
                                 : (ed.selection().kind == EdSelKind::Site ? L.sites[ed.selection().index].radius : 4.5f);
            const char lbl = ed.selection().kind == EdSelKind::Site ? (ed.selection().index == 0 ? 'A' : 'B') : (ed.tool() == EdTool::SiteB ? 'B' : 'A');
            BombSite s{lbl, pp.x, pp.y, pp.z, sr};
            siteMarker(s, 0.18f);
        } else if (pk == EdSelKind::Sound) {
            queueAlpha(Mat4::scale(0.4f, 0.4f, 0.4f) * Mat4::translation(pp.x, pp.y, pp.z), {0.35f, 0.9f, 0.4f}, 0.6f, true, false, pp);
        } else if (pk == EdSelKind::Light) {
            queueAlpha(Mat4::scale(0.25f, 0.25f, 0.25f) * Mat4::translation(pp.x, pp.y, pp.z), {1.0f, 0.95f, 0.8f}, 0.6f, true, true, pp);
        } else {
            SpawnPoint s{pp.x, pp.y, pp.z, std::round(ed.camYaw / (kPi * 0.25f)) * (kPi * 0.25f)};
            spawnMarker(s, pk == EdSelKind::SpawnT ? tCol : ctCol, 0.45f);
        }
    }
    // Ghost of the prop the Prop tool would place, or of a prop being dragged / resized / elevated.
    MapProp gp;
    if (ed.previewProp(gp)) {
        MapBox c = propCollider(gp);
        Vec3 cc{(c.minX + c.maxX) * 0.5f, (c.minY + c.maxY) * 0.5f, (c.minZ + c.maxZ) * 0.5f};
        Vec3 tint = propSwatch(gp) * 1.15f;
        if (gp.type == PropType::Model) {
            drawPropModelAt(gp.variant, Mat4::scale(gp.scaleX, gp.scaleY, gp.scaleZ) * Mat4::rotationY(gp.yaw) * Mat4::translation(gp.x, gp.y, gp.z), {gp.x, gp.y, gp.z});
        } else if (gp.type == PropType::Drum) {
            float d = prop::kDrumRadius * 2.0f * std::max(gp.scaleX, gp.scaleZ), h = c.maxY - c.minY;
            queueAlphaMesh(cyl_, Mat4::scale(d, d, h) * Mat4::rotationX(kPi * 0.5f) * Mat4::translation(cc.x, cc.y, cc.z), tint, 0.55f, false, cc);
        } else {
            queueAlpha(Mat4::scale(c.maxX - c.minX, c.maxY - c.minY, c.maxZ - c.minZ) * Mat4::translation(cc.x, cc.y, cc.z), tint, 0.5f, false, false, cc);
        }
        edgeBox({c.minX, c.minY, c.minZ}, {c.maxX, c.maxY, c.maxZ}, {1.0f, 1.0f, 1.0f}, 0.02f);
    }
    flushAlpha();

    postProcess(fp.dt);
    beginHud();
    drawEditorUi(fp);
    endHud();
    captureIfRequested();
    presentFrame();
}

void Renderer::drawEditorUi(const FrameParams& fp) {
    const LevelEditor& ed = *fp.editor;
    const LevelData& L = ed.level();
    const float W = float(width_), H = float(height_);
    POINT mouse = fp.mouse;
    auto block = [&](float x, float y, float w, float h) { clickTargets_.push_back({x, y, w, h, {UiAction::EdPanel, 0}}); };
    auto act = [](UiAction::Type t, int p = 0) { return UiAction{t, p}; };
    char buf[160];

    // Labels on spawns and sites in the view.
    float sx, sy;
    for (int i = 0; i < 2; ++i) {
        if (!L.hasSite[i] || !worldToScreen({L.sites[i].x, L.sites[i].y + 3.1f, L.sites[i].z}, sx, sy)) continue;
        textS(i == 0 ? "A" : "B", sx - sc(30), sy - sc(30), sc(60), sc(60), tfLarge_, col(1.0f, 0.4f, 0.3f), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    auto spawnLabels = [&](const std::vector<SpawnPoint>& v, const char* t, D2D1_COLOR_F c) {
        for (size_t i = 0; i < v.size(); ++i) {
            if (!worldToScreen({v[i].x, v[i].y + 2.1f, v[i].z}, sx, sy)) continue;
            std::snprintf(buf, sizeof(buf), "%s%zu", t, i + 1);
            textS(buf, sx - sc(30), sy - sc(12), sc(60), sc(24), tfSmall_, c, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    };
    spawnLabels(L.spawnsT, "A", col(1.0f, 0.8f, 0.3f));
    spawnLabels(L.spawnsCT, "B", col(0.5f, 0.7f, 1.0f));
    for (size_t i = 0; i < L.sounds.size(); ++i) {
        if (!worldToScreen(L.sounds[i].pos + Vec3{0, 0.5f, 0}, sx, sy)) continue;
        textS(ambientLabel(L.sounds[i].kind), sx - sc(50), sy - sc(12), sc(100), sc(24), tfSmall_, col(0.7f, 1.0f, 0.75f),
              DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    for (size_t i = 0; i < L.lights.size(); ++i) {
        if (!worldToScreen(L.lights[i].pos + Vec3{0, 0.45f, 0}, sx, sy)) continue;
        std::snprintf(buf, sizeof(buf), "L%zu", i + 1);
        textS(buf, sx - sc(30), sy - sc(12), sc(60), sc(24), tfSmall_, col(1.0f, 0.95f, 0.7f), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    // Live tooltip / dimension badge when hovering or dragging a Select-tool resize or elevation handle.
    const EdHandle shownH = ed.activeHandle() != EdHandle::None ? ed.activeHandle() : ed.hoverHandle();
    if (shownH != EdHandle::None) {
        Vec3 bmn, bmx;
        if (ed.activeBounds(bmn, bmx)) {
            if (ed.activeHandle() != EdHandle::None) {
                if (shownH == EdHandle::ElevateY)
                    std::snprintf(buf, sizeof(buf), "Y: %.2f m  (top %.2f m)", bmn.y, bmx.y);
                else if (ed.previewSiteRadius() > 0.0f)
                    std::snprintf(buf, sizeof(buf), "Radius: %.2f m", ed.previewSiteRadius());
                else
                    std::snprintf(buf, sizeof(buf), "%.2f x %.2f x %.2f m", bmx.x - bmn.x, bmx.y - bmn.y, bmx.z - bmn.z);
            } else if (shownH == EdHandle::ElevateY) {
                std::snprintf(buf, sizeof(buf), "Drag up/down to raise or lower");
            } else {
                const int bits = static_cast<int>(shownH) - static_cast<int>(EdHandle::Corner000);
                std::snprintf(buf, sizeof(buf), (bits & 2) ? "Drag corner to enlarge & raise/lower" : "Drag corner to enlarge / resize");
            }
            const float bw = sc(250), bh = sc(28);
            const float bx = clampf(float(mouse.x) + sc(16), sc(10), W - bw - sc(10));
            const float by = clampf(float(mouse.y) - sc(34), sc(90), H - bh - sc(40));
            fillRect(bx, by, bw, bh, col(0.05f, 0.08f, 0.11f, 0.90f));
            text(buf, bx, by, bw, bh, tfSmall_, col(0.45f, 0.98f, 1.0f), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    // ---- top bar
    float barH = sc(46);
    fillRect(0, 0, W, barH, kEdPanel);
    block(0, 0, W, barH);
    text("LEVEL EDITOR", sc(14), 0, sc(200), barH, tfMed_, kEdAccent);
    std::string title = ed.renaming() ? ed.renameText() + "_" : L.name + (ed.dirty() ? " *" : "");
    button(sc(200), sc(6), sc(300), barH - sc(12), title.c_str(), act(UiAction::EdRename), mouse, ed.renaming(), true, tfBody_);
    struct TopBtn { const char* label; UiAction::Type t; float w; bool primary; };
    const TopBtn top[] = {{"NEW", UiAction::EdNew, 64, false},   {"OPEN", UiAction::EdOpen, 72, false},
                          {"IMPORT VPK", UiAction::ImportVpk, 114, false},
                          {"SAVE", UiAction::EdSave, 72, false}, {"UNDO", UiAction::EdUndo, 72, false},
                          {"REDO", UiAction::EdRedo, 72, false}, {"VIEW", UiAction::EdModelView, 142, false},
                          {"LIGHTING", UiAction::EdLighting, 174, false},
                          {"TEST PLAY  (F5)", UiAction::EdTest, 162, true},
                          {"EXIT", UiAction::EdExit, 72, false}};
    float tx = W - sc(10);
    for (int i = static_cast<int>(sizeof(top) / sizeof(top[0])) - 1; i >= 0; --i) {
        if (top[i].t == UiAction::EdModelView && L.model.empty()) continue; // only levels drawn from a model have the choice
        tx -= sc(top[i].w);
        const char* lbl = (top[i].t == UiAction::EdExit && ed.exitArmed) ? "DISCARD?" : top[i].label;
        if (top[i].t == UiAction::EdLighting) lbl = ed.bakedPreview ? "LIGHTING: BAKED" : "LIGHTING: FLAT";
        if (top[i].t == UiAction::EdModelView) lbl = ed.showModel ? "VIEW: MODEL" : "VIEW: BOXES";
        bool on = top[i].primary || (top[i].t == UiAction::EdLighting && ed.bakedPreview);
        button(tx, sc(6), sc(top[i].w), barH - sc(12), lbl, act(top[i].t), mouse, on, true, tfBody_);
        tx -= sc(6);
    }

    // ---- second viewport bar: Preset Camera Views + Floor Storey Work-Plane switcher
    float camBarY = barH + sc(2), camBarH = sc(36);
    fillRect(0, camBarY, W, camBarH, col(0.04f, 0.05f, 0.07f, 0.90f));
    block(0, camBarY, W, camBarH);
    text("CAMERA", sc(14), camBarY, sc(80), camBarH, tfSmall_, kEdDim);
    struct CamBtn { const char* label; EdCamPreset p; float w; };
    const CamBtn cams[] = {
        {"3D Free (F1)", EdCamPreset::Free3D, 112},
        {"Top: Floors (F2)", EdCamPreset::TopFloor, 134},
        {"3/4: Walls (F3)", EdCamPreset::Wall34, 126},
        {"Elev N (F4)", EdCamPreset::ElevNorth, 96},
        {"Elev E", EdCamPreset::ElevEast, 72},
        {"Eye 1.6m (F6)", EdCamPreset::EyeLevel, 116},
        {"Focus (F)", EdCamPreset::Focus, 90},
    };
    float cx = sc(92);
    for (const CamBtn& cb : cams) {
        bool active = cb.p != EdCamPreset::Focus && ed.camPreset() == cb.p;
        button(cx, camBarY + sc(4), sc(cb.w), camBarH - sc(8), cb.label, act(UiAction::EdCamPreset, static_cast<int>(cb.p)), mouse, active, true, tfSmall_);
        cx += sc(cb.w) + sc(6);
    }
    // Right side of viewport bar: Floor Storey working plane controls
    float fx = W - sc(312);
    std::snprintf(buf, sizeof(buf), "FLOOR %dF  (%.1fm)", ed.floorLevel(), ed.workY());
    text(buf, fx, camBarY, sc(150), camBarH, tfSmall_, ed.workY() > 0.01f ? col(0.30f, 0.90f, 1.0f) : kEdText);
    button(fx + sc(154), camBarY + sc(4), sc(42), camBarH - sc(8), "-1F", act(UiAction::EdWorkFloor, -1), mouse, false, ed.workY() > 0.01f, tfSmall_);
    button(fx + sc(200), camBarY + sc(4), sc(42), camBarH - sc(8), "+1F", act(UiAction::EdWorkFloor, 1), mouse, false, true, tfSmall_);
    button(fx + sc(246), camBarY + sc(4), sc(56), camBarH - sc(8), "GND", act(UiAction::EdWorkFloor, 0), mouse, ed.workY() <= 0.01f, true, tfSmall_);

    // Live 3D dimension badge when dragging a brush/wall/floor/room or hovering a preview.
    {
        auto previews = ed.previewBrushes();
        if (!previews.empty() && (ed.dragging() || ed.cursorValid())) {
            Vec3 bmn = previews[0].mn, bmx = previews[0].mx;
            for (const Brush& pb : previews) {
                bmn = {std::min(bmn.x, pb.mn.x), std::min(bmn.y, pb.mn.y), std::min(bmn.z, pb.mn.z)};
                bmx = {std::max(bmx.x, pb.mx.x), std::max(bmx.y, pb.mx.y), std::max(bmx.z, pb.mx.z)};
            }
            float dsx, dsy;
            if (worldToScreen({(bmn.x + bmx.x) * 0.5f, bmx.y + 0.35f, (bmn.z + bmx.z) * 0.5f}, dsx, dsy)) {
                std::snprintf(buf, sizeof(buf), "%.2f x %.2f x %.2f m  (Y %.1f)", bmx.x - bmn.x, bmx.z - bmn.z, bmx.y - bmn.y, bmn.y);
                float dw = sc(240), dh = sc(26);
                fillRect(dsx - dw * 0.5f, dsy - dh, dw, dh, col(0.04f, 0.05f, 0.07f, 0.88f));
                text(buf, dsx - dw * 0.5f, dsy - dh, dw, dh, tfSmall_, kEdAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }

    // ---- left: tools and materials
    float lx = sc(10), ly = camBarY + camBarH + sc(8), lw = sc(340);
    static const SurfaceMat mats[] = {SurfaceMat::DevOrange, SurfaceMat::DevGrey,    SurfaceMat::DevFloor,  SurfaceMat::DevDark,
                                      SurfaceMat::DevWhite,  SurfaceMat::DevWood,    SurfaceMat::DevMetal,  SurfaceMat::DevLight,
                                      SurfaceMat::Concrete,  SurfaceMat::Sandstone,  SurfaceMat::WoodCrate, SurfaceMat::MetalDoor,
                                      SurfaceMat::FloorTile, SurfaceMat::DarkTrim,   SurfaceMat::SandGround, SurfaceMat::Asphalt,
                                      SurfaceMat::Sidewalk,  SurfaceMat::Brick,      SurfaceMat::Plaster,   SurfaceMat::Roof,
                                      SurfaceMat::Grass,     SurfaceMat::Gravel,     SurfaceMat::LineWhite, SurfaceMat::LineYellow,
                                      SurfaceMat::Glass};
    const int nMats = static_cast<int>(sizeof(mats) / sizeof(mats[0]));
    const int toolRows = (static_cast<int>(EdTool::Count) + 1) / 2, matRows = (nMats + 2) / 3;
    float leftH = sc(36) + toolRows * sc(32) + sc(40) + matRows * sc(30) + sc(16);
    fillRect(lx, ly, lw, leftH, kEdPanel);
    block(lx, ly, lw, leftH);
    float y = ly + sc(6);
    text("TOOLS", lx + sc(10), y, lw, sc(26), tfSmall_, kEdDim);
    y += sc(28);
    const float toolW = (lw - sc(22)) * 0.5f;
    for (int t = 0; t < static_cast<int>(EdTool::Count); ++t) {
        EdTool tool = static_cast<EdTool>(t);
        const char key = toolKey(tool);
        if (key) std::snprintf(buf, sizeof(buf), "%c %s", key, toolName(tool));
        else std::snprintf(buf, sizeof(buf), "%s", toolName(tool));
        button(lx + sc(8) + (t % 2) * (toolW + sc(6)), y + (t / 2) * sc(32), toolW, sc(28), buf, act(UiAction::EdTool, t), mouse, ed.tool() == tool,
               true, tfSmall_);
    }
    y += toolRows * sc(32) + sc(6);
    text("MATERIAL", lx + sc(10), y, lw, sc(26), tfSmall_, kEdDim);
    y += sc(28);
    float colW = (lw - sc(28)) / 3.0f;
    for (int i = 0; i < nMats; ++i) {
        float bx = lx + sc(8) + (i % 3) * (colW + sc(6));
        float by = y + (i / 3) * sc(30);
        button(bx, by, colW, sc(27), "", act(UiAction::EdMat, static_cast<int>(mats[i])), mouse, ed.material() == mats[i]);
        Vec3 c = matSwatch(mats[i]);
        fillRect(bx + sc(4), by + sc(6), sc(15), sc(15), col(c.x, c.y, c.z));
        text(materialLabel(mats[i]), bx + sc(22), by, colW - sc(23), sc(27), tfSmall_, kEdText);
    }

    // ---- right: selection / level properties (widens automatically for the visual 3D Asset Library)
    propThumbsLoadedThisFrame_ = 0;
    const EdSel curSel = ed.selection();
    const bool assetLibraryWide = (ed.tool() == EdTool::Prop && ed.propType() == PropType::Model) ||
                                  (curSel.kind == EdSelKind::Prop && curSel.index < static_cast<int>(L.props.size()) &&
                                   L.props[curSel.index].type == PropType::Model);
    float rw = assetLibraryWide ? sc(440) : sc(300), rx = W - rw - sc(10), ry = camBarY + camBarH + sc(8);
    float rh = H - ry - sc(42);
    fillRect(rx, ry, rw, rh, kEdPanel);
    block(rx, ry, rw, rh);
    y = ry + sc(8);
    auto header = [&](const std::string& s) {
        text(s, rx + sc(12), y, rw - sc(24), sc(30), tfMed_, kEdAccent);
        y += sc(36);
    };
    auto row = [&](const char* label, const std::string& value, EdProp p) {
        text(label, rx + sc(12), y, sc(90), sc(30), tfBody_, kEdDim);
        text(value, rx + sc(96), y, sc(90), sc(30), tfBody_, kEdText, DWRITE_TEXT_ALIGNMENT_CENTER);
        button(rx + rw - sc(84), y, sc(34), sc(30), "-", act(UiAction::EdProp, static_cast<int>(p) * 2), mouse, false, true, tfBody_);
        button(rx + rw - sc(46), y, sc(34), sc(30), "+", act(UiAction::EdProp, static_cast<int>(p) * 2 + 1), mouse, false, true, tfBody_);
        y += sc(34);
    };
    auto num = [&](float v) {
        std::snprintf(buf, sizeof(buf), "%.2f", v);
        return std::string(buf);
    };
    auto line = [&](const std::string& s, D2D1_COLOR_F c) {
        text(s, rx + sc(12), y, rw - sc(24), sc(26), tfSmall_, c);
        y += sc(24);
    };
    // Props: the three types, and the settings of one (paint, stack height, wall length and courses).
    auto propTypeButtons = [&](PropType cur) {
        float bw = (rw - sc(42)) / 4.0f;
        const PropType types[] = {PropType::Drum, PropType::PalletStack, PropType::Sandbags, PropType::Model};
        for (int i = 0; i < 4; ++i)
            button(rx + sc(12) + i * (bw + sc(6)), y, bw, sc(30), propLabel(types[i]), act(UiAction::EdPropType, static_cast<int>(types[i])), mouse,
                   cur == types[i], true, tfSmall_);
        y += sc(38);
    };
    // Visual 3D Asset Library: + Import 3D Model CTA, category tabs, selected-asset inspector, and 3-column preview grid.
    auto objectBrowser = [&](int chosen, float bottom) {
        const auto& cat = propModels();
        const std::vector<std::string> cats = propModelCategories();
        // Top header bar + primary Import 3D Model button
        {
            const float hdrH = sc(32);
            text("ASSET LIBRARY", rx + sc(12), y, sc(180), hdrH, tfSmall_, kEdAccent);
            const float impW = sc(168);
            const float impX = rx + rw - sc(12) - impW;
            const bool impHov = mouse.x >= impX && mouse.x <= impX + impW && mouse.y >= y && mouse.y <= y + hdrH;
            fillRound(impX, y, impW, hdrH, sc(5), impHov ? col(0.98f, 0.66f, 0.18f, 0.96f) : col(0.88f, 0.54f, 0.14f, 0.88f));
            text("+ IMPORT 3D MODEL", impX, y, impW, hdrH, tfSmall_, col(0.05f, 0.04f, 0.03f, 1.0f), DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({impX, y, impW, hdrH, act(UiAction::EdImportModel, 0)});
            y += hdrH + sc(8);
        }
        if (cat.empty()) {
            line("No assets yet — click + IMPORT 3D MODEL", kEdBad);
            return;
        }
        // Selected asset summary card (name, dimensions, collision mode, triangle count)
        if (chosen >= 0 && chosen < static_cast<int>(cat.size())) {
            const PropModelDef& d = cat[chosen];
            const float cardH = sc(44);
            fillRound(rx + sc(12), y, rw - sc(24), cardH, sc(5), col(1.0f, 1.0f, 1.0f, 0.05f));
            strokeRound(rx + sc(12.5f), y + 0.5f, rw - sc(25), cardH - 1.0f, sc(5), col(0.95f, 0.65f, 0.18f, 0.40f));
            text(d.label, rx + sc(20), y + sc(4), rw - sc(120), sc(18), tfSmall_, kEdText);
            const char* colTag = !d.solid ? "Walk-through" : (d.pole ? "Cylinder" : "Solid Box");
            std::snprintf(buf, sizeof(buf), "%.1f x %.1f x %.1f m  \xC2\xB7  %s  \xC2\xB7  %d tris",
                          d.hi.x - d.lo.x, d.hi.z - d.lo.z, d.hi.y - d.lo.y, colTag, d.tris);
            text(buf, rx + sc(20), y + sc(22), rw - sc(40), sc(18), tfSmall_, kEdDim);
            y += cardH + sc(8);
        }
        // Category filter pills (4 per row in the wider library)
        const int catCols = 4;
        const float tw = (rw - sc(24) - sc(5) * (catCols - 1)) / static_cast<float>(catCols);
        for (size_t i = 0; i < cats.size(); ++i) {
            const float bx = rx + sc(12) + (i % catCols) * (tw + sc(5));
            button(bx, y, tw, sc(24), cats[i].c_str(), act(UiAction::EdObjCat, static_cast<int>(i)), mouse,
                   ed.objectCategory() == static_cast<int>(i), true, tfSmall_);
            if (static_cast<int>(i % catCols) == catCols - 1 || i + 1 == cats.size()) y += sc(28);
        }
        y += sc(6);
        std::vector<int> items;
        const std::string want = cats[std::clamp(ed.objectCategory(), 0, static_cast<int>(cats.size()) - 1)];
        for (size_t i = 0; i < cat.size(); ++i)
            if (cat[i].category == want) items.push_back(static_cast<int>(i));

        // 3-column Visual 3D Preview Card Grid
        const int gridCols = 3;
        const float gridGap = sc(8);
        const float cardW = (rw - sc(24) - gridGap * (gridCols - 1)) / static_cast<float>(gridCols);
        const float thumbH = cardW * 0.78f;
        const float cardH = thumbH + sc(34);
        const float availH = std::max(cardH, bottom - y - sc(38));
        const int gridRows = std::max(1, static_cast<int>(availH / (cardH + gridGap)));
        const int perPage = gridCols * gridRows;
        const int pages = std::max(1, (static_cast<int>(items.size()) + perPage - 1) / perPage);
        const int page = std::min(ed.objectPage(), pages - 1);

        for (int idx = 0; idx < perPage; ++idx) {
            const int k = page * perPage + idx;
            if (k >= static_cast<int>(items.size())) break;
            const int catIdx = items[k];
            const PropModelDef& d = cat[catIdx];
            const int gc = idx % gridCols;
            const int gr = idx / gridCols;
            const float cx = rx + sc(12) + gc * (cardW + gridGap);
            const float cy = y + gr * (cardH + gridGap);
            const bool active = (catIdx == chosen);
            const bool hov = mouse.x >= cx && mouse.x <= cx + cardW && mouse.y >= cy && mouse.y <= cy + cardH;

            fillRound(cx, cy, cardW, cardH, sc(6),
                      active ? col(0.18f, 0.14f, 0.08f, 0.96f) : (hov ? col(0.14f, 0.16f, 0.19f, 0.94f) : col(0.08f, 0.09f, 0.11f, 0.92f)));
            // 3D studio thumbnail preview
            const float tx = cx + sc(4), ty = cy + sc(4), tW = cardW - sc(8), tH = thumbH - sc(4);
            fillRound(tx, ty, tW, tH, sc(4), col(0.06f, 0.07f, 0.09f, 1.0f));
            if (ID2D1Bitmap* bmp = propThumb(d.key)) {
                drawPicture(bmp, tx, ty, tW, tH, false);
            } else {
                text("3D", tx, ty, tW, tH, tfMed_, col(0.45f, 0.48f, 0.52f, 0.55f), DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            // Height badge in top-right corner of preview
            std::snprintf(buf, sizeof(buf), "%.1fm", d.hi.y - d.lo.y);
            fillRound(tx + tW - sc(38), ty + sc(3), sc(35), sc(15), sc(3), col(0.02f, 0.02f, 0.03f, 0.72f));
            text(buf, tx + tW - sc(38), ty + sc(3), sc(35), sc(15), tfSmall_, col(0.84f, 0.86f, 0.88f, 0.85f),
                 DWRITE_TEXT_ALIGNMENT_CENTER);

            // Card label (clipped cleanly to card bounds so long names never overlap adjacent cards)
            d2dRt_->PushAxisAlignedClip(D2D1::RectF(cx + sc(3), cy + thumbH + sc(2), cx + cardW - sc(3), cy + cardH - sc(2)),
                                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            text(d.label, cx + sc(5), cy + thumbH + sc(4), cardW - sc(10), sc(26), tfSmall_,
                 active ? kEdAccent : (hov ? col(1, 1, 1, 1) : kEdText), DWRITE_TEXT_ALIGNMENT_CENTER);
            d2dRt_->PopAxisAlignedClip();
            strokeRound(cx + 0.5f, cy + 0.5f, cardW - 1.0f, cardH - 1.0f, sc(6),
                        active ? kEdAccent : (hov ? col(1, 1, 1, 0.28f) : col(1, 1, 1, 0.09f)), active ? sc(1.6f) : 1.0f);
            clickTargets_.push_back({cx, cy, cardW, cardH, act(UiAction::EdObjPick, catIdx)});
        }
        y += gridRows * (cardH + gridGap) + sc(2);

        // Footer pagination bar
        std::snprintf(buf, sizeof(buf), "%s (%zu)  \xC2\xB7  Page %d / %d", want.c_str(), items.size(), page + 1, pages);
        text(buf, rx + sc(12), y, rw - sc(110), sc(28), tfSmall_, kEdDim);
        if (pages > 1) {
            button(rx + rw - sc(84), y, sc(34), sc(28), "<", act(UiAction::EdObjPage, -1), mouse, false, page > 0, tfBody_);
            button(rx + rw - sc(46), y, sc(34), sc(28), ">", act(UiAction::EdObjPage, 1), mouse, false, page + 1 < pages, tfBody_);
        }
        y += sc(32);
    };
    auto cycleRow = [&](const char* label, const std::string& value, EdProp p, const Vec3* swatch) {
        text(label, rx + sc(12), y, sc(90), sc(30), tfBody_, kEdDim);
        float vx = rx + sc(96);
        if (swatch) {
            fillRect(vx + sc(2), y + sc(7), sc(16), sc(16), col(swatch->x, swatch->y, swatch->z));
            vx += sc(18);
        }
        text(value, vx, y, sc(90), sc(30), tfBody_, kEdText, DWRITE_TEXT_ALIGNMENT_CENTER);
        button(rx + rw - sc(84), y, sc(34), sc(30), "<", act(UiAction::EdProp, static_cast<int>(p) * 2), mouse, false, true, tfBody_);
        button(rx + rw - sc(46), y, sc(34), sc(30), ">", act(UiAction::EdProp, static_cast<int>(p) * 2 + 1), mouse, false, true, tfBody_);
        y += sc(34);
    };
    auto propRows = [&](const MapProp& p) {
        if (p.type == PropType::Drum) {
            Vec3 sw = propSwatch(p);
            cycleRow("Paint", drumPaintLabel(p.variant), EdProp::PropVariant, &sw);
        } else if (p.type == PropType::PalletStack) {
            row("Stack", std::to_string(p.count), EdProp::PropCount);
            cycleRow("Wood", palletWeatherLabel(p.variant), EdProp::PropVariant, nullptr);
            std::snprintf(buf, sizeof(buf), "%.2f m high", p.count * prop::kPalletHeight);
            line(buf, kEdDim);
        } else {
            std::snprintf(buf, sizeof(buf), "%.1f m", p.length);
            row("Length", buf, EdProp::PropLength);
            row("Courses", std::to_string(p.count), EdProp::PropCount);
            float h = p.count * prop::kBagCourse;
            std::snprintf(buf, sizeof(buf), "%.2f m high%s", h, h > 0.9f && h < 1.3f ? " - crouch cover" : h >= 1.3f ? " - full cover" : "");
            line(buf, kEdDim);
        }
    };
    EdSel sel = ed.selection();
    if (sel.kind == EdSelKind::Prop) {
        const MapProp& p = L.props[sel.index];
        const PropModelDef* md = propModelOf(p);
        header(md ? md->label : p.type == PropType::Drum ? "Drum" : p.type == PropType::PalletStack ? "Pallet stack" : p.type == PropType::Door ? "Door" : "Sandbag wall");
        propTypeButtons(p.type);
        row("X", num(p.x), EdProp::PosX);
        row("Y (base)", num(p.y), EdProp::PosY);
        row("Z", num(p.z), EdProp::PosZ);
        if (std::fabs(p.scaleX - p.scaleY) < 0.02f && std::fabs(p.scaleX - p.scaleZ) < 0.02f)
            std::snprintf(buf, sizeof(buf), "%.2fx", p.scaleX);
        else
            std::snprintf(buf, sizeof(buf), "%.1f/%.1f/%.1f", p.scaleX, p.scaleY, p.scaleZ);
        row("Scale", buf, EdProp::PropScale);
        if (md) {
            static const char* kFacing[4] = {"north (+Z)", "east (+X)", "south (-Z)", "west (-X)"};
            std::snprintf(buf, sizeof(buf), "Faces %s  (R turns it)", kFacing[static_cast<int>(std::lround(p.yaw / (kPi * 0.5f))) & 3]);
            line(buf, kEdText);
            objectBrowser(p.variant, ry + rh - sc(60));
        } else if (p.type == PropType::Door) {
            std::snprintf(buf, sizeof(buf), "%.2f m wide, %.2f m high", p.length * p.scaleX, (p.count / 100.0f) * p.scaleY);
            line(buf, kEdDim);
            line("Opens by itself when someone comes near", kEdDim);
        } else {
            propRows(p);
        }
        if (p.type != PropType::Drum && p.type != PropType::Door && !md) line(std::fabs(std::sin(p.yaw)) > 0.7071f ? "Runs along Z  (R turns it)" : "Runs along X  (R turns it)", kEdText);
        y += sc(6);
    } else if (sel.kind == EdSelKind::Brush) {
        const Brush& b = L.brushes[sel.index];
        const char* type = b.type == BrushType::Stairs ? "Stairs" : b.type == BrushType::Ramp ? "Ramp" : b.type == BrushType::Cylinder ? "Pillar" : "Box";
        header(type);
        if (b.type == BrushType::Box) {
            float bw = (rw - sc(36)) / 3.0f;
            button(rx + sc(12), y, bw, sc(30), "Wall", act(UiAction::EdKind, 0), mouse, b.kind == BoxKind::Wall, true, tfSmall_);
            button(rx + sc(18) + bw, y, bw, sc(30), "Cover", act(UiAction::EdKind, 1), mouse, b.kind == BoxKind::Crate, true, tfSmall_);
            button(rx + sc(24) + 2 * bw, y, bw, sc(30), "Floor", act(UiAction::EdKind, 2), mouse, b.kind == BoxKind::Platform, true, tfSmall_);
            y += sc(38);
        }
        row("X", num(b.mn.x), EdProp::PosX);
        row("Y (base)", num(b.mn.y), EdProp::PosY);
        row("Z", num(b.mn.z), EdProp::PosZ);
        row("Width", num(b.mx.x - b.mn.x), EdProp::SizeX);
        const bool flatTop = b.type == BrushType::Box || b.type == BrushType::Cylinder;
        row(flatTop ? "Height" : "Rise", num(b.mx.y - b.mn.y), EdProp::SizeY);
        row("Depth", num(b.mx.z - b.mn.z), EdProp::SizeZ);
        if (!flatTop) {
            const char* d = b.dir == RiseDir::PosZ ? "+Z" : b.dir == RiseDir::NegZ ? "-Z" : b.dir == RiseDir::PosX ? "+X" : "-X";
            std::snprintf(buf, sizeof(buf), "Climbs toward %s  (R rotates)", d);
            line(buf, kEdText);
        }
        std::snprintf(buf, sizeof(buf), "Material: %s", materialLabel(b.mat));
        line(buf, kEdText);
        if (b.group > 0) line("Part of a group: Shift+drag moves it all", kEdDim);
        y += sc(6);
    } else if (sel.kind == EdSelKind::SpawnT || sel.kind == EdSelKind::SpawnCT) {
        const SpawnPoint& s = (sel.kind == EdSelKind::SpawnT ? L.spawnsT : L.spawnsCT)[sel.index];
        std::snprintf(buf, sizeof(buf), "%s spawn %d", sel.kind == EdSelKind::SpawnT ? "Team A" : "Team B", sel.index + 1);
        header(buf);
        row("X", num(s.x), EdProp::PosX);
        row("Y", num(s.y), EdProp::PosY);
        row("Z", num(s.z), EdProp::PosZ);
        std::snprintf(buf, sizeof(buf), "%.0f deg", s.yaw * 180.0f / kPi);
        row("Facing", buf, EdProp::Yaw);
    } else if (sel.kind == EdSelKind::Sound) {
        const MapSound& s = L.sounds[sel.index];
        std::snprintf(buf, sizeof(buf), "Sound %d", sel.index + 1);
        header(buf);
        cycleRow("Sound", ambientLabel(s.kind), EdProp::SoundKind, nullptr);
        row("X", num(s.pos.x), EdProp::PosX);
        row("Y", num(s.pos.y), EdProp::PosY);
        row("Z", num(s.pos.z), EdProp::PosZ);
        row("Reach", num(s.radius), EdProp::Radius);
        row("Volume", num(s.volume), EdProp::Intensity);
        line("Trees (birds) and street lamps (hum) make their own", kEdDim);
    } else if (sel.kind == EdSelKind::Light) {
        const MapLight& l = L.lights[sel.index];
        std::snprintf(buf, sizeof(buf), "Light %d", sel.index + 1);
        header(buf);
        row("X", num(l.pos.x), EdProp::PosX);
        row("Y", num(l.pos.y), EdProp::PosY);
        row("Z", num(l.pos.z), EdProp::PosZ);
        row("Brightness", num(l.intensity), EdProp::Intensity);
        row("Reach", num(l.range), EdProp::Range);
        text("Colour", rx + sc(12), y, sc(90), sc(30), tfBody_, kEdDim);
        fillRect(rx + sc(110), y + sc(5), sc(60), sc(20), col(l.color.x, l.color.y, l.color.z));
        button(rx + rw - sc(84), y, sc(34), sc(30), "<", act(UiAction::EdProp, static_cast<int>(EdProp::LightColor) * 2), mouse, false, true, tfBody_);
        button(rx + rw - sc(46), y, sc(34), sc(30), ">", act(UiAction::EdProp, static_cast<int>(EdProp::LightColor) * 2 + 1), mouse, false, true, tfBody_);
        y += sc(38);
        if (!ed.bakedPreview) line("Turn on LIGHTING: BAKED to see it", kEdDim);
    } else if (sel.kind == EdSelKind::Site) {
        const BombSite& s = L.sites[sel.index];
        header(sel.index == 0 ? "Bombsite A" : "Bombsite B");
        row("X", num(s.x), EdProp::PosX);
        row("Y", num(s.y), EdProp::PosY);
        row("Z", num(s.z), EdProp::PosZ);
        row("Radius", num(s.radius), EdProp::Radius);
    } else {
        header("Level");
        row("Width", num(L.width), EdProp::LevelW);
        row("Depth", num(L.depth), EdProp::LevelD);
        text("Ground", rx + sc(12), y, sc(90), sc(30), tfBody_, kEdDim);
        text(materialLabel(L.ground), rx + sc(96), y, sc(90), sc(30), tfBody_, kEdText, DWRITE_TEXT_ALIGNMENT_CENTER);
        button(rx + rw - sc(84), y, sc(72), sc(30), "Change", act(UiAction::EdGround), mouse, false, true, tfSmall_);
        y += sc(40);
        std::snprintf(buf, sizeof(buf), "%zu brushes, %zu props", L.brushes.size(), L.props.size());
        line(buf, kEdText);
        std::snprintf(buf, sizeof(buf), "Team A spawns: %zu", L.spawnsT.size());
        line(buf, kEdText);
        std::snprintf(buf, sizeof(buf), "Team B spawns: %zu   Sites: %s%s", L.spawnsCT.size(), L.hasSite[0] ? "A " : "",
                      L.hasSite[1] ? "B" : "");
        line(buf, kEdText);
        std::vector<std::string> issues = ed.issues();
        if (issues.empty()) line("Ready to play: press TEST PLAY", kEdGood);
        for (const std::string& s : issues) line("- " + s, kEdBad);
        y += sc(8);
    }
    if (sel.valid()) {
        float bw = (rw - sc(36)) / 3.0f;
        button(rx + sc(12), y, bw, sc(32), "Rotate", act(UiAction::EdRotate), mouse, false, sel.kind != EdSelKind::Site, tfSmall_);
        button(rx + sc(18) + bw, y, bw, sc(32), "Duplicate", act(UiAction::EdDuplicate), mouse, false, sel.kind != EdSelKind::Site, tfSmall_);
        button(rx + sc(24) + 2 * bw, y, bw, sc(32), "Delete", act(UiAction::EdDelete), mouse, false, true, tfSmall_);
        y += sc(44);
    }
    // Tool settings.
    text("TOOL", rx + sc(12), y, rw, sc(26), tfSmall_, kEdDim);
    y += sc(26);
    std::snprintf(buf, sizeof(buf), "%.3g m", ed.grid());
    text("Grid", rx + sc(12), y, sc(90), sc(30), tfBody_, kEdDim);
    text(buf, rx + sc(96), y, sc(90), sc(30), tfBody_, kEdText, DWRITE_TEXT_ALIGNMENT_CENTER);
    button(rx + rw - sc(84), y, sc(34), sc(30), "-", act(UiAction::EdGrid, -1), mouse, false, true, tfBody_);
    button(rx + rw - sc(46), y, sc(34), sc(30), "+", act(UiAction::EdGrid, 1), mouse, false, true, tfBody_);
    y += sc(34);
    if ((ed.tool() >= EdTool::Wall && ed.tool() <= EdTool::Room) || ed.tool() == EdTool::Cylinder || ed.tool() == EdTool::Tunnel) {
        const char* lbl = ed.tool() == EdTool::Floor ? "Thickness" : (ed.tool() == EdTool::Stairs || ed.tool() == EdTool::Ramp) ? "Rise" : "Height";
        row(lbl, num(ed.toolHeight()), EdProp::ToolHeight);
        if (ed.tool() == EdTool::Wall || ed.tool() == EdTool::Box) {
            float pw = (rw - sc(42)) / 4.0f;
            static const struct { const char* lbl; int cm; } kH[4] = {{"1.1m", 110}, {"1.5m", 150}, {"3.5m", 350}, {"5.0m", 500}};
            for (int i = 0; i < 4; ++i)
                button(rx + sc(12) + i * (pw + sc(6)), y, pw, sc(26), kH[i].lbl, act(UiAction::EdHeightPreset, kH[i].cm), mouse,
                       std::fabs(ed.toolHeight() - kH[i].cm / 100.0f) < 0.05f, true, tfSmall_);
            y += sc(32);
        }
        if (ed.tool() == EdTool::Wall) {
            text("Thick", rx + sc(12), y, sc(60), sc(26), tfSmall_, kEdDim);
            float tw = (rw - sc(90)) / 3.0f;
            static const struct { const char* lbl; int cm; } kT[3] = {{"0.25m", 25}, {"0.50m", 50}, {"1.0m", 100}};
            for (int i = 0; i < 3; ++i)
                button(rx + sc(72) + i * (tw + sc(6)), y, tw, sc(26), kT[i].lbl, act(UiAction::EdWallThick, kT[i].cm), mouse,
                       std::fabs(ed.wallThickness() - kT[i].cm / 100.0f) < 0.05f, true, tfSmall_);
            y += sc(32);
        }
    }
    bool browsing = false;
    if (ed.tool() == EdTool::Prop && !(sel.kind == EdSelKind::Prop && L.props[sel.index].type == PropType::Model)) {
        propTypeButtons(ed.propType());
        if (ed.propType() == PropType::Model) {
            objectBrowser(ed.propTemplate().variant, ry + rh - sc(10));
            browsing = true;
        } else if (sel.kind == EdSelKind::Prop) {
            line("Applies to the next prop too", kEdDim);
        } else {
            propRows(ed.propTemplate());
        }
    }
    y += sc(4);
    if (!browsing && sel.kind != EdSelKind::Prop) {
    line("F1 3D | F2 Top | F3 3/4 | F4 Elev | F6 Eye", kEdDim);
    line("Right-drag: look    WASD: fly / pan", kEdDim);
    line("Q / E: down / up    PgUp/Dn: floor", kEdDim);
    line("Wheel: zoom    F: focus    [ ]: grid", kEdDim);
    line("Ctrl+Z/Y: undo/redo  Ctrl+S: save", kEdDim);
    }

    // ---- bottom status bar
    float sbH = sc(32);
    fillRect(0, H - sbH, W, sbH, kEdPanel);
    block(0, H - sbH, W, sbH);
    text(toolHint(ed.tool()), sc(14), H - sbH, W - sc(360), sbH, tfSmall_, kEdText);
    if (ed.cursorValid()) {
        Vec3 c = ed.cursor();
        std::snprintf(buf, sizeof(buf), "x %.2f   y %.2f   z %.2f", c.x, c.y, c.z);
        text(buf, W - sc(330), H - sbH, sc(320), sbH, tfSmall_, kEdDim, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
    if (!ed.status().empty() && ed.statusAge() < 4.0f) {
        float a = clampf(4.0f - ed.statusAge(), 0.0f, 1.0f);
        float w = std::min(W - sc(500), textWidth(ed.status(), tfBody_) + sc(40));
        float bx = (W - w) * 0.5f, by = H - sbH - sc(48);
        fillRect(bx, by, w, sc(38), col(0.05f, 0.06f, 0.07f, 0.85f * a));
        text(ed.status(), bx, by, w, sc(38), tfBody_, col(1, 1, 1, a), DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // ---- open dialog
    if (ed.openDialog) {
        fillRect(0, 0, W, H, col(0, 0, 0, 0.55f));
        block(0, 0, W, H);
        float pw = sc(520);
        float ph = sc(110) + std::min<size_t>(ed.openList.size(), 12) * sc(46);
        float px = (W - pw) * 0.5f, py = (H - ph) * 0.5f;
        fillRect(px, py, pw, ph, col(0.07f, 0.08f, 0.10f, 0.97f));
        text("OPEN LEVEL", px, py + sc(10), pw, sc(40), tfMed_, kEdAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
        float yy = py + sc(58);
        for (size_t i = 0; i < ed.openList.size() && i < 12; ++i) {
            const LevelEntry& e = ed.openList[i];
            std::string lbl = e.path.empty() ? e.name + "  (built-in, opens a copy)" : e.name;
            button(px + sc(20), yy, pw - sc(40), sc(40), lbl.c_str(), act(UiAction::EdOpenPick, static_cast<int>(i)), mouse, false, true, tfBody_);
            yy += sc(46);
        }
        button(px + pw * 0.5f - sc(80), yy + sc(4), sc(160), sc(38), "CANCEL", act(UiAction::EdOpenCancel), mouse, false, true, tfBody_);
    }

    // ---- new map dialog
    if (ed.newDialog) {
        fillRect(0, 0, W, H, col(0, 0, 0, 0.55f));
        block(0, 0, W, H);
        const float pw = sc(620), ph = sc(430);
        const float px = (W - pw) * 0.5f, py = (H - ph) * 0.5f;
        fillRect(px, py, pw, ph, col(0.07f, 0.08f, 0.10f, 0.97f));
        text("NEW MAP", px, py + sc(10), pw, sc(40), tfMed_, kEdAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
        float yy = py + sc(62);
        const float bx = px + sc(24), bwAll = pw - sc(48);
        auto choices = [&](const char* label, const char* const* names, int n, int first, int current, UiAction::Type t) {
            text(label, bx, yy, bwAll, sc(26), tfSmall_, kEdDim);
            yy += sc(28);
            const float bw = (bwAll - sc(10) * (n - 1)) / n;
            for (int k = 0; k < n; ++k)
                button(bx + k * (bw + sc(10)), yy, bw, sc(44), names[k], act(t, first + k), mouse, current == first + k, true, tfBody_);
            yy += sc(58);
        };
        static const char* kSize[3] = {"SMALL  64 m", "MEDIUM  112 m", "LARGE  176 m"};
        static const char* kStoreys[2] = {"1 STOREY", "2 STOREYS"};
        static const char* kKind[2] = {"TOWN", "EMPTY GROUND"};
        choices("SIZE", kSize, 3, 0, ed.newSize, UiAction::EdNewSize);
        choices("START WITH", kKind, 2, 0, ed.newKind, UiAction::EdNewKind);
        if (ed.newKind == 0) {
            choices("BUILDINGS YOU CAN ENTER", kStoreys, 2, 1, ed.newStoreys, UiAction::EdNewStoreys);
            text("Roads, sidewalks, street lamps, parked cars, shops, townhouses, a park and both teams' spawns.", bx, yy - sc(10),
                 bwAll, sc(24), tfSmall_, kEdDim);
        } else {
            text("Grass with both teams' spawns and both sites: build everything yourself.", bx, yy, bwAll, sc(24), tfSmall_, kEdDim);
            yy += sc(86);
        }
        const float by = py + ph - sc(62);
        button(px + pw * 0.5f - sc(176), by, sc(170), sc(44), "CREATE", act(UiAction::EdNewCreate), mouse, true, true, tfBody_);
        button(px + pw * 0.5f + sc(6), by, sc(170), sc(44), "CANCEL", act(UiAction::EdNewCancel), mouse, false, true, tfBody_);
    }
}

} // namespace us
