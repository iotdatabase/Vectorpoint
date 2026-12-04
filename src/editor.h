#pragma once
// In-game level editor: fly camera, brush tools (walls, boxes, floors, stairs, ramps, rooms), spawns and
// bombsites, lights, props (drums, pallet stacks, sandbag walls), selection with move / resize / rotate / duplicate,
// undo, save / load and test play.
#include "level.h"
#include <string>
#include <vector>

namespace us {

// Wall..Rail are dragged out on the floor; Door and Window click a wall; SpawnT..Light place points; Prop places props.
enum class EdTool : uint8_t {
    Select, Wall, Box, Floor, Stairs, Ramp, Room, Cylinder, Tunnel, Road, Rail, Door, Window, SpawnT, SpawnCT, SiteA, SiteB, Light, Sound, Prop,
    Count
};

// The Road tool's pieces: asphalt, a raised sidewalk each side, white edge lines and a dashed yellow centre line, from s0
// to s1 along x (or z), centred on c across, standing on y0.
std::vector<Brush> roadBrushes(bool alongX, float s0, float s1, float c, float y0);
// Lays a new road's pieces where they meet roads already in `brushes` (same height): one asphalt surface through the
// crossing (no doubled surfaces flickering), each road's sidewalks and painted lines cut where the other's asphalt runs,
// and a corner's sidewalk kept once. Works for crossings and T-junctions. Changes both lists.
void joinRoads(std::vector<Brush>& brushes, std::vector<Brush>& road);

enum class EdSelKind : uint8_t { None, Brush, SpawnT, SpawnCT, Site, Light, Prop, Sound };

// Interactive 3D handles shown on the selected object in the Select tool.
// Corner000..Corner111 map to the 8 corners of the selection AABB (bit0=maxX, bit1=maxY, bit2=maxZ).
// ElevateY sits above top-center to raise or lower the whole object vertically.
enum class EdHandle : uint8_t {
    None = 0,
    Corner000, Corner100, Corner010, Corner110,
    Corner001, Corner101, Corner011, Corner111,
    ElevateY,
    AxisX,
    AxisZ,
    Count
};

struct EdSnapGuide {
    Vec3 a{};
    Vec3 b{};
};

struct EdSel {
    EdSelKind kind = EdSelKind::None;
    int index = -1;
    bool operator==(const EdSel& o) const { return kind == o.kind && index == o.index; }
    bool valid() const { return kind != EdSelKind::None && index >= 0; }
};

// Property rows edited with -/+ buttons in the side panel.
// PropVariant / PropCount / PropLength edit the selected prop, or the Prop tool's next prop when none is selected.
enum class EdProp : int {
    PosX, PosY, PosZ, SizeX, SizeY, SizeZ, Yaw, Radius, LevelW, LevelD, ToolHeight, Intensity, Range, LightColor,
    PropVariant, // drum paint, pallet weathering
    PropCount,   // pallets in the stack, sandbag courses
    PropLength,  // sandbag wall length
    PropScale,   // uniform scale of a prop
    SoundKind,   // a sound emitter's loop (traffic, birds, wind, train, hum)
    Count
};

const char* toolName(EdTool t);
char toolKey(EdTool t); // its number key, or 0
const char* toolHint(EdTool t);

// Preset viewport cameras for fast AAA architectural editing (smoothly animated on switch).
enum class EdCamPreset : uint8_t { Free3D, TopFloor, Wall34, ElevNorth, ElevEast, EyeLevel, Focus, Count };
const char* camPresetName(EdCamPreset p);

// Selection filter in Select mode so users can click strictly Props, Brushes, or Markers without grabbing walls/floors.
enum class EdSelFilter : uint8_t { All = 0, Props, Brushes, Markers, Count };
const char* selFilterName(EdSelFilter f);

class LevelEditor {
public:
    LevelEditor();

    // ---- level / files
    void newLevel();
    void openLevel(const LevelEntry& e);
    bool save();
    void setLevel(const LevelData& level, const std::string& path);
    const LevelData& level() const { return level_; }
    const std::string& path() const { return path_; }
    bool dirty() const { return dirty_; }
    // Set when the runtime map / world mesh should be rebuilt from level(); the app clears it.
    bool worldDirty = true;

    // ---- per-frame update: camera fly from held keys, hover under the mouse
    struct Keys {
        bool fwd = false, back = false, left = false, right = false, up = false, down = false, fast = false;
    };
    void update(float dt, const Keys& keys, float mouseX, float mouseY, int viewW, int viewH);
    void look(float dx, float dy);
    void wheel(int steps);

