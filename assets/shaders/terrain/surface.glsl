// The surface of ground at this fragment: the one or two materials that cover
// it, each laid from above and, where it is steep, from the side; and far off, a
// picture of the whole ground instead.
//
// Every read gives its own gradients, because what is read differs from one
// pixel to the next.

layout(set = TERRAIN_SET, binding = 3) uniform utexture2D uGroundPoints;
layout(std430, set = TERRAIN_SET, binding = 4) readonly buffer GroundRows { uint groundRows[]; };
layout(set = TERRAIN_SET, binding = 5) uniform texture2D uGroundPicture;
layout(set = TERRAIN_SET, binding = 6) uniform texture2D uGroundNoise;

#define GROUND_NOISE_SAMPLER uMaterialSampler
#include "terrain/cover.glsl"

// How level the ground is, as its normal's height, where textures start to be
// laid from the side and where they no longer are from above: 45 and 60 degrees.
const float kSideStarts = 0.707;
const float kSideOnly   = 0.5;
// How quickly one side gives way to the other as the ground turns from facing
// along one axis to the other.
const float kSideTurn   = 4.0;
// A projection with less of the surface than this is not read.
const float kLeastProjected = 0.004;

// How much of a picture's texel a pixel covers where the picture starts to
// show, and where it is all that does: before a pixel is as large as a texel
// the picture would look blurred.
const float kPictureStarts = 0.35;
const float kPictureOnly   = 1.0;

// What gives a repeating texture away is its large light and dark patches, which
// line up in rows once several repeats are in view. So they are evened out with
// distance, leaving the detail finer than they are; and once a pixel is as large
// as one of them there is none of that left, only the texture's average. How
// much of a repeat one pixel covers where the evening out starts and is done,
// as powers of two.
const vec2  kEvenOut       = vec2(-10.0, -7.0);
// The same for where bumps, in the normals and along borders, fade away.
const vec2  kFadeBumps     = vec2(-8.0, -4.5);
// The large patches are those in a mip of this many texels along a side.
const float kPatchTexels   = 16.0;

// How far one material's bumps reach over the other where the two mix, against
// how much there is of each.
const float kBumpReach = 2.5;
// Brightness and occlusion differ from their average by little; this makes a
// bump of about one of it.
const float kBumpGain  = 3.0;
// Past any texture's last mip, which holds its average.
const float kAverageMip = 16.0;
const vec3  kLuminance  = vec3(0.2126, 0.7152, 0.0722);

const float kLeastRoughness = 0.04;
const float kPlainIor       = 1.5;

// One way the textures are laid on the ground.
struct Projection
{
    vec2  uv;
    vec2  uvX;
    vec2  uvY;
    vec3  right; // which way the textures' right side points
    vec3  up;    // and their top
    float share;
};

const int kProjections = 3;

struct GroundLay
{
    Projection ways[kProjections];
    float      footprint; // metres of ground a pixel covers, the shorter way
    float      evened;     // how much of the large patches is taken out
    float      patchScale; // how much larger than a pixel they are, or one
    float      bumps;      // how much of the bumps is left
};

vec4 SampleGround(uint slot, Projection way)
{
    return textureGrad(sampler2D(uTextures[nonuniformEXT(slot)], uMaterialSampler), way.uv, way.uvX, way.uvY);
}

// The large light and dark patches of a texture. Longer gradients pick the mip
// whatever size the texture is: asking its size is not safe where neighbouring
// pixels read different textures. They keep the shape of the pixel, because
// patches read as if it were square leave rows behind on ground seen at a slant.
vec3 PatchesOf(uint slot, Projection way, float scale)
{
    return textureGrad(sampler2D(uTextures[nonuniformEXT(slot)], uMaterialSampler), way.uv, way.uvX * scale,
                       way.uvY * scale).rgb;
}

vec4 AverageOf(uint slot)
{
    return textureLod(sampler2D(uTextures[nonuniformEXT(slot)], uMaterialSampler), vec2(0.5), kAverageMip);
}

