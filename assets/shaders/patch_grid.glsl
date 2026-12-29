// The patches a wide surface is drawn with, water or ground: how many quads one
// has, and how far a vertex has slid toward the next coarser level. Must match
// Render/PatchGrid.hpp, which says why the numbers are what they are.

const uint  kPatchQuads      = 32u;
const uint  kPatchVertices   = kPatchQuads + 1u;
const float kPatchRangeScale = 3.75;
const float kPatchMorphStart = 0.9;

// 0 at the patch's own level, 1 wholly the coarser one, for a vertex
// @p distance from the camera in a patch drawn out to @p range.
float PatchMorph(float distance, float range)
{
    return clamp((distance - range * kPatchMorphStart) / (range * (1.0 - kPatchMorphStart)), 0.0, 1.0);
}
