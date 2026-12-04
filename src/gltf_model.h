#pragma once
// Loads the glTF character and weapon meshes in models/ and poses characters onto the gameplay skeleton.
#include "vecmath.h"
#include "weapons.h"
#include "weapon_models.h"
#include "ragdoll.h"
#include "motion.h"
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Buffer;
struct ID3D11ShaderResourceView;

namespace us {

struct HumanLook;
class HumanLibrary;

constexpr int kMaxSkinBones = 128;

using LoadProgressFn = std::function<void(float frac, const char* stage)>;

struct ModelPart {
    ID3D11Buffer* vb = nullptr;
    ID3D11Buffer* ib = nullptr;
    uint32_t indexCount = 0;
    uint32_t stride = 0;
    ID3D11ShaderResourceView* albedo = nullptr;
    bool skinned = false;
    bool alpha = false;
    bool cutout = false; // alpha-tested (glTF MASK: leaves): drawn with the opaque parts, empty texels discarded
    bool glass = false; // optic lens: skipped by drawModelParts, drawn as coated glass by the renderer
    bool ironSight = false; // flip-up backup iron sights (BUIS): automatically tucked away when an optic is mounted
    bool foldedSight = false; // folded-flat BUIS blades: shown ONLY when an optic is mounted (e.g. CV9-K folding BUIS)
    // Weapons (tools/wpnbuild.cpp material extras): rounds, triggers, glass and inner parts keep their own look under a
    // loadout finish; finishRef is the texture's typical luminance on the model (the finish keeps its shading from it).
    bool keepFinish = false;
    float finishRef = 0.15f;      // plain (black / grey) texels
    float finishRefPaint = 0.15f; // painted (coloured, e.g. worn tan) texels
    int8_t team = -1;   // characters: -1 always drawn; 0 / 1 only when the wearer is on T / CT (team gear)
    // Character surface (skinned parts): maps and how the surface responds to light.
    enum Shade : uint8_t { Hard = 0, Cloth = 1, Skin = 2, Hair = 3, Eye = 4 };
    ID3D11ShaderResourceView* normal = nullptr; // tangent-space normal map
    ID3D11ShaderResourceView* orm = nullptr;    // AO (r), roughness (g), metal (b) - or AO only (ormKind 2)
    uint8_t shade = Hard;
    int8_t normalY = 1;   // normal map green channel: +1 points up the image (glTF / OpenGL), -1 down (DirectX)
    uint8_t ormKind = 0;  // 0 no map, 1 ORM, 2 AO only
    float rough = 0.6f;   // without a map
    float metal = 0.0f;   // without a map
    float normalStrength = 1.0f;
    float sheen = 0.0f;   // cloth fibre sheen
    float detail = 0.0f;  // skin pore detail strength
    bool notArms = false; // never part of the first-person arms (hair, eyes, helmet, vest...)
    int8_t modSlot = -1;  // modular character slot (-1 always drawn; 0..8 = Headgear..LowerGear)
    uint16_t modMask = 0; // bitmask of choices within modSlot that display this part
    int8_t modCamoGroup = -1; // camo texture family index (-1 = fixed albedo)
    float tint[3] = {1.0f, 1.0f, 1.0f}; // the material's base colour factor (sRGB), multiplying the albedo
    float emissive = 0.0f; // level models: how much brighter than its baked texture it glows (lamps, signs)
    bool lit = false; // level models: true = dynamic PBR sun/shadow/normal shading (e.g. imported VPK maps); false = pre-baked albedo
    bool toon = false; // level models: true = crisp 2-tone comic-book cel shading + cool periwinkle shadows (clean-line comic maps)
    bool inkHull = false; // comic-book inverted-hull silhouette outline mesh (clips front faces in PSBaked)
    float windAmp = 0.0f;     // level models: GPU hierarchical foliage wind sway amplitude (0 = static)
    float subsurface = 0.0f;  // level models: backlit leaf/grass subsurface translucency strength
    float pomDepth = 0.0f;    // level models: Parallax Occlusion Mapping depth in UV space (samples RaoTex.a heightmap)
    float puddleLevel = 0.0f; // level models: height-driven standing puddle threshold inside recessed impressions (0..1)
    float microDetail = 0.0f; // level models: close-range dual-scale micro-detail normal/roughness breakup strength
};

// Loads a picture WIC can read (PNG, JPEG, BMP...) as a mip-mapped RGBA texture, at most maxDim on its longest side.
// Also gives its size, whether any texel is see-through, and a small RGBA copy (at most thumbMax) for UI thumbnails.
struct LoadedImage {
    ID3D11ShaderResourceView* srv = nullptr;
    unsigned w = 0, h = 0;
    bool alpha = false;
    std::vector<unsigned char> thumb; // RGBA
    unsigned tw = 0, th = 0;
};
bool loadImageFile(ID3D11Device* device, const std::string& path, unsigned maxDim, unsigned thumbMax, LoadedImage& out,
                   int blurRadius = 0);
// A block-compressed DDS texture (DXT1 / DXT5 / BC4 / BC5) with its mips; null when it cannot be read.
ID3D11ShaderResourceView* loadDdsTexture(ID3D11Device* device, const std::string& path);

struct WeaponAsset {
    std::vector<ModelPart> parts;      // the body
    std::vector<ModelPart> magParts;   // magazine (comes out during reloads)
    std::vector<ModelPart> boltParts;  // bolt / slide / charging handle / pump (moves along the barrel)
    std::vector<ModelPart> shellParts; // shotgun: a loose shell, only drawn in the reloading hand
    wm::Rig rig{};
    bool ok = false;
    // Optic lenses (glass parts): centre, radius and which way the glass faces along Z (+1 front, -1 eyepiece).
    struct Lens {
        Vec3 c{};
        float r = 0.0f;
        float facing = 1.0f;
    };
    std::vector<Lens> lenses;
    // The highest points along the gun (within 4 cm of its centreline), one per centimetre of length: the centred hold
    // rests the gun so its top sits just under the hip crosshair.
    std::vector<Vec3> topProfile;
    Vec3 bmin{}, bmax{}; // the model's bounds (weapon space): image wraps are laid over this box
};

// Targets are in character space before the world matrix: +X character right, +Y up, +Z forward.
struct CharacterAnim {
    float duck = 0.0f;
    float prone = 0.0f;
    float gaitPhase = 0.0f;  // radians, 0 = right heel strike
    float gait = 0.0f;       // 0 standing .. 1 full locomotion blend
    float speed = 0.0f;      // horizontal m/s (smoothed)
    float strideLen = 2.0f;  // metres travelled per full gait cycle (two steps)
    Vec3 moveDir{0, 0, 1};   // horizontal travel direction in character space
    float pitch = 0.0f;
    float air = 0.0f;        // 0 grounded .. 1 airborne (smoothed)
    float vertVel = 0.0f;    // m/s, + rising
    float jumpLead = 1.0f;   // +1 left knee drives up on jump launch, -1 right knee drives up (matches takeoff stride)
    float land = 0.0f;       // velocity-scaled landing shock-absorption compression (spring rebound curve)
    float turn = 0.0f;       // smoothed yaw rate, rad/s
    float kick = 0.0f;       // weapon recoil impulse
    float time = 0.0f;       // per-character clock for idle breathing / weight shift
    float deathT = -1.0f;    // seconds since death, < 0 while alive
    float fallDir = 1.0f;    // +1 topples forward, -1 backward
    float deathSide = 0.0f;  // -1..1 sideways twist of the collapse
    float footYaw[2]{};      // [0] left, [1] right: planted-foot yaw relative to the body (turn in place)
    float footLift[2]{};     // metres, raises a foot while it steps around to a new heading
    float stepWeightShift = 0.0f; // -1..+1 lateral hip shift onto planted stance leg during turn-in-place pivot steps
    float exertion = 0.0f;        // 0..1 recent sprint/jump exertion driving chest breathing rate & depth
    float slopePitch = 0.0f;      // terrain slope pitch along character forward (+ uphill, - downhill, rad)
    float footGroundY[2]{};  // [0] left, [1] right: terrain height offset under each foot relative to pos.y (world metres)
    Vec3 footNormal[2]{{0, 1, 0}, {0, 1, 0}}; // character-space ground normal under each foot (engine axes)
    Vec3 accel{};            // smoothed horizontal linear acceleration in character space (+X right, +Z forward, m/s^2)
    Vec3 footWorldOff[2]{};  // world-space foot-pinning XZ offset in character space (engine axes, world metres)
    float footLockW[2]{};    // 0..1 blend weight for world-space foot pinning
    float aimTwist = 0.0f;   // shoulders turn to bring the support side forward (bladed shooting stance)
    float aim = 0.0f;        // 0 ready .. 1 cheek on the stock looking through a scope
    float hipTurn = 0.0f;    // radians (+ right): the hips and legs turned toward the travel direction, the upper body
                             // twisted back to the aim (moving sideways or diagonally)
    float sprint = 0.0f;     // 0 .. 1: sprinting, the weapon carried low across the body (and a running gait)
    float tacSprint = 0.0f;  // 0 .. 1: high-speed Tactical Sprint, raised high-ready muzzle-up weapon carry
    float slide = 0.0f;      // 0 .. 1: tactical combat slide (lead leg extended, trailing knee tucked)
    float lean = 0.0f;       // -1 left .. +1 right tactical corner lean
    bool grounded = true;
    bool alive = true;
    bool armed = true;       // holding a weapon (ready stance); false: the relaxed, empty-handed idle
    // Bullet hit reaction (HitReaction, character space): rotation vectors of the upper body about the waist and of the
    // head about the neck, hips offset (model units), and struck-knee buckle (0..1, [0] left / [1] right).
    Vec3 hitTorso{}, hitHead{}, hitPelvis{};
    float hitKnee[2]{};
    bool ikRight = false;    // right hand follows handR, otherwise hangs and swings
    bool ikLeft = false;     // left hand follows handL, otherwise hangs and swings
    Vec3 handR{};
    Vec3 handL{};
    Vec3 acrossR{0.0f, 1.0f, 0.28f}, palmR{-1.0f, 0.0f, 0.12f}; // character space (engine axes): right hand frame
    Vec3 acrossL{0.0f, 1.0f, 0.28f}, palmL{1.0f, 0.0f, 0.12f};  // character space (engine axes): left hand frame
    Vec3 poleR{0.55f, -0.75f, -0.35f};  // character space (engine axes): right elbow bend direction
    Vec3 poleL{-0.35f, -0.90f, -0.15f}; // character space (engine axes): left elbow bend direction
    float gripRadR = 0.016f;
    float gripRadL = 0.022f;
    float gripLeft = 0.92f;  // left finger curl (opens slightly while reaching for mag/bolt)
    bool orientHands = false; // align wrists & twist forearms to weapon frame (palm placed on handR/handL)
    bool triggerRight = true; // right index finger on trigger (false for knife/grenade/bomb)
};

// Procedural body motion derived from CharacterAnim. Positions are in character space (engine axes).
struct CharacterMotion {
    Vec3 pelvis{};           // pelvis offset from bind
    float hipYaw = 0.0f;     // + = right hip rotated forward
    float leanFwd = 0.0f;    // + = torso pitches forward
    float leanSide = 0.0f;   // + = torso leans to character right
    float breath = 0.0f;     // chest rise, roughly -1..1 scaled
    Vec3 foot[2]{};          // [0] left, [1] right: ankle offset from bind
    float planted[2]{};      // [0] left, [1] right: 1 while foot is planted in stance, 0 in swing
    float footPitch[2]{};    // + = toe down along the travel direction
    float toeBend[2]{};      // + = toes bend up (heel raised on planted toes)
    Vec3 chest{};            // upper-chest offset, used to carry the weapon with the body
    float fall = 0.0f;       // death topple 0..1 (overshoots a little on impact)
    float buckle = 0.0f;     // death knee buckle 0..1
};

CharacterMotion computeCharacterMotion(const CharacterAnim& anim);

// Metres per full gait cycle at this speed, shortened when the legs can't reach a natural stride so the
// cadence rises instead of the planted foot sliding. Use it to advance CharacterAnim::gaitPhase.
float characterStrideLength(float speed, float duck, const Vec3& moveDir = Vec3{0.0f, 0.0f, 1.0f}, float walkUpTo = 0.0f,
                            float bodyScale = 1.0f);

// Where a third-person character holds a weapon, anchored on real contact points instead of the model
// origin (which differs wildly between weapon files): long guns put the butt in the shoulder pocket and
// pivot there with the aim; pistols are pushed out in both hands and pivot at the shoulder.
struct WeaponHold {
    Mat4 gun = Mat4::identity(); // weapon space -> character space (pre-scale, engine axes)
    Vec3 handR{}, handL{};       // palm/grip anchor targets for the arm IK (character space, engine axes)
    Vec3 acrossR{0.0f, 1.0f, 0.28f}, palmR{-1.0f, 0.0f, 0.12f};
    Vec3 acrossL{0.0f, 1.0f, 0.28f}, palmL{1.0f, 0.0f, 0.12f};
    Vec3 poleR{0.55f, -0.75f, -0.35f};
    Vec3 poleL{-0.35f, -0.90f, -0.15f};
    float gripRadR = 0.016f;
    float gripRadL = 0.022f;
    float gripLeft = 0.92f;
    bool orientHands = true;
    bool triggerRight = true;
    bool ikLeft = false;
    float twist = 0.0f;          // CharacterAnim::aimTwist to use with this hold
};

WeaponHold computeWeaponHold(const wm::Rig& rig, WeaponCategory cat, const CharacterMotion& motion, float pitch, float aim,
                             float kick, float gait, float gaitPhase, float sprint = 0.0f, float tacSprint = 0.0f,
                             float slide = 0.0f, float reloadPhase = -1.0f, bool dryReload = false,
                             const Vec3& accel = Vec3{}, float land = 0.0f);

// Engine-axes yaw of a horizontal vector (+ turns right: forward (0,0,1) by +90 degrees is (1,0,0)).
inline Vec3 yawEngine(const Vec3& v, float a) {
    const float c = std::cos(a), s = std::sin(a);
    return {v.x * c + v.z * s, v.y, -v.x * s + v.z * c};
}

// First-person arms: the player's own character holding the weapon as the viewmodel draws it (stock soldiers: their
// first-person arm, glove and sleeve meshes; editable people: the arms of their own body, clothes and gloves).
struct ViewArmsInput {
    Mat4 gun = Mat4::identity(); // weapon space -> camera space (x right, y up, z forward, eye at the origin, metres)
    Vec3 gripR{};                // weapon space: centre of the pistol grip where the firing hand closes (the weapon's hand point)
    Vec3 holdL{};                // weapon space: centre of what the support hand closes round (handguard, magazine)
    Vec3 holdRestL{};            // weapon space: the support hand's usual hold (places its shoulder while holdL moves)
    enum Hold : uint8_t { Rifle, Smg, Sniper, Pistol, OneHand, Knife, Bomb } hold = Rifle;
    bool leftOnGun = true;       // otherwise the support arm is left out of the picture
    bool trigger = true;         // the firing hand's index finger rests on the trigger
    float gripRadius = 0.016f;   // metres: half the pistol grip's thickness
    float holdRadius = 0.024f;   // metres: the handguard's radius
    Vec3 holdAxis{0.0f, 0.0f, 1.0f}; // weapon space: the axis of what the support hand closes round (a foregrip: up it)
    bool holdVertical = false;   // it is a vertical foregrip (the fingers wrap straight round it)
    // The support hand taken off its usual hold (reloads: on the magazine, the charging handle, a shell), blended in by
    // leftAway (0 = usual hold, 1 = this). Weapon space: what it closes round (centre, axis, radius in metres) and its
    // knuckle line (pinky to index) and palm direction.
    float leftAway = 0.0f;
    Vec3 awayAt{}, awayAxis{0.0f, 1.0f, 0.0f};
    float awayRadius = 0.015f;
    Vec3 awayAcross{0.0f, 1.0f, 0.0f}, awayPalm{1.0f, 0.0f, 0.0f};
    float leftOpen = 0.0f;       // 0 fingers closed round what the hand holds .. 1 open (reaching for it)
    float aim = 0.0f;            // 0 hip .. 1 aiming down the sights (the support elbow drops out of the sight picture)
};
struct ViewArmsPose {
    Mat4 bones[kMaxSkinBones];
    int boneCount = 0;
    Mat4 toCamera = Mat4::identity();              // model space -> camera space
    const std::vector<ModelPart>* parts = nullptr; // what to draw (with `mask`)
    float mask[kMaxSkinBones] = {};                // per bone: 1 drawn, 0 left out
    float reachError = 0.0f;                       // metres the wrists ended short of their targets
    Vec3 hold[2]{}, wrist[2]{}, knuckles[2]{};     // camera space: what each hand closes round, its wrist, its knuckles
};

enum class AttachModelId : uint8_t {
    MuzzleComp = 0,
    MuzzleFlash,
    MuzzleSupp,
    UnderVGrip,
    UnderAfg,
    UnderPeq15,
    MagFast,
    MagExt,
    OpticReflex,
    OpticHolo,
    OpticMag,
    OpticMicroT2,
    OpticAcro,
    OpticSro,
    Cv9kComp,
    Cv9kOpticRd1,
    Cv9kForegrip,
    Cv9kLightLumo,
    Count
};

class ModelLibrary {
    friend struct ModelBuilder;

public:
    struct CharacterAsset;
    ModelLibrary();
    ModelLibrary(const ModelLibrary&) = delete;
    ModelLibrary& operator=(const ModelLibrary&) = delete;
    ~ModelLibrary();