GroundLay LayGround(Terrain ground, vec3 N)
{
    vec3  alongX    = dFdx(vWorldPos);
    vec3  alongY    = dFdy(vWorldPos);
    float footprint = min(length(alongX), length(alongY));
    float repeats   = ground.texturing.z;
    float covered   = max(footprint * repeats, 1e-9);
    vec3  at        = vec3(ground.texturing.x, ground.texturing.w, ground.texturing.y) + vWorldPos * repeats;
    vec3  atX       = alongX * repeats;
    vec3  atY       = alongY * repeats;

    float side = 1.0 - smoothstep(kSideOnly, kSideStarts, N.y);
    vec2  turn = abs(N.xz);
    float east = clamp((turn.x - turn.y) / max(turn.x + turn.y, 1e-6) * kSideTurn + 0.5, 0.0, 1.0);

    const vec3 kEast  = vec3(1.0, 0.0, 0.0);
    const vec3 kUp    = vec3(0.0, 1.0, 0.0);
    const vec3 kSouth = vec3(0.0, 0.0, 1.0);
    GroundLay lay;
    lay.footprint  = footprint;
    lay.evened     = smoothstep(kEvenOut.x, kEvenOut.y, log2(covered));
    lay.bumps      = 1.0 - smoothstep(kFadeBumps.x, kFadeBumps.y, log2(covered));
    lay.patchScale = max(1.0 / (kPatchTexels * covered), 1.0);
    // From above as a map lies, its right side east and its top north; from the
    // side with its top up.
    lay.ways[0] = Projection(at.xz, atX.xz, atY.xz, kEast, -kSouth, 1.0 - side);
    lay.ways[1] = Projection(vec2(at.z, -at.y), vec2(atX.z, -atX.y), vec2(atY.z, -atY.y), kSouth, kUp, side * east);
    lay.ways[2] =
        Projection(vec2(at.x, -at.y), vec2(atX.x, -atX.y), vec2(atY.x, -atY.y), kEast, kUp, side * (1.0 - east));
    return lay;
}

// @p direction with what points along @p N taken out.
vec3 AlongSurface(vec3 direction, vec3 N)
{
    vec3 along = direction - dot(direction, N) * N;
    return along * inversesqrt(max(dot(along, along), kMinTangentLengthSq));
}

