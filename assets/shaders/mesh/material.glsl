// The surface a mesh's material, or the ground's, describes at this fragment.

#include "mesh/material_table.glsl"

// How many times smaller than the pixels ask for textures are read, as a power
// of two.
#ifndef MATERIAL_MIP_BIAS
#define MATERIAL_MIP_BIAS 0.0
#endif

vec4 sampleMaterialTex(uint slot, vec2 uv)
{
    return texture(sampler2D(uTextures[nonuniformEXT(slot)], uMaterialSampler), uv, MATERIAL_MIP_BIAS);
}

// Variance of the pixel footprint the specular AA kernel assumes, in pixels
// squared.
const float kSpecAaScreenSpaceVariance = 0.5;

// |N.y| past which N is too close to world up to cross with it, so the
// fallback tangent is built from world X instead.
const float kNearlyVerticalNormalY = 0.99;

// Geometric specular antialiasing: widen roughness by the normal's variance
// across the pixel, by at most @p most; zero leaves it as it is. Call outside
// any branch that can differ within a quad.
Surface WidenRoughness(Surface s, float most)
{
    vec3  dNdx     = dFdx(s.normal);
    vec3  dNdy     = dFdy(s.normal);
    float variance = kSpecAaScreenSpaceVariance * (dot(dNdx, dNdx) + dot(dNdy, dNdy));
    float kernel   = min(2.0 * variance, most);
    float a        = s.roughness * s.roughness;
    s.roughness    = sqrt(sqrt(clamp(a * a + kernel, 0.0, 1.0)));
    return s;
}

#ifdef ASSISI_IMPOSTOR
#include "impostor/surface.glsl"
#elif defined(ASSISI_TERRAIN)
#include "terrain/surface.glsl"
#else
Surface SampleMaterial()
{
    Surface s;
    MaterialRow mat = materials[vMaterialIndex];

    // The base colour texture is sRGB, so the sampler returns linear values.
    vec4 base = sampleMaterialTex(mat.texIndices.x, vTexCoord) * mat.baseColorFactor;
    s.albedo = base.rgb * mat.openPbrParams.x;
    s.alpha = base.a;

    // glTF packing: R = occlusion when packed here, G = roughness, B = metallic.
    vec4 orm = sampleMaterialTex(mat.texIndices.z, vTexCoord);
    s.roughness = clamp(mat.metalRoughOcclusion.y * orm.g, 0.04, 1.0);
    s.metallic  = clamp(mat.metalRoughOcclusion.x * orm.b, 0.0, 1.0);

    // Each read below is skipped where it cannot change the answer: a texture
    // that is the default white, or a factor of zero.
    s.occlusion = 1.0;
    if ((mat.flags.x & kMatFlagHasOcclusion) != 0u)
    {
        // Occlusion packed into the metal-roughness texture is already read.
        float ao = mat.texIndices.w == mat.texIndices.z ? orm.r : sampleMaterialTex(mat.texIndices.w, vTexCoord).r;
        s.occlusion = 1.0 + mat.metalRoughOcclusion.z * (ao - 1.0);
    }

    s.emissive = vec3(0.0);
    if ((mat.flags.x & kMatFlagHasEmissive) != 0u)
    {
        s.emissive = sampleMaterialTex(mat.texIndicesEmissive.x, vTexCoord).rgb * mat.emissiveFactorNormalScale.xyz;
    }

    s.specColor = mat.specularColorIor.rgb;
    s.specWeight = mat.openPbrParams.y;
    s.specIor = mat.specularColorIor.w;
    s.diffuseRoughness = clamp(mat.openPbrParams.z, 0.0, 1.0);
    s.eonDiffuse = (mat.flags.x & kMatFlagEnergyPreservingDiffuse) != 0u;
    s.followSmoothing = (mat.flags.x & kMatFlagShadowsFollowSmoothing) != 0u;
    s.normalMapped    = (mat.flags.x & kMatFlagHasNormalTexture) != 0u;

    // A back face (double-sided pipelines only) faces the viewer with -N.
    vec3 N = normalize(vNormal);
    if (!gl_FrontFacing)
    {
        N = -N;
    }
    if ((mat.flags.x & kMatFlagHasNormalTexture) != 0u)
    {
        // Gram-Schmidt the tangent against N, with an arbitrary perpendicular
        // where the tangent is parallel to N.
        vec3 Traw = vTangent - dot(vTangent, N) * N;
        vec3 T    = dot(Traw, Traw) > kMinTangentLengthSq
                        ? normalize(Traw)
                        : normalize(abs(N.y) < kNearlyVerticalNormalY ? cross(N, vec3(0.0, 1.0, 0.0))
                                                                      : cross(N, vec3(1.0, 0.0, 0.0)));
        vec3 B = cross(N, T) * vTangentSign;

        // Only X and Y are read, and Z is rebuilt from them. A BC5-compressed
        // normal map stores two channels and leaves the third meaningless, so
        // sampling Z would read whatever the format happens to put there. An
        // uncompressed map gives the same answer through this path, because a
        // tangent-space normal is a unit vector whose Z is always positive —
        // which makes it one rule rather than one per texture format.
        vec2 sampledXY = sampleMaterialTex(mat.texIndices.y, vTexCoord).xy * 2.0 - 1.0;
        sampledXY *= mat.emissiveFactorNormalScale.w;
        // Clamped because scaling XY can push their length past one, and a
        // negative radicand would make Z NaN and blacken the surface.
        float sampledZ = sqrt(clamp(1.0 - dot(sampledXY, sampledXY), 0.0, 1.0));
        s.normal = normalize(mat3(T, B, N) * vec3(sampledXY, sampledZ));
    }
    else
    {
        s.normal = N;
    }

    // Safe in this branch because the flag is uniform across a quad.
    if ((mat.flags.x & kMatFlagSpecularAntiAliasing) != 0u)
    {
        s = WidenRoughness(s, mat.metalRoughOcclusion.w);
    }

    return s;
}
#endif
