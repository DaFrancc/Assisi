#version 450
#extension GL_EXT_samplerless_texture_functions : require
#extension GL_GOOGLE_include_directive : require

// Places one vertex of a patch of ground: at its height in the heightmap,
// slid toward the coarser level near the patch's outer range.
//
// Three builds of one stage. The plain one is lit by mesh.frag's terrain build
// and writes what mesh.vert does. ASSISI_DEPTH_ONLY is the prepass, whose
// position the lit one must match to the bit, as mesh.vert explains.
// ASSISI_SHADOW draws into the sun's shadow maps.

#ifndef ASSISI_SHADOW
invariant gl_Position;
#endif

#include "terrain/ground.glsl"

#ifdef ASSISI_SHADOW
layout(push_constant) uniform PushConstants
{
    mat4 lightViewProjection;
} pc;
#else
// The leading members of Render::FrameConstants, all this stage reads.
layout(set = 0, binding = 256) uniform FrameConstants
{
    mat4 viewProjection;
    mat4 view;
} uFrame;
#endif

#if !defined(ASSISI_DEPTH_ONLY) && !defined(ASSISI_SHADOW)
#define ASSISI_LIT
layout(location = 0) out vec3  vWorldPos;
layout(location = 1) out vec3  vNormal;
layout(location = 2) out vec2  vTexCoord;
layout(location = 3) out float vViewZ;
layout(location = 4) out vec3  vTangent;
layout(location = 5) out float vTangentSign;
layout(location = 6) out flat uint vMaterialIndex;
layout(location = 7) out float vPlaneDistance;
layout(location = 8) out flat uint vTerrain;
#endif

float HeightAt(ivec2 texel)
{
    return texelFetch(uHeights, texel, 0).r;
}

// Metres across the ground from the camera to a height. From the whole number
// of heights between the two, so it is exact near the camera wherever on the
// map that is, and the same in every patch that shares the vertex.
vec2 AcrossFromEye(Terrain ground, ivec2 texel)
{
    return ground.grid.xy + vec2(texel - ground.eye.xy) * ground.grid.z;
}

#ifdef ASSISI_LIT
// The ground's normal at a height, from the four around it.
vec3 NormalAt(Terrain ground, ivec2 texel)
{
    ivec2 low  = max(texel - 1, ivec2(0));
    ivec2 high = min(texel + 1, ivec2(ground.eye.z));
    vec2  rise = vec2(HeightAt(ivec2(high.x, texel.y)) - HeightAt(ivec2(low.x, texel.y)),
                      HeightAt(ivec2(texel.x, high.y)) - HeightAt(ivec2(texel.x, low.y)));
    vec2  slope = rise * ground.heights.y / (vec2(high - low) * ground.grid.z);
    return normalize(vec3(-slope.x, 1.0, -slope.y));
}
#endif

void main()
{
    TerrainNode node   = terrainNodes[gl_InstanceIndex];
    Terrain     ground = terrains[node.terrain];
    ivec2       index  = ivec2(gl_VertexIndex % int(kPatchVertices), gl_VertexIndex / int(kPatchVertices));
    int         apart  = 1 << node.level;
    ivec2       texel  = node.corner + index * apart;
    // The vertex an odd one slides onto; an even one stays where it is.
    ivec2       onto   = texel - (index & 1) * apart;

#ifdef ASSISI_SHADOW
    float rangeScale = ground.shadow.w;
#else
    float rangeScale = ground.grid.w;
#endif
    // Measured as the walk that chose the patch did: across the ground, and up
    // to one height for all of it.
    vec2  across = AcrossFromEye(ground, texel);
    float side   = float(int(kPatchQuads) * apart) * ground.grid.z;
    float morph  = PatchMorph(length(vec3(across, ground.heights.z)), rangeScale * side);

    float height = HeightAt(texel);
    if (morph > 0.0)
    {
        // At the end of the slide exactly the other vertex, which the coarser
        // patch beside this one draws: a blend that came out a rounding error
        // away would leave a crack.
        vec2  ontoAcross = AcrossFromEye(ground, onto);
        float ontoHeight = HeightAt(onto);
        across = morph < 1.0 ? mix(across, ontoAcross, morph) : ontoAcross;
        height = morph < 1.0 ? mix(height, ontoHeight, morph) : ontoHeight;
    }
    vec3 position = vec3(across.x, ground.heights.x + height * ground.heights.y, across.y);

#ifdef ASSISI_LIT
    vec3 normal = NormalAt(ground, texel);
    if (morph > 0.0)
    {
        normal = normalize(mix(normal, NormalAt(ground, onto), morph));
    }
    vWorldPos      = position;
    vNormal        = normal;
    vTexCoord      = ground.texturing.xy + position.xz * ground.texturing.z;
    vViewZ         = (uFrame.view * vec4(position, 1.0)).z;
    // The textures lie as a map does, their right side east and their top north.
    vTangent       = vec3(1.0, 0.0, 0.0);
    vTangentSign   = 1.0;
    vMaterialIndex = uint(ground.eye.w);
    vPlaneDistance = dot(position, normal);
    vTerrain       = node.terrain;
#endif

#ifdef ASSISI_SHADOW
    gl_Position = pc.lightViewProjection * vec4(position + ground.shadow.xyz, 1.0);
#else
    gl_Position = uFrame.viewProjection * vec4(position, 1.0);
#endif
}