    // ---- mouse in the 3D view (UI clicks are handled by the app before these)
    void mouseDown(float x, float y, bool shift, bool ctrl);
    void mouseMove(float x, float y);
    void mouseUp(float x, float y);
    bool dragging() const { return drag_ != Drag::None; }

    // ---- keyboard; returns true when the editor consumed the key
    bool keyPress(int vk, bool ctrl, bool shift);
    void charInput(wchar_t c);

    // ---- panel actions
    void setTool(EdTool t);
    void setMaterial(SurfaceMat m);
    void setKind(BoxKind k);
    void adjust(EdProp p, int sign);
    void rotateSelection();
    void deleteSelection();
    void duplicateSelection();
    void dropSelectionToFloor();
    void cyclePickAtCursor();
    void selectObject(EdSel s, bool focusCamera = false);
    void deleteObject(EdSel s);
    std::string describeSel(const EdSel& s) const;
    void setSelFilter(EdSelFilter f);
    EdSelFilter selFilter() const { return selFilter_; }
    void toggleColliders();
    void toggleMarkers();
    void toggleOutliner();
    void setOutlinerTab(int tab);
    void pageOutliner(int dir);
    // Live text search filter (Asset Library & Scene Assets Outliner)
    void focusSearch(bool on = true);
    void clearSearch();
    void setSearchQuery(const std::string& q);
    bool searching() const { return searchFocused_; }
    const std::string& searchQuery() const { return searchQuery_; }
    static bool matchesSearch(const std::string& text, const std::string& query);
    // Multi-select (Shift+Click & Marquee Drag)
    const std::vector<EdSel>& multiSelection() const { return multiSel_; }
    bool isSelected(const EdSel& s) const;
    void clearSelection();
    void toggleMultiSelect(const EdSel& s);
    bool marqueeActive() const { return drag_ == Drag::Marquee; }
    void marqueeRect(float& x0, float& y0, float& x1, float& y1) const;
    // Live alignment snap guides & axis-move numeric delta readout
    const std::vector<EdSnapGuide>& snapGuides() const { return snapGuides_; }
    bool axisDragDelta(Vec3& outDelta, int& outAxis) const; // outAxis: 0=X, 1=Y, 2=Z
    void cycleGround();
    void cycleMood(int dir = 1);
    void cycleWeather(int dir = 1);
    void undo();
    void redo();
    void beginRename();
    void cycleGrid(int dir);
    // Viewport camera presets & working floor level (storey plane for easy multi-storey floor/wall building).
    void setCamPreset(EdCamPreset preset);
    EdCamPreset camPreset() const { return camPreset_; }
    float workY() const { return workY_; }
    int floorLevel() const { return static_cast<int>(std::lround(workY_ / 3.5f)) + 1; }
    void stepWorkFloor(int delta);
    void setWorkY(float y);
    float wallThickness() const { return wallThick_; }
    void setWallThickness(float t);
    void setToolHeightPreset(float h);
    // Prop tool: which prop the next click places; with a prop selected, it also changes that prop's type.
    void setPropType(PropType t);
    // Objects (PropType::Model): the browser's category tab and page, and the object the next click places (with an
    // object selected, it swaps that one).
    void setObjectCategory(int c);
    void pageObjects(int dir);
    void setPropModel(int catalogIndex);
    int objectCategory() const { return objCategory_; }
    int objectPage() const { return objPage_; }

    // ---- new map dialog: size (0 small, 1 medium, 2 large), storeys (1 or 2), a town or empty ground
    bool newDialog = false;
    int newSize = 1, newStoreys = 2, newKind = 0;
    void showNewDialog();
    void createNewLevel();

    // ---- maps dialog (switch / delete maps)
    bool openDialog = false;
    int openPage = 0;
    int deleteArmIndex = -1; // 2-step delete confirmation inside MAPS dialog
    int openArmIndex = -1;   // unsaved-changes guard when clicking another map in MAPS dialog
    int switchArmDir = 0;    // unsaved-changes guard when clicking < / > map switch arrows
    std::vector<LevelEntry> openList;
    void showOpenDialog();

