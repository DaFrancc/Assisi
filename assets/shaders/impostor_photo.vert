#version 450

// Frames a model for one of its impostor's photos: flat, with no perspective,
// and just large enough for the sphere around it.

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in vec4 inTangent;

layout(location = 0) out vec3  vNormal;
layout(location = 1) out vec2  vTexCoord;
layout(location = 2) out vec3  vTangent;
layout(location = 3) out float vTangentSign;
layout(location = 4) out float vRaised; // how far in front of the model's middle, in radii

layout(push_constant) uniform PushConstants // Render::PhotoConstants
{
    vec4 right;   // the photo's right in the model's space; w = 1 / the radius it shows
    vec4 up;      // w = how much coarser than it would be a texture is read, in copies
    vec4 toward;  // from the model to the camera
    vec3 centre;
    uint material;
} pc;

void main()
{
    vec3 from = (inPosition - pc.centre) * pc.right.w;
    vNormal      = inNormal;
    vTexCoord    = inTexCoord;
    vTangent     = inTangent.xyz;
    vTangentSign = inTangent.w;
    vRaised      = dot(from, pc.toward.xyz);
    gl_Position  = vec4(dot(from, pc.right.xyz), dot(from, pc.up.xyz), 0.5 - 0.5 * vRaised, 1.0);
}
