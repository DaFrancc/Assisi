// How the ground kept near the camera is stored, shared by the shader that
// paints it and the ones that draw it. Mirrors Render::GroundCacheGrid's.

const int   kCacheLevels = 10;
const int   kCacheSize   = 2048;
// Metres a texel of the finest level is across.
const float kCacheFinest = 0.004;

// Bumps are kept as how far east and south a normal leans. Straight up is a
// value each channel's compression can hold exactly: the second has six bits.
const vec2  kLeanMiddle = vec2(128.0, 130.0) / 255.0;
const float kLeanRange  = 125.0 / 255.0;

vec2 StoredLean(vec2 lean)
{
    return lean * kLeanRange + kLeanMiddle;
}

vec2 LeanOf(vec2 stored)
{
    return (stored - kLeanMiddle) / kLeanRange;
}