// What one material looks like here, and its bump: how far it stands above its
// own average, which is only worked out where @p mixed says another material is
// there to stand out of.
Surface SampleGroundMaterial(uint row, GroundLay lay, vec3 N, bool mixed, out float bump)
{
    MaterialRow mat = materials[row];
    bool hasOcclusion = (mat.flags.x & kMatFlagHasOcclusion) != 0u;
    bool hasEmissive  = (mat.flags.x & kMatFlagHasEmissive) != 0u;
    // Each read is left out where it cannot show: once a texture has faded to
    // its average, that is all there is to read.
    bool readColor     = lay.patchScale > 1.0 || lay.evened < 1.0;
    bool readOrm       = lay.evened < 1.0;
    bool readAverage   = mixed || lay.evened > 0.0;
    bool readOcclusion = hasOcclusion && (lay.bumps > 0.0 || lay.evened < 1.0);
    bool readNormal    = (mat.flags.x & kMatFlagHasNormalTexture) != 0u && lay.bumps > 0.0;

    vec3  color     = vec3(0.0);
    vec3  patches   = vec3(0.0);
    vec3  orm       = vec3(0.0);
    float occlusion = 0.0;
    vec3  emissive  = vec3(0.0);
    vec3  normal    = vec3(0.0);
    float total     = 0.0;
    for (int i = 0; i < kProjections; ++i)
    {
        Projection way = lay.ways[i];
        if (way.share < kLeastProjected)
        {
            continue;
        }
        total += way.share;
        if (readColor)
        {
            color += SampleGround(mat.texIndices.x, way).rgb * way.share;
            if (lay.evened > 0.0)
            {
                patches += PatchesOf(mat.texIndices.x, way, lay.patchScale) * way.share;
            }
        }
        if (readOrm)
        {
            orm += SampleGround(mat.texIndices.z, way).rgb * way.share;
        }
        if (readOcclusion)
        {
            occlusion += SampleGround(mat.texIndices.w, way).r * way.share;
        }
        if (hasEmissive)
        {
            emissive += SampleGround(mat.texIndicesEmissive.x, way).rgb * way.share;
        }
        vec2 bent = vec2(0.0);
        if (readNormal)
        {
            bent = (SampleGround(mat.texIndices.y, way).xy * 2.0 - 1.0) *
                   (mat.emissiveFactorNormalScale.w * lay.bumps);
        }
        float straight = sqrt(clamp(1.0 - dot(bent, bent), 0.0, 1.0));
        normal +=
            (AlongSurface(way.right, N) * bent.x + AlongSurface(way.up, N) * bent.y + N * straight) * way.share;
    }
    // Where there is no average nothing is evened out, and no bump is used.
    vec3 average = readAverage ? AverageOf(mat.texIndices.x).rgb : vec3(0.0);
    color = readColor ? max((color - patches * lay.evened) / total + average * lay.evened, vec3(0.0)) : average;
    if (lay.evened > 0.0)
    {
        orm = mix(orm / total, AverageOf(mat.texIndices.z).rgb, lay.evened);
    }
    else
    {
        orm /= total;
    }
    emissive /= total;

    bump = dot(color - average, kLuminance);
    if (hasOcclusion)
    {
        float averageOcclusion = readAverage ? AverageOf(mat.texIndices.w).r : 1.0;
        occlusion = readOcclusion ? occlusion / total : averageOcclusion;
        bump      = occlusion - averageOcclusion;
        // Occlusion is all patches, and shows the repeats as they do.
        occlusion = mix(occlusion, averageOcclusion, lay.evened);
    }
    bump *= kBumpGain * lay.bumps;

    Surface s;
    s.albedo           = color * mat.baseColorFactor.rgb * mat.openPbrParams.x;
    s.alpha            = 1.0;
    s.roughness        = clamp(mat.metalRoughOcclusion.y * orm.g, kLeastRoughness, 1.0);
    s.metallic         = clamp(mat.metalRoughOcclusion.x * orm.b, 0.0, 1.0);
    s.occlusion        = hasOcclusion ? 1.0 + mat.metalRoughOcclusion.z * (occlusion - 1.0) : 1.0;
    s.emissive         = emissive * mat.emissiveFactorNormalScale.xyz;
    s.normal           = normalize(normal);
    s.specColor        = mat.specularColorIor.rgb;
    s.specWeight       = mat.openPbrParams.y;
    s.specIor          = mat.specularColorIor.w;
    s.diffuseRoughness = clamp(mat.openPbrParams.z, 0.0, 1.0);
    s.eonDiffuse       = (mat.flags.x & kMatFlagEnergyPreservingDiffuse) != 0u;
    s.followSmoothing  = (mat.flags.x & kMatFlagShadowsFollowSmoothing) != 0u;
    s.normalMapped     = true;
    return s;
}

// @p share of @p b over @p a.
Surface MixSurfaces(Surface a, Surface b, float share)
{
    Surface s = share < 0.5 ? a : b;
    s.albedo           = mix(a.albedo, b.albedo, share);
    s.roughness        = mix(a.roughness, b.roughness, share);
    s.metallic         = mix(a.metallic, b.metallic, share);
    s.occlusion        = mix(a.occlusion, b.occlusion, share);
    s.emissive         = mix(a.emissive, b.emissive, share);
    s.normal           = normalize(mix(a.normal, b.normal, share));
    s.specColor        = mix(a.specColor, b.specColor, share);
    s.specWeight       = mix(a.specWeight, b.specWeight, share);
    s.specIor          = mix(a.specIor, b.specIor, share);
    s.diffuseRoughness = mix(a.diffuseRoughness, b.diffuseRoughness, share);
    return s;
}

