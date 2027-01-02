// How far one copy of a model leans in the wind where it stands, for the
// shaders that decide what to draw. Render::Sway.hpp is the specification and
// its tests hold it; this transcribes it. wind/sway.glsl moves the vertices.
//
// Uses wind/gusts.glsl.

// Must match Sway.cpp's kLeanPerSpeed, kMaxLean and kFullShare.
const float kLeanPerSpeed = 0.005;
const float kMaxLean      = 0.14;
const float kFullShare    = 0.7;

// 1 near the view's origin, easing to 0 at @p radius.
float SwayNearness(float distance, float radius)
{
    if (distance >= radius)
        return 0.0;
    float past = clamp((distance / radius - kFullShare) / (1.0 - kFullShare), 0.0, 1.0);
    return 1.0 - past * past * (3.0 - 2.0 * past);
}

// x = how far the wind carries the top of a copy whose origin is @p foot from
// the view's origin and which stands @p height metres above it; y = one over
// that height. Zero for one that stands still.
vec2 SwingAt(GustConstants gusts, float radius, vec3 foot, vec2 heightAndAmount)
{
    float nearness = SwayNearness(length(foot), radius);
    if (!(nearness > 0.0) || !(heightAndAmount.x > 0.0) || !(heightAndAmount.y > 0.0))
        return vec2(0.0);
    float speed = GustSpeedNear(gusts, foot.xz);
    return vec2(min(speed * kLeanPerSpeed, kMaxLean) * heightAndAmount.x * heightAndAmount.y * nearness,
                1.0 / heightAndAmount.x);
}

// As Render::PackSwing.
uint PackSwing(vec2 swing)
{
    return swing.x > 0.0 ? packHalf2x16(swing) : 0u;
}
