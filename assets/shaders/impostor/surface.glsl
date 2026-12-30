// The surface an impostor's photo shows at this fragment.

#include "impostor/texels.glsl"

// As a mesh's material is held to: a photo stores a hair less.
const float kLeastRoughness = 0.04;

vec3 Turned(vec3 v, vec4 turn)
{
    return v + 2.0 * cross(turn.xyz, cross(turn.xyz, v) + turn.w * v);
}

// One texel of a photo, of the copy nearest in size to what is seen. Blended with
// those beside it, a leaf's normal would lose its lean (see impostor_shrink.comp).
vec4 OneTexel(uint slot, vec2 at)
{
    int copy = int(textureQueryLod(sampler2D(uTextures[nonuniformEXT(slot)], uMaterialSampler), at).x + 0.5);
    ivec2 size = textureSize(uTextures[nonuniformEXT(slot)], copy);
    return texelFetch(uTextures[nonuniformEXT(slot)], ivec2(at * vec2(size)), copy);
}

Surface SampleMaterial()
{
    MaterialRow mat = materials[vMaterialIndex];
    vec3 albedo = sampleMaterialTex(mat.texIndices.x, PhotoCoord()).rgb;
    vec4 shape  = OneTexel(mat.texIndices.z, PhotoCoord());
    vNormal   = Turned(UnpackNormal(shape.xy), vTurn);
    vWorldPos = vCardPos + vTowardViewer * (shape.z * 2.0 - 1.0);

    Surface s;
    s.albedo = albedo;
    UnpackGloss(shape.w, s.roughness, s.metallic);
    s.roughness        = max(s.roughness, kLeastRoughness);
    s.occlusion        = 1.0;
    s.emissive         = vec3(0.0);
    s.normal           = vNormal;
    s.specColor        = mat.specularColorIor.rgb;
    s.specWeight       = mat.openPbrParams.y;
    s.specIor          = mat.specularColorIor.w;
    s.diffuseRoughness = 0.0;
    s.eonDiffuse       = false;
    s.followSmoothing  = false;
    s.normalMapped     = false;
    s.alpha            = 1.0;
    return s;
}
