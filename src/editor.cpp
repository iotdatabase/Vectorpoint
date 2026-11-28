#include "editor.h"
#include "props.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>

namespace us {

namespace {
constexpr float kPropWallGap = 0.06f; // props stand this far off walls, clear of the frames and base course the dressing adds
constexpr float kPropGap = 0.04f;     // and this far from each other
} // namespace

const char* toolName(EdTool t) {
    switch (t) {
    case EdTool::Select: return "Select";
    case EdTool::Wall: return "Wall";
    case EdTool::Box: return "Box";
    case EdTool::Floor: return "Floor";
    case EdTool::Stairs: return "Stairs";
    case EdTool::Ramp: return "Ramp";
    case EdTool::Room: return "Room";
    case EdTool::Cylinder: return "Pillar";
    case EdTool::Tunnel: return "Tunnel";
    case EdTool::Road: return "Road";
    case EdTool::Rail: return "Rail line";
    case EdTool::Door: return "Door";
    case EdTool::Window: return "Window";
    case EdTool::SpawnT: return "Team A spawn";
    case EdTool::SpawnCT: return "Team B spawn";
    case EdTool::SiteA: return "Site A";
    case EdTool::SiteB: return "Site B";
    case EdTool::Light: return "Light";
    case EdTool::Sound: return "Sound";
    case EdTool::Prop: return "Props";
    default: return "";
    }
}

const char* camPresetName(EdCamPreset p) {
    switch (p) {
    case EdCamPreset::Free3D: return "3D Free";
    case EdCamPreset::TopFloor: return "Top: Floors";
    case EdCamPreset::Wall34: return "3/4: Walls";
    case EdCamPreset::ElevNorth: return "Elev N";
    case EdCamPreset::ElevEast: return "Elev E";
    case EdCamPreset::EyeLevel: return "Eye 1.6m";
    case EdCamPreset::Focus: return "Focus";
    default: return "";
    }
}

char toolKey(EdTool t) {
    switch (t) {
    case EdTool::Select: return '1';
    case EdTool::Wall: return '2';
    case EdTool::Box: return '3';
    case EdTool::Floor: return '4';
    case EdTool::Stairs: return '5';
    case EdTool::Ramp: return '6';
    case EdTool::Room: return '7';
    case EdTool::SpawnT: return '8';
    case EdTool::SpawnCT: return '9';
    case EdTool::Prop: return '0';
    default: return 0;
    }
}

const char* toolHint(EdTool t) {
    switch (t) {
    case EdTool::Select:
        return "Click to select, drag body to move (Shift: whole room)  |  Drag corners to resize/raise, green handle to raise/lower  |  "
               "R rotate  |  Ctrl+D duplicate  |  Del delete  |  Esc deselect";
    case EdTool::Wall: return "Drag along the floor to draw a wall, or click for a 4 m wall  |  height = Tool height";
    case EdTool::Box: return "Drag a footprint or click for a box  |  boxes are cover players can jump onto";
    case EdTool::Floor: return "Drag a floor / platform slab  |  click a top surface to build on it (upper floors, ledges)";
    case EdTool::Stairs: return "Drag in the direction to climb, or click for stairs going away from you  |  rise = Tool height";
    case EdTool::Ramp: return "Drag in the direction to climb, or click for a ramp going away from you  |  rise = Tool height";
    case EdTool::Room: return "Drag a room: four walls, a doorway on the side facing you, and a ceiling";
    case EdTool::Cylinder: return "Drag a round pillar's footprint, or click for a 0.8 m pillar  |  height = Tool height";
    case EdTool::Tunnel: return "Drag along the floor: two walls and a roof 4 m apart, lit inside  |  height = Tool height (inside)";
    case EdTool::Road: return "Drag along the floor: a two-lane road with lane lines and raised sidewalks on both sides";
    case EdTool::Rail: return "Drag along the floor: a gravel rail bed with track on it (put train cars on it with Props > Objects)";
    case EdTool::Door: return "Click a wall to cut a doorway with a door that swings open when someone comes near";
    case EdTool::Window: return "Click a wall to cut a window opening (1.2 x 1.2 m, sill at 1 m)";
    case EdTool::SpawnT:
    case EdTool::SpawnCT: return "Click to place a spawn facing your view direction  |  five per team is ideal";
    case EdTool::SiteA:
    case EdTool::SiteB: return "Click to place the bombsite centre (plant zone 4.5 m radius)";
    case EdTool::Sound:
        return "Click to place an ambient sound (traffic, birds, wind, train, lamp hum)  |  set the sound, reach and volume in the panel";
    case EdTool::Light:
        return "Click to place a light 2.4 m above the surface  |  set colour, brightness and reach in the panel  |  "
               "light panels (material) light themselves";
    case EdTool::Prop:
        return "Click the floor to place a prop, or a wall to stand it flush against it  |  R turns it  |  "
               "pick Drum / Pallets / Sandbags or Objects (buildings, cars, trees, street furniture, rail) in the panel";
    default: return "";
    }
}

LevelEditor::LevelEditor() {
    propTpl_[0].type = PropType::Drum;
    propTpl_[1].type = PropType::PalletStack;
    propTpl_[1].count = 4;
    propTpl_[1].variant = 1;
    propTpl_[2].type = PropType::Sandbags;
    propTpl_[2].length = 2.4f;
    propTpl_[2].count = 9; // 1.07 m: cover when crouched, see over it standing
    propTpl_[3].type = PropType::Model;
    propTpl_[3].variant = 0;
    seedCounter_ = static_cast<uint32_t>(GetTickCount()) | 1u;
    setLevel(makeStarterLevel(), "");
}

// ---------------------------------------------------------------------------------------------
// Level management
// ---------------------------------------------------------------------------------------------

void LevelEditor::setLevel(const LevelData& level, const std::string& path) {
    level_ = level;
    path_ = path;
    dirty_ = false;
    worldDirty = true;
    undo_.clear();
    redo_.clear();
    sel_ = hover_ = EdSel{};
    hoverHandle_ = activeHandle_ = EdHandle::None;
    drag_ = Drag::None;
    exitArmed = false;
    nextGroup_ = 1;
    for (const Brush& b : level_.brushes) nextGroup_ = std::max(nextGroup_, b.group + 1);
    // Props saved without a look of their own keep the one their place in the list gives them.
    for (size_t i = 0; i < level_.props.size(); ++i)
        if (level_.props[i].seed == 0) level_.props[i].seed = static_cast<uint32_t>(i + 1);
    float span = std::max(level_.width, level_.depth);
    camPos = {level_.width * 0.5f, std::max(10.0f, span * 0.42f), -span * 0.12f};
    camYaw = 0.0f;
    camPitch = -0.62f;
    camPreset_ = EdCamPreset::Free3D;
    camGliding_ = false;
    workY_ = 0.0f;
}

void LevelEditor::newLevel() {
    setLevel(makeStarterLevel(), "");
    flash("New level: a starter room with spawns and both bombsites, ready to play and extend");
}

void LevelEditor::showNewDialog() {
    openDialog = false;
    newDialog = true;
}

void LevelEditor::createNewLevel() {
    static const char* kSizes[3] = {"small (64 m)", "medium (112 m)", "large (176 m)"};
    newDialog = false;
    const int size = std::clamp(newSize, 0, 2);
    if (newKind == 0) {
        setLevel(makeTownLevel(size, newStoreys, static_cast<uint32_t>(GetTickCount())), "");
        flash(std::string("New ") + kSizes[size] + " town with " + (newStoreys > 1 ? "two-storey" : "one-storey") +
              " buildings: rename it, then build on it");
    } else {
        setLevel(makeEmptyLevel(size), "");
        flash(std::string("New ") + kSizes[size] + " empty map with spawns and sites");
    }
}

void LevelEditor::openLevel(const LevelEntry& e) {
    openDialog = false;
    if (e.path.empty()) {
        LevelData d = levelFromGameMap(makeDustyardMap());
        d.name = "vp_dustyard_copy";
        setLevel(d, "");
        flash("Opened a copy of vp_dustyard (saves as a new level)");
        return;
    }
    LevelData d;
    std::string err;
    if (!loadLevelFile(e.path, d, &err)) {
        flash("Could not open: " + err);
        return;
    }
    setLevel(d, e.path);
    flash("Opened " + e.path);
}

bool LevelEditor::save() {
    std::string want = levelPathForName(level_.name);
    if (path_.empty() || path_ != want) path_ = want;
    std::string err;
    if (!saveLevelFile(path_, level_, &err)) {
        flash("Save failed: " + err);
        return false;
    }
    dirty_ = false;
    exitArmed = false;
    flash("Saved " + path_);
    return true;
}

void LevelEditor::showOpenDialog() {
    openList = listLevels();
    openDialog = true;
}

void LevelEditor::flash(const std::string& msg) {
    status_ = msg;
    statusAge_ = 0.0f;
}

void LevelEditor::pushUndo() {
    undo_.push_back(level_);
    if (undo_.size() > 120) undo_.erase(undo_.begin());
    redo_.clear();
}

void LevelEditor::modified() {
    dirty_ = true;
    worldDirty = true;
    exitArmed = false;
    auto valid = [&](const EdSel& s) {
        switch (s.kind) {
        case EdSelKind::Brush: return s.index < static_cast<int>(level_.brushes.size());
        case EdSelKind::SpawnT: return s.index < static_cast<int>(level_.spawnsT.size());
        case EdSelKind::SpawnCT: return s.index < static_cast<int>(level_.spawnsCT.size());
        case EdSelKind::Site: return s.index < 2 && level_.hasSite[s.index];
        case EdSelKind::Light: return s.index < static_cast<int>(level_.lights.size());
        case EdSelKind::Prop: return s.index < static_cast<int>(level_.props.size());
        case EdSelKind::Sound: return s.index < static_cast<int>(level_.sounds.size());
        default: return false;
        }
    };
    if (!valid(sel_)) sel_ = EdSel{};
    if (!valid(hover_)) hover_ = EdSel{};
}

void LevelEditor::undo() {
    if (undo_.empty()) {
        flash("Nothing to undo");
        return;
    }
    redo_.push_back(level_);
    level_ = undo_.back();
    undo_.pop_back();
    modified();
    flash("Undo");
}

void LevelEditor::redo() {
    if (redo_.empty()) {
        flash("Nothing to redo");
        return;
    }
    undo_.push_back(level_);
    level_ = redo_.back();
    redo_.pop_back();
    modified();
    flash("Redo");
}

// ---------------------------------------------------------------------------------------------
// Camera and picking
// ---------------------------------------------------------------------------------------------

Vec3 LevelEditor::forwardDir() const { return anglesToDir(camYaw, camPitch); }
Vec3 LevelEditor::rightDir() const { return {std::cos(camYaw), 0.0f, -std::sin(camYaw)}; }
Vec3 LevelEditor::upDir() const { return cross(forwardDir(), rightDir()); }

void LevelEditor::update(float dt, const Keys& k, float mx, float my, int w, int h) {
    statusAge_ += dt;
    viewW_ = std::max(1, w);
    viewH_ = std::max(1, h);
    mouseX_ = mx;
    mouseY_ = my;
    if (!renaming_) {
        const bool anyMove = k.fwd || k.back || k.left || k.right || k.up || k.down;
        if (anyMove) {
            camGliding_ = false;
            if (camPreset_ != EdCamPreset::TopFloor) camPreset_ = EdCamPreset::Free3D;
        }
        if (camGliding_) {
            camGlideT_ = std::min(1.0f, camGlideT_ + dt / 0.24f);
            float t = camGlideT_ * camGlideT_ * (3.0f - 2.0f * camGlideT_);
            camPos = camFromPos_ + (camToPos_ - camFromPos_) * t;
            camYaw = wrapAngle(camFromYaw_ + wrapAngle(camToYaw_ - camFromYaw_) * t);
            camPitch = camFromPitch_ + (camToPitch_ - camFromPitch_) * t;
            if (camGlideT_ >= 1.0f) camGliding_ = false;
        }
        if (anyMove) {
            if (camPreset_ == EdCamPreset::TopFloor && camPitch < -1.25f) {
                // Top-down floor-plan navigation: WASD pans cleanly horizontally along world XZ, Q/E zooms altitude.
                float altScale = clampf((camPos.y - workY_) / 24.0f, 0.45f, 3.0f);
                float speed = (k.fast ? 34.0f : 14.0f) * altScale;
                Vec3 pan{((k.right ? 1.0f : 0.0f) - (k.left ? 1.0f : 0.0f)),
                         ((k.up ? 1.0f : 0.0f) - (k.down ? 1.0f : 0.0f)),
                         ((k.fwd ? 1.0f : 0.0f) - (k.back ? 1.0f : 0.0f))};
                camPos += pan * (speed * dt);
            } else {
                float speed = k.fast ? 26.0f : 9.0f;
                Vec3 f = forwardDir(), r = rightDir();
                Vec3 move = f * ((k.fwd ? 1.0f : 0.0f) - (k.back ? 1.0f : 0.0f)) + r * ((k.right ? 1.0f : 0.0f) - (k.left ? 1.0f : 0.0f)) +
                            Vec3{0, 1, 0} * ((k.up ? 1.0f : 0.0f) - (k.down ? 1.0f : 0.0f));
                camPos += move * (speed * dt);
            }
            camPos.y = clampf(camPos.y, -4.0f, 260.0f);
        }
    }
    if (drag_ == Drag::None) {
        hoverHandle_ = (tool_ == EdTool::Select && sel_.valid()) ? pickHandle(mx, my) : EdHandle::None;
        Vec3 o, d, n;
        float t = 0.0f;
        hover_ = hoverHandle_ == EdHandle::None && screenRay(mx, my, o, d) ? pick(o, d, t, n) : EdSel{};
        Vec3 p;
        cursorValid_ = surfacePoint(mx, my, p);
        if (cursorValid_) cursor_ = snapXZ(p);
        ghostValid_ = tool_ == EdTool::Prop && propAt(mx, my, propTemplate(), -1, ghost_);
    } else {
        mouseMove(mx, my);
    }
}

void LevelEditor::look(float dx, float dy) {
    camGliding_ = false;
    camPreset_ = EdCamPreset::Free3D;
    camYaw = wrapAngle(camYaw + dx * 0.0035f);
    camPitch = clampf(camPitch - dy * 0.0035f, -1.53f, 1.53f);
}

void LevelEditor::wheel(int steps) {
    camGliding_ = false;
    if (camPreset_ == EdCamPreset::TopFloor && camPitch < -1.25f) {
        float altStep = std::max(2.0f, (camPos.y - workY_) * 0.14f);
        camPos.y = clampf(camPos.y - altStep * steps, workY_ + 5.0f, 220.0f);
        return;
    }
    camPos += forwardDir() * (2.5f * steps);
}

void LevelEditor::setCamPreset(EdCamPreset preset) {
    Vec3 focus{level_.width * 0.5f, workY_, level_.depth * 0.5f};
    float focusSpan = std::max(level_.width, level_.depth) * 0.45f;
    Vec3 mn, mx;
    if (selectionBounds(sel_, mn, mx)) {
        focus = (mn + mx) * 0.5f;
        focusSpan = std::max(4.5f, length(mx - mn));
    } else if (cursorValid_) {
        focus = cursor_;
        focusSpan = 12.0f;
    }

    camFromPos_ = camPos;
    camFromYaw_ = camYaw;
    camFromPitch_ = camPitch;
    camGlideT_ = 0.0f;
    camGliding_ = true;

    switch (preset) {
    case EdCamPreset::Free3D:
        camPreset_ = EdCamPreset::Free3D;
        if (camPitch < -1.15f) {
            camToPos_ = {focus.x, std::max(workY_ + 10.0f, camPos.y * 0.55f), focus.z - 14.0f};
            camToYaw_ = 0.0f;
            camToPitch_ = -0.55f;
        } else {
            camGliding_ = false;
        }
        flash("Camera: Free 3D perspective (WASD fly, Right-drag look)");
        break;
    case EdCamPreset::TopFloor: {
        camPreset_ = EdCamPreset::TopFloor;
        float alt = clampf(std::max(24.0f, std::max(level_.width, level_.depth) * 0.55f), 18.0f, 140.0f);
        if (sel_.valid()) alt = clampf(focusSpan * 2.2f, 14.0f, 80.0f);
        camToPos_ = {focus.x, workY_ + alt, focus.z - 0.15f};
        camToYaw_ = 0.0f;
        camToPitch_ = -1.52f;
        flash("Camera: Top-Down Floor Plan (WASD pan, Wheel zoom — ideal for floors, rooms & roads)");
        break;
    }
    case EdCamPreset::Wall34:
        camPreset_ = EdCamPreset::Wall34;
        camToYaw_ = 0.7854f; // 45 deg isometric architectural view
        camToPitch_ = -0.56f;
        camToPos_ = focus + Vec3{-11.5f, 10.5f, -11.5f};
        flash("Camera: 3/4 Architectural Wall View (ideal for walls, doorways, windows & cover)");
        break;
    case EdCamPreset::ElevNorth:
        camPreset_ = EdCamPreset::ElevNorth;
        camToYaw_ = 0.0f;
        camToPitch_ = -0.05f;
        camToPos_ = {focus.x, workY_ + 2.4f, focus.z - std::max(14.0f, focusSpan * 1.4f)};
        flash("Camera: North Elevation (align wall heights, stairs, ramps & upper storeys)");
        break;
    case EdCamPreset::ElevEast:
        camPreset_ = EdCamPreset::ElevEast;
        camToYaw_ = kPi * 0.5f;
        camToPitch_ = -0.05f;
        camToPos_ = {focus.x - std::max(14.0f, focusSpan * 1.4f), workY_ + 2.4f, focus.z};
        flash("Camera: East Elevation (align wall heights, stairs, ramps & upper storeys)");
        break;
    case EdCamPreset::EyeLevel:
        camPreset_ = EdCamPreset::EyeLevel;
        camToYaw_ = camYaw;
        camToPitch_ = 0.0f;
        camToPos_ = {focus.x, workY_ + 1.62f, focus.z - 4.5f};
        flash("Camera: Player Eye Level (1.62 m — check cover heights, head-glitches & sightlines)");
        break;
    case EdCamPreset::Focus: {
        camPreset_ = EdCamPreset::Free3D;
        Vec3 dir = anglesToDir(camYaw, std::min(-0.35f, camPitch));
        if (camPitch < -1.25f) dir = anglesToDir(0.55f, -0.55f);
        camToYaw_ = std::atan2(dir.x, dir.z);
        camToPitch_ = std::asin(clampf(dir.y, -1.45f, 1.45f));
        float dist = std::max(5.0f, focusSpan * 1.55f);
        camToPos_ = focus - dir * dist;
        camToPos_.y = std::max(camToPos_.y, workY_ + 1.8f);
        flash(sel_.valid() ? "Camera: Focused on selection" : "Camera: Framed level");
        break;
    }
    default: camGliding_ = false; break;
    }
}

void LevelEditor::setWorkY(float y) {
    workY_ = clampf(std::round(y * 2.0f) * 0.5f, 0.0f, 28.0f);
    if (camPos.y < workY_ + 1.6f) camPos.y = workY_ + 8.0f;
    char buf[80];
    std::snprintf(buf, sizeof(buf), "Working floor plane: %.1f m (Floor %d)", workY_, floorLevel());
    flash(buf);
}

void LevelEditor::stepWorkFloor(int delta) {
    setWorkY(workY_ + delta * 3.5f);
}

void LevelEditor::setWallThickness(float t) {
    wallThick_ = clampf(t, 0.15f, 2.0f);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "Wall thickness: %.2f m", wallThick_);
    flash(buf);
}

