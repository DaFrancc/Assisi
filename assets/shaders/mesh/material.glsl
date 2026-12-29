// The material's textures and constants, and the surface they describe at this
// fragment.

// Every material texture, bindless, in descriptor set 1.
layout(set = 1, binding = 0) uniform texture2D uTextures[];
layout(binding = 128) uniform sampler uMaterialSampler;

vec4 sampleMaterialTex(uint slot, vec2 uv)
{
    return texture(sampler2D(uTextures[nonuniformEXT(slot)], uMaterialSampler), uv);
}

// Mirrors Render::MaterialConstants, member for member.
struct MaterialRow
{
    vec4  baseColorFactor;
    vec4  emissiveFactorNormalScale; // xyz = emissive, w = normalScale
    vec4  metalRoughOcclusion;       // x = metallic, y = roughness, z = occlusion strength, w = specular AA variance clamp
    vec4  specularColorIor;          // rgb = specularColor, w = specularIor
    vec4  openPbrParams;             // x = baseWeight, y = specularWeight, z = baseDiffuseRoughness, w = alphaCutoff (0 unless masked)
    uvec4 flags;                     // x = material flag bits below
    uvec4 texIndices;                // bindless slots: x=baseColor y=normal z=metalRough w=occlusion
    uvec4 texIndicesEmissive;        // x = emissive bindless slot
};

// Must match Render::MaterialFlagBits.
const uint kMatFlagHasNormalTexture        = 1u;
const uint kMatFlagEnergyPreservingDiffuse = 2u;
const uint kMatFlagSpecularAntiAliasing    = 4u;
const uint kMatFlagShadowsFollowSmoothing  = 8u;
const uint kMatFlagHasEmissive             = 16u;
const uint kMatFlagHasOcclusion            = 32u;

layout(std430, binding = 0) readonly buffer Materials
{
    MaterialRow materials[];
};

// Variance of the pixel footprint the specular AA kernel assumes, in pixels
// squared.
const float kSpecAaScreenSpaceVariance = 0.5;

// Below this squared length the tangent left after removing its normal part
// has no usable direction, and a perpendicular is built from N instead.
const float kMinTangentLengthSq = 1e-8;

// |N.y| past which N is too close to world up to cross with it, so the
// fallback tangent is built from world X instead.
const float kNearlyVerticalNormalY = 0.99;

struct Surface
{
    vec3  albedo;    // base colour x baseWeight
    float metallic;
    float roughness;
    float occlusion; // 1 = unoccluded
    vec3  emissive;
    vec3  normal;    // world-space, normal-mapped if present
    vec3  specColor; // OpenPBR specular_color
    float specWeight;
    float specIor;
    float diffuseRoughness; // OpenPBR base_diffuse_roughness
    bool  eonDiffuse;       // material uses the EON diffuse lobe
    bool  followSmoothing;  // shadow lookups lift onto the smooth-shaded curve
    bool  normalMapped;     // normal comes from a normal map, not the mesh alone
    float alpha;           // base colour alpha; read by the ASSISI_ALPHA_BLEND build
};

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

#ifdef ASSISI_TERRAIN
    vec3 N = TerrainNormal();
    // It bends away from the drawn patch as a normal map's does, so light is
    // kept off it past that patch's horizon in the same way.
    s.normalMapped = true;
#else
    // A back face (double-sided pipelines only) faces the viewer with -N.
    vec3 N = normalize(vNormal);
    if (!gl_FrontFacing)
    {
        N = -N;
    }
#endif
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

    // Geometric specular antialiasing: widen roughness by the normal's variance
    // across the pixel, capped by the material's clamp. Derivatives are safe in
    // this branch because the flag is uniform across a quad.
    if ((mat.flags.x & kMatFlagSpecularAntiAliasing) != 0u)
    {
        vec3  dNdx     = dFdx(s.normal);
        vec3  dNdy     = dFdy(s.normal);
        float variance = kSpecAaScreenSpaceVariance * (dot(dNdx, dNdx) + dot(dNdy, dNdy));
        float kernel   = min(2.0 * variance, mat.metalRoughOcclusion.w);
        float a        = s.roughness * s.roughness;
        s.roughness    = sqrt(sqrt(clamp(a * a + kernel, 0.0, 1.0)));
    }

    return s;
}
