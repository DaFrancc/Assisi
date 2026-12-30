// How a copy that is between two detail levels is drawn as both: a pattern of
// dots gives each pixel to one of them.

#include "mesh/noise.glsl"

// Whether @p fade leaves this pixel to the copy's other level. A copy that is
// not fading has 0 and keeps every pixel. The finer level has its share of the
// pixels, and the coarser the same number negated: it keeps exactly those the
// finer leaves, so none is drawn by both and none by neither.
bool FadedOut(float fade)
{
    float place = InterleavedGradientNoise(gl_FragCoord.xy);
    return fade > 0.0 ? place >= fade : place < -fade;
}
