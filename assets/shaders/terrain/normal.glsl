// The ground's normal at a fragment, from the full heightmap rather than the
// patch drawn there. A coarse patch is then lit by the same slopes as a fine
// one, so nothing changes in the light as patches change level.
//
// Uses vWorldPos, which the including shader declares as an input.

#include "terrain/ground.glsl"

layout(location = 8) in flat uint vTerrain;

layout(set = TERRAIN_SET, binding = 128) uniform sampler uHeightSampler;

// How much longer than wide a pixel's footprint on the ground may be before the
// normal blurs across it.
const float kTerrainAnisotropy = 4.0;

vec3 TerrainNormal()
{
    Terrain ground = terrains[vTerrain];
    // vWorldPos is measured from the camera.
    vec2  texel   = vec2(ground.eye.xy) + (vWorldPos.xz - ground.grid.xy) / ground.grid.z;
    vec2  alongX  = dFdx(texel);
    vec2  alongY  = dFdy(texel);
    float lengthX = length(alongX);
    float lengthY = length(alongY);
    // The slope is taken across as many heights as the pixel covers, and at least
    // one, from the level of the heightmap whose heights are that far apart. An
    // anisotropic read looks the same here and costs up to four times the reads.
    float reach   = max(max(min(lengthX, lengthY), max(lengthX, lengthY) / kTerrainAnisotropy), 1.0);

    float perSide = 1.0 / float(ground.eye.z + 1);
    vec2  uv      = (texel + 0.5) * perSide;
    float toUv    = reach * perSide;
    float level   = log2(reach);
    float east    = textureLod(sampler2D(uHeights, uHeightSampler), uv + vec2(toUv, 0.0), level).r;
    float west    = textureLod(sampler2D(uHeights, uHeightSampler), uv - vec2(toUv, 0.0), level).r;
    float south   = textureLod(sampler2D(uHeights, uHeightSampler), uv + vec2(0.0, toUv), level).r;
    float north   = textureLod(sampler2D(uHeights, uHeightSampler), uv - vec2(0.0, toUv), level).r;
    vec2  slope   = vec2(east - west, south - north) * ground.heights.y / (2.0 * reach * ground.grid.z);
    return normalize(vec3(-slope.x, 1.0, -slope.y));
}