void LevelEditor::setToolHeightPreset(float h) {
    h = clampf(h, 0.25f, 16.0f);
    if (tool_ == EdTool::Box) boxSize_ = h;
    else if (tool_ == EdTool::Room) roomHeight_ = h;
    else if (tool_ == EdTool::Cylinder) pillarHeight_ = h;
    else if (tool_ == EdTool::Tunnel) tunnelHeight_ = h;
    else wallHeight_ = h;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "Height preset: %.2f m", h);
    flash(buf);
}

bool LevelEditor::screenRay(float x, float y, Vec3& o, Vec3& d) const {
    float ndcX = 2.0f * x / viewW_ - 1.0f;
    float ndcY = 1.0f - 2.0f * y / viewH_;
    float th = std::tan(fovY * 0.5f);
    float aspect = viewW_ / float(viewH_);
    o = camPos;
    d = normalize(forwardDir() + rightDir() * (ndcX * th * aspect) + upDir() * (ndcY * th));
    return true;
}

static bool rayBox(const Vec3& o, const Vec3& d, const Vec3& mn, const Vec3& mx, float& tHit, Vec3& nHit) {
    float t0 = 0.0f, t1 = 1e9f;
    Vec3 n0{};
    const float* oo = &o.x;
    const float* dd = &d.x;
    const float* lo = &mn.x;
    const float* hi = &mx.x;
    for (int a = 0; a < 3; ++a) {
        if (std::fabs(dd[a]) < 1e-8f) {
            if (oo[a] < lo[a] || oo[a] > hi[a]) return false;
            continue;
        }
        float inv = 1.0f / dd[a];
        float ta = (lo[a] - oo[a]) * inv, tb = (hi[a] - oo[a]) * inv;
        float sgn = -1.0f;
        if (ta > tb) {
            std::swap(ta, tb);
            sgn = 1.0f;
        }
        if (ta > t0) {
            t0 = ta;
            n0 = Vec3{};
            (&n0.x)[a] = sgn;
        }
        t1 = std::min(t1, tb);
        if (t0 > t1) return false;
    }
    if (t0 <= 0.0f) return false; // camera inside
    tHit = t0;
    nHit = n0;
    return true;
}

bool LevelEditor::selectionBounds(const EdSel& s, Vec3& mn, Vec3& mx) const {
    switch (s.kind) {
    case EdSelKind::Brush:
        if (s.index < 0 || s.index >= static_cast<int>(level_.brushes.size())) return false;
        mn = level_.brushes[s.index].mn;
        mx = level_.brushes[s.index].mx;
        return true;
    case EdSelKind::SpawnT:
    case EdSelKind::SpawnCT: {
        const auto& v = s.kind == EdSelKind::SpawnT ? level_.spawnsT : level_.spawnsCT;
        if (s.index < 0 || s.index >= static_cast<int>(v.size())) return false;
        mn = {v[s.index].x - 0.4f, v[s.index].y, v[s.index].z - 0.4f};
        mx = {v[s.index].x + 0.4f, v[s.index].y + 1.85f, v[s.index].z + 0.4f};
        return true;
    }
    case EdSelKind::Sound:
        if (s.index < 0 || s.index >= static_cast<int>(level_.sounds.size())) return false;
        mn = level_.sounds[s.index].pos - Vec3{0.35f, 0.35f, 0.35f};
        mx = level_.sounds[s.index].pos + Vec3{0.35f, 0.35f, 0.35f};
        return true;
    case EdSelKind::Light:
        if (s.index < 0 || s.index >= static_cast<int>(level_.lights.size())) return false;
        mn = level_.lights[s.index].pos - Vec3{0.3f, 0.3f, 0.3f};
        mx = level_.lights[s.index].pos + Vec3{0.3f, 0.3f, 0.3f};
        return true;
    case EdSelKind::Prop: {
        if (s.index < 0 || s.index >= static_cast<int>(level_.props.size())) return false;
        MapBox b = propCollider(level_.props[s.index]);
        mn = {b.minX, b.minY, b.minZ};
        mx = {b.maxX, b.maxY, b.maxZ};
        return true;
    }
    case EdSelKind::Site:
        if (s.index < 0 || s.index > 1 || !level_.hasSite[s.index]) return false;
        mn = {level_.sites[s.index].x - 0.6f, level_.sites[s.index].y, level_.sites[s.index].z - 0.6f};
        mx = {level_.sites[s.index].x + 0.6f, level_.sites[s.index].y + 2.6f, level_.sites[s.index].z + 0.6f};
        return true;
    default: return false;
    }
}

bool LevelEditor::worldToView(const Vec3& p, float& sx, float& sy) const {
    Vec3 rel = p - camPos;
    float z = dot(rel, forwardDir());
    if (z <= 0.05f) return false;
    float x = dot(rel, rightDir());
    float y = dot(rel, upDir());
    float th = std::tan(fovY * 0.5f);
    float aspect = viewW_ / float(viewH_);
    float ndcX = x / (z * th * aspect);
    float ndcY = y / (z * th);
    sx = (ndcX + 1.0f) * 0.5f * viewW_;
    sy = (1.0f - ndcY) * 0.5f * viewH_;
    return true;
}

bool LevelEditor::activeBounds(Vec3& mn, Vec3& mx) const {
    if (!sel_.valid()) return false;
    if (drag_ == Drag::ResizeBrush || (drag_ == Drag::Elevate && sel_.kind == EdSelKind::Brush)) {
        mn = resizeBrush_.mn;
        mx = resizeBrush_.mx;
        return true;
    }
    if (drag_ == Drag::Move && sel_.kind == EdSelKind::Brush) {
        mn = moveOrig_.mn + moveDelta_;
        mx = moveOrig_.mx + moveDelta_;
        return true;
    }
    if (drag_ == Drag::ResizeProp || (drag_ == Drag::Elevate && sel_.kind == EdSelKind::Prop) ||
        (drag_ == Drag::MoveProp && moveStarted_ && sel_.kind == EdSelKind::Prop)) {
        MapBox b = propCollider(moveProp_);
        mn = {b.minX, b.minY, b.minZ};
        mx = {b.maxX, b.maxY, b.maxZ};
        return true;
    }
    if (drag_ == Drag::ResizeSite && sel_.kind == EdSelKind::Site) {
        const BombSite& st = level_.sites[sel_.index];
        mn = {st.x - resizeSiteCurR_, st.y, st.z - resizeSiteCurR_};
        mx = {st.x + resizeSiteCurR_, st.y + 2.6f, st.z + resizeSiteCurR_};
        return true;
    }
    if ((drag_ == Drag::Elevate || drag_ == Drag::MovePoint) && sel_.kind != EdSelKind::Brush && sel_.kind != EdSelKind::Prop) {
        if (!selectionBounds(sel_, mn, mx)) return false;
        Vec3 delta = movePointPos_ - pointOf(sel_);
        mn += delta;
        mx += delta;
        return true;
    }
    if (sel_.kind == EdSelKind::Site && sel_.index >= 0 && sel_.index <= 1 && level_.hasSite[sel_.index]) {
        const BombSite& st = level_.sites[sel_.index];
        mn = {st.x - 0.6f, st.y, st.z - 0.6f};
        mx = {st.x + 0.6f, st.y + 2.6f, st.z + 0.6f};
        return true;
    }
    return selectionBounds(sel_, mn, mx);
}