    // ---- state for drawing
    Vec3 camPos{0, 12, -6};
    float camYaw = 0.0f, camPitch = -0.6f;
    float fovY = 1.15f; // vertical field of view, radians
    EdTool tool() const { return tool_; }
    SurfaceMat material() const { return mat_; }
    float grid() const { return grid_; }
    EdSel selection() const { return sel_; }
    EdSel hover() const { return hover_; }
    bool cursorValid() const { return cursorValid_; }
    Vec3 cursor() const { return cursor_; }           // snapped point under the mouse
    float toolHeight() const;
    // Brushes the current drag would create, or the moved selection while dragging it.
    std::vector<Brush> previewBrushes() const;
    // A spawn / site being placed or moved, for the ghost marker.
    bool previewPoint(EdSelKind& kind, Vec3& p) const;
    // The prop the Prop tool would place under the mouse, or the prop being dragged to a new spot.
    bool previewProp(MapProp& out) const;
    PropType propType() const { return propType_; }
    bool propArmed() const { return propArmed_; }
    const MapProp& propTemplate() const { return propTpl_[static_cast<int>(propType_)]; }
    bool renaming() const { return renaming_; }
    const std::string& renameText() const { return renameBuf_; }
    const std::string& status() const { return status_; }
    float statusAge() const { return statusAge_; }
    std::vector<std::string> issues() const;
    // Audits & repairs spawns/objectives on the current editor level so AI bots can always play it;
    // caches any remaining structural nav warnings (e.g. an unbridged wall dividing teams) for display in issues().
    AiPlayabilityReport prepareAiPlayability(std::vector<std::string>* autoFixes = nullptr);
    bool exitArmed = false;  // first EXIT click with unsaved changes only warns
    bool bakedPreview = false; // show baked lighting in the editor (re-bakes after each change) instead of flat light
    void toggleLightingPreview();
    // A level drawn from a model (the backrooms): show the model as it looks in play (true), or only the boxes solid (false).
    // Collision wireframes (`showColliders`) stay OFF by default so existing maps open clean without hundreds of cyan lines.
    bool showModel = true;
    bool showColliders = false;
    bool showMarkers = true;
    bool outlinerOpen = false;
    int outlinerTab = 0;  // 0 Props, 1 Brushes, 2 Lights, 3 Spawns, 4 Sounds
    int outlinerPage = 0;
    void toggleModelView();
    void flash(const std::string& msg);

    // Bounds of a selectable thing (brush AABB, or a box around a spawn / site marker).
    bool selectionBounds(const EdSel& s, Vec3& mn, Vec3& mx) const;
    // Live bounds of the current selection, including any active corner-resize, elevate, or move drag.
    bool activeBounds(Vec3& mn, Vec3& mx) const;
    // Interactive corner / elevation handles for the current selection in Select mode.
    bool selectionHandles(std::vector<std::pair<EdHandle, Vec3>>& out) const;
    EdHandle hoverHandle() const { return hoverHandle_; }
    EdHandle activeHandle() const { return activeHandle_; }
    float previewSiteRadius() const { return drag_ == Drag::ResizeSite ? resizeSiteCurR_ : 0.0f; }
    // Projects a 3D world point to editor viewport pixels (returns false when behind the camera).
    bool worldToView(const Vec3& p, float& sx, float& sy) const;
    Vec3 forwardDir() const;
    Vec3 rightDir() const;
    Vec3 upDir() const;

private:
    enum class Drag { None, Place, Move, MovePoint, MoveProp, ResizeBrush, ResizeProp, ResizeSite, Elevate, AxisMove, Marquee };

    void pushUndo();
    void modified();
    void syncMultiWithSel();
    void snapshotMultiOrig();
    void applyDeltaToMulti(const Vec3& delta);
    Vec3 computeSnapGuidesForBounds(const Vec3& mn, const Vec3& mx, bool snapX, bool snapZ);
    bool axisRayCoord(float x, float y, const Vec3& origin, int axis, float& outVal) const;
    bool screenRay(float x, float y, Vec3& o, Vec3& d) const;
    EdHandle pickHandle(float x, float y) const;
    bool cornerRayTarget(float x, float y, bool topCorner, const Vec3& grabPos, float floorY, Vec3& out) const;
    bool verticalRayY(float x, float y, const Vec3& anchorPos, float& outY) const;
    EdSel pick(const Vec3& o, const Vec3& d, float& t, Vec3& normal, EdSel skip = {}, bool forPlacement = false) const;
    bool passesFilter(const EdSel& s, bool forPlacement) const;
    // Where a prop goes for the mouse at (x, y): on the floor or a top surface, or flush against the side of a wall,
    // crate or prop (turned to run along it), then pushed clear of anything it would cut into. skip = the prop being
    // moved (index into level_.props), or -1.
    bool propAt(float x, float y, const MapProp& base, int skip, MapProp& out) const;
    void settleProp(MapProp& p, int skip) const;
    uint32_t newSeed();
    bool surfacePoint(float x, float y, Vec3& p, float planeY = -1.0f) const;
    float snap(float v) const;
    Vec3 snapXZ(Vec3 p) const;
    std::vector<Brush> brushesFromDrag(Vec3 a, Vec3 b) const;
    Vec3 pointOf(const EdSel& s) const;
    void setPointOf(const EdSel& s, const Vec3& p);
    void placePoint(EdTool t, Vec3 p);
    RiseDir awayFromCamera() const;

