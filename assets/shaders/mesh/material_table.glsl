// Every material's textures and constants, and what a surface made of one is
// described by. For any stage: what needs a fragment is in material.glsl.

// Every material texture, bindless, in descriptor set 1.
layout(set = 1, binding = 0) uniform texture2D uTextures[];
layout(binding = 128) uniform sampler uMaterialSampler;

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

// Where the includer's binding set holds the table.
#ifndef MATERIALS_BINDING
#define MATERIALS_BINDING 0
#endif

layout(std430, binding = MATERIALS_BINDING) readonly buffer Materials
{
    MaterialRow materials[];
};

// Below this squared length the tangent left after removing its normal part
// has no usable direction, and a perpendicular is built from N instead.
const float kMinTangentLengthSq = 1e-8;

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
