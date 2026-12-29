// The surface of ground at this fragment. Near the camera it is read from the
// levels kept there, already blended; where those cannot show it, the materials
// are blended here; and far off it is a picture of the whole ground.
//
// ASSISI_GROUND_KEPT builds the shader for patches that never need blending
// here. Leaving that out makes the rest a good deal quicker, even where the
// blending would not have run.

layout(set = TERRAIN_SET, binding = 3) uniform utexture2D uGroundPoints;
layout(std430, set = TERRAIN_SET, binding = 4) readonly buffer GroundRows { uint groundRows[]; };
layout(set = TERRAIN_SET, binding = 5) uniform texture2D uGroundPicture;
layout(set = TERRAIN_SET, binding = 6) uniform texture2D uGroundNoise;

// Mirrors Render::GroundCacheLevel.
struct CacheLevel
{
    // xy = texture coordinates under the camera, z = of them a metre, w = metres
    // a texel is across.
    vec4 texturing;
    // What of it is painted, in metres from the camera: xy = the north-west
    // corner, zw = the south-east.
    vec4 painted;
};

layout(set = TERRAIN_SET, binding = 7) uniform texture2DArray uCacheColor;
layout(set = TERRAIN_SET, binding = 8) uniform texture2DArray uCacheBumps;
layout(std430, set = TERRAIN_SET, binding = 9) readonly buffer CacheLevels { CacheLevel cacheLevels[]; };

#define GROUND_NOISE_SAMPLER uMaterialSampler
#include "terrain/blend.glsl"
#include "terrain/cache.glsl"

// How much of a picture's texel a pixel covers where the picture starts to
// show, and where it is all that does: before a pixel is as large as a texel
// the picture would look blurred.
const float kPictureStarts = 0.35;
const float kPictureOnly   = 1.0;

// A level has one mip, so what a pixel covers beyond this many texels the longer
// way is taken from a coarser level.
const float kCacheAnisotropy = 16.0;
// How many times wider than a pixel a level's texel may be before blending the
// materials here is worth it for the detail: through a scope, mostly.
const float kCacheMostWide   = 4.0;
// Where between two levels the coarser one starts to show.
const float kCacheMixStarts  = 0.6;
// Texels from the edge of what is painted over which a level gives way.
const float kCacheEdge       = 128.0;
// Texels from the camera that the coarsest level is sure to reach once painted,
// past which the picture is all there is.
const float kCacheReach      = 976.0;

const float kPlainIor = 1.5;

bool InCacheLevel(int level, vec2 from)
{
    vec4 painted = cacheLevels[level].painted;
    return all(greaterThan(from, painted.xy)) && all(lessThan(from, painted.zw));
}

// Reads the ground kept @p from metres from the camera, of which a pixel covers
// @p alongX by @p alongY. False where it is not kept, or not finely enough.
bool ReadCache(vec2 from, vec2 alongX, vec2 alongY, out vec4 color, out vec4 bumps)
{
    float lengthX = length(alongX);
    float lengthY = length(alongY);
    float covered = max(min(lengthX, lengthY), max(lengthX, lengthY) / kCacheAnisotropy);
    float wanted  = log2(max(covered / kCacheFinest, 1.0));
    int   level   = min(int(wanted), kCacheLevels - 1);
    while (level < kCacheLevels && !InCacheLevel(level, from))
    {
        ++level;
    }
    color = vec4(0.0);
    bumps = vec4(0.0);
    if (level >= kCacheLevels)
    {
        return false;
    }
#ifndef ASSISI_GROUND_KEPT
    // The finest level is as fine as the materials' textures usually are.
    if (level > 0 && cacheLevels[level].texturing.w > covered * kCacheMostWide)
    {
        return false;
    }
#endif

    CacheLevel kept = cacheLevels[level];
    vec3  uv = vec3(kept.texturing.xy + from * kept.texturing.z, level);
    color    = textureGrad(sampler2DArray(uCacheColor, uMaterialSampler), uv, alongX * kept.texturing.z,
                           alongY * kept.texturing.z);
    bumps    = textureGrad(sampler2DArray(uCacheBumps, uMaterialSampler), uv, alongX * kept.texturing.z,
                           alongY * kept.texturing.z);

    vec2  inside = min(from - kept.painted.xy, kept.painted.zw - from);
    float edge   = 1.0 - min(min(inside.x, inside.y) / (kCacheEdge * kept.texturing.w), 1.0);
    float next   = max(smoothstep(kCacheMixStarts, 1.0, wanted - float(level)), edge);
    int   above  = level + 1;
    if (next > 0.0 && above < kCacheLevels && InCacheLevel(above, from))
    {
        kept  = cacheLevels[above];
        uv    = vec3(kept.texturing.xy + from * kept.texturing.z, above);
        color = mix(color,
                    textureGrad(sampler2DArray(uCacheColor, uMaterialSampler), uv, alongX * kept.texturing.z,
                                alongY * kept.texturing.z),
                    next);
        bumps = mix(bumps,
                    textureGrad(sampler2DArray(uCacheBumps, uMaterialSampler), uv, alongX * kept.texturing.z,
                                alongY * kept.texturing.z),
                    next);
    }
    return true;
}

