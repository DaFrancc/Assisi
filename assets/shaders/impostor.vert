#version 450
#extension GL_GOOGLE_include_directive : require

// A copy far off, as one flat card turned toward whoever looks at it: the
// camera, or the sun in a shadow map. It shows the photo taken from nearest
// that direction.
//
// Three builds. ASSISI_DEPTH_ONLY is the depth prepass and ASSISI_SHADOW a
// sun shadow map; the plain one is lit by mesh.frag, whose depth has to match
// the prepass's to the bit.
invariant gl_Position;

#include "impostor/views.glsl"

// The card's mesh holds one model's measurements, the same in all four corners
// but for which corner each is (Render::MakeImpostorCard).
layout(location = 0) in vec3 inCorner;  // xy = -1 or 1; z = the radius a photo shows
layout(location = 1) in vec3 inCentre;  // the model's middle
layout(location = 2) in vec2 inAround;  // x = how far the model reaches from the upright line through it
layout(location = 3) in vec4 inExtent;  // xyz = half its box

#ifdef ASSISI_SHADOW
layout(location = 0) out vec2 vPhoto;
layout(location = 1) out flat vec2 vPhotoCell;
#else
layout(location = 0) out vec4 vPhotoAB;
layout(location = 1) out vec2 vPhotoC;
layout(location = 7) out flat vec4 vPhotoCells;
layout(location = 8) out flat vec2 vPhotoShares;
#endif
layout(location = 2) out flat uint vMaterialIndex;
#ifdef ASSISI_SHADOW
layout(location = 3) out flat float vDepthReach;
#elif defined(ASSISI_DEPTH_ONLY)
layout(location = 3) out flat float vFade;
#else
layout(location = 3) out vec3 vCardPos;
layout(location = 4) out flat vec3 vTowardViewer;
layout(location = 5) out flat vec4 vTurn;
layout(location = 6) out float vViewZ;
#endif

// As mesh.vert's and shadow_depth.vert's.
struct InstanceData
{
    mat4 model;
    uint materialIndex;
    float fade;
};

#ifdef ASSISI_SHADOW
layout(std430, binding = 0) readonly buffer Instances { InstanceData instances[]; };
layout(push_constant) uniform PushConstants
{
    mat4 lightViewProjection;
} pc;
#else
layout(std430, binding = 6) readonly buffer Instances { InstanceData instances[]; };
// The start of Render::FrameConstants; the rest is not read here.
layout(binding = 256) uniform FrameConstants
{
    mat4  viewProjection;
    mat4  view;
    uvec4 gridDim;
    vec4  screenSizeNearFar;
    uvec4 lightCounts;
    vec4  cameraPosition;
} uFrame;
#endif

// How steeply a model is looked down on, as the sine of the angle, before it is
// taken for something lying flat rather than standing.
const float kSteep = 0.7;

// A rotation's quaternion, from its largest part, so nothing is divided by a
// number near zero.
vec4 QuaternionOf(mat3 m)
{
    vec4 squared = max(1.0 + vec4(m[0][0] - m[1][1] - m[2][2], m[1][1] - m[0][0] - m[2][2],
                                  m[2][2] - m[0][0] - m[1][1], m[0][0] + m[1][1] + m[2][2]), 0.0);
    vec3 turning = vec3(m[1][2] - m[2][1], m[2][0] - m[0][2], m[0][1] - m[1][0]);
    vec3 shared_ = vec3(m[1][2] + m[2][1], m[2][0] + m[0][2], m[0][1] + m[1][0]);
    vec4 q;
    if (squared.w >= 1.0)
    {
        q = vec4(turning, squared.w);
    }
    else if (squared.x >= max(squared.y, squared.z))
    {
        q = vec4(squared.x, shared_.z, shared_.y, turning.x);
    }
    else if (squared.y >= squared.z)
    {
        q = vec4(shared_.z, squared.y, shared_.x, turning.y);
    }
    else
    {
        q = vec4(shared_.y, shared_.x, squared.z, turning.z);
    }
    return normalize(q);
}

// Where point @p on of the model is in the photo at @p cell, 0 to 1 across it.
vec2 InPhoto(vec3 on, vec2 cell)
{
    ViewFrame taken = FrameToward(ViewDirection(cell));
    return vec2(dot(on, taken.right), -dot(on, taken.up)) / inCorner.z * 0.5 + 0.5;
}

void main()
{
    InstanceData copy = instances[gl_InstanceIndex];
    float size   = length(copy.model[0].xyz);
    mat3  turn   = mat3(copy.model) / size;
    vec3  middle = (copy.model * vec4(inCentre, 1.0)).xyz;
#ifdef ASSISI_SHADOW
    // The row that makes depth, which grows away from the light.
    vec3 deeper = vec3(pc.lightViewProjection[0][2], pc.lightViewProjection[1][2], pc.lightViewProjection[2][2]);
    vec3 toward = -normalize(deeper);
#else
    vec3 toward = normalize(uFrame.cameraPosition.xyz - middle);
#endif

    // From here on in the model's own space. From below, it is seen as from its
    // horizon.
    vec3 seen = transpose(turn) * toward;
    seen = normalize(vec3(seen.x, max(seen.y, 0.0), seen.z));
    ViewFrame card = FrameToward(seen);

    // As much of the photo as the model can reach: its box and the upright
    // cylinder around it, whichever is narrower from here.
    vec3  extent = inExtent.xyz;
    float across = min(dot(abs(card.right), extent), inAround.x);
    float lying  = min(dot(abs(card.up.xz), extent.xz), length(card.up.xz) * inAround.x);
    vec2  reach  = min(vec2(across, lying + abs(card.up.y) * extent.y), vec2(inCorner.z));
    vec3  point  = card.right * (inCorner.x * reach.x) + card.up * (inCorner.y * reach.y);

    // A photo was taken from a little to the side, so the card's point is carried along
    // the line of sight onto the upright plane through the model's middle, and
    // found in the photo from there. A trunk is in that plane, and its foot stays
    // on the ground whichever photo shows it.
    vec3 facing = normalize(vec3(seen.x, max(seen.y - kSteep, 0.0) / (1.0 - kSteep), seen.z));
    vec3 on = point - seen * (dot(point, facing) / dot(seen, facing));
    vec2 among = clamp(ViewToward(seen), 0.0, kLastView);
#ifdef ASSISI_SHADOW
    vPhotoCell = floor(among + 0.5);
    vPhoto     = InPhoto(on, vPhotoCell);
#else
    PhotoMix photos = PhotosAround(among);
    vPhotoAB     = vec4(InPhoto(on, photos.first), InPhoto(on, photos.low + vec2(1.0, 0.0)));
    vPhotoC      = InPhoto(on, photos.low + vec2(0.0, 1.0));
    vPhotoCells  = vec4(photos.first, photos.low);
    vPhotoShares = photos.shares.xy;
#endif

    vMaterialIndex = copy.materialIndex;
    vec4 world = copy.model * vec4(inCentre + point, 1.0);
#ifdef ASSISI_SHADOW
    vDepthReach = length(deeper) * inCorner.z * size;
    gl_Position = pc.lightViewProjection * world;
#else
#ifdef ASSISI_DEPTH_ONLY
    vFade         = copy.fade;
#else
    vCardPos      = world.xyz;
    vTowardViewer = toward * (inCorner.z * size);
    vTurn         = QuaternionOf(turn);
    vViewZ        = (uFrame.view * world).z;
#endif
    gl_Position = uFrame.viewProjection * world;
#endif
}
