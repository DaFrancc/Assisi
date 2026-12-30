#version 450
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_GOOGLE_include_directive : require

// What one of an impostor's photos records: the surface before any light falls
// on it. The photo is taken larger than it is kept, and impostor_shrink.comp
// brings it down.

layout(location = 0) in vec3  vNormal;
layout(location = 1) in vec2  vTexCoord;
layout(location = 2) in vec3  vTangent;
layout(location = 3) in float vTangentSign;
layout(location = 4) in float vRaised;

layout(location = 0) out vec4 outColor; // a = 1 where the model is
layout(location = 1) out vec4 outShape;

layout(push_constant) uniform PushConstants // Render::PhotoConstants
{
    vec4 right;
    vec4 up;
    vec4 toward;
    vec3 centre;
    uint material;
} pc;

#define vMaterialIndex pc.material

// Textures are read at the detail a photo of its kept size would get, which is
// what the model shows where the impostor takes over. The full detail would
// not: a leaf's small copies are not the average of its large one, and the
// switch would show as a change of colour.
#define MATERIAL_MIP_BIAS pc.up.w

#include "mesh/material.glsl"
#include "impostor/texels.glsl"

void main()
{
    Surface surface = SampleMaterial();
    if (surface.alpha < materials[pc.material].openPbrParams.w)
    {
        discard;
    }
    outColor = vec4(surface.albedo, 1.0);
    outShape = vec4(PackNormal(surface.normal), vRaised * 0.5 + 0.5, PackGloss(surface.roughness, surface.metallic));
}