// How much of the second material shows once each one's bumps stand out of the
// other: all of either where there is all of it.
float BumpedShare(float share, float firstBump, float secondBump, float bumps)
{
    float lean = 2.0 * share - 1.0;
    float over = lean + clamp(secondBump - firstBump, -1.0, 1.0) * kBumpReach * (1.0 - abs(lean));
    return ShownShare(over, bumps);
}

// The materials at @p place, in metres from the ground's north-west corner.
Surface GroundUpClose(Terrain ground, GroundLay lay, vec2 place, vec3 N, out float antiAliasing)
{
    uint      base = uint(ground.eye.w);
    GroundMix both = GroundMix(0u, 0u, 0.0);
    if (ground.cover.z > 0.0)
    {
        both = GroundMixAt(GroundBend(place * ground.cover.z));
    }
    uint    firstRow = groundRows[base + both.first];
    float   firstBump;
    Surface surface  = SampleGroundMaterial(firstRow, lay, N, both.share > 0.0, firstBump);
    vec4    firstPbr = materials[firstRow].metalRoughOcclusion;
    antiAliasing = (materials[firstRow].flags.x & kMatFlagSpecularAntiAliasing) != 0u ? firstPbr.w : 0.0;
    if (both.share > 0.0)
    {
        float   secondBump;
        Surface second = SampleGroundMaterial(groundRows[base + both.second], lay, N, true, secondBump);
        surface = MixSurfaces(surface, second, BumpedShare(both.share, firstBump, secondBump, lay.bumps));
    }
    surface.albedo *= GroundShade(place);
    return surface;
}

// The ground as its picture has it.
Surface GroundFarOff(vec4 picture, vec3 N)
{
    Surface s;
    // Stored as its square root, which keeps dark ground from banding.
    s.albedo           = picture.rgb * picture.rgb;
    s.alpha            = 1.0;
    s.roughness        = max(picture.a, kLeastRoughness);
    s.metallic         = 0.0;
    s.occlusion        = 1.0;
    s.emissive         = vec3(0.0);
    s.normal           = N;
    s.specColor        = vec3(1.0);
    s.specWeight       = 1.0;
    s.specIor          = kPlainIor;
    s.diffuseRoughness = 0.0;
    s.eonDiffuse       = false;
    s.followSmoothing  = false;
    s.normalMapped     = true;
    return s;
}

Surface SampleMaterial()
{
    Terrain   ground = terrains[vTerrain];
    vec3      N      = TerrainNormal();
    GroundLay lay    = LayGround(ground, N);
    vec2      place  = ground.cover.xy + vWorldPos.xz;

    float texels  = float(textureSize(uGroundPicture, 0).x);
    float across  = ground.grid.z * float(ground.eye.z);
    float covered = lay.footprint * texels / across;
    // The one that stands in where there is no picture is a single texel.
    float far     = texels > 1.0 ? smoothstep(kPictureStarts, kPictureOnly, covered) : 0.0;
    vec2  alongX  = dFdx(vWorldPos.xz) / across;
    vec2  alongY  = dFdy(vWorldPos.xz) / across;

    // Each is read only where it shows, since most of the screen is all one.
    float   antiAliasing = 0.0;
    Surface surface;
    if (far < 1.0)
    {
        surface = GroundUpClose(ground, lay, place, N, antiAliasing);
    }
    if (far > 0.0)
    {
        vec4 picture = textureGrad(sampler2D(uGroundPicture, uHeightSampler), place / across, alongX, alongY);
        Surface farOff = GroundFarOff(picture, N);
        surface = far < 1.0 ? MixSurfaces(surface, farOff, far) : farOff;
    }
    return WidenRoughness(surface, antiAliasing);
}
