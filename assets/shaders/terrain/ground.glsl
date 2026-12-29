// What every stage that draws ground shares: where each terrain lies, its
// heights, and the patches to draw.
//
// The shadow build has these in set 0, alone; the others after the mesh pass's
// frame and the material textures.

#include "patch_grid.glsl"

#ifdef ASSISI_SHADOW
#define TERRAIN_SET 0
#else
#define TERRAIN_SET 2
#endif

// Mirrors Render::TerrainConstants, member for member.
struct Terrain
{
    // xy = the height the camera is over, counted along the heightmap, z = the
    // last one along a side, w = the material's row.
    ivec4 eye;
    // xy = metres from the camera to that height, z = metres between
    // heights, w = how many of its sides away a patch's level is drawn.
    vec4  grid;
    // x = the lowest height measured from the camera, y = metres from it to
    // the highest, z = how far the camera is above the highest.
    vec4  heights;
    // xy = the material's texture coordinates under the camera, z = repeats a
    // metre.
    vec4  texturing;
    // xyz = the camera from the shadow maps' origin, w = grid.w for them.
    vec4  shadow;
};

// Mirrors Render::TerrainNode.
struct TerrainNode
{
    ivec2 corner;
    uint  level;
    uint  terrain;
};

layout(std430, set = TERRAIN_SET, binding = 0) readonly buffer Terrains { Terrain terrains[]; };
layout(set = TERRAIN_SET, binding = 1) uniform texture2D uHeights;
layout(std430, set = TERRAIN_SET, binding = 2) readonly buffer TerrainNodes { TerrainNode terrainNodes[]; };