bool LevelEditor::selectionHandles(std::vector<std::pair<EdHandle, Vec3>>& out) const {
    out.clear();
    if (tool_ != EdTool::Select || !sel_.valid()) return false;
    Vec3 mn, mx;
    if (!activeBounds(mn, mx)) return false;
    if (sel_.kind == EdSelKind::Brush || sel_.kind == EdSelKind::Prop) {
        for (int bits = 0; bits < 8; ++bits) {
            EdHandle h = static_cast<EdHandle>(static_cast<int>(EdHandle::Corner000) + bits);
            Vec3 p{(bits & 1) ? mx.x : mn.x, (bits & 2) ? mx.y : mn.y, (bits & 4) ? mx.z : mn.z};
            out.push_back({h, p});
        }
    } else if (sel_.kind == EdSelKind::Site) {
        const BombSite& st = level_.sites[sel_.index];
        const float r = drag_ == Drag::ResizeSite ? resizeSiteCurR_ : st.radius;
        const float y = (drag_ == Drag::Elevate || drag_ == Drag::MovePoint) ? movePointPos_.y : st.y;
        const float cx = (drag_ == Drag::MovePoint) ? movePointPos_.x : st.x;
        const float cz = (drag_ == Drag::MovePoint) ? movePointPos_.z : st.z;
        out.push_back({EdHandle::Corner000, {cx - r, y + 0.08f, cz - r}});
        out.push_back({EdHandle::Corner100, {cx + r, y + 0.08f, cz - r}});
        out.push_back({EdHandle::Corner001, {cx - r, y + 0.08f, cz + r}});
        out.push_back({EdHandle::Corner101, {cx + r, y + 0.08f, cz + r}});
    }
    // In straight top-down view (pitch <= -1.20 rad), ElevateY sits directly on top of the object's center
    // and would intercept body-move drags; show ElevateY in all 3D and elevation views.
    if (camPitch > -1.20f) {
        Vec3 center{(mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f};
        float dist = std::max(1.0f, length(center - camPos));
        float stem = clampf(dist * 0.055f, 0.35f, 2.0f);
        out.push_back({EdHandle::ElevateY, {center.x, mx.y + stem, center.z}});
    }
    return !out.empty();
}

EdHandle LevelEditor::pickHandle(float x, float y) const {
    std::vector<std::pair<EdHandle, Vec3>> handles;
    if (!selectionHandles(handles)) return EdHandle::None;
    constexpr float kPickRadiusPx = 18.0f;
    EdHandle best = EdHandle::None;
    float bestScore = 1e9f;
    for (const auto& [h, pos] : handles) {
        float sx = 0.0f, sy = 0.0f;
        if (!worldToView(pos, sx, sy)) continue;
        float dx = sx - x, dy = sy - y;
        float distPx = std::sqrt(dx * dx + dy * dy);
        if (distPx > kPickRadiusPx) continue;
        float depth = std::max(0.1f, dot(pos - camPos, forwardDir()));
        // Prefer handles closer to the cursor, using camera depth to break ties when corners overlap on screen.
        float score = distPx + depth * 0.15f;
        if (score < bestScore) {
            bestScore = score;
            best = h;
        }
    }
    return best;
}

bool LevelEditor::cornerRayTarget(float x, float y, bool topCorner, const Vec3& grabPos, float floorY, Vec3& out) const {
    Vec3 o, d;
    if (!screenRay(x, y, o, d)) return false;
    if (!topCorner && std::fabs(d.y) > 0.08f) {
        float t = (floorY - o.y) / d.y;
        if (t > 0.05f && t < 2000.0f) {
            out = o + d * t;
            out.y = floorY;
            return true;
        }
    }
    Vec3 n = forwardDir();
    float denom = dot(d, n);
    if (std::fabs(denom) < 1e-4f) return false;
    float t = dot(grabPos - o, n) / denom;
    if (t <= 0.05f || t > 2000.0f) return false;
    out = o + d * t;
    if (!topCorner) out.y = floorY;
    return true;
}

bool LevelEditor::verticalRayY(float x, float y, const Vec3& anchorPos, float& outY) const {
    if (std::fabs(camPitch) > 1.35f) {
        outY = anchorPos.y + (pressY_ - y) * 0.04f;
        return true;
    }
    Vec3 o, d;
    if (!screenRay(x, y, o, d)) return false;
    Vec3 f = forwardDir();
    Vec3 n{f.x, 0.0f, f.z};
    if (lengthSq(n) < 1e-4f) return false;
    n = normalize(n);
    float denom = dot(d, n);
    if (std::fabs(denom) < 1e-4f) return false;
    float t = dot(anchorPos - o, n) / denom;
    if (t <= 0.05f || t > 2000.0f) return false;
    outY = o.y + d.y * t;
    return true;
}

EdSel LevelEditor::pick(const Vec3& o, const Vec3& d, float& tBest, Vec3& nBest, EdSel skip) const {
    EdSel best;
    tBest = 1e9f;
    auto test = [&](EdSel s) {
        Vec3 mn, mx, n;
        float t;
        if (s == skip) return;
        if (selectionBounds(s, mn, mx) && rayBox(o, d, mn, mx, t, n) && t < tBest) {
            tBest = t;
            nBest = n;
            best = s;
        }
    };
    // Markers first in the list so they win ties with the floor they stand on.
    for (int i = 0; i < static_cast<int>(level_.spawnsT.size()); ++i) test({EdSelKind::SpawnT, i});
    for (int i = 0; i < static_cast<int>(level_.spawnsCT.size()); ++i) test({EdSelKind::SpawnCT, i});
    for (int i = 0; i < 2; ++i) test({EdSelKind::Site, i});
    for (int i = 0; i < static_cast<int>(level_.lights.size()); ++i) test({EdSelKind::Light, i});
    for (int i = 0; i < static_cast<int>(level_.sounds.size()); ++i) test({EdSelKind::Sound, i});
    for (int i = 0; i < static_cast<int>(level_.props.size()); ++i) test({EdSelKind::Prop, i});
    for (int i = 0; i < static_cast<int>(level_.brushes.size()); ++i) test({EdSelKind::Brush, i});
    return best;
}

bool LevelEditor::surfacePoint(float x, float y, Vec3& p, float planeY) const {
    Vec3 o, d;
    screenRay(x, y, o, d);
    if (planeY < 0.0f) {
        if (workY_ > 0.01f && tool_ != EdTool::Select) {
            planeY = workY_; // multi-storey mode: draw cleanly on the active working floor plane
        } else {
            float t;
            Vec3 n;
            EdSel s = pick(o, d, t, n);
            Vec3 mn, mx;
            if ((s.kind == EdSelKind::Brush || s.kind == EdSelKind::Prop) && selectionBounds(s, mn, mx)) {
                p = o + d * t;
                if (n.y > 0.5f) {
                    p.y = mx.y; // build on top of it
                } else {
                    p = p + n * 0.02f;
                    p.y = mn.y;  // against its side, at its base
                }
                return true;
            }
            planeY = workY_;
        }
    }
    if (std::fabs(d.y) < 1e-4f) return false;
    float t = (planeY - o.y) / d.y;
    if (t <= 0.0f || t > 2000.0f) return false;
    p = o + d * t;
    p.y = planeY;
    return true;
}

float LevelEditor::snap(float v) const { return std::round(v / grid_) * grid_; }

Vec3 LevelEditor::snapXZ(Vec3 p) const { return {snap(p.x), p.y, snap(p.z)}; }

RiseDir LevelEditor::awayFromCamera() const {
    Vec3 f = forwardDir();
    if (std::fabs(f.x) > std::fabs(f.z)) return f.x > 0 ? RiseDir::PosX : RiseDir::NegX;
    return f.z > 0 ? RiseDir::PosZ : RiseDir::NegZ;
}

float LevelEditor::toolHeight() const {
    switch (tool_) {
    case EdTool::Wall: return wallHeight_;
    case EdTool::Box: return boxSize_;
    case EdTool::Floor: return floorThick_;
    case EdTool::Stairs: return stairsRise_;
    case EdTool::Ramp: return rampRise_;
    case EdTool::Room: return roomHeight_;
    case EdTool::Cylinder: return pillarHeight_;
    case EdTool::Tunnel: return tunnelHeight_;
    default: return 0.0f;
    }
}

// ---------------------------------------------------------------------------------------------
// Placement
// ---------------------------------------------------------------------------------------------

std::vector<Brush> roadBrushes(bool alongX, float s0, float s1, float c, float y0) {
    std::vector<Brush> out;
    auto strip = [&](float w0, float w1, float yA, float yB, SurfaceMat m, float a0 = -1e9f, float a1 = 1e9f) {
        const float b0 = std::max(s0, a0), b1 = std::min(s1, a1);
        if (b1 - b0 < 0.05f) return;
        Brush br;
        br.kind = BoxKind::Platform;
        br.mat = m;
        br.mn = alongX ? Vec3{b0, yA, c + w0} : Vec3{c + w0, yA, b0};
        br.mx = alongX ? Vec3{b1, yB, c + w1} : Vec3{c + w1, yB, b1};
        out.push_back(br);
    };
    const float lane = 3.5f, walk = 2.5f, curb = 0.15f;
    strip(-lane, lane, y0, y0 + 0.02f, SurfaceMat::Asphalt);
    strip(-lane - walk, -lane, y0, y0 + curb, SurfaceMat::Sidewalk);
    strip(lane, lane + walk, y0, y0 + curb, SurfaceMat::Sidewalk);
    strip(-lane + 0.25f, -lane + 0.4f, y0 + 0.02f, y0 + 0.026f, SurfaceMat::LineWhite);
    strip(lane - 0.4f, lane - 0.25f, y0 + 0.02f, y0 + 0.026f, SurfaceMat::LineWhite);
    for (float d = s0 + 1.5f; d < s1 - 1.0f; d += 7.5f) strip(-0.07f, 0.07f, y0 + 0.02f, y0 + 0.026f, SurfaceMat::LineYellow, d, d + 3.0f);
    return out;
}

namespace {

bool roadSurface(const Brush& b) {
    if (b.type != BrushType::Box || b.kind != BoxKind::Platform || b.mx.y - b.mn.y > 0.2f) return false;
    return b.mat == SurfaceMat::Asphalt || b.mat == SurfaceMat::Sidewalk || b.mat == SurfaceMat::LineWhite || b.mat == SurfaceMat::LineYellow;
}

// b without r's floor area: up to four pieces round it (b itself when they don't overlap).
void cutOut(const Brush& b, const Brush& r, std::vector<Brush>& out) {
    if (r.mn.x >= b.mx.x - 1e-4f || r.mx.x <= b.mn.x + 1e-4f || r.mn.z >= b.mx.z - 1e-4f || r.mx.z <= b.mn.z + 1e-4f) {
        out.push_back(b);
        return;
    }
    auto piece = [&](float x0, float z0, float x1, float z1) {
        if (x1 - x0 < 0.05f || z1 - z0 < 0.05f) return;
        Brush p = b;
        p.mn.x = x0;
        p.mn.z = z0;
        p.mx.x = x1;
        p.mx.z = z1;
        out.push_back(p);
    };
    const float cx0 = std::max(b.mn.x, r.mn.x), cx1 = std::min(b.mx.x, r.mx.x);
    piece(b.mn.x, b.mn.z, cx0, b.mx.z);
    piece(cx1, b.mn.z, b.mx.x, b.mx.z);
    piece(cx0, b.mn.z, cx1, std::max(b.mn.z, r.mn.z));
    piece(cx0, std::min(b.mx.z, r.mx.z), cx1, b.mx.z);
}

std::vector<Brush> cutAll(std::vector<Brush> bs, const std::vector<Brush>& cutters) {
    for (const Brush& r : cutters) {
        std::vector<Brush> next;
        for (const Brush& b : bs) cutOut(b, r, next);
        bs.swap(next);
    }
    return bs;
}

} // namespace

void joinRoads(std::vector<Brush>& brushes, std::vector<Brush>& road) {
    if (road.empty()) return;
    const float y = road[0].mn.y;
    auto here = [&](const Brush& b) { return roadSurface(b) && std::fabs(b.mn.y - y) < 0.05f; };
    std::vector<Brush> oldAsphalt, oldWalk, newAsphalt;
    for (const Brush& b : brushes) {
        if (!here(b)) continue;
        if (b.mat == SurfaceMat::Asphalt) oldAsphalt.push_back(b);
        else if (b.mat == SurfaceMat::Sidewalk) oldWalk.push_back(b);
    }
    for (const Brush& b : road)
        if (b.mat == SurfaceMat::Asphalt) newAsphalt.push_back(b);
    // The new road: no asphalt, sidewalk or paint where the old asphalt already is; its sidewalks not over old ones.
    std::vector<Brush> laid;
    for (const Brush& b : road) {
        std::vector<Brush> v = cutAll({b}, oldAsphalt);
        if (b.mat == SurfaceMat::Sidewalk) v = cutAll(v, oldWalk);
        laid.insert(laid.end(), v.begin(), v.end());
    }
    if (laid.empty()) { // all of it is road already: leave the old one as it is
        road.clear();
        return;
    }
    // The old roads: their sidewalks and paint opened where the new asphalt runs through.
    std::vector<Brush> kept;
    kept.reserve(brushes.size());
    for (const Brush& b : brushes) {
        if (here(b) && b.mat != SurfaceMat::Asphalt) {
            const std::vector<Brush> v = cutAll({b}, newAsphalt);
            kept.insert(kept.end(), v.begin(), v.end());
        } else {
            kept.push_back(b);
        }
    }
    brushes.swap(kept);
    road.swap(laid);
}

std::vector<Brush> LevelEditor::brushesFromDrag(Vec3 a, Vec3 b) const {
    std::vector<Brush> out;
    float y0 = a.y;
    float x0 = std::min(a.x, b.x), x1 = std::max(a.x, b.x);
    float z0 = std::min(a.z, b.z), z1 = std::max(a.z, b.z);
    bool click = (x1 - x0) < grid_ * 0.5f && (z1 - z0) < grid_ * 0.5f;
    Vec3 r = rightDir();
    bool rightAlongX = std::fabs(r.x) >= std::fabs(r.z);
    auto centred = [&](float w, float d) {
        x0 = a.x - w * 0.5f;
        x1 = a.x + w * 0.5f;
        z0 = a.z - d * 0.5f;
        z1 = a.z + d * 0.5f;
    };
    auto add = [&](float bx0, float by0, float bz0, float bx1, float by1, float bz1, BoxKind k, SurfaceMat m,
                   BrushType t = BrushType::Box, RiseDir dir = RiseDir::PosZ) {
        Brush br;
        br.type = t;
        br.kind = k;
        br.mat = m;
        br.mn = {bx0, by0, bz0};
        br.mx = {bx1, by1, bz1};
        br.dir = dir;
        out.push_back(br);
    };
    const float thick = wallThick_;
    switch (tool_) {
    case EdTool::Wall: {
        if (click) {
            if (rightAlongX) centred(4.0f, thick);
            else centred(thick, 4.0f);
        } else if (x1 - x0 < z1 - z0) {
            if (x1 - x0 < thick) {
                float c = (x0 + x1) * 0.5f;
                x0 = c - thick * 0.5f;
                x1 = c + thick * 0.5f;
            }
        } else if (z1 - z0 < thick) {
            float c = (z0 + z1) * 0.5f;
            z0 = c - thick * 0.5f;
            z1 = c + thick * 0.5f;
        }
        add(x0, y0, z0, x1, y0 + wallHeight_, z1, BoxKind::Wall, mat_);
        break;
    }
    case EdTool::Box:
        if (click) centred(boxSize_, boxSize_);
        x1 = std::max(x1, x0 + 0.25f);
        z1 = std::max(z1, z0 + 0.25f);
        add(x0, y0, z0, x1, y0 + boxSize_, z1, BoxKind::Crate, mat_);
        break;
    case EdTool::Floor:
        if (click) centred(4.0f, 4.0f);
        x1 = std::max(x1, x0 + 0.5f);
        z1 = std::max(z1, z0 + 0.5f);
        add(x0, y0, z0, x1, y0 + floorThick_, z1, BoxKind::Platform, mat_);
        break;
    case EdTool::Stairs:
    case EdTool::Ramp: {
        RiseDir dir;
        if (click) {
            dir = awayFromCamera();
            bool alongX = dir == RiseDir::PosX || dir == RiseDir::NegX;
            float len = tool_ == EdTool::Stairs ? std::max(2.0f, stairsRise_ * 1.4f) : std::max(3.0f, rampRise_ * 4.0f);
            if (alongX) centred(len, 2.0f);
            else centred(2.0f, len);
        } else if (x1 - x0 > z1 - z0) {
            dir = b.x >= a.x ? RiseDir::PosX : RiseDir::NegX;
            if (z1 - z0 < 1.0f) z1 = z0 + 1.0f;
        } else {
            dir = b.z >= a.z ? RiseDir::PosZ : RiseDir::NegZ;
            if (x1 - x0 < 1.0f) x1 = x0 + 1.0f;
        }
        float rise = tool_ == EdTool::Stairs ? stairsRise_ : rampRise_;
        add(x0, y0, z0, x1, y0 + rise, z1, BoxKind::Platform, mat_, tool_ == EdTool::Stairs ? BrushType::Stairs : BrushType::Ramp,
            dir);
        break;
    }
    case EdTool::Room: {
        if (click) centred(8.0f, 6.0f);
        x1 = std::max(x1, x0 + 2.5f);
        z1 = std::max(z1, z0 + 2.5f);
        float H = roomHeight_, t = thick;
        float y1 = y0 + H;
        // Doorway on the side nearest the camera.
        float dS = std::fabs(camPos.z - z0), dN = std::fabs(camPos.z - z1), dW = std::fabs(camPos.x - x0), dE = std::fabs(camPos.x - x1);
        bool camInside = camPos.x > x0 && camPos.x < x1 && camPos.z > z0 && camPos.z < z1;
        int doorSide = 0; // 0 S, 1 N, 2 W, 3 E
        float best = 1e9f;
        if (!camInside) {
            if (camPos.z < z0 && dS < best) { best = dS; doorSide = 0; }
            if (camPos.z > z1 && dN < best) { best = dN; doorSide = 1; }
            if (camPos.x < x0 && dW < best) { best = dW; doorSide = 2; }
            if (camPos.x > x1 && dE < best) { best = dE; doorSide = 3; }
        }
        const float doorW = 1.4f, doorH = std::min(2.3f, H - 0.3f);
        auto wallX = [&](float zz0, float zz1, bool door) { // wall running along X
            if (!door) {
                add(x0, y0, zz0, x1, y1, zz1, BoxKind::Wall, mat_);
                return;
            }
            float c = std::clamp(navDoorCentre((x0 + x1) * 0.5f), x0 + doorW * 0.5f + 0.1f, x1 - doorW * 0.5f - 0.1f);
            add(x0, y0, zz0, c - doorW * 0.5f, y1, zz1, BoxKind::Wall, mat_);
            add(c + doorW * 0.5f, y0, zz0, x1, y1, zz1, BoxKind::Wall, mat_);
            add(c - doorW * 0.5f, y0 + doorH, zz0, c + doorW * 0.5f, y1, zz1, BoxKind::Wall, mat_);
        };
        auto wallZ = [&](float xx0, float xx1, bool door) { // wall running along Z (between the X walls)
            float za = z0 + t, zb = z1 - t;
            if (!door) {
                add(xx0, y0, za, xx1, y1, zb, BoxKind::Wall, mat_);
                return;
            }
            float c = std::clamp(navDoorCentre((za + zb) * 0.5f), za + doorW * 0.5f + 0.1f, zb - doorW * 0.5f - 0.1f);
            add(xx0, y0, za, xx1, y1, c - doorW * 0.5f, BoxKind::Wall, mat_);
            add(xx0, y0, c + doorW * 0.5f, xx1, y1, zb, BoxKind::Wall, mat_);
            add(xx0, y0 + doorH, c - doorW * 0.5f, xx1, y1, c + doorW * 0.5f, BoxKind::Wall, mat_);
        };
        wallX(z0, z0 + t, doorSide == 0);
        wallX(z1 - t, z1, doorSide == 1);
        wallZ(x0, x0 + t, doorSide == 2);
        wallZ(x1 - t, x1, doorSide == 3);
        add(x0, y1, z0, x1, y1 + 0.2f, z1, BoxKind::Platform, SurfaceMat::DevDark); // ceiling / roof you can stand on
        break;
    }
    case EdTool::Cylinder: {
        if (click) centred(0.8f, 0.8f);
        x1 = std::max(x1, x0 + 0.3f);
        z1 = std::max(z1, z0 + 0.3f);
        add(x0, y0, z0, x1, y0 + pillarHeight_, z1, BoxKind::Wall, mat_, BrushType::Cylinder);
        break;
    }
    case EdTool::Tunnel:
    case EdTool::Road:
    case EdTool::Rail: {
        // Along the drag's longer axis (a click: 20 m ahead of the camera), centred on the drag line.
        bool alongX;
        float s0, s1, c;
        if (click) {
            const Vec3 f = forwardDir();
            alongX = std::fabs(f.x) > std::fabs(f.z);
            const float dir = alongX ? (f.x >= 0 ? 1.0f : -1.0f) : (f.z >= 0 ? 1.0f : -1.0f);
            const float start = alongX ? a.x : a.z;
            s0 = std::min(start, start + dir * 20.0f);
            s1 = std::max(start, start + dir * 20.0f);
            c = alongX ? a.z : a.x;
        } else {
            alongX = x1 - x0 >= z1 - z0;
            s0 = alongX ? x0 : z0;
            s1 = alongX ? x1 : z1;
            c = alongX ? a.z : a.x;
            s1 = std::max(s1, s0 + 2.0f);
        }
        // A box running from s0 to s1, across from c + w0 to c + w1.
        auto strip = [&](float w0, float w1, float yA, float yB, BoxKind k, SurfaceMat m, float a0 = -1e9f, float a1 = 1e9f) {
            const float b0 = std::max(s0, a0), b1 = std::min(s1, a1);
            if (b1 - b0 < 0.05f) return;
            if (alongX) add(b0, yA, c + w0, b1, yB, c + w1, k, m);
            else add(c + w0, yA, b0, c + w1, yB, b1, k, m);
        };
        if (tool_ == EdTool::Tunnel) {
            const float hw = 2.0f, t = 0.5f, H = tunnelHeight_;
            strip(-hw - t, -hw, y0, y0 + H, BoxKind::Wall, mat_);
            strip(hw, hw + t, y0, y0 + H, BoxKind::Wall, mat_);
            strip(-hw - t, hw + t, y0 + H, y0 + H + t, BoxKind::Platform, mat_);
        } else if (tool_ == EdTool::Road) {
            for (const Brush& r : roadBrushes(alongX, s0, s1, c, y0)) out.push_back(r);
        } else {
            strip(-1.8f, 1.8f, y0, y0 + 0.12f, BoxKind::Platform, SurfaceMat::Gravel); // the ballast bed
        }
        break;
    }
    default: break;
    }
    return out;
}

std::vector<MapProp> LevelEditor::railTrack(Vec3 a, Vec3 b) const {
    std::vector<MapProp> out;
    const int track = propModelIndex("rail_track");
    if (track < 0) return out;
    const PropModelDef& d = propModels()[track];
    const float piece = std::max(1.0f, d.hi.z - d.lo.z);
    std::vector<Brush> bed = brushesFromDrag(a, b);
    if (bed.empty()) return out;
    const Brush& g = bed[0];
    const bool alongX = g.mx.x - g.mn.x > g.mx.z - g.mn.z;
    const float s0 = alongX ? g.mn.x : g.mn.z, s1 = alongX ? g.mx.x : g.mx.z;
    const float c = alongX ? (g.mn.z + g.mx.z) * 0.5f : (g.mn.x + g.mx.x) * 0.5f;
    for (float s = s0 + piece * 0.5f; s + piece * 0.5f <= s1 + 0.01f; s += piece) {
        MapProp p;
        p.type = PropType::Model;
        p.variant = track;
        p.x = alongX ? s : c;
        p.z = alongX ? c : s;
        p.y = g.mx.y;
        p.yaw = alongX ? kPi * 0.5f : 0.0f;
        out.push_back(p);
    }
    return out;
}

bool LevelEditor::cutOpening(float x, float y, bool door) {
    Vec3 o, d;
    if (!screenRay(x, y, o, d)) return false;
    float t;
    Vec3 n;
    EdSel s = pick(o, d, t, n);
    if (s.kind != EdSelKind::Brush) {
        flash("Click a wall");
        return false;
    }
    const Brush w = level_.brushes[s.index];
    const float sx = w.mx.x - w.mn.x, sz = w.mx.z - w.mn.z, sy = w.mx.y - w.mn.y;
    if (w.type != BrushType::Box || std::min(sx, sz) > 1.2f) {
        flash("Click a straight wall (up to 1.2 m thick)");
        return false;
    }
    const bool alongX = sx >= sz;
    const float width = door ? 1.4f : 1.2f; // doors as wide as the towns' (bots fit through)
    const float bottom = door ? 0.0f : 1.0f, height = door ? std::min(2.2f, sy - 0.2f) : std::min(1.2f, sy - 1.3f);
    if (height < 0.8f || (alongX ? sx : sz) < width + 0.4f) {
        flash("That wall is too small for a " + std::string(door ? "door" : "window"));
        return false;
    }
    const Vec3 hit = o + d * t;
    const float lo = alongX ? w.mn.x : w.mn.z, hi = alongX ? w.mx.x : w.mx.z;
    float c = snap(alongX ? hit.x : hit.z);
    if (door) c = navDoorCentre(c); // centred where the bots' path grid has a cell (they walk through it)
    c = std::clamp(c, lo + width * 0.5f + 0.2f, hi - width * 0.5f - 0.2f);
    const float a0 = c - width * 0.5f, a1 = c + width * 0.5f;
    pushUndo();
    std::vector<Brush> parts;
    auto piece = [&](float p0, float p1, float y0, float y1) {
        if (p1 - p0 < 0.05f || y1 - y0 < 0.05f) return;
        Brush b = w;
        if (alongX) b.mn.x = p0, b.mx.x = p1;
        else b.mn.z = p0, b.mx.z = p1;
        b.mn.y = y0;
        b.mx.y = y1;
        b.inModel = false;
        parts.push_back(b);
    };
    piece(lo, a0, w.mn.y, w.mx.y);                                   // left of the opening
    piece(a1, hi, w.mn.y, w.mx.y);                                   // right of it
    piece(a0, a1, w.mn.y + bottom + height, w.mx.y);                 // above it
    if (bottom > 0.0f) piece(a0, a1, w.mn.y, w.mn.y + bottom);       // the sill under a window
    const int group = w.group > 0 ? w.group : nextGroup_++;
    level_.brushes.erase(level_.brushes.begin() + s.index);
    for (Brush& b : parts) {
        b.group = group;
        level_.brushes.push_back(b);
    }
    if (door && level_.props.size() < prop::kMaxProps) {
        MapProp p;
        p.type = PropType::Door;
        p.x = alongX ? c : (w.mn.x + w.mx.x) * 0.5f;
        p.z = alongX ? (w.mn.z + w.mx.z) * 0.5f : c;
        p.y = w.mn.y;
        p.yaw = alongX ? 0.0f : kPi * 0.5f;
        p.length = width;
        p.count = static_cast<int>(std::lround(height * 100.0f));
        p.seed = newSeed();
        level_.props.push_back(p);
        sel_ = {EdSelKind::Prop, static_cast<int>(level_.props.size()) - 1};
    } else {
        sel_ = {EdSelKind::Brush, static_cast<int>(level_.brushes.size()) - 1};
    }
    flash(door ? "Doorway cut, with a door that opens when someone comes near" : "Window cut");
    modified();
    return true;
}

std::vector<Brush> LevelEditor::previewBrushes() const {
    if (drag_ == Drag::Place) return brushesFromDrag(dragA_, dragB_);
    if (drag_ == Drag::ResizeBrush) return {resizeBrush_};
    if (drag_ == Drag::Move || (drag_ == Drag::Elevate && sel_.kind == EdSelKind::Brush)) {
        std::vector<Brush> v;
        if (moveGroup_.empty()) {
            Brush b = moveOrig_;
            b.mn += moveDelta_;
            b.mx += moveDelta_;
            v.push_back(b);
        } else {
            for (Brush b : moveGroupOrig_) {
                b.mn += moveDelta_;
                b.mx += moveDelta_;
                v.push_back(b);
            }
        }
        return v;
    }
    bool brushTool = tool_ >= EdTool::Wall && tool_ <= EdTool::Rail;
    if (brushTool && cursorValid_) return brushesFromDrag(cursor_, cursor_);
    return {};
}

bool LevelEditor::previewPoint(EdSelKind& kind, Vec3& p) const {
    if (drag_ == Drag::MovePoint || drag_ == Drag::ResizeSite ||
        (drag_ == Drag::Elevate && sel_.valid() && sel_.kind != EdSelKind::Brush && sel_.kind != EdSelKind::Prop)) {
        kind = sel_.kind;
        p = movePointPos_;
        return true;
    }
    if (!cursorValid_) return false;
    if (tool_ == EdTool::SpawnT) kind = EdSelKind::SpawnT;
    else if (tool_ == EdTool::SpawnCT) kind = EdSelKind::SpawnCT;
    else if (tool_ == EdTool::SiteA || tool_ == EdTool::SiteB) kind = EdSelKind::Site;
    else if (tool_ == EdTool::Light) kind = EdSelKind::Light;
    else if (tool_ == EdTool::Sound) kind = EdSelKind::Sound;
    else return false;
    p = cursor_;
    if (kind == EdSelKind::Light) p.y += 2.4f;
    if (kind == EdSelKind::Sound) p.y += 1.5f;
    return true;
}

Vec3 LevelEditor::pointOf(const EdSel& s) const {
    switch (s.kind) {
    case EdSelKind::SpawnT: return {level_.spawnsT[s.index].x, level_.spawnsT[s.index].y, level_.spawnsT[s.index].z};
    case EdSelKind::SpawnCT: return {level_.spawnsCT[s.index].x, level_.spawnsCT[s.index].y, level_.spawnsCT[s.index].z};
    case EdSelKind::Site: return {level_.sites[s.index].x, level_.sites[s.index].y, level_.sites[s.index].z};
    case EdSelKind::Light: return level_.lights[s.index].pos;
    case EdSelKind::Sound: return level_.sounds[s.index].pos;
    default: return {};
    }
}

void LevelEditor::setPointOf(const EdSel& s, const Vec3& p) {
    switch (s.kind) {
    case EdSelKind::SpawnT: level_.spawnsT[s.index].x = p.x; level_.spawnsT[s.index].y = p.y; level_.spawnsT[s.index].z = p.z; break;
    case EdSelKind::SpawnCT: level_.spawnsCT[s.index].x = p.x; level_.spawnsCT[s.index].y = p.y; level_.spawnsCT[s.index].z = p.z; break;
    case EdSelKind::Site: level_.sites[s.index].x = p.x; level_.sites[s.index].y = p.y; level_.sites[s.index].z = p.z; break;
    case EdSelKind::Light: level_.lights[s.index].pos = p; break;
    case EdSelKind::Sound: level_.sounds[s.index].pos = p; break;
    default: break;
    }
}

void LevelEditor::placePoint(EdTool t, Vec3 p) {
    pushUndo();
    float yaw = std::round(camYaw / (kPi * 0.25f)) * (kPi * 0.25f);
    if (t == EdTool::SpawnT || t == EdTool::SpawnCT) {
        auto& v = t == EdTool::SpawnT ? level_.spawnsT : level_.spawnsCT;
        v.push_back({p.x, p.y, p.z, yaw});
        sel_ = {t == EdTool::SpawnT ? EdSelKind::SpawnT : EdSelKind::SpawnCT, static_cast<int>(v.size()) - 1};
        flash(std::string(t == EdTool::SpawnT ? "Team A" : "Team B") + " spawn " + std::to_string(v.size()) + " placed");
    } else if (t == EdTool::Sound) {
        MapSound s;
        s.kind = soundKind_;
        s.pos = p + Vec3{0.0f, 1.5f, 0.0f};
        s.radius = s.kind == AmbientKind::Hum ? 6.0f : s.kind == AmbientKind::Train ? 45.0f : s.kind == AmbientKind::Traffic ? 34.0f : 22.0f;
        level_.sounds.push_back(s);
        sel_ = {EdSelKind::Sound, static_cast<int>(level_.sounds.size()) - 1};
        flash(std::string(ambientLabel(s.kind)) + " sound placed  -  heard within " + std::to_string(static_cast<int>(s.radius)) + " m");
    } else if (t == EdTool::Light) {
        MapLight l;
        l.pos = p + Vec3{0.0f, 2.4f, 0.0f};
        level_.lights.push_back(l);
        sel_ = {EdSelKind::Light, static_cast<int>(level_.lights.size()) - 1};
        flash("Light " + std::to_string(level_.lights.size()) + " placed  -  turn on LIGHTING: BAKED to see it");
    } else {
        int i = t == EdTool::SiteA ? 0 : 1;
        float r = level_.hasSite[i] ? level_.sites[i].radius : 4.5f;
        level_.sites[i] = {i == 0 ? 'A' : 'B', p.x, p.y, p.z, r};
        level_.hasSite[i] = true;
        sel_ = {EdSelKind::Site, i};
        flash(std::string("Bombsite ") + (i == 0 ? "A" : "B") + " placed");
    }
    modified();
}

// ---------------------------------------------------------------------------------------------
// Props
// ---------------------------------------------------------------------------------------------

uint32_t LevelEditor::newSeed() {
    uint32_t x = seedCounter_++ * 0x9E3779B9u ^ static_cast<uint32_t>(level_.props.size()) * 2654435761u ^ 0xA511E9B3u;
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x ? x : 1u;
}

// Height of the walkable surface of a stairs / ramp brush at (x, z).
static float slopeTopY(const Brush& b, float x, float z) {
    bool alongX = b.dir == RiseDir::PosX || b.dir == RiseDir::NegX;
    bool neg = b.dir == RiseDir::NegZ || b.dir == RiseDir::NegX;
    float lo = alongX ? b.mn.x : b.mn.z, hi = alongX ? b.mx.x : b.mx.z;
    float f = clampf(((alongX ? x : z) - lo) / std::max(1e-3f, hi - lo), 0.0f, 1.0f);
    if (neg) f = 1.0f - f;
    float h = b.mx.y - b.mn.y;
    if (b.type == BrushType::Stairs) {
        int n = std::max(1, static_cast<int>(std::ceil(h / 0.25f)));
        f = std::min(1.0f, std::floor(f * n + 1.0f) / n);
    }
    return b.mn.y + h * f;
}

void LevelEditor::settleProp(MapProp& p, int skip) const {
    // Push out of whatever the prop cuts into at its own height: drums as circles, the rest as boxes.
    const bool round = p.type == PropType::Drum;
    for (int pass = 0; pass < 8; ++pass) {
        bool moved = false;
        auto pushOut = [&](float x0, float x1, float y0, float y1, float z0, float z1, bool otherRound, float gap) {
            MapBox c = propCollider(p);
            if (y1 <= c.minY + 0.05f || y0 >= c.maxY - 0.02f) return; // the floor it stands on, or overhead
            if (round && otherRound) {
                float ox = (x0 + x1) * 0.5f, oz = (z0 + z1) * 0.5f;
                float want = prop::kDrumCollide * std::max(p.scaleX, p.scaleZ) + (x1 - x0) * 0.5f + gap;
                float dx = p.x - ox, dz = p.z - oz, d = std::sqrt(dx * dx + dz * dz);
                if (d >= want - 1e-4f) return;
                if (d < 1e-4f) {
                    dx = 1.0f;
                    dz = 0.0f;
                    d = 1.0f;
                }
                p.x = ox + dx / d * want;
                p.z = oz + dz / d * want;
                moved = true;
                return;
            }
            x0 -= gap;
            x1 += gap;
            z0 -= gap;
            z1 += gap;
            if (round) {
                float qx = clampf(p.x, x0, x1), qz = clampf(p.z, z0, z1);
                float dx = p.x - qx, dz = p.z - qz, d = std::sqrt(dx * dx + dz * dz);
                const float R = prop::kDrumCollide * std::max(p.scaleX, p.scaleZ);
                if (d > 1e-4f) {
                    if (d >= R - 1e-4f) return;
                    p.x = qx + dx / d * R;
                    p.z = qz + dz / d * R;
                    moved = true;
                    return;
                }
            } else if (c.maxX <= x0 + 1e-4f || c.minX >= x1 - 1e-4f || c.maxZ <= z0 + 1e-4f || c.minZ >= z1 - 1e-4f) {
                return;
            }
            // Overlapping: out along the shallower axis, to the side the prop's centre is on.
            float hx = (c.maxX - c.minX) * 0.5f, hz = (c.maxZ - c.minZ) * 0.5f;
            float toLoX = p.x - (x0 - hx), toHiX = (x1 + hx) - p.x;
            float toLoZ = p.z - (z0 - hz), toHiZ = (z1 + hz) - p.z;
            float bx = std::min(toLoX, toHiX), bz = std::min(toLoZ, toHiZ);
            if (bx <= bz) p.x = toLoX < toHiX ? x0 - hx : x1 + hx;
            else p.z = toLoZ < toHiZ ? z0 - hz : z1 + hz;
            moved = true;
        };
        for (const Brush& b : level_.brushes) pushOut(b.mn.x, b.mx.x, b.mn.y, b.mx.y, b.mn.z, b.mx.z, false, kPropWallGap);
        for (int i = 0; i < static_cast<int>(level_.props.size()); ++i) {
            if (i == skip) continue;
            MapBox o = propCollider(level_.props[i]);
            pushOut(o.minX, o.maxX, o.minY, o.maxY, o.minZ, o.maxZ, o.shape == BoxShape::Cylinder, kPropGap);
        }
        // Inside the level.
        MapBox c = propCollider(p);
        float hx = (c.maxX - c.minX) * 0.5f, hz = (c.maxZ - c.minZ) * 0.5f;
        p.x = clampf(p.x, hx + 0.05f, std::max(hx + 0.05f, level_.width - hx - 0.05f));
        p.z = clampf(p.z, hz + 0.05f, std::max(hz + 0.05f, level_.depth - hz - 0.05f));
        if (!moved) break;
    }
}

bool LevelEditor::propAt(float x, float y, const MapProp& base, int skip, MapProp& out) const {
    Vec3 o, d, n;
    float t = 0.0f;
    screenRay(x, y, o, d);
    out = base;
    EdSel s = pick(o, d, t, n, skip >= 0 ? EdSel{EdSelKind::Prop, skip} : EdSel{});
    // Markers (spawns, sites, lights) don't hold props up: look past them to the floor.
    if (s.kind != EdSelKind::Brush && s.kind != EdSelKind::Prop) s = EdSel{};
    Vec3 mn, mx;
    bool solid = s.valid() && selectionBounds(s, mn, mx);
    const Brush* brush = s.kind == EdSelKind::Brush ? &level_.brushes[s.index] : nullptr;
    bool slope = brush && brush->type != BrushType::Box;
    if (solid) {
        Vec3 h = o + d * t;
        if (n.y > 0.5f) {
            // On top of it.
            out.x = snap(h.x);
            out.z = snap(h.z);
            out.y = slope ? slopeTopY(*brush, out.x, out.z) : mx.y;
        } else if (!slope) {
            // Flush against its side, turned to run along it.
            bool faceX = std::fabs(n.x) > 0.5f; // the face looks along X, so it runs along Z
            if (out.type != PropType::Drum) out.yaw = faceX ? kPi * 0.5f : 0.0f;
            out.y = mn.y;
            MapBox c = propCollider(out);
            float hx = (c.maxX - c.minX) * 0.5f, hz = (c.maxZ - c.minZ) * 0.5f;
            float gap = s.kind == EdSelKind::Prop ? kPropGap : kPropWallGap;
            if (faceX) {
                out.x = n.x > 0.0f ? mx.x + hx + gap : mn.x - hx - gap;
                out.z = snap(h.z);
            } else {
                out.z = n.z > 0.0f ? mx.z + hz + gap : mn.z - hz - gap;
                out.x = snap(h.x);
            }
        } else {
            // The side of a staircase or ramp: on the floor beside it.
            Vec3 q = h + n * 0.3f;
            out.x = snap(q.x);
            out.z = snap(q.z);
            out.y = mn.y;
        }
    } else {
        if (std::fabs(d.y) < 1e-4f) return false;
        float tg = -o.y / d.y;
        if (tg <= 0.0f || tg > 2000.0f) return false;
        Vec3 h = o + d * tg;
        out.x = snap(h.x);
        out.z = snap(h.z);
        out.y = 0.0f;
    }
    clampProp(out);
    settleProp(out, skip);
    return true;
}

bool LevelEditor::previewProp(MapProp& out) const {
    if (drag_ == Drag::MoveProp || drag_ == Drag::ResizeProp || (drag_ == Drag::Elevate && sel_.kind == EdSelKind::Prop)) {
        if (drag_ == Drag::MoveProp && !moveStarted_) return false;
        out = moveProp_;
        return true;
    }
    if (drag_ != Drag::None || tool_ != EdTool::Prop || !ghostValid_) return false;
    out = ghost_;
    return true;
}

void LevelEditor::setPropType(PropType t) {
    propType_ = t;
    if (sel_.kind == EdSelKind::Prop) {
        MapProp& p = level_.props[sel_.index];
        if (p.type != t) {
            pushUndo();
            MapProp q = propTpl_[static_cast<int>(t)];
            q.x = p.x;
            q.y = p.y;
            q.z = p.z;
            q.yaw = p.yaw;
            q.seed = p.seed;
            settleProp(q, sel_.index);
            level_.props[sel_.index] = q;
            modified();
        }
    }
    flash(std::string("Prop: ") + propLabel(t));
}

void LevelEditor::setObjectCategory(int c) {
    const int n = static_cast<int>(propModelCategories().size());
    objCategory_ = n ? std::clamp(c, 0, n - 1) : 0;
    objPage_ = 0;
}

void LevelEditor::pageObjects(int dir) { objPage_ = std::max(0, objPage_ + (dir > 0 ? 1 : -1)); }

void LevelEditor::setPropModel(int index) {
    if (index < 0 || index >= static_cast<int>(propModels().size())) return;
    propTpl_[3].variant = index;
    propType_ = PropType::Model;
    if (sel_.kind == EdSelKind::Prop && level_.props[sel_.index].type == PropType::Model) {
        MapProp& p = level_.props[sel_.index];
        if (p.variant != index) {
            pushUndo();
            p.variant = index;
            settleProp(p, sel_.index);
            modified();
        }
    }
    flash(propModels()[index].label);
}

// ---------------------------------------------------------------------------------------------
// Mouse
// ---------------------------------------------------------------------------------------------

void LevelEditor::mouseDown(float x, float y, bool shift, bool) {
    if (renaming_) {
        renaming_ = false;
        return;
    }
    if (openDialog || newDialog) return;
    mouseX_ = x;
    mouseY_ = y;
    if (tool_ == EdTool::Select) {
        if (sel_.valid()) {
            EdHandle h = pickHandle(x, y);
            if (h != EdHandle::None) {
                activeHandle_ = h;
                hoverHandle_ = h;
                pressX_ = x;
                pressY_ = y;
                selectionBounds(sel_, resizeOrigMn_, resizeOrigMx_);
                std::vector<std::pair<EdHandle, Vec3>> handles;
                selectionHandles(handles);
                resizeGrabPos_ = (resizeOrigMn_ + resizeOrigMx_) * 0.5f;
                for (const auto& [hk, hp] : handles)
                    if (hk == h) resizeGrabPos_ = hp;
                if (h == EdHandle::ElevateY) {
                    elevateGrabY_ = resizeGrabPos_.y;
                    verticalRayY(x, y, resizeGrabPos_, elevateGrabY_);
                    if (sel_.kind == EdSelKind::Brush) {
                        moveOrig_ = level_.brushes[sel_.index];
                        resizeBrush_ = moveOrig_;
                        moveGroup_.clear();
                        moveGroupOrig_.clear();
                        if (shift && moveOrig_.group > 0) {
                            for (int i = 0; i < static_cast<int>(level_.brushes.size()); ++i) {
                                if (level_.brushes[i].group == moveOrig_.group) {
                                    moveGroup_.push_back(i);
                                    moveGroupOrig_.push_back(level_.brushes[i]);
                                }
                            }
                        }
                        moveDelta_ = {};
                    } else if (sel_.kind == EdSelKind::Prop) {
                        resizePropOrig_ = level_.props[sel_.index];
                        moveProp_ = resizePropOrig_;
                        moveStarted_ = true;
                    } else {
                        movePointPos_ = pointOf(sel_);
                    }
                    drag_ = Drag::Elevate;
                    return;
                }
                if (sel_.kind == EdSelKind::Brush) {
                    moveOrig_ = level_.brushes[sel_.index];
                    resizeBrush_ = moveOrig_;
                    drag_ = Drag::ResizeBrush;
                    return;
                }
                if (sel_.kind == EdSelKind::Prop) {
                    resizePropOrig_ = level_.props[sel_.index];
                    moveProp_ = resizePropOrig_;
                    moveStarted_ = true;
                    drag_ = Drag::ResizeProp;
                    return;
                }
                if (sel_.kind == EdSelKind::Site) {
                    resizeSiteOrigR_ = level_.sites[sel_.index].radius;
                    resizeSiteCurR_ = resizeSiteOrigR_;
                    movePointPos_ = pointOf(sel_);
                    drag_ = Drag::ResizeSite;
                    return;
                }
            }
        }
        Vec3 o, d, n;
        float t;
        screenRay(x, y, o, d);
        EdSel s = pick(o, d, t, n);
        sel_ = s;
        activeHandle_ = EdHandle::None;
        if (!s.valid()) return;
        if (s.kind == EdSelKind::Prop) {
            moveProp_ = level_.props[s.index];
            moveStarted_ = false;
            pressX_ = x;
            pressY_ = y;
            drag_ = Drag::MoveProp;
            return;
        }
        if (s.kind == EdSelKind::Brush) {
            moveOrig_ = level_.brushes[s.index];
            moveGroup_.clear();
            moveGroupOrig_.clear();
            if (shift && moveOrig_.group > 0) {
                for (int i = 0; i < static_cast<int>(level_.brushes.size()); ++i) {
                    if (level_.brushes[i].group == moveOrig_.group) {
                        moveGroup_.push_back(i);
                        moveGroupOrig_.push_back(level_.brushes[i]);
                    }
                }
            }
            dragPlaneY_ = moveOrig_.mn.y;
            Vec3 hit;
            if (!surfacePoint(x, y, hit, std::max(0.0f, dragPlaneY_))) hit = o + d * t;
            grabOffset_ = Vec3{hit.x - moveOrig_.mn.x, 0.0f, hit.z - moveOrig_.mn.z};
            moveDelta_ = {};
            drag_ = Drag::Move;
        } else {
            movePointPos_ = pointOf(s);
            drag_ = Drag::MovePoint;
        }
        return;
    }
    if (tool_ == EdTool::Prop) {
        MapProp pr;
        if (!propAt(x, y, propTemplate(), -1, pr)) return;
        if (level_.props.size() >= prop::kMaxProps) {
            flash("Too many props");
            return;
        }
        pushUndo();
        pr.seed = newSeed();
        level_.props.push_back(pr);
        sel_ = {EdSelKind::Prop, static_cast<int>(level_.props.size()) - 1};
        char buf[96];
        if (pr.type == PropType::Drum) std::snprintf(buf, sizeof(buf), "Drum placed (%s)", drumPaintLabel(pr.variant));
        else if (pr.type == PropType::PalletStack) std::snprintf(buf, sizeof(buf), "Stack of %d pallets placed", pr.count);
        else if (const PropModelDef* d = propModelOf(pr)) std::snprintf(buf, sizeof(buf), "%s placed  (R turns it)", d->label.c_str());
        else std::snprintf(buf, sizeof(buf), "Sandbag wall placed  (%.1f m long, %.2f m high)", pr.length, pr.count * prop::kBagCourse);
        flash(buf);
        modified();
        return;
    }
    if (tool_ == EdTool::Door || tool_ == EdTool::Window) {
        cutOpening(x, y, tool_ == EdTool::Door);
        return;
    }
    Vec3 p;
    if (!surfacePoint(x, y, p)) return;
    p = snapXZ(p);
    if (tool_ >= EdTool::SpawnT) {
        placePoint(tool_, p);
        return;
    }
    dragA_ = dragB_ = p;
    dragPlaneY_ = p.y;
    drag_ = Drag::Place;
}

void LevelEditor::mouseMove(float x, float y) {
    mouseX_ = x;
    mouseY_ = y;
    Vec3 p;
    switch (drag_) {
    case Drag::Place:
        if (surfacePoint(x, y, p, std::max(0.0f, dragPlaneY_))) dragB_ = Vec3{snap(p.x), dragPlaneY_, snap(p.z)};
        break;
    case Drag::Move:
        if (surfacePoint(x, y, p, std::max(0.0f, dragPlaneY_))) {
            Vec3 ref{p.x - grabOffset_.x, 0.0f, p.z - grabOffset_.z};
            moveDelta_ = Vec3{snap(ref.x) - moveOrig_.mn.x, 0.0f, snap(ref.z) - moveOrig_.mn.z};
        }
        break;
    case Drag::MovePoint: {
        // Points follow the surface under the cursor, ignoring the marker being dragged.
        EdSel keep = sel_;
        Vec3 o, d;
        screenRay(x, y, o, d);
        float best = 1e9f, t;
        Vec3 n, hitP{};
        bool hit = false;
        for (int i = 0; i < static_cast<int>(level_.brushes.size()); ++i) {
            if (rayBox(o, d, level_.brushes[i].mn, level_.brushes[i].mx, t, n) && t < best && n.y > 0.5f) {
                best = t;
                hitP = o + d * t;
                hitP.y = level_.brushes[i].mx.y;
                hit = true;
            }
        }
        if (!hit && surfacePoint(x, y, hitP, 0.0f)) hit = true;
        if (hit) movePointPos_ = snapXZ(hitP);
        if (keep.kind == EdSelKind::Light || keep.kind == EdSelKind::Sound) movePointPos_.y = pointOf(keep).y; // lights and sounds keep their height
        sel_ = keep;
        break;
    }
    case Drag::MoveProp:
        if (!moveStarted_ && std::fabs(x - pressX_) + std::fabs(y - pressY_) < 5.0f) break;
        moveStarted_ = true;
        if (sel_.kind == EdSelKind::Prop && sel_.index < static_cast<int>(level_.props.size())) {
            MapProp q;
            if (propAt(x, y, level_.props[sel_.index], sel_.index, q)) moveProp_ = q;
        }
        break;
    case Drag::ResizeBrush: {
        int bits = static_cast<int>(activeHandle_) - static_cast<int>(EdHandle::Corner000);
        if (bits < 0 || bits > 7) break;
        const bool maxX = (bits & 1) != 0, maxY = (bits & 2) != 0, maxZ = (bits & 4) != 0;
        Vec3 hit;
        if (!cornerRayTarget(x, y, maxY, resizeGrabPos_, resizeOrigMn_.y, hit)) break;
        const float kMin = 0.2f;
        Brush b = moveOrig_;
        if (maxX) b.mx.x = std::max(resizeOrigMn_.x + kMin, snap(hit.x));
        else b.mn.x = std::min(resizeOrigMx_.x - kMin, snap(hit.x));
        if (maxZ) b.mx.z = std::max(resizeOrigMn_.z + kMin, snap(hit.z));
        else b.mn.z = std::min(resizeOrigMx_.z - kMin, snap(hit.z));
        if (maxY) b.mx.y = std::max(resizeOrigMn_.y + kMin, snap(hit.y));
        resizeBrush_ = b;
        break;
    }
    case Drag::ResizeProp: {
        int bits = static_cast<int>(activeHandle_) - static_cast<int>(EdHandle::Corner000);
        if (bits < 0 || bits > 7) break;
        const bool maxX = (bits & 1) != 0, maxY = (bits & 2) != 0, maxZ = (bits & 4) != 0;
        Vec3 hit;
        if (!cornerRayTarget(x, y, maxY, resizeGrabPos_, resizeOrigMn_.y, hit)) break;
        const float kMin = 0.2f;
        Vec3 nmn = resizeOrigMn_, nmx = resizeOrigMx_;
        if (maxX) nmx.x = std::max(resizeOrigMn_.x + kMin, snap(hit.x));
        else nmn.x = std::min(resizeOrigMx_.x - kMin, snap(hit.x));
        if (maxZ) nmx.z = std::max(resizeOrigMn_.z + kMin, snap(hit.z));
        else nmn.z = std::min(resizeOrigMx_.z - kMin, snap(hit.z));
        if (maxY) nmx.y = std::max(resizeOrigMn_.y + kMin, snap(hit.y));
        const float origW = std::max(0.1f, resizeOrigMx_.x - resizeOrigMn_.x);
        const float origH = std::max(0.1f, resizeOrigMx_.y - resizeOrigMn_.y);
        const float origD = std::max(0.1f, resizeOrigMx_.z - resizeOrigMn_.z);
        const float rx = (nmx.x - nmn.x) / origW;
        const float ry = (nmx.y - nmn.y) / origH;
        const float rz = (nmx.z - nmn.z) / origD;
        const bool side = std::fabs(std::sin(resizePropOrig_.yaw)) > 0.70710678f;
        const float localRx = side ? rz : rx;
        const float localRz = side ? rx : rz;
        MapProp pr = resizePropOrig_;
        const PropModelDef* md = propModelOf(pr);
        if (pr.type == PropType::Drum || (md && md->pole)) {
            float rRatio = std::sqrt(std::max(0.01f, localRx * localRz));
            pr.scaleX = pr.scaleZ = clampf(resizePropOrig_.scaleX * rRatio, 0.25f, 8.0f);
            if (maxY) pr.scaleY = clampf(resizePropOrig_.scaleY * ry, 0.25f, 8.0f);
        } else {
            pr.scaleX = clampf(resizePropOrig_.scaleX * localRx, 0.25f, 8.0f);
            pr.scaleZ = clampf(resizePropOrig_.scaleZ * localRz, 0.25f, 8.0f);
            if (maxY) pr.scaleY = clampf(resizePropOrig_.scaleY * ry, 0.25f, 8.0f);
        }
        clampProp(pr);
        MapBox curB = propCollider(pr);
        pr.x += maxX ? (resizeOrigMn_.x - curB.minX) : (resizeOrigMx_.x - curB.maxX);
        pr.z += maxZ ? (resizeOrigMn_.z - curB.minZ) : (resizeOrigMx_.z - curB.maxZ);
        moveProp_ = pr;
        break;
    }
    case Drag::ResizeSite: {
        Vec3 hit;
        if (!cornerRayTarget(x, y, false, resizeGrabPos_, resizeOrigMn_.y, hit)) break;
        Vec3 c = pointOf(sel_);
        float r = std::max(std::fabs(hit.x - c.x), std::fabs(hit.z - c.z));
        resizeSiteCurR_ = clampf(snap(r), 2.0f, 12.0f);
        break;
    }
    case Drag::Elevate: {
        float curY = elevateGrabY_;
        if (!verticalRayY(x, y, resizeGrabPos_, curY)) break;
        float dy = snap(curY - elevateGrabY_);
        if (sel_.kind == EdSelKind::Brush) {
            dy = std::max(dy, -resizeOrigMn_.y);
            moveDelta_ = {0.0f, dy, 0.0f};
            resizeBrush_ = moveOrig_;
            resizeBrush_.mn.y += dy;
            resizeBrush_.mx.y += dy;
        } else if (sel_.kind == EdSelKind::Prop) {
            moveProp_ = resizePropOrig_;
            moveProp_.y = std::max(0.0f, resizePropOrig_.y + dy);
        } else {
            Vec3 orig = pointOf(sel_);
            float minY = (sel_.kind == EdSelKind::Light || sel_.kind == EdSelKind::Sound) ? 0.1f : 0.0f;
            movePointPos_ = {orig.x, std::max(minY, orig.y + dy), orig.z};
        }
        break;
    }
    default: break;
    }
}

void LevelEditor::mouseUp(float, float) {
    Drag d = drag_;
    drag_ = Drag::None;
    activeHandle_ = EdHandle::None;
    if (d == Drag::Place) {
        std::vector<Brush> add = brushesFromDrag(dragA_, dragB_);
        if (add.empty()) return;
        pushUndo();
        bool joined = false;
        if (tool_ == EdTool::Road) {
            const size_t before = level_.brushes.size(), pieces = add.size();
            joinRoads(level_.brushes, add); // junctions with the roads already there
            if (add.empty()) {
                flash("There is road there already");
                modified();
                return;
            }
            joined = level_.brushes.size() != before || add.size() != pieces;
        }
        int group = add.size() > 1 ? nextGroup_++ : 0;
        for (Brush& b : add) {
            b.group = group;
            level_.brushes.push_back(b);
        }
        if (tool_ == EdTool::Tunnel) { // lamps along the roof, 8 m apart
            const Brush& roof = add.back();
            const bool alongX = roof.mx.x - roof.mn.x > roof.mx.z - roof.mn.z;
            const float s0 = alongX ? roof.mn.x : roof.mn.z, s1 = alongX ? roof.mx.x : roof.mx.z;
            const float c = alongX ? (roof.mn.z + roof.mx.z) * 0.5f : (roof.mn.x + roof.mx.x) * 0.5f;
            for (float s = s0 + 4.0f; s < s1 - 1.0f; s += 8.0f) {
                MapLight l;
                l.pos = alongX ? Vec3{s, roof.mn.y - 0.35f, c} : Vec3{c, roof.mn.y - 0.35f, s};
                l.color = {1.0f, 0.92f, 0.78f};
                l.intensity = 5.0f;
                l.range = 9.0f;
                level_.lights.push_back(l);
            }
        }
        if (tool_ == EdTool::Rail) {
            const Brush& bed = add[0];
            level_.sounds.push_back({AmbientKind::Train, (bed.mn + bed.mx) * 0.5f + Vec3{0.0f, 1.0f, 0.0f}, 45.0f, 1.0f});
        }
        if (tool_ == EdTool::Rail)
            for (MapProp& p : railTrack(dragA_, dragB_))
                if (level_.props.size() < prop::kMaxProps) {
                    p.seed = newSeed();
                    level_.props.push_back(p);
                }
        sel_ = {EdSelKind::Brush, static_cast<int>(level_.brushes.size()) - static_cast<int>(add.size())};
        Vec3 sz = add[0].mx - add[0].mn;
        char buf[128];
        std::snprintf(buf, sizeof(buf), "%s placed  (%.2f x %.2f x %.2f m)%s", toolName(tool_), sz.x, sz.y, sz.z,
                      joined ? "  -  joined to the roads it meets" : group ? "  -  Shift+drag moves the whole room" : "");
        flash(buf);
        modified();
    } else if (d == Drag::Move) {
        if (length(moveDelta_) < 1e-4f) return;
        pushUndo();
        if (moveGroup_.empty()) {
            Brush& b = level_.brushes[sel_.index];
            b.mn = moveOrig_.mn + moveDelta_;
            b.mx = moveOrig_.mx + moveDelta_;
        } else {
            for (size_t i = 0; i < moveGroup_.size(); ++i) {
                level_.brushes[moveGroup_[i]].mn = moveGroupOrig_[i].mn + moveDelta_;
                level_.brushes[moveGroup_[i]].mx = moveGroupOrig_[i].mx + moveDelta_;
            }
        }
        modified();
    } else if (d == Drag::MovePoint) {
        if (length(movePointPos_ - pointOf(sel_)) < 1e-4f) return;
        pushUndo();
        setPointOf(sel_, movePointPos_);
        modified();
    } else if (d == Drag::MoveProp) {
        if (!moveStarted_ || sel_.kind != EdSelKind::Prop || sel_.index >= static_cast<int>(level_.props.size())) return;
        const MapProp& cur = level_.props[sel_.index];
        if (std::fabs(cur.x - moveProp_.x) + std::fabs(cur.y - moveProp_.y) + std::fabs(cur.z - moveProp_.z) + std::fabs(cur.yaw - moveProp_.yaw) < 1e-4f)
            return;
        pushUndo();
        level_.props[sel_.index] = moveProp_;
        modified();
    } else if (d == Drag::ResizeBrush) {
        if (sel_.kind != EdSelKind::Brush || sel_.index >= static_cast<int>(level_.brushes.size())) return;
        if (length(resizeBrush_.mn - moveOrig_.mn) + length(resizeBrush_.mx - moveOrig_.mx) < 1e-4f) return;
        pushUndo();
        level_.brushes[sel_.index] = resizeBrush_;
        modified();
    } else if (d == Drag::ResizeProp) {
        if (sel_.kind != EdSelKind::Prop || sel_.index >= static_cast<int>(level_.props.size())) return;
        const MapProp& cur = level_.props[sel_.index];
        if (std::fabs(cur.x - moveProp_.x) + std::fabs(cur.y - moveProp_.y) + std::fabs(cur.z - moveProp_.z) +
                std::fabs(cur.scaleX - moveProp_.scaleX) + std::fabs(cur.scaleY - moveProp_.scaleY) + std::fabs(cur.scaleZ - moveProp_.scaleZ) <
            1e-4f)
            return;
        pushUndo();
        level_.props[sel_.index] = moveProp_;
        modified();
    } else if (d == Drag::ResizeSite) {
        if (sel_.kind != EdSelKind::Site || sel_.index < 0 || sel_.index > 1) return;
        if (std::fabs(resizeSiteCurR_ - resizeSiteOrigR_) < 1e-4f) return;
        pushUndo();
        level_.sites[sel_.index].radius = resizeSiteCurR_;
        modified();
    } else if (d == Drag::Elevate) {
        if (sel_.kind == EdSelKind::Brush && sel_.index < static_cast<int>(level_.brushes.size())) {
            if (std::fabs(moveDelta_.y) < 1e-4f) return;
            pushUndo();
            if (moveGroup_.empty()) {
                Brush& b = level_.brushes[sel_.index];
                b.mn = moveOrig_.mn + moveDelta_;
                b.mx = moveOrig_.mx + moveDelta_;
            } else {
                for (size_t i = 0; i < moveGroup_.size(); ++i) {
                    level_.brushes[moveGroup_[i]].mn = moveGroupOrig_[i].mn + moveDelta_;
                    level_.brushes[moveGroup_[i]].mx = moveGroupOrig_[i].mx + moveDelta_;
                }
            }
            modified();
        } else if (sel_.kind == EdSelKind::Prop && sel_.index < static_cast<int>(level_.props.size())) {
            if (std::fabs(moveProp_.y - resizePropOrig_.y) < 1e-4f) return;
            pushUndo();
            level_.props[sel_.index].y = moveProp_.y;
            modified();
        } else if (sel_.valid()) {
            if (std::fabs(movePointPos_.y - pointOf(sel_).y) < 1e-4f) return;
            pushUndo();
            setPointOf(sel_, movePointPos_);
            modified();
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Panel actions
// ---------------------------------------------------------------------------------------------

void LevelEditor::setTool(EdTool t) {
    tool_ = t;
    drag_ = Drag::None;
    hoverHandle_ = activeHandle_ = EdHandle::None;
    if (t != EdTool::Select) sel_ = EdSel{};
}

void LevelEditor::setMaterial(SurfaceMat m) {
    mat_ = m;
    if (sel_.kind == EdSelKind::Brush) {
        pushUndo();
        level_.brushes[sel_.index].mat = m;
        modified();
    }
    flash(std::string("Material: ") + materialLabel(m));
}

void LevelEditor::setKind(BoxKind k) {
    if (sel_.kind != EdSelKind::Brush || level_.brushes[sel_.index].type != BrushType::Box) return;
    pushUndo();
    level_.brushes[sel_.index].kind = k;
    modified();
}

void LevelEditor::adjust(EdProp p, int sign) {
    float s = static_cast<float>(sign);
    // Prop settings: the selected prop (and the tool remembers them for the next one), else the tool's next prop.
    auto propSetting = [&](MapProp& pr) {
        if (p == EdProp::PropVariant) {
            int n = pr.type == PropType::Drum ? prop::kDrumPaints
                    : pr.type == PropType::Model ? std::max(1, static_cast<int>(propModels().size()))
                                                 : prop::kPalletWeathers;
            pr.variant = ((pr.variant + (sign > 0 ? 1 : -1)) % n + n) % n;
        }
        if (p == EdProp::PropScale) {
            const float step = 0.15f * s;
            pr.scaleX += step;
            pr.scaleY += step;
            pr.scaleZ += step;
        }
        if (p == EdProp::PropCount || (p == EdProp::SizeY && (pr.type == PropType::PalletStack || pr.type == PropType::Sandbags)))
            pr.count += sign > 0 ? 1 : -1;
        else if (p == EdProp::SizeY)
            pr.scaleY += 0.15f * s;
        if (p == EdProp::PropLength || ((p == EdProp::SizeX || p == EdProp::SizeZ) && pr.type == PropType::Sandbags))
            pr.length += 0.2f * s;
        else if (p == EdProp::SizeX)
            pr.scaleX += 0.15f * s;
        else if (p == EdProp::SizeZ)
            pr.scaleZ += 0.15f * s;
        clampProp(pr);
    };
    bool propOnly = p == EdProp::PropVariant || p == EdProp::PropCount || p == EdProp::PropLength || p == EdProp::PropScale;
    if (propOnly && sel_.kind != EdSelKind::Prop) {
        propSetting(propTpl_[static_cast<int>(propType_)]);
        return;
    }
    if (p == EdProp::LevelW || p == EdProp::LevelD) {
        pushUndo();
        float& v = p == EdProp::LevelW ? level_.width : level_.depth;
        v = clampf(v + 4.0f * s, 16.0f, 400.0f);
        modified();
        return;
    }
    if (p == EdProp::ToolHeight) {
        float* h = nullptr;
        switch (tool_) {
        case EdTool::Wall: h = &wallHeight_; break;
        case EdTool::Box: h = &boxSize_; break;
        case EdTool::Floor: h = &floorThick_; break;
        case EdTool::Stairs: h = &stairsRise_; break;
        case EdTool::Ramp: h = &rampRise_; break;
        case EdTool::Room: h = &roomHeight_; break;
        case EdTool::Cylinder: h = &pillarHeight_; break;
        case EdTool::Tunnel: h = &tunnelHeight_; break;
        default: break;
        }
        if (h) *h = clampf(*h + 0.25f * s, 0.25f, 16.0f);
        return;
    }
    if (!sel_.valid()) return;
    pushUndo();
    float g = grid_ * s;
    if (sel_.kind == EdSelKind::Brush) {
        Brush& b = level_.brushes[sel_.index];
        switch (p) {
        case EdProp::PosX: b.mn.x += g; b.mx.x += g; break;
        case EdProp::PosY: b.mn.y += g; b.mx.y += g; break;
        case EdProp::PosZ: b.mn.z += g; b.mx.z += g; break;
        case EdProp::SizeX: b.mx.x = std::max(b.mn.x + 0.1f, b.mx.x + g); break;
        case EdProp::SizeY: b.mx.y = std::max(b.mn.y + 0.1f, b.mx.y + g); break;
        case EdProp::SizeZ: b.mx.z = std::max(b.mn.z + 0.1f, b.mx.z + g); break;
        default: break;
        }
    } else if (sel_.kind == EdSelKind::SpawnT || sel_.kind == EdSelKind::SpawnCT) {
        SpawnPoint& sp = (sel_.kind == EdSelKind::SpawnT ? level_.spawnsT : level_.spawnsCT)[sel_.index];
        if (p == EdProp::PosX) sp.x += g;
        if (p == EdProp::PosY) sp.y = std::max(0.0f, sp.y + g);
        if (p == EdProp::PosZ) sp.z += g;
        if (p == EdProp::Yaw) sp.yaw = wrapAngle(sp.yaw + s * kPi * 0.25f);
    } else if (sel_.kind == EdSelKind::Sound) {
        MapSound& sd = level_.sounds[sel_.index];
        if (p == EdProp::PosX) sd.pos.x += g;
        if (p == EdProp::PosY) sd.pos.y = std::max(0.1f, sd.pos.y + g);
        if (p == EdProp::PosZ) sd.pos.z += g;
        if (p == EdProp::Radius) sd.radius = clampf(sd.radius + s * 2.0f, 2.0f, 200.0f);
        if (p == EdProp::Intensity) sd.volume = clampf(sd.volume * (sign > 0 ? 1.25f : 0.8f), 0.05f, 4.0f);
        if (p == EdProp::SoundKind) {
            const int n = static_cast<int>(AmbientKind::Count);
            sd.kind = static_cast<AmbientKind>((static_cast<int>(sd.kind) + (sign > 0 ? 1 : n - 1)) % n);
            soundKind_ = sd.kind;
        }
    } else if (sel_.kind == EdSelKind::Light) {
        MapLight& l = level_.lights[sel_.index];
        static const Vec3 colors[] = {{1.0f, 0.95f, 0.88f}, {1.0f, 0.80f, 0.55f}, {0.75f, 0.85f, 1.0f},
                                      {1.0f, 0.55f, 0.20f}, {1.0f, 0.25f, 0.18f}, {0.35f, 1.0f, 0.45f}};
        if (p == EdProp::PosX) l.pos.x += g;
        if (p == EdProp::PosY) l.pos.y = std::max(0.1f, l.pos.y + g);
        if (p == EdProp::PosZ) l.pos.z += g;
        if (p == EdProp::Intensity) l.intensity = clampf(l.intensity * (sign > 0 ? 1.25f : 0.8f), 0.5f, 120.0f);
        if (p == EdProp::Range) l.range = clampf(l.range + s, 2.0f, 60.0f);
        if (p == EdProp::LightColor) {
            int n = static_cast<int>(sizeof(colors) / sizeof(colors[0])), cur = 0;
            for (int i = 0; i < n; ++i)
                if (length(colors[i] - l.color) < 0.01f) cur = i;
            l.color = colors[(cur + (sign > 0 ? 1 : n - 1)) % n];
        }
    } else if (sel_.kind == EdSelKind::Prop) {
        MapProp& pr = level_.props[sel_.index];
        if (p == EdProp::PosX) pr.x += g;
        if (p == EdProp::PosY) pr.y = std::max(0.0f, pr.y + g);
        if (p == EdProp::PosZ) pr.z += g;
        float oldLen = pr.length;
        propSetting(pr);
        if (pr.length != oldLen) settleProp(pr, sel_.index);
        // The tool keeps the look for the next prop of this type.
        MapProp& tpl = propTpl_[static_cast<int>(pr.type)];
        tpl.variant = pr.variant;
        tpl.count = pr.count;
        tpl.length = pr.length;
        propType_ = pr.type;
    } else if (sel_.kind == EdSelKind::Site) {
        BombSite& st = level_.sites[sel_.index];
        if (p == EdProp::PosX) st.x += g;
        if (p == EdProp::PosY) st.y = std::max(0.0f, st.y + g);
        if (p == EdProp::PosZ) st.z += g;
        if (p == EdProp::Radius) st.radius = clampf(st.radius + 0.5f * s, 2.0f, 12.0f);
    }
    modified();
}

void LevelEditor::rotateSelection() {
    if (sel_.kind == EdSelKind::Brush) {
        pushUndo();
        Brush& b = level_.brushes[sel_.index];
        float cx = (b.mn.x + b.mx.x) * 0.5f, cz = (b.mn.z + b.mx.z) * 0.5f;
        float hx = (b.mx.x - b.mn.x) * 0.5f, hz = (b.mx.z - b.mn.z) * 0.5f;
        b.mn.x = cx - hz;
        b.mx.x = cx + hz;
        b.mn.z = cz - hx;
        b.mx.z = cz + hx;
        switch (b.dir) {
        case RiseDir::PosZ: b.dir = RiseDir::PosX; break;
        case RiseDir::PosX: b.dir = RiseDir::NegZ; break;
        case RiseDir::NegZ: b.dir = RiseDir::NegX; break;
        case RiseDir::NegX: b.dir = RiseDir::PosZ; break;
        }
        modified();
    } else if (sel_.kind == EdSelKind::SpawnT || sel_.kind == EdSelKind::SpawnCT) {
        adjust(EdProp::Yaw, 2);
    } else if (sel_.kind == EdSelKind::Prop) {
        pushUndo();
        MapProp& pr = level_.props[sel_.index];
        pr.yaw = wrapAngle(pr.yaw + kPi * 0.5f);
        settleProp(pr, sel_.index);
        modified();
    } else if (tool_ == EdTool::Prop) {
        MapProp& tpl = propTpl_[static_cast<int>(propType_)];
        tpl.yaw = wrapAngle(tpl.yaw + kPi * 0.5f);
        flash("Turned (props against a wall line up with it by themselves)");
    }
}

void LevelEditor::deleteSelection() {
    if (!sel_.valid()) return;
    pushUndo();
    switch (sel_.kind) {
    case EdSelKind::Brush: level_.brushes.erase(level_.brushes.begin() + sel_.index); break;
    case EdSelKind::SpawnT: level_.spawnsT.erase(level_.spawnsT.begin() + sel_.index); break;
    case EdSelKind::SpawnCT: level_.spawnsCT.erase(level_.spawnsCT.begin() + sel_.index); break;
    case EdSelKind::Site: level_.hasSite[sel_.index] = false; break;
    case EdSelKind::Light: level_.lights.erase(level_.lights.begin() + sel_.index); break;
    case EdSelKind::Sound: level_.sounds.erase(level_.sounds.begin() + sel_.index); break;
    case EdSelKind::Prop: level_.props.erase(level_.props.begin() + sel_.index); break;
    default: break;
    }
    sel_ = EdSel{};
    flash("Deleted");
    modified();
}

void LevelEditor::duplicateSelection() {
    if (!sel_.valid()) return;
    pushUndo();
    if (sel_.kind == EdSelKind::Brush) {
        Brush b = level_.brushes[sel_.index];
        float w = b.mx.x - b.mn.x;
        Vec3 off = rightDir();
        off = std::fabs(off.x) >= std::fabs(off.z) ? Vec3{(off.x >= 0 ? 1.0f : -1.0f) * std::max(grid_, w), 0, 0}
                                                    : Vec3{0, 0, (off.z >= 0 ? 1.0f : -1.0f) * std::max(grid_, b.mx.z - b.mn.z)};
        b.mn += off;
        b.mx += off;
        b.group = 0;
        b.inModel = false; // the model has nothing there: a copy is a new box, drawn in play
        level_.brushes.push_back(b);
        sel_ = {EdSelKind::Brush, static_cast<int>(level_.brushes.size()) - 1};
    } else if (sel_.kind == EdSelKind::SpawnT || sel_.kind == EdSelKind::SpawnCT) {
        auto& v = sel_.kind == EdSelKind::SpawnT ? level_.spawnsT : level_.spawnsCT;
        SpawnPoint sp = v[sel_.index];
        sp.x += 1.5f;
        v.push_back(sp);
        sel_.index = static_cast<int>(v.size()) - 1;
    } else if (sel_.kind == EdSelKind::Sound) {
        MapSound sd = level_.sounds[sel_.index];
        sd.pos += snapXZ(rightDir() * 2.0f);
        level_.sounds.push_back(sd);
        sel_.index = static_cast<int>(level_.sounds.size()) - 1;
    } else if (sel_.kind == EdSelKind::Light) {
        MapLight l = level_.lights[sel_.index];
        l.pos += snapXZ(rightDir() * 2.0f);
        level_.lights.push_back(l);
        sel_.index = static_cast<int>(level_.lights.size()) - 1;
    } else if (sel_.kind == EdSelKind::Prop) {
        if (level_.props.size() >= prop::kMaxProps) return;
        MapProp pr = level_.props[sel_.index];
        MapBox c = propCollider(pr);
        Vec3 r = rightDir();
        if (std::fabs(r.x) >= std::fabs(r.z)) pr.x += (r.x >= 0 ? 1.0f : -1.0f) * (c.maxX - c.minX + kPropGap);
        else pr.z += (r.z >= 0 ? 1.0f : -1.0f) * (c.maxZ - c.minZ + kPropGap);
        pr.seed = newSeed();
        settleProp(pr, -1);
        level_.props.push_back(pr);
        sel_.index = static_cast<int>(level_.props.size()) - 1;
    }
    flash("Duplicated");
    modified();
}

void LevelEditor::cycleGround() {
    static const SurfaceMat order[] = {SurfaceMat::DevFloor, SurfaceMat::DevGrey, SurfaceMat::DevOrange, SurfaceMat::DevDark,
                                       SurfaceMat::DevWhite, SurfaceMat::SandGround, SurfaceMat::Concrete, SurfaceMat::FloorTile,
                                       SurfaceMat::Grass,    SurfaceMat::Asphalt,    SurfaceMat::Sidewalk, SurfaceMat::Gravel};
    int n = static_cast<int>(sizeof(order) / sizeof(order[0]));
    int i = 0;
    for (; i < n; ++i)
        if (order[i] == level_.ground) break;
    pushUndo();
    level_.ground = order[(i + 1) % n];
    modified();
}

void LevelEditor::toggleLightingPreview() {
    bakedPreview = !bakedPreview;
    worldDirty = true;
    flash(bakedPreview ? "Baked lighting preview on: sun, sky, bounce light and lights (re-bakes after each change)"
                       : "Flat lighting (fast editing)");
}

void LevelEditor::toggleModelView() {
    showModel = !showModel;
    flash(showModel ? "Showing the level's model as it looks in play, with its collision boxes outlined"
                    : "Showing only the collision boxes (what players walk on and are blocked by)");
}

void LevelEditor::beginRename() {
    renaming_ = true;
    renameBuf_ = level_.name;
}

void LevelEditor::cycleGrid(int dir) {
    static const float sizes[] = {0.125f, 0.25f, 0.5f, 1.0f, 2.0f};
    int i = 2;
    for (int k = 0; k < 5; ++k)
        if (std::fabs(sizes[k] - grid_) < 1e-4f) i = k;
    i = std::clamp(i + dir, 0, 4);
    grid_ = sizes[i];
    char buf[48];
    std::snprintf(buf, sizeof(buf), "Grid %.3g m", grid_);
    flash(buf);
}

// ---------------------------------------------------------------------------------------------
// Keyboard
// ---------------------------------------------------------------------------------------------

bool LevelEditor::keyPress(int vk, bool ctrl, bool shift) {
    if (renaming_) {
        if (vk == VK_RETURN) {
            std::string n = renameBuf_;
            while (!n.empty() && n.back() == ' ') n.pop_back();
            if (!n.empty() && n != level_.name) {
                pushUndo();
                level_.name = n;
                modified();
                flash("Renamed to " + n + " (saves as " + levelPathForName(n) + ")");
            }
            renaming_ = false;
        } else if (vk == VK_ESCAPE) {
            renaming_ = false;
        } else if (vk == VK_BACK) {
            if (!renameBuf_.empty()) renameBuf_.pop_back();
        }
        return true;
    }
    if (openDialog) {
        if (vk == VK_ESCAPE) openDialog = false;
        return true;
    }
    if (newDialog) {
        if (vk == VK_ESCAPE) newDialog = false;
        if (vk == VK_RETURN) createNewLevel();
        return true;
    }
    if (ctrl) {
        switch (vk) {
        case 'Z': undo(); return true;
        case 'Y': redo(); return true;
        case 'S': save(); return true;
        case 'D': duplicateSelection(); return true;
        default: return false;
        }
    }
    // Camera-relative axis for nudging: the world axis closest to the view direction.
    Vec3 f = forwardDir();
    bool fwdX = std::fabs(f.x) > std::fabs(f.z);
    float fs = fwdX ? (f.x >= 0 ? 1.0f : -1.0f) : (f.z >= 0 ? 1.0f : -1.0f);
    float rs = fwdX ? (f.x >= 0 ? -1.0f : 1.0f) : (f.z >= 0 ? 1.0f : -1.0f);
    auto nudge = [&](bool alongX, float sign) {
        EdProp pos = alongX ? EdProp::PosX : EdProp::PosZ;
        EdProp size = alongX ? EdProp::SizeX : EdProp::SizeZ;
        if (shift) adjust(size, sign > 0 ? 1 : -1);
        else adjust(pos, sign > 0 ? 1 : -1);
    };
    switch (vk) {
    case '1': setTool(EdTool::Select); return true;
    case '2': setTool(EdTool::Wall); return true;
    case '3': setTool(EdTool::Box); return true;
    case '4': setTool(EdTool::Floor); return true;
    case '5': setTool(EdTool::Stairs); return true;
    case '6': setTool(EdTool::Ramp); return true;
    case '7': setTool(EdTool::Room); return true;
    case '8': setTool(EdTool::SpawnT); return true;
    case '9': setTool(EdTool::SpawnCT); return true;
    case '0': setTool(EdTool::Prop); return true;
    case 'R': rotateSelection(); return true;
    case 'F': setCamPreset(EdCamPreset::Focus); return true;
    case VK_F1: setCamPreset(EdCamPreset::Free3D); return true;
    case VK_F2: setCamPreset(EdCamPreset::TopFloor); return true;
    case VK_F3: setCamPreset(EdCamPreset::Wall34); return true;
    case VK_F4: setCamPreset(shift ? EdCamPreset::ElevEast : EdCamPreset::ElevNorth); return true;
    case VK_F6: setCamPreset(EdCamPreset::EyeLevel); return true;
    case VK_DELETE:
    case VK_BACK: deleteSelection(); return true;
    case VK_OEM_4: cycleGrid(-1); return true; // [
    case VK_OEM_6: cycleGrid(1); return true;  // ]
    case VK_UP: nudge(fwdX, fs); return true;
    case VK_DOWN: nudge(fwdX, -fs); return true;
    case VK_RIGHT: nudge(!fwdX, rs); return true;
    case VK_LEFT: nudge(!fwdX, -rs); return true;
    case VK_PRIOR:
        if (sel_.valid()) adjust(shift ? EdProp::SizeY : EdProp::PosY, 1);
        else stepWorkFloor(1);
        return true;
    case VK_NEXT:
        if (sel_.valid()) adjust(shift ? EdProp::SizeY : EdProp::PosY, -1);
        else stepWorkFloor(-1);
        return true;
    case VK_ESCAPE:
        if (drag_ != Drag::None) {
            drag_ = Drag::None;
            activeHandle_ = EdHandle::None;
        } else if (tool_ != EdTool::Select) {
            tool_ = EdTool::Select;
            hoverHandle_ = EdHandle::None;
            flash(sel_.valid() ? "Select tool  -  drag corners to resize/raise, green handle to elevate, or body to move" : "Select tool");
        } else if (sel_.valid()) {
            sel_ = EdSel{};
            hoverHandle_ = EdHandle::None;
        }
        return true;
    default: return false;
    }
}

void LevelEditor::charInput(wchar_t c) {
    if (!renaming_) return;
    if (renameBuf_.size() >= 32) return;
    if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_' || c == L'-' || c == L' ')
        renameBuf_ += static_cast<char>(c);
}

} // namespace us