// The ground as it is kept, or as its picture has it where @p bumps are flat.
// Only materials whose every other quality is the plain one are kept, so those
// are constants, which the lighting is quicker for.
Surface GroundKept(vec4 color, vec4 bumps, vec3 N)
{
    vec2  lean     = LeanOf(bumps.ag);
    float straight = sqrt(clamp(1.0 - dot(lean, lean), 0.0, 1.0));
    Surface s;
    // Stored as its square root, which keeps dark ground from banding.
    s.albedo           = color.rgb * color.rgb;
    s.alpha            = 1.0;
    s.roughness        = max(color.a, kLeastRoughness);
    s.metallic         = bumps.b;
    s.occlusion        = bumps.r;
    s.emissive         = vec3(0.0);
    s.normal           = normalize(AlongSurface(vec3(1.0, 0.0, 0.0), N) * lean.x +
                                   AlongSurface(vec3(0.0, 0.0, 1.0), N) * lean.y + N * straight);
    s.specColor        = vec3(1.0);
    s.specWeight       = 1.0;
    s.specIor          = kPlainIor;
    s.diffuseRoughness = 0.0;
    s.eonDiffuse       = false;
    s.followSmoothing  = false;
    s.normalMapped     = true;
    return s;
}

// The bumps of ground that has none: lit in full, no metal, straight up.
const vec4 kFlatBumps = vec4(1.0, kLeanMiddle.y, 0.0, kLeanMiddle.x);

// What a pixel of ground covers, and how much of it is the picture's.
struct GroundPixel
{
    vec3  stepX;  // metres to the next pixel each way
    vec3  stepY;
    vec2  place;  // metres from the ground's north-west corner
    float across; // metres along a side of the ground
    float far;
};

GroundPixel PixelOf(Terrain ground)
{
    GroundPixel pixel;
    pixel.stepX  = dFdx(vWorldPos);
    pixel.stepY  = dFdy(vWorldPos);
    pixel.place  = ground.cover.xy + vWorldPos.xz;
    pixel.across = ground.grid.z * float(ground.eye.z);
    // The one that stands in where there is no picture is a single texel.
    float texels  = float(textureSize(uGroundPicture, 0).x);
    float covered = min(length(pixel.stepX), length(pixel.stepY)) * texels / pixel.across;
    pixel.far     = texels > 1.0 ? smoothstep(kPictureStarts, kPictureOnly, covered) : 0.0;
    if (texels > 1.0 && ground.kept.x > 0.0)
    {
        float widest = kCacheFinest * float(1 << (kCacheLevels - 1));
        float away   = max(abs(vWorldPos.x), abs(vWorldPos.z)) / widest;
        pixel.far    = max(pixel.far, smoothstep(kCacheReach - kCacheEdge, kCacheReach, away));
    }
    return pixel;
}

vec4 PictureAt(GroundPixel pixel)
{
    return textureGrad(sampler2D(uGroundPicture, uHeightSampler), pixel.place / pixel.across,
                       pixel.stepX.xz / pixel.across, pixel.stepY.xz / pixel.across);
}

#ifdef ASSISI_GROUND_KEPT
Surface SampleMaterial()
{
    Terrain     ground = terrains[vTerrain];
    vec3        N      = TerrainNormal();
    GroundPixel pixel  = PixelOf(ground);
    // Each is read only where it shows, since most of the screen is all one.
    vec4 color = vec4(0.0);
    vec4 bumps = kFlatBumps;
    if (pixel.far < 1.0)
    {
        ReadCache(vWorldPos.xz, pixel.stepX.xz, pixel.stepY.xz, color, bumps);
    }
    if (pixel.far > 0.0)
    {
        color = mix(color, PictureAt(pixel), pixel.far);
        bumps = mix(bumps, kFlatBumps, pixel.far);
    }
    return WidenRoughness(GroundKept(color, bumps, N), ground.kept.y);
}
#else
Surface SampleMaterial()
{
    Terrain     ground = terrains[vTerrain];
    vec3        N      = TerrainNormal();
    GroundPixel pixel  = PixelOf(ground);
    float   antiAliasing = 0.0;
    Surface surface;
    if (pixel.far < 1.0)
    {
        vec4 color;
        vec4 bumps;
        // Kept as seen from above, which stretches on steep ground.
        if (ground.kept.x > 0.0 && N.y > kSideStarts &&
            ReadCache(vWorldPos.xz, pixel.stepX.xz, pixel.stepY.xz, color, bumps))
        {
            surface      = GroundKept(color, bumps, N);
            antiAliasing = ground.kept.y;
        }
        else
        {
            float     repeats = ground.texturing.z;
            vec3      at      = ground.texturing.xwy + vWorldPos * repeats;
            GroundLay lay     = LayGround(repeats, at, pixel.stepX, pixel.stepY, N);
            surface = GroundUpClose(uint(ground.eye.w), ground.cover.z, lay, pixel.place, N, antiAliasing);
        }
    }
    if (pixel.far > 0.0)
    {
        Surface farOff = GroundKept(PictureAt(pixel), kFlatBumps, N);
        surface = pixel.far < 1.0 ? MixSurfaces(surface, farOff, pixel.far) : farOff;
    }
    return WidenRoughness(surface, antiAliasing);
}
#endif
