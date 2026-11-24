#pragma once
// Architectural dressing generated from a level's boxes, so blockout geometry reads as buildings: stone copings on
// wall tops, a base course along the foot of sandstone walls, timber frames around doorways and the window opening,
// shuttered windows and closed doors on building walls, and cables strung across alleys.
//
// It is purely visual. The returned map (the level plus the dressing) feeds the renderer and the light baker, so
// the dressing gets lightmaps, shadows and textures like any wall, while the game keeps colliding with the original
// level. Nothing that sticks out more than a few centimetres sits below head height. Levels built from dev
// materials only are left as they are.
#include "map.h"
#include <vector>

namespace us {

// A cable hanging between two wall anchors; it sags by `sag` metres at the middle.
struct DetailCable {
    Vec3 a{}, b{};
    float sag = 0.4f;
    float radius = 0.012f;
};

struct LevelDetail {
    GameMap visual;                 // the level plus the dressing boxes (render and light bake only)
    std::vector<MapBox> addedBoxes; // the dressing alone (decals are moved onto its surfaces)
    std::vector<DetailCable> cables;
    int windows = 0, doors = 0, doorways = 0;
};

LevelDetail buildLevelDetail(const GameMap& map);

// Points on a cable from a to b (count >= 2), hanging as a parabola that drops `sag` at the middle.
std::vector<Vec3> cablePoints(const DetailCable& c, int count);

} // namespace us
