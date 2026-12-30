#version 450
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_GOOGLE_include_directive : require

// Cuts an impostor's card to the model's outline, in the depth prepass, and
// built with ASSISI_SHADOW in a sun shadow map.

#ifdef ASSISI_SHADOW
#define MATERIALS_BINDING 1
#endif
#include "mesh/material_table.glsl"
#include "mesh/cutout.glsl"
#include "impostor/photo.glsl"
#ifndef ASSISI_SHADOW
#include "mesh/fade.glsl"
#endif

layout(location = 2) in flat uint vMaterialIndex;
#ifdef ASSISI_SHADOW
layout(location = 3) in flat float vDepthReach; // of a photo, in the map's depth
#else
layout(location = 3) in flat float vFade;
// Nothing is written to the colour target; alpha-to-coverage reads the alpha.
layout(location = 0) out vec4 outCoverage;
#endif

vec4 ReadPhoto(uint slot)
{
    vec2 slope = PhotoSlope();
    return textureGrad(sampler2D(uTextures[nonuniformEXT(slot)], uMaterialSampler), PhotoCoord(), dFdx(slope),
                       dFdy(slope));
}

void main()
{
    MaterialRow mat = materials[vMaterialIndex];
    float alpha = ReadPhoto(mat.texIndices.x).a;
#ifdef ASSISI_SHADOW
    if (alpha < mat.openPbrParams.w)
    {
        discard;
    }
    // The depth of what the photo shows rather than of the card. A flat card
    // cannot shade itself, and a wood of them is a good deal brighter than the
    // trees it stands for.
    float raised = ReadPhoto(mat.texIndices.z).z * 2.0 - 1.0;
    gl_FragDepth = gl_FragCoord.z - raised * vDepthReach;
#else
    float coverage = CutoutCoverage(alpha, mat.openPbrParams.w);
    if (coverage < 0.0 || FadedOut(vFade))
    {
        discard;
    }
    outCoverage = vec4(0.0, 0.0, 0.0, coverage);
#endif
}