    bool load(ID3D11Device* device, ID3D11DeviceContext* ctx);
    void release();

    const WeaponAsset* weapon(WeaponId id, Team team) const;
    const WeaponAsset* attachment(AttachModelId id) const;
    const WeaponAsset* defuser() const { return defuser_.ok ? &defuser_ : nullptr; }
    // Rifle optic taken from the AUG model. Origin = centre of its mounting base; rig.sight = eyepiece centre.
    const WeaponAsset* optic() const { return optic_.ok ? &optic_ : nullptr; }

    // Characters live in slots: 0 and 1 are the stock T and CT soldiers, editable humans are added after them.
    static constexpr int kSlotT = 0, kSlotCT = 1;
    static int teamSlot(Team team) { return team == Team::T ? kSlotT : kSlotCT; }
    int characterCount() const { return static_cast<int>(chars_.size()); }
    bool hasCharacter(int slot) const;
    bool characterOwnViewArms(int slot) const; // first person shows its own arms (robot or modular elite), not generic view arms
    bool characterMechanical(int slot) const;  // stiff mechanical ragdoll (robots only)
    bool characterModular(int slot) const;     // supports modular parts & camo swapping
    ID3D11ShaderResourceView* characterCamoAlbedo(int slot, int camoIndex, int camoGroup) const;
    // A level's model (tools/mapbuild.cpp; path relative to models\): every primitive a static part in game coordinates
    // with its colour texture (up to 2048 px); lamp and sign materials marked to glow. False if it is missing.
    // sharedTextures: textures stay in a cache shared by every model loaded that way (the editor's objects, whose sets
    // share their texture files) until the library is released.
    bool loadLevelModel(const std::string& relPath, std::vector<ModelPart>& out, bool sharedTextures = false,
                        LoadProgressFn progress = {});
    static void releaseLevelModel(std::vector<ModelPart>& parts);
    // A model of rigid parts posed by the game (the robot dog; path relative to models\): one part per mesh primitive as
    // it is in the file (no node transforms), with its colour, normal and occlusion / roughness / metal maps, and each
    // part's mesh name in `names`. Release with releaseLevelModel. False if it is missing.
    bool loadRigidModel(const std::string& relPath, std::vector<ModelPart>& out, std::vector<std::string>& names);
    const std::vector<ModelPart>& characterParts(int slot) const;
    float characterScale(int slot) const;
    float characterBodyScale(int slot) const; // world metres per capture metre (for exact phase-to-ground matching)
    float characterFoot(int slot) const;

