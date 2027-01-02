// How far the wind moves a vertex from where it is in still air.
// Render::Sway.hpp is the specification and its tests hold it; this transcribes
// it. wind/swing.glsl works out how far the whole copy leans.

// Must match Sway.cpp's constants of the same names.
const float kTrunkSwing     = 0.25;
const float kTrunkAcross    = 0.05;
const float kBranchLean     = 0.4;
const float kBranchSwing    = 0.3;
const float kBranchRise     = 0.6;
const float kBranchFree     = 0.75;
const float kBranchLee      = 0.25;
const float kTrunkWidth     = 0.04;
const float kFlutterSide    = 0.5;
const float kShareSpread    = 0.2;
const vec3  kRipplePerMetre = vec3(0.31, 0.43, 0.37);
const vec2  kPhasePerMetre  = vec2(0.2718281828, 0.3819660113);

const float kSwayTurn = 6.28318530718;

// Mirrors Render::SwayConstants.
struct SwayConstants
{
    // xy = where the trunks' two waves are in their cycles; zw = the branches'.
    vec4 trunkAndBranch;
    // xy = the leaves'; z = what the view's origin adds to a copy's own place in
    // every cycle; w = how far a leaf flutters, as a share of its copy's lean.
    vec4 leafAndPlace;
    // xy = which way the steady wind blows, along x and z.
    vec4 toward;
};

// A swing from -1 to 1 that builds up and dies down: two waves at rates that
// never line up, in shares that depend on @p phase.
float SwayWave(vec2 cycles, float phase)
{
    float share = 0.5 + kShareSpread * sin(kSwayTurn * 3.0 * phase);
    return mix(sin(kSwayTurn * (cycles.x + phase)), sin(kSwayTurn * (cycles.y + 2.0 * phase)), share);
}

// @p swing is the instance's, as Render::PackSwing packs it, and @p wind the
// vertex's Geometry::VertexWind. @p offset is where the vertex is from the
// copy's origin @p foot, as the copy stands.
vec3 SwayOffset(SwayConstants constants, uint swing, uint wind, vec3 foot, vec3 offset)
{
    vec2  leaning = unpackHalf2x16(swing);
    vec4  parts   = unpackUnorm4x8(wind); // bend, branch, leaf, flutter
    float place   = dot(foot.xz, kPhasePerMetre) + constants.leafAndPlace.z;
    vec2  toward  = constants.toward.xy;
    vec2  side    = vec2(-toward.y, toward.x);

    // A trunk is a beam held at its foot that grows thinner upward: it hardly
    // bends low down and most near its top.
    float up    = clamp(offset.y * leaning.y, 0.0, 1.0);
    float trunk = up * up * (0.75 + 0.25 * up * up);
    vec2  level = trunk * (toward * (1.0 + kTrunkSwing * SwayWave(constants.trunkAndBranch.xy, place)) +
                          side * (kTrunkAcross * SwayWave(constants.trunkAndBranch.xy, 2.0 * place)));

    // A branch can only move across its own length: round its trunk, where the
    // wind pushes it, and up and down. Both follow one wave, so its tip goes to
    // and fro along a line. Two waves would take it round in a circle.
    float trunkWidth  = kTrunkWidth / leaning.y;
    vec2  along       = offset.xz / sqrt(dot(offset.xz, offset.xz) + trunkWidth * trunkWidth);
    vec2  around      = vec2(-along.y, along.x);
    float push        = dot(toward, around);
    float branchSwing = kBranchSwing * (kBranchFree + kBranchLee * dot(toward, along)) *
                        SwayWave(constants.trunkAndBranch.zw, place + parts.y);
    level += parts.x * push * (kBranchLean + branchSwing) * around;
    float rise = parts.x * kBranchRise * branchSwing;

    float leafSwing = parts.w * constants.leafAndPlace.w *
                      SwayWave(constants.leafAndPlace.xy, place + parts.z + dot(offset, kRipplePerMetre));
    level += kFlutterSide * leafSwing * side;
    rise  += leafSwing;
    return leaning.x * vec3(level.x, rise, level.y);
}
