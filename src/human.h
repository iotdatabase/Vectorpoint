#pragma once
// Editable humans built from the MakeHuman assets (CC0) that tools/humanbuild.cpp packs into humans/human.bin:
// a body shaped by slider values, the skin, eyes, eyebrows, eyelashes, hair and clothes fitted to that body, and the
// 53-bone game-engine skeleton placed inside it. Everything here is CPU-side; ModelLibrary uploads the result.
//
// Axes are MakeHuman's (the same as the glTF characters): +X is the character's left, +Y up, +Z forward, metres.
#include "vecmath.h"
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace us {

// Team gear worn over the clothes (each team has its own set and colours).
struct HumanGear {
    bool helmet = true;
    bool vest = true;     // plate carrier with plates and pouches
    bool gloves = true;
    bool kneePads = false;
    bool belt = true;     // belt with a thigh holster
    bool operator==(const HumanGear& o) const {
        return helmet == o.helmet && vest == o.vest && gloves == o.gloves && kneePads == o.kneePads && belt == o.belt;
    }
};

// What a person looks like. Body values run 0..1 with 0.5 = average; shape modifiers run -1..1 (0 = neutral).
struct HumanLook {
    float gender = 1.0f;      // 0 female .. 1 male
    float age = 0.56f;        // MakeHuman scale, adults only: 0.5 = 25 years .. 1 = 90 years
    float muscle = 0.5f;
    float weight = 0.5f;
    float height = 0.5f;      // MakeHuman height before the game fits the body to the player's standing height
    float proportions = 0.5f;
    float african = 0.0f, asian = 0.0f, caucasian = 1.0f; // ancestry mix (normalised when built)
    std::vector<std::pair<std::string, float>> shape;     // e.g. {"nose-scale-horiz-decr-incr", 0.3}
    std::string skin = "young_caucasian_male";
    std::string eyes = "brown";
    std::string eyebrows = "eyebrow001";
    std::string eyelashes = "eyelashes01";
    std::string hair = "short02";                         // empty = shaved
    std::vector<std::string> clothes;                     // e.g. {"male_worksuit01", "shoes01"}
    HumanGear gear[2];                                    // [0] on the T side, [1] on the CT side
};

constexpr float kHumanYearsAt(float age) { return 25.0f + (age - 0.5f) * 130.0f; }

struct HumanMaterial {
    std::string diffuse, normal, ao; // paths relative to the humans folder (may be empty)
    Vec3 color{1, 1, 1};
    bool transparent = false;
    bool cull = true;
};

// One built person, ready for upload: skinned parts and the bind skeleton.
struct HumanBuild {
    struct Part {
        std::string name;             // "body", "eyes", "hair/short02", ...
        std::vector<float> pos, nrm, uv, joints, weights; // per vertex: 3, 3, 2, 4, 4 floats
        std::vector<uint32_t> idx;
        HumanMaterial mat;
        int zDepth = 0;
        int team = -1; // -1 worn on both sides; 0 only on T, 1 only on CT (team gear)
    };
    struct Bone {
        std::string name;
        int parent = -1;
        Vec3 head{}, tail{};
    };
    std::vector<Part> parts;
    std::vector<Bone> bones;
    float minY = 0.0f, maxY = 0.0f; // body extent (feet .. top of the head)
};

class HumanLibrary {
public:
    HumanLibrary();
    ~HumanLibrary();
    HumanLibrary(const HumanLibrary&) = delete;
    HumanLibrary& operator=(const HumanLibrary&) = delete;

    bool load(const std::string& path); // humans/human.bin
    bool ok() const;
    const std::string& folder() const { return folder_; } // where texture paths are relative to (ends in a slash)

    bool build(const HumanLook& look, HumanBuild& out) const;
    // Texture files (relative to folder()) a look uses, so they can be decoded ahead of building.
    std::vector<std::string> textures(const HumanLook& look) const;

    // A believable random adult (bots, quick play): body, face, skin matching age and ancestry, hair and an
    // outfit. The same seed always gives the same person.
    HumanLook randomLook(uint32_t seed, bool terrorist) const;

    // Catalogue, for the character screens and for picking random looks.
    std::vector<std::string> skins() const;
    std::vector<std::string> eyeColours() const;
    std::vector<std::string> assets(const char* category) const; // "eyebrows", "eyelashes", "hair", "clothes", "eyes"
    std::vector<std::string> modifiers() const;                   // shape modifier names
    bool hasModifier(const std::string& name) const;
    int baseVertexCount() const;

    struct Data;

private:
    std::unique_ptr<Data> d_;
    std::string folder_;
};

} // namespace us
