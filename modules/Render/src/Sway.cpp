/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/Sway.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace Assisi::Render
{
namespace
{

/// How far a top leans for each metre per second of wind, as a share of the
/// copy's height: in a breeze of 5 m/s a 20 m tree's top moves 50 cm.
constexpr float kLeanPerSpeed = 0.005f;
/// It leans no farther than this share of its height, however hard it blows.
constexpr float kMaxLean = 0.14f;
/// Copies nearer than this share of the radius move in full.
constexpr float kFullShare = 0.7f;

/// How far a trunk swings about its lean, and how far to the side, as shares of it.
constexpr float kTrunkSwing = 0.25f;
constexpr float kTrunkAcross = 0.05f;
/// How far the wind pushes the tip of a branch that stands across it past its
/// trunk, and how far that tip swings, as shares of the lean.
constexpr float kBranchLean = 0.4f;
constexpr float kBranchSwing = 0.3f;
/// How far a branch swings up and down for each metre a branch across the wind
/// swings sideways.
constexpr float kBranchRise = 0.6f;
/// A branch in its tree's lee swings in full, and one the wind presses against
/// the trunk by half.
constexpr float kBranchFree = 0.75f;
constexpr float kBranchLee = 0.25f;
/// Nearer the trunk's middle than this share of the height, a branch's own
/// direction fades out.
constexpr float kTrunkWidth = 0.04f;
/// How far a leaf's free edge flutters, as a share of the lean, in a wind up to
/// kFlutterFullSpeed. It flutters no farther in a stronger one.
constexpr float kFlutter = 0.15f;
constexpr float kFlutterFullSpeed = 4.0f;
/// How far to the side a leaf moves for each metre up and down.
constexpr float kFlutterSide = 0.5f;
/// How many cycles apart two parts of one clump of leaves are for each metre
/// between them, so that it ripples and does not shake as one piece.
constexpr glm::vec3 kRipplePerMetre(0.31f, 0.43f, 0.37f);

/// How often the two waves of a trunk, a branch and a leaf come round, a second.
constexpr glm::dvec2 kTrunkRates(0.27, 0.41);
constexpr glm::dvec2 kBranchRates(0.83, 1.27);
constexpr glm::dvec2 kLeafRates(3.1, 4.7);
/// How far the two waves' shares go from a half each.
constexpr float kShareSpread = 0.2f;

/// How far into its cycle a copy is for each metre along x and z. Neighbours a
/// few metres apart land far apart in it, and the same place always lands on
/// the same spot.
constexpr glm::dvec2 kPhasePerMetre(0.2718281828, 0.3819660113);

/// What a VertexWind's bytes are out of.
constexpr float kWindByte = 255.0f;

float SinTurn(float cycles)
{
    return std::sin(2.0f * std::numbers::pi_v<float> * cycles);
}

/// A swing from -1 to 1 that builds up and dies down, as a plant's does: two
/// waves at rates that never line up, in shares that depend on @p phase, so
/// parts with other phases also seem to swing at other rates. Every multiple of
/// @p phase is whole, because what the view's origin adds to it has wrapped.
float SwayWave(glm::vec2 cycles, float phase)
{
    const float share = 0.5f + kShareSpread * SinTurn(3.0f * phase);
    return glm::mix(SinTurn(cycles.x + phase), SinTurn(cycles.y + 2.0f * phase), share);
}

/// 1 near the view's origin, easing to 0 at @p radius.
float Nearness(float distance, float radius)
{
    if (distance >= radius)
    {
        return 0.0f;
    }
    const float past = std::clamp((distance / radius - kFullShare) / (1.0f - kFullShare), 0.0f, 1.0f);
    return 1.0f - past * past * (3.0f - 2.0f * past);
}

} // namespace

SwaySettings Sanitized(SwaySettings settings)
{
    settings.radius =
        std::isfinite(settings.radius) ? std::clamp(settings.radius, 0.0f, kMaxSwayRadius) : SwaySettings{}.radius;
    return settings;
}

SwayView MakeSwayView(const Gusts &gusts, const SwaySettings &settings, glm::dvec3 origin, double seconds)
{
    const glm::dvec2 trunk = glm::fract(seconds * kTrunkRates);
    const glm::dvec2 branch = glm::fract(seconds * kBranchRates);
    const glm::dvec2 leaf = glm::fract(seconds * kLeafRates);
    const double place = glm::fract(glm::dot(glm::dvec2(origin.x, origin.z), kPhasePerMetre));
    const float flutter = kFlutter * std::min(1.0f, kFlutterFullSpeed / std::max(gusts.speed, kFlutterFullSpeed));
    return SwayView{.gusts = MakeGustConstants(gusts, origin, seconds),
                    .constants = {.trunkAndBranch = glm::vec4(glm::dvec4(trunk, branch)),
                                  .leafAndPlace = glm::vec4(glm::vec3(glm::dvec3(leaf, place)), flutter),
                                  .toward = glm::vec4(gusts.toward, 0.0f, 0.0f)},
                    .radius = gusts.speed > 0.0f ? settings.radius : 0.0f};
}

Swing SwingAt(const SwayView &view, glm::vec3 foot, float height, float amount)
{
    const float nearness = Nearness(glm::length(foot), view.radius);
    if (!(nearness > 0.0f) || !(height > 0.0f) || !(amount > 0.0f))
    {
        return Swing{};
    }
    const float speed = GustSpeedNear(view.gusts, glm::vec2(foot.x, foot.z));
    return Swing{.lean = std::min(speed * kLeanPerSpeed, kMaxLean) * height * amount * nearness,
                 .perHeight = 1.0f / height};
}

glm::vec3 SwayOffset(const SwayConstants &constants, const Swing &swing, Geometry::VertexWind wind, glm::vec3 foot,
                     glm::vec3 offset)
{
    const float bend = static_cast<float>(wind.Bend) / kWindByte;
    const float flutter = static_cast<float>(wind.Flutter) / kWindByte;
    const float place = glm::dot(glm::vec2(foot.x, foot.z), glm::vec2(kPhasePerMetre)) + constants.leafAndPlace.z;
    const glm::vec2 toward(constants.toward);
    const glm::vec2 side(-toward.y, toward.x);

    // A trunk is a beam held at its foot that grows thinner upward: it hardly
    // bends low down and most near its top.
    const float up = std::clamp(offset.y * swing.perHeight, 0.0f, 1.0f);
    const float trunk = up * up * (0.75f + 0.25f * up * up);
    const glm::vec2 trunkCycles(constants.trunkAndBranch);
    glm::vec2 level = trunk * (toward * (1.0f + kTrunkSwing * SwayWave(trunkCycles, place)) +
                               side * (kTrunkAcross * SwayWave(trunkCycles, 2.0f * place)));

    // A branch can only move across its own length: round its trunk, where the
    // wind pushes it, and up and down. Both follow one wave, so its tip goes to
    // and fro along a line. Two waves would take it round in a circle.
    const glm::vec2 out(offset.x, offset.z);
    const float trunkWidth = kTrunkWidth / swing.perHeight;
    const glm::vec2 along = out / std::sqrt(glm::dot(out, out) + trunkWidth * trunkWidth);
    const glm::vec2 around(-along.y, along.x);
    const float push = glm::dot(toward, around);
    const float branchSwing = kBranchSwing * (kBranchFree + kBranchLee * glm::dot(toward, along)) *
                              SwayWave(glm::vec2(constants.trunkAndBranch.z, constants.trunkAndBranch.w),
                                       place + static_cast<float>(wind.Branch) / kWindByte);
    level += bend * push * (kBranchLean + branchSwing) * around;
    float rise = bend * kBranchRise * branchSwing;

    const float leafSwing =
        flutter * constants.leafAndPlace.w *
        SwayWave(glm::vec2(constants.leafAndPlace),
                 place + static_cast<float>(wind.Leaf) / kWindByte + glm::dot(offset, kRipplePerMetre));
    level += kFlutterSide * leafSwing * side;
    rise += leafSwing;
    return swing.lean * glm::vec3(level.x, rise, level.y);
}

float SwayReach(const Swing &swing)
{
    // Everything above at its largest, added up as if it all pulled one way.
    constexpr float kFarthest = 1.0f + kTrunkSwing + kTrunkAcross + kBranchLean + kBranchSwing * (1.0f + kBranchRise) +
                                kFlutter * (1.0f + kFlutterSide);
    return swing.lean * kFarthest;
}

float MaxSwayReach(float height, float amount)
{
    return SwayReach(Swing{.lean = kMaxLean * std::max(height, 0.0f) * std::max(amount, 0.0f)});
}

uint32_t PackSwing(const Swing &swing)
{
    return swing.lean > 0.0f ? glm::packHalf2x16(glm::vec2(swing.lean, swing.perHeight)) : 0u;
}

Swing UnpackSwing(uint32_t packed)
{
    const glm::vec2 halves = glm::unpackHalf2x16(packed);
    return Swing{.lean = halves.x, .perHeight = halves.y};
}

} // namespace Assisi::Render
