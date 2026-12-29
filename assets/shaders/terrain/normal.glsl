// The ground's normal at a fragment, from the full heightmap rather than the
// patch drawn there. A coarse patch is then lit by the same slopes as a fine
// one, so nothing changes in the light as patches change level.
//
// Uses vWorldPos, which the including shader declares as an input.

#include "terrain/ground.glsl"

layout(location = 8) in flat uint vTerrain;

layout(set = TERRAIN_SET, binding = 128) uniform sampler uHeightSampler;

// How much longer than wide a pixel's footprint on the ground may be before the
// normal blurs across it. Must match Render::kTerrainAnisotropy.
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
    // The slope is taken across as many heights as the pixel covers, so it is
    // the slope of the detail the sampler leaves in, and at least one.
    float reach   = max(max(min(lengthX, lengthY), max(lengthX, lengthY) / kTerrainAnisotropy), 1.0);

    float perSide = 1.0 / float(ground.eye.z + 1);
    vec2  uv      = (texel + 0.5) * perSide;
    vec2  uvX     = alongX * perSide;
    vec2  uvY     = alongY * perSide;
    float toUv    = reach * perSide;
    float east    = textureGrad(sampler2D(uHeights, uHeightSampler), uv + vec2(toUv, 0.0), uvX, uvY).r;
    float west    = textureGrad(sampler2D(uHeights, uHeightSampler), uv - vec2(toUv, 0.0), uvX, uvY).r;
    float south   = textureGrad(sampler2D(uHeights, uHeightSampler), uv + vec2(0.0, toUv), uvX, uvY).r;
    float north   = textureGrad(sampler2D(uHeights, uHeightSampler), uv - vec2(0.0, toUv), uvX, uvY).r;
    vec2  slope   = vec2(east - west, south - north) * ground.heights.y / (2.0 * reach * ground.grid.z);
    return normalize(vec3(-slope.x, 1.0, -slope.y));
}
