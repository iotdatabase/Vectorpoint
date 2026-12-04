#pragma once
// Sound meets the level: walls between you and a sound, the room you are standing in, and what is underfoot.
#include "audio_mix.h"
#include "map.h"

namespace us {

// Total length of solid level geometry the straight line from a to b passes through, in metres.
float solidAlongSegment(const GameMap& map, const Vec3& a, const Vec3& b);

// 0 = clear line, ~0.35-0.5 = heard around a corner, over cover or through a doorway, 0.62-1 = through walls.
float soundOcclusion(const GameMap& map, const Vec3& listener, const Vec3& source);

// CS2 Steam Audio multi-band wall transmission: separates bass warmth transmission from high-frequency cutoff
// based on the actual materials (concrete, brick, wood, metal, glass) between listener and sound source.
struct WallTransmission {
    float occlusion = 0.0f;    // overall occlusion 0..1 (matches soundOcclusion)
    float lowGain = 1.0f;      // 0..1 low-frequency transmission kept through walls (concrete passes bass thump)
    float highCutHz = 20000.0f;// material-dependent low-pass cutoff frequency in Hz
};
WallTransmission soundTransmission(const GameMap& map, const Vec3& listener, const Vec3& source);

// Reverb settings for a listening position, from rays cast into the level: open sky gives a faint, long
// outdoor tail; tunnels and rooms give strong reverb that grows with their size.
Environment probeAcousticSpace(const GameMap& map, const Vec3& pos);

// Sound class (SoundSurface) of a level material, and of the surface under a pair of feet.
int soundSurfaceOf(SurfaceMat m);
int surfaceUnderFeet(const GameMap& map, const Vec3& feet);
const char* soundSurfaceName(int surface);

} // namespace us