    // Writes skin matrices for the engine's row-vector shader. bones must hold kMaxSkinBones entries.
    // jointsOut (RjCount entries, optional) receives the ragdoll joint positions of the pose, in model space.
    bool poseCharacter(int slot, const CharacterAnim& anim, Mat4* bones, int& boneCount, Vec3* jointsOut = nullptr) const;
    // Loads more glTF characters (paths relative to the character folder, e.g. "ctm_st6\\ctm_st6_variante.gltf") as
    // fixed slots after the stock soldiers, decoding their images on all cores; a path already loaded keeps its slot.
    // Frees any humans first. Returns the slot for each path (-1 if it would not load).
    std::vector<int> addCharacterFiles(const std::vector<std::string>& relPaths);
    // Frees a loaded character file's meshes and textures; its slot stays reserved for that file, and
    // addCharacterFiles loads it back into the same slot. Players wearing it fall back to the stock soldier meanwhile.
    void unloadCharacter(int slot);
    bool characterFileLoaded(int slot) const;
    // Ragdoll joint positions (model space, engine axes) of the pose `anim` gives.
    bool characterJoints(int slot, const CharacterAnim& anim, Vec3* joints) const;
    // Skin matrices for the skeleton bent to follow ragdoll joint positions (model space, engine axes).
    bool poseCharacterRagdoll(int slot, const Vec3* joints, Mat4* bones, int& boneCount) const;
    // The character's arms holding a weapon in first person (see ViewArmsInput).
    bool poseViewArms(int slot, const ViewArmsInput& in, ViewArmsPose& out) const;
    // Per-bone mask (1 on hips/legs/boots, 0 on upper body/arms/head) for visible first-person tactical legs.
    bool characterLegsMask(int slot, float outMask[kMaxSkinBones]) const;