    LevelData level_;
    std::string path_;
    bool dirty_ = false;
    std::vector<LevelData> undo_, redo_;

    EdTool tool_ = EdTool::Select;
    EdSelFilter selFilter_ = EdSelFilter::All;
    SurfaceMat mat_ = SurfaceMat::DevOrange;
    float grid_ = 0.5f;
    float wallHeight_ = 3.0f, wallThick_ = 0.3f, boxSize_ = 1.2f, floorThick_ = 0.25f, stairsRise_ = 2.0f, rampRise_ = 1.0f, roomHeight_ = 3.2f;
    float pillarHeight_ = 3.0f, tunnelHeight_ = 3.5f;
    // Preset camera & smooth transition state + active working floor elevation.
    EdCamPreset camPreset_ = EdCamPreset::Free3D;
    bool camGliding_ = false;
    float camGlideT_ = 0.0f;
    Vec3 camFromPos_{}, camToPos_{};
    float camFromYaw_ = 0.0f, camToYaw_ = 0.0f;
    float camFromPitch_ = 0.0f, camToPitch_ = 0.0f;
    float workY_ = 0.0f;
    // Cuts a doorway (with a door) or a window into the wall brush under the mouse; false when there is no wall there.
    bool cutOpening(float x, float y, bool door);
    // The rail track pieces laid along a rail drag (on top of its ballast).
    std::vector<MapProp> railTrack(Vec3 a, Vec3 b) const;
    EdSel sel_, hover_;
    std::vector<EdSel> multiSel_; // multi-select list (always contains sel_ when sel_.valid())
    struct MultiOrig {
        EdSel s;
        Brush brush;
        MapProp prop;
        Vec3 pt;
    };
    std::vector<MultiOrig> multiOrig_;
    std::vector<EdSnapGuide> snapGuides_;
    float marqueeX0_ = 0.0f, marqueeY0_ = 0.0f, marqueeX1_ = 0.0f, marqueeY1_ = 0.0f;
    int activeAxis_ = -1; // 0=X, 1=Y, 2=Z
    float axisGrabCoord_ = 0.0f;
    std::string searchQuery_;
    bool searchFocused_ = false;
    bool cursorValid_ = false;
    Vec3 cursor_{};
    int viewW_ = 1, viewH_ = 1;
    float mouseX_ = 0, mouseY_ = 0;

    Drag drag_ = Drag::None;
    Vec3 dragA_{}, dragB_{};
    float dragPlaneY_ = 0.0f;
    Vec3 grabOffset_{};
    Brush moveOrig_{};
    std::vector<int> moveGroup_;          // brushes moved together (a room)
    std::vector<Brush> moveGroupOrig_;
    Vec3 moveDelta_{};
    Vec3 movePointPos_{};
    EdHandle hoverHandle_ = EdHandle::None;
    EdHandle activeHandle_ = EdHandle::None;
    Vec3 resizeOrigMn_{}, resizeOrigMx_{};
    Vec3 resizeGrabPos_{};
    float elevateGrabY_ = 0.0f;
    Brush resizeBrush_{};
    MapProp resizePropOrig_{};
    float resizeSiteOrigR_ = 4.5f;
    float resizeSiteCurR_ = 4.5f;

    bool renaming_ = false;
    std::string renameBuf_;
    std::string status_;
    float statusAge_ = 99.0f;
    std::vector<std::string> aiWarnings_; // cached nav-connectivity warnings from last save/test AI audit
    int nextGroup_ = 1;

    PropType propType_ = PropType::Drum;
    bool propArmed_ = true;               // false after Esc in Props/Asset Library: keeps library open without placing
    MapProp propTpl_[5];                  // the next prop of each type (paint, stack height, wall length, object...)
    int objCategory_ = 0, objPage_ = 0;
    AmbientKind soundKind_ = AmbientKind::Birds; // the Sound tool's next emitter
    bool ghostValid_ = false;
    MapProp ghost_{};
    MapProp moveProp_{};
    bool moveStarted_ = false;            // a click on a prop only selects it until the mouse really moves
    float pressX_ = 0.0f, pressY_ = 0.0f;
    uint32_t seedCounter_ = 1;
};

} // namespace us