    // Editable humans (humans/human.bin). addHuman returns the new slot, or -1; replaceHuman rebuilds a slot
    // in place (the character screens call it as sliders move).
    const HumanLibrary* humans() const;
    int addHuman(const HumanLook& look);
    // First-person arms for a side: a muscular body in a long-sleeved shirt printed with the side's camouflage and the
    // side's gloves (properly modelled fingers, unlike the operators' scanned hands). Returns the slot, or -1. Like any
    // human it is freed by clearHumans / addCharacterFiles.
    int addViewArms(Team team);
    bool replaceHuman(int slot, const HumanLook& look);
    void clearHumans();                    // frees every human slot (the stock soldiers stay)
    float characterHeight(int slot) const; // the body's real height in metres (before fitting it to the hull)
    float characterShownHeight(int slot) const; // height as drawn in the game (metres)
    // Decodes the textures these looks use on all cores, so adding them afterwards only uploads.
    void prefetchHumans(const std::vector<HumanLook>& looks);

private:
    const CharacterAsset* character(int slot) const;
    bool buildHuman(const HumanLook& look, CharacterAsset& out, const char* clothesTexture = nullptr);

    WeaponAsset weapons_[static_cast<int>(WeaponId::Count)];
    WeaponAsset attachments_[static_cast<int>(AttachModelId::Count)];
    WeaponAsset knifeT_;
    WeaponAsset defuser_;
    WeaponAsset optic_;
    std::vector<CharacterAsset*> chars_;
    std::vector<std::string> charPaths_; // file of each fixed (non-human) slot, relative to the character folder
    size_t fixedSlots_ = 2;              // slots before the first editable human
    std::unique_ptr<HumanLibrary> humans_;
    std::unordered_map<std::string, ID3D11ShaderResourceView*> humanTex_;
    std::unordered_map<std::string, ID3D11ShaderResourceView*> sharedTex_; // loadLevelModel(..., true)
    struct DecodedCache;
    std::unique_ptr<DecodedCache> humanDecoded_;
    ID3D11DeviceContext* ctx_ = nullptr;
    ID3D11ShaderResourceView* white_ = nullptr;
    ID3D11Device* device_ = nullptr;
};

} // namespace us
