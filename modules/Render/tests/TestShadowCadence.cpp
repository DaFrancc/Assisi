/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestShadowCadence.cpp
/// @brief The stale-cascade cases, written down.
///
/// A cascade kept when it should have been redrawn is a wrong image with no
/// visual tell — a shadow that quietly stopped following its object. Every test
/// here is one way that can happen: the camera walks, the sun turns, a caster
/// moves in, a caster moves out. The decision is device-free precisely so these
/// can be asserted rather than looked for on screen.

#include <doctest/doctest.h>

#include <Assisi/Render/ShadowCadence.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

using namespace Assisi::Render;
using Assisi::Geometry::BoundingSphere;

namespace
{
constexpr std::uint32_t kResolution = 2048;

/// One cascade of @p radius centred at @p center, as the real fit builds it for
/// a sun straight down: a box padded by @p padding of the radius on every side, deeper
/// than it is wide toward the sun, and a texel of that box divided by the map's width.
ShadowCascade CascadeOf(float radius, const glm::vec3 &center, float splitNear, float splitFar,
                        float padding = kCascadePadding)
{
    const float extent = radius * (1.f + padding);
    const float depthRange = 2.f * extent * kSunDepthPerWidth;
    const glm::vec3 eye = center + glm::vec3(0.f, depthRange - extent, 0.f);
    const glm::mat4 view = glm::lookAt(eye, center, glm::vec3(0.f, 0.f, 1.f));
    const glm::mat4 projection = glm::ortho(-extent, extent, -extent, extent, 0.f, depthRange);
    return ShadowCascade{.viewProjection = projection * view,
                         .center = center,
                         .radius = radius,
                         .extent = extent,
                         .splitNearView = splitNear,
                         .splitFarView = splitFar,
                         .worldUnitsPerTexel = 2.f * extent / static_cast<float>(kResolution),
                         .depthRange = depthRange};
}

/// A fit of @p count cascades, each twice the radius of the one before it and
/// all centred on the origin — the shape the real fit produces for a camera
/// looking down a logarithmic split scheme.
CascadeFit FitOf(std::uint32_t count, const glm::vec3 &center = glm::vec3(0.f))
{
    CascadeFit fit;
    fit.count = count;
    float radius = 4.f;
    float near = 0.1f;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const float far = near + radius;
        fit.cascades[i] = CascadeOf(radius, center, near, far);
        near = far;
        radius *= 2.f;
    }
    return fit;
}

SunShadowCadenceFrame FrameAt(std::uint32_t index, std::span<const ShadowMover> dynamic = {},
                              const glm::vec3 &lightDirection = glm::vec3(0.f, -1.f, 0.f))
{
    SunShadowCadenceFrame frame;
    frame.frameIndex = index;
    frame.lightDirection = lightDirection;
    frame.dynamic = dynamic;
    return frame;
}

/// A frame in which @p changed changed sides and nothing is moving.
SunShadowCadenceFrame ChangedAt(std::uint32_t index, std::span<const ShadowMover> changed)
{
    SunShadowCadenceFrame frame = FrameAt(index);
    frame.invalidations = changed;
    return frame;
}

ShadowMover CasterAt(std::uint64_t id, const glm::vec3 &position, float radius = 0.5f)
{
    return ShadowMover{id, BoundingSphere{position, radius}};
}

/// The sun rotated @p radians about the world X axis, from straight down.
glm::vec3 SunTiltedBy(float radians)
{
    return glm::vec3(0.f, -std::cos(radians), std::sin(radians));
}

/// How far an overhead sun turns while a shadow moves by @p step.
float TurnOver(float step)
{
    return step / kShadowStepCasterHeight;
}

/// How often one map of @p radius is drawn again while the sun, @p height radians
/// above the horizon to begin with, sinks by @p perFrame a frame for @p frames.
std::uint32_t RedrawsAt(float height, float radius, float perFrame, std::uint32_t frames)
{
    constexpr float kOverhead = 1.57079633f;
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    CascadeFit fit;
    fit.count = 1;
    fit.cascades[0] = CascadeOf(radius, glm::vec3(0.f), 0.1f, radius);
    std::uint32_t redraws = 0;
    for (std::uint32_t frame = 0; frame <= frames; ++frame)
    {
        const float tilt = kOverhead - height + perFrame * static_cast<float>(frame);
        cadence.Plan(FrameAt(frame + 1, {}, SunTiltedBy(tilt)), fit, plan);
        redraws += frame > 0 ? plan.redrawCount : 0u;
    }
    return redraws;
}
} // namespace

TEST_CASE("SunShadowCadence: a still scene draws every cascade once and then nothing")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit fit = FitOf(4);

    cadence.Plan(FrameAt(1), fit, plan);
    CHECK(plan.redrawCount == 4);
    CHECK(cadence.Stats().kept == 0);

    for (std::uint32_t frame = 2; frame < 10; ++frame)
    {
        cadence.Plan(FrameAt(frame), fit, plan);
        CHECK(plan.redrawCount == 0);
        CHECK(cadence.Stats().kept == 4);
    }
    // Ages count from the frame the depth was drawn, which is what a panel
    // showing a cascade that has been paying nothing reads.
    CHECK(plan.ageFrames[0] == 8);
}

TEST_CASE("SunShadowCadence: switched off, every cascade draws every frame")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit fit = FitOf(4);

    SunShadowCadenceFrame frame = FrameAt(1);
    frame.settings.enabled = false;
    for (std::uint32_t index = 1; index < 5; ++index)
    {
        frame.frameIndex = index;
        cadence.Plan(frame, fit, plan);
        CHECK(plan.redrawCount == 4);
        CHECK(cadence.Stats().kept == 0);
        CHECK(plan.ageFrames[3] == 0);
    }
}

TEST_CASE("SunShadowCadence: a kept cascade publishes the fit its depth was drawn at")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit drawn = FitOf(1);
    cadence.Plan(FrameAt(1), drawn, plan);

    // A centre a tenth of a texel away — inside the tolerance, so the slice is
    // kept. What the shader must be handed is the matrix the depth in that slice
    // was rasterized with, not this frame's: sampling held depth with a newer
    // matrix slides every shadow by the difference.
    const float texel = drawn.cascades[0].worldUnitsPerTexel;
    const CascadeFit candidate = FitOf(1, glm::vec3(texel * 0.1f, 0.f, 0.f));
    cadence.Plan(FrameAt(2), candidate, plan);

    REQUIRE(plan.redrawCount == 0);
    CHECK(plan.fit.cascades[0].center == drawn.cascades[0].center);
    CHECK(plan.fit.cascades[0].center != candidate.cascades[0].center);
    CHECK(plan.fit.count == 1);
}

TEST_CASE("SunShadowCadence: a redrawn cascade publishes this frame's fit")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    cadence.Plan(FrameAt(1), FitOf(1), plan);

    const CascadeFit candidate = FitOf(1, glm::vec3(100.f, 0.f, 0.f));
    cadence.Plan(FrameAt(2), candidate, plan);

    REQUIRE(plan.redrawCount == 1);
    CHECK(plan.fit.cascades[0].center == candidate.cascades[0].center);
}

TEST_CASE("SunShadowCadence: a cascade is kept until its slice leaves the padded map")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit drawn = FitOf(3);
    cadence.Plan(FrameAt(1), drawn, plan);
    REQUIRE(plan.redrawCount == 3);

    // Inside the nearest cascade's margin: every map still covers its slice, so
    // nothing is redrawn however many texels the camera crossed.
    const float margin0 = drawn.cascades[0].radius * kCascadePadding;
    CascadeFit candidate = FitOf(3, glm::vec3(margin0 * 0.5f, 0.f, 0.f));
    cadence.Plan(FrameAt(2), candidate, plan);
    CHECK(plan.redrawCount == 0);

    // Past the nearest margin and inside the next one, which is twice as wide:
    // the nearest cascade alone is redrawn, which is the whole of what
    // "per-cascade cadence" means here, and it comes from the fit.
    candidate = FitOf(3, glm::vec3(margin0 * 1.5f, 0.f, 0.f));
    cadence.Plan(FrameAt(3), candidate, plan);
    REQUIRE(plan.redrawCount == 1);
    CHECK(plan.redraw[0] == 0);
    CHECK(cadence.Stats().kept == 2);
}

TEST_CASE("SunShadowCadence: a slice that leaves its map along the light redraws it")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit drawn = FitOf(1);
    cadence.Plan(FrameAt(1), drawn, plan);

    // Straight down the light, which leaves the box's depth range rather than
    // its footprint: a map that no longer spans the slice's depth would miss
    // what stands below it.
    const float margin = drawn.cascades[0].radius * kCascadePadding;
    cadence.Plan(FrameAt(2), FitOf(1, glm::vec3(0.f, margin * -1.5f, 0.f)), plan);
    REQUIRE(plan.redrawCount == 1);
    REQUIRE(plan.IsScrolled(0));
    CHECK(plan.scrolls[0].texels == glm::ivec2(0));
    CHECK(plan.scrolls[0].depth > 0.f);
}

TEST_CASE("SunShadowCadence: a map the camera walked out of slides over")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit drawn = FitOf(3);
    cadence.Plan(FrameAt(1), drawn, plan);
    CHECK(plan.scrolledMask == 0u); // nothing to slide yet

    const float margin = drawn.cascades[0].radius * kCascadePadding;
    const CascadeFit moved = FitOf(3, glm::vec3(margin * 1.5f, 0.f, 0.f));
    cadence.Plan(FrameAt(2), moved, plan);
    REQUIRE(plan.redrawCount == 1);
    CHECK(plan.redraw[0] == 0);
    CHECK(plan.scrolledMask == 0x1u);
    CHECK(cadence.Stats().scrolled == 1);
    CHECK(plan.scrolls[0].texels != glm::ivec2(0));
    CHECK(plan.fit.partialMask == 0u);
    CHECK(plan.ageFrames[0] == 0);
    // Where the camera is, to within the texel it has to land on.
    CHECK(glm::distance(plan.fit.cascades[0].center, moved.cascades[0].center) < drawn.cascades[0].worldUnitsPerTexel);

    // Off to somewhere the map holds nothing of.
    cadence.Plan(FrameAt(3), FitOf(3, glm::vec3(100.f, 0.f, 0.f)), plan);
    REQUIRE(plan.redrawCount == 1);
    CHECK(plan.redraw[0] == 2);
    CHECK(plan.scrolledMask == 0u);
}

TEST_CASE("SunShadowCadence: a map with something wrong in it is drawn whole, not slid over")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit drawn = FitOf(1);
    const float margin = drawn.cascades[0].radius * kCascadePadding;
    const CascadeFit moved = FitOf(1, glm::vec3(margin * 1.5f, 0.f, 0.f));

    SUBCASE("a caster joined or left it")
    {
        cadence.Plan(FrameAt(1), drawn, plan);
        const std::vector<ShadowMover> changed{CasterAt(1, glm::vec3(0.f))};
        SunShadowCadenceFrame frame = ChangedAt(2, changed);
        cadence.Plan(frame, moved, plan);
        CHECK(cadence.Stats().dirtiedByMotion == 1);
    }
    SUBCASE("the sun has turned further than a shadow may step")
    {
        cadence.Plan(FrameAt(1), drawn, plan);
        cadence.Plan(FrameAt(2, {}, SunTiltedBy(TurnOver(SunShadowCadenceSettings{}.shadowStep) * 1.2f)), moved, plan);
    }
    SUBCASE("it covers other distances now")
    {
        cadence.Plan(FrameAt(1), drawn, plan);
        CascadeFit other = moved;
        other.cascades[0].splitFarView += 1.f;
        cadence.Plan(FrameAt(2), other, plan);
    }
    SUBCASE("keeping is switched off")
    {
        cadence.Plan(FrameAt(1), drawn, plan);
        SunShadowCadenceFrame frame = FrameAt(2);
        frame.settings.enabled = false;
        cadence.Plan(frame, moved, plan);
    }
    CHECK(plan.redrawCount == 1);
    CHECK(plan.scrolledMask == 0u);
    CHECK(plan.fit.cascades[0].center == moved.cascades[0].center);
}

TEST_CASE("SunShadowCadence: sliding a map over does not restart the sun's step")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit drawn = FitOf(1);
    cadence.Plan(FrameAt(1), drawn, plan);

    // Half of what is allowed, and the camera leaves the map.
    const float allowed = TurnOver(SunShadowCadenceSettings{}.shadowStep);
    const float margin = drawn.cascades[0].radius * kCascadePadding;
    const CascadeFit moved = FitOf(1, glm::vec3(margin * 1.5f, 0.f, 0.f));
    cadence.Plan(FrameAt(2, {}, SunTiltedBy(allowed * 0.6f)), moved, plan);
    REQUIRE(plan.scrolledMask == 0x1u);

    // As much again. What was kept from the first frame is out by all of it.
    cadence.Plan(FrameAt(3, {}, SunTiltedBy(allowed * 1.2f)), moved, plan);
    CHECK(plan.redrawCount == 1);
    CHECK(plan.scrolledMask == 0u);
}

TEST_CASE("SunShadowCadence: cascades the sun has moved a step for take turns")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit fit = FitOf(4);
    cadence.Plan(FrameAt(1), fit, plan);

    // All of these are fine enough to show a step, so all are due after the same one.
    const float threshold = TurnOver(SunShadowCadenceSettings{}.shadowStep);

    cadence.Plan(FrameAt(2, {}, SunTiltedBy(threshold * 0.5f)), fit, plan);
    CHECK(plan.redrawCount == 0);

    // All four are due, and are drawn over the next four frames instead of in one.
    std::uint32_t drawn = 0;
    for (std::uint32_t frame = 3; frame < 7; ++frame)
    {
        cadence.Plan(FrameAt(frame, {}, SunTiltedBy(threshold * 1.5f)), fit, plan);
        REQUIRE(plan.redrawCount == 1);
        CHECK(cadence.Stats().waiting == 6 - frame);
        drawn |= 1u << plan.redraw[0];
    }
    CHECK(drawn == 0xFu);
    cadence.Plan(FrameAt(7, {}, SunTiltedBy(threshold * 1.5f)), fit, plan);
    CHECK(plan.redrawCount == 0);
}

TEST_CASE("SunShadowCadence: under a real day's sun a map is kept for many seconds")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit fit = FitOf(4);

    // A 24-hour cycle at 60 fps. An overhead sun takes about a thousand frames to
    // move a shadow one step, and turns so little in one that a dot-product angle
    // would measure it as no rotation at all and hold for ever.
    constexpr float kPerFrame = 1.2e-6f;
    std::uint32_t firstRedraw = 0;
    for (std::uint32_t frameIndex = 1; frameIndex <= 1500; ++frameIndex)
    {
        cadence.Plan(FrameAt(frameIndex, {}, SunTiltedBy(kPerFrame * static_cast<float>(frameIndex))), fit, plan);
        if (frameIndex > 1 && plan.redrawCount > 0 && firstRedraw == 0)
        {
            firstRedraw = frameIndex;
        }
    }
    CHECK(firstRedraw > 900);
    CHECK(firstRedraw < 1200);
}

TEST_CASE("SunShadowCadence: a six-second day redraws every cascade every frame")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit fit = FitOf(4);

    // The sun crosses more than its own width a frame, so no map is worth waiting with.
    constexpr float kPerFrame = 0.017f;
    for (std::uint32_t frameIndex = 1; frameIndex <= 10; ++frameIndex)
    {
        cadence.Plan(FrameAt(frameIndex, {}, SunTiltedBy(kPerFrame * static_cast<float>(frameIndex))), fit, plan);
        CHECK(plan.redrawCount == 4);
    }
}

TEST_CASE("SunShadowCadence: a longer step keeps a map a shorter one redraws")
{
    const float rotation = TurnOver(0.03f);
    const CascadeFit fit = FitOf(2);

    SunShadowCadence tight;
    SunShadowCadencePlan plan;
    SunShadowCadenceFrame frame = FrameAt(1);
    frame.settings.shadowStep = 0.02f;
    tight.Plan(frame, fit, plan);
    frame = FrameAt(2, {}, SunTiltedBy(rotation));
    frame.settings.shadowStep = 0.02f;
    tight.Plan(frame, fit, plan);
    CHECK(plan.redrawCount == 1);
    CHECK(tight.Stats().waiting == 1);

    SunShadowCadence loose;
    frame = FrameAt(1);
    frame.settings.shadowStep = 0.1f;
    loose.Plan(frame, fit, plan);
    frame = FrameAt(2, {}, SunTiltedBy(rotation));
    frame.settings.shadowStep = 0.1f;
    loose.Plan(frame, fit, plan);
    CHECK(plan.redrawCount == 0);
}

TEST_CASE("SunShadowCadence: a low sun has maps drawn as often as its shadows move")
{
    constexpr float kHigh = 1.57079633f;
    constexpr float kLow = 0.34906585f; // 20 degrees, where a shadow moves 8.5 times as far
    constexpr float kPerFrame = 2.5e-5f;
    const std::uint32_t high = RedrawsAt(kHigh, 4.f, kPerFrame, 1000);
    const std::uint32_t low = RedrawsAt(kLow, 4.f, kPerFrame, 1000);
    CHECK(high >= 18);
    CHECK(high <= 21);
    // It sinks while this runs, so it ends up a little over that.
    CHECK(low > high * 8);
    CHECK(low < high * 12);

    // On the horizon it is still not every frame.
    CHECK(RedrawsAt(0.01f, 4.f, 1e-6f, 1000) < 150);
}

TEST_CASE("SunShadowCadence: a map too coarse to show a step waits for half a texel")
{
    constexpr float kHigh = 1.57079633f;
    constexpr float kPerFrame = 2.5e-5f;
    const std::uint32_t fine = RedrawsAt(kHigh, 4.f, kPerFrame, 1000);
    // Texels 6.4 cm wide, so 3.2 cm at a time instead of 2.5.
    const std::uint32_t coarse = RedrawsAt(kHigh, 60.f, kPerFrame, 1000);
    CHECK(coarse < fine);
    CHECK(coarse >= 14);
    // Texels half a metre wide, which would hide a turn a far hill's shadow does not.
    CHECK(RedrawsAt(kHigh, 500.f, kPerFrame, 1000) >= 12);
}

TEST_CASE("SunShadowCadence: the farthest cascade is not drawn ahead of its turn because the sun moved")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit fit = FitOf(3);
    cadence.Plan(FrameAt(1), fit, plan);
    const float turn = TurnOver(SunShadowCadenceSettings{}.shadowStep) * 1.2f;

    // Due every time, as at sunset, all three get the same number of turns.
    std::array<std::uint32_t, 3> draws{};
    for (std::uint32_t frame = 1; frame <= 9; ++frame)
    {
        cadence.Plan(FrameAt(frame + 1, {}, SunTiltedBy(turn * static_cast<float>(frame))), fit, plan);
        REQUIRE(plan.redrawCount == 1);
        ++draws[plan.redraw[0]];
    }
    CHECK(draws[0] == 3);
    CHECK(draws[1] == 3);
    CHECK(draws[2] == 3);

    // Once the camera has left it as well there is nothing to stand in for it.
    const CascadeFit away = FitOf(3, glm::vec3(8.f, 0.f, 0.f));
    cadence.Plan(FrameAt(20, {}, SunTiltedBy(turn * 11.f)), away, plan);
    CHECK(plan.IsRedrawn(2));
}

TEST_CASE("SunShadowCadence: a changed split redraws however little the sun moved")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    cadence.Plan(FrameAt(1), FitOf(2), plan);

    // The camera's far plane or the shadow distance moved, so the slice this
    // cascade covers is a different slice. Nothing about the depth it holds
    // describes it any more, and no tolerance applies to that.
    CascadeFit candidate = FitOf(2);
    candidate.cascades[1].splitFarView += 1.f;
    cadence.Plan(FrameAt(2), candidate, plan);

    REQUIRE(plan.redrawCount == 1);
    CHECK(plan.redraw[0] == 1);
}

TEST_CASE("SunShadowCadence: a moving caster leaves the still layers alone")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit fit = FitOf(3);
    cadence.Plan(FrameAt(1), fit, plan);

    // Well inside cascade 0, and the wider cascades are centred on the same
    // point, so it is drawn over all three — and into no still layer, which it
    // is not part of.
    const ShadowMover moving[] = {CasterAt(7, glm::vec3(1.f, 0.f, 0.f))};
    cadence.Plan(FrameAt(2, moving), fit, plan);
    CHECK(plan.redrawCount == 0);
    CHECK(plan.movingRedrawCount == 3);
}

TEST_CASE("SunShadowCadence: movers are drawn again only when they change")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit fit = FitOf(1);
    cadence.Plan(FrameAt(1), fit, plan);

    const ShadowMover here[] = {CasterAt(7, glm::vec3(1.f, 0.f, 0.f))};
    cadence.Plan(FrameAt(2, here), fit, plan);
    REQUIRE(plan.movingRedrawCount == 1);

    // A frame in which nothing moved: where the slice already has it.
    cadence.Plan(FrameAt(3, here), fit, plan);
    CHECK(plan.movingRedrawCount == 0);
    CHECK(cadence.Stats().movingKept == 1);

    const ShadowMover there[] = {CasterAt(7, glm::vec3(1.01f, 0.f, 0.f))};
    cadence.Plan(FrameAt(4, there), fit, plan);
    CHECK(plan.movingRedrawCount == 1);

    // It left: its texels still hold its depth, and have to be put back once.
    cadence.Plan(FrameAt(5), fit, plan);
    CHECK(plan.movingRedrawCount == 1);
    cadence.Plan(FrameAt(6), fit, plan);
    CHECK(plan.movingRedrawCount == 0);
}

TEST_CASE("SunShadowCadence: a mover turning in place is drawn again")
{
    // A cube spinning about its centre keeps its sphere exactly; only its pose
    // says the depth it casts has changed.
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit fit = FitOf(1);
    cadence.Plan(FrameAt(1), fit, plan);

    ShadowMover turning = CasterAt(7, glm::vec3(1.f, 0.f, 0.f));
    turning.poseHash = 1;
    cadence.Plan(FrameAt(2, std::span(&turning, 1)), fit, plan);
    REQUIRE(plan.movingRedrawCount == 1);

    turning.poseHash = 2;
    cadence.Plan(FrameAt(3, std::span(&turning, 1)), fit, plan);
    CHECK(plan.movingRedrawCount == 1);

    // Standing as it stood, it is kept.
    cadence.Plan(FrameAt(4, std::span(&turning, 1)), fit, plan);
    CHECK(plan.movingRedrawCount == 0);
}

TEST_CASE("SunShadowCadence: a refitted still layer has its movers drawn over it again")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit drawn = FitOf(1);
    const ShadowMover here[] = {CasterAt(7, glm::vec3(1.f, 0.f, 0.f))};
    cadence.Plan(FrameAt(1, here), drawn, plan);
    REQUIRE(plan.movingRedrawCount == 1);

    // The same mover in the same place, but the camera has left the map: the
    // still layer is drawn through a new matrix and copied whole into the
    // sampled slice, which then holds no mover until one is drawn over it.
    const float margin = drawn.cascades[0].radius * kCascadePadding;
    cadence.Plan(FrameAt(2, here), FitOf(1, glm::vec3(margin * 1.5f, 0.f, 0.f)), plan);
    CHECK(plan.redrawCount == 1);
    CHECK(plan.movingRedrawCount == 1);
}

TEST_CASE("SunShadowCadence: a caster changing sides dirties the still layers it reaches")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit fit = FitOf(3);
    cadence.Plan(FrameAt(1), fit, plan);

    // Starting or stopping moving: it has to leave, or join, every still layer
    // it reaches.
    const ShadowMover changed[] = {CasterAt(7, glm::vec3(1.f, 0.f, 0.f))};
    cadence.Plan(ChangedAt(2, changed), fit, plan);
    CHECK(plan.redrawCount == 3);
    CHECK(cadence.Stats().dirtiedByMotion == 3);
}

TEST_CASE("SunShadowCadence: a caster changing sides near one cascade dirties only it")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;

    // Two cascades side by side rather than concentric, so a caster can be
    // inside one and outside the other — which is what the per-cascade
    // invalidation has to be able to tell apart.
    CascadeFit fit;
    fit.count = 2;
    fit.cascades[0] = CascadeOf(4.f, glm::vec3(0.f), 0.1f, 4.f);
    fit.cascades[1] = CascadeOf(4.f, glm::vec3(100.f, 0.f, 0.f), 4.f, 8.f);
    cadence.Plan(FrameAt(1), fit, plan);

    const ShadowMover changed[] = {CasterAt(3, glm::vec3(0.5f, 0.f, 0.f))};
    cadence.Plan(ChangedAt(2, changed), fit, plan);
    REQUIRE(plan.redrawCount == 1);
    CHECK(plan.redraw[0] == 0);
}

TEST_CASE("SunShadowCadence: a caster changing sides where no cascade reaches dirties nothing")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;

    CascadeFit fit;
    fit.count = 1;
    fit.cascades[0] = CascadeOf(4.f, glm::vec3(0.f), 0.1f, 4.f);
    cadence.Plan(FrameAt(1), fit, plan);

    const ShadowMover far1[] = {CasterAt(11, glm::vec3(0.f, 0.f, 400.f))};
    cadence.Plan(ChangedAt(2, far1), fit, plan);
    CHECK(plan.redrawCount == 0);
    cadence.Plan(FrameAt(3, far1), fit, plan);
    CHECK(plan.movingRedrawCount == 0);
}

TEST_CASE("SunShadowCadence: a caster up-light of a cascade still reaches it")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;

    CascadeFit fit;
    fit.count = 1;
    fit.cascades[0] = CascadeOf(4.f, glm::vec3(0.f), 0.1f, 4.f);
    cadence.Plan(FrameAt(1), fit, plan);

    // Overhead, and the sun travels straight down — so it casts into the
    // cascade from far outside it. Testing the sphere where it sits would lose
    // the shadow of everything above the camera.
    const ShadowMover overhead[] = {CasterAt(5, glm::vec3(0.f, 200.f, 0.f))};
    cadence.Plan(ChangedAt(2, overhead), fit, plan);
    CHECK(plan.redrawCount == 1);
    cadence.Plan(FrameAt(3, overhead), fit, plan);
    CHECK(plan.movingRedrawCount == 1);
}

TEST_CASE("SunShadowCadence: forgetting draws everything again")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit fit = FitOf(4);

    cadence.Plan(FrameAt(1), fit, plan);
    cadence.Plan(FrameAt(2), fit, plan);
    REQUIRE(plan.redrawCount == 0);

    // What a time skip, a level load or a reallocation wants: nothing stale is
    // displayed, and the whole of today's per-frame cost is paid once.
    cadence.Forget();
    cadence.Plan(FrameAt(3), fit, plan);
    CHECK(plan.redrawCount == 4);
}

TEST_CASE("SunShadowCadence: an unfitted frame keeps nothing across it")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit fit = FitOf(2);

    cadence.Plan(FrameAt(1), fit, plan);
    cadence.Plan(FrameAt(2), CascadeFit{}, plan);
    CHECK(plan.redrawCount == 0);
    CHECK(plan.fit.count == 0);

    // The sun came back. Whatever was in those slices is a frame old at best and
    // was drawn for a fit nothing has checked since.
    cadence.Plan(FrameAt(3), fit, plan);
    CHECK(plan.redrawCount == 2);
}

TEST_CASE("SunShadowCadence: raising the cascade count draws the new ones")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;

    cadence.Plan(FrameAt(1), FitOf(2), plan);
    cadence.Plan(FrameAt(2), FitOf(4), plan);

    // The two that already existed are fitted identically and keep their depth;
    // the two that did not have never been drawn.
    REQUIRE(plan.redrawCount == 2);
    CHECK(plan.redraw[0] == 2);
    CHECK(plan.redraw[1] == 3);
}

namespace
{
/// @p cascades cascades and two zoom maps @p ahead metres down -Z, each of
/// @p zoomRadius.
CascadeFit ZoomedFitOf(std::uint32_t cascades, float ahead, float zoomRadius = 8.f)
{
    CascadeFit fit = FitOf(cascades);
    for (std::uint32_t i = 0; i < kMaxZoomShadowMaps; ++i)
    {
        const float near = ahead + static_cast<float>(i) * zoomRadius;
        fit.cascades[fit.count++] =
            CascadeOf(zoomRadius, glm::vec3(0.f, 0.f, -near), near, near + zoomRadius, kZoomPadding);
    }
    fit.zoomCount = kMaxZoomShadowMaps;
    return fit;
}

bool PutsEverythingOutside(const ShadowCascade &cascade)
{
    for (const float at : {-100.f, 0.f, 100.f})
    {
        const glm::vec4 clip = cascade.viewProjection * glm::vec4(at, at, at, 1.f);
        if (std::abs(clip.x / clip.w) <= 1.f)
        {
            return false;
        }
    }
    return true;
}
} // namespace

TEST_CASE("SunShadowCadence: a camera that leaves several maps redraws one a frame")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit drawn = FitOf(4);
    cadence.Plan(FrameAt(1), drawn, plan);
    REQUIRE(plan.redrawCount == 4);
    CHECK(plan.fit.partialMask == 0u);

    // Past the margins of the three nearest and inside the farthest's.
    const CascadeFit moved = FitOf(4, glm::vec3(2.f, 0.f, 0.f));
    const std::uint32_t partial[] = {0x6u, 0x4u, 0x0u};
    for (std::uint32_t i = 0; i < 3; ++i)
    {
        cadence.Plan(FrameAt(2 + i), moved, plan);
        REQUIRE(plan.redrawCount == 1);
        CHECK(plan.redraw[0] == i);
        // The ones still waiting are named, so nothing reads past their edge.
        CHECK(plan.fit.partialMask == partial[i]);
        CHECK(cadence.Stats().waiting == 2 - i);
    }
}

TEST_CASE("SunShadowCadence: the farthest cascade never waits")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    cadence.Plan(FrameAt(1), FitOf(4), plan);

    // Out of every map. A place no cascade holds would have no shadow at all,
    // so the one the others fall back to is drawn first.
    cadence.Plan(FrameAt(2), FitOf(4, glm::vec3(50.f, 0.f, 0.f)), plan);
    REQUIRE(plan.redrawCount == 1);
    CHECK(plan.redraw[0] == 3);
    CHECK(plan.fit.partialMask == 0x7u);
}

TEST_CASE("SunShadowCadence: a map that keeps waiting is not passed over")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    cadence.Plan(FrameAt(1), FitOf(3), plan);

    // The nearest cascade is left behind again every frame. The second is left
    // behind once, and still has to have its turn.
    bool secondDrawn = false;
    for (std::uint32_t frame = 2; frame < 6; ++frame)
    {
        cadence.Plan(FrameAt(frame), FitOf(3, glm::vec3(1.f + 0.45f * static_cast<float>(frame - 2), 0.f, 0.f)), plan);
        REQUIRE(plan.redrawCount == 1);
        secondDrawn |= plan.redraw[0] == 1;
    }
    CHECK(secondDrawn);
}

TEST_CASE("SunShadowCadence: a map is drawn a little before it is left")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit drawn = FitOf(1);
    cadence.Plan(FrameAt(1), drawn, plan);
    const float margin = drawn.cascades[0].radius * kCascadePadding;

    cadence.Plan(FrameAt(2), FitOf(1, glm::vec3(margin * 0.7f, 0.f, 0.f)), plan);
    CHECK(plan.redrawCount == 0);
    cadence.Plan(FrameAt(3), FitOf(1, glm::vec3(margin * 0.9f, 0.f, 0.f)), plan);
    CHECK(plan.redrawCount == 1);
    CHECK(cadence.Stats().waiting == 0);
}

TEST_CASE("SunShadowCadence: zooming in draws the zoom maps one a frame and leaves the cascades")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    cadence.Plan(FrameAt(1), FitOf(3), plan);

    const CascadeFit zoomed = ZoomedFitOf(3, 20.f);
    cadence.Plan(FrameAt(2), zoomed, plan);
    REQUIRE(plan.redrawCount == 1);
    CHECK(plan.redraw[0] == 3);
    CHECK(plan.fit.zoomCount == 2);
    // The one not drawn yet must not be read: its layer holds anything.
    CHECK_FALSE(PutsEverythingOutside(plan.fit.cascades[3]));
    CHECK(PutsEverythingOutside(plan.fit.cascades[4]));

    cadence.Plan(FrameAt(3), zoomed, plan);
    REQUIRE(plan.redrawCount == 1);
    CHECK(plan.redraw[0] == 4);
    CHECK_FALSE(PutsEverythingOutside(plan.fit.cascades[4]));

    // Zooming out costs nothing, and what they held is not trusted again.
    cadence.Plan(FrameAt(4), FitOf(3), plan);
    CHECK(plan.redrawCount == 0);
    CHECK(plan.fit.zoomCount == 0);
    cadence.Plan(FrameAt(5), zoomed, plan);
    CHECK(plan.redrawCount == 1);
    CHECK(PutsEverythingOutside(plan.fit.cascades[4]));
}

TEST_CASE("SunShadowCadence: a zoom map is read over the view's stretch, not the one it was drawn for")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit drawn = ZoomedFitOf(3, 20.f);
    cadence.Plan(FrameAt(1), drawn, plan);
    cadence.Plan(FrameAt(2), drawn, plan);
    cadence.Plan(FrameAt(3), drawn, plan);
    cadence.Plan(FrameAt(4), drawn, plan);
    REQUIRE(plan.redrawCount == 0);

    // The field of view changed by a hair, and the stretches with it.
    CascadeFit wider = drawn;
    wider.cascades[3].splitFarView += 0.25f;
    wider.cascades[4].splitNearView += 0.25f;
    cadence.Plan(FrameAt(5), wider, plan);
    CHECK(plan.redrawCount == 0);
    CHECK(plan.fit.cascades[3].splitFarView == wider.cascades[3].splitFarView);
    CHECK(plan.fit.cascades[3].viewProjection == drawn.cascades[3].viewProjection);
}

TEST_CASE("SunShadowCadence: zooming in further redraws a zoom map grown too coarse")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    cadence.Plan(FrameAt(1), ZoomedFitOf(3, 20.f, 8.f), plan);
    cadence.Plan(FrameAt(2), ZoomedFitOf(3, 20.f, 8.f), plan);
    cadence.Plan(FrameAt(3), ZoomedFitOf(3, 20.f, 8.f), plan);
    cadence.Plan(FrameAt(4), ZoomedFitOf(3, 20.f, 8.f), plan);
    REQUIRE(plan.redrawCount == 0);

    // The same place through half the view: the map still holds it, at half the
    // sharpness it could have.
    CascadeFit closer = ZoomedFitOf(3, 20.f, 8.f);
    closer.cascades[3] = CascadeOf(4.f, glm::vec3(0.f, 0.f, -20.f), 20.f, 28.f, kZoomPadding);
    cadence.Plan(FrameAt(5), closer, plan);
    REQUIRE(plan.redrawCount == 1);
    CHECK(plan.redraw[0] == 3);
}

TEST_CASE("SunShadowCadence: a caster changing sides under a zoom map sends it to the queue")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    const CascadeFit zoomed = ZoomedFitOf(4, 20.f);
    for (std::uint32_t frame = 1; frame < 5; ++frame)
    {
        cadence.Plan(FrameAt(frame), zoomed, plan);
    }
    REQUIRE(plan.redrawCount == 0);

    // In the two farthest cascades and the first zoom map. The cascades answer
    // at once, and the zoom map is out of use until it is drawn, so its old
    // shadow is not left on screen over their new one.
    const ShadowMover changed[] = {CasterAt(9, glm::vec3(0.f, 0.f, -20.f), 0.25f)};
    cadence.Plan(ChangedAt(5, changed), zoomed, plan);
    CHECK_FALSE(plan.IsRedrawn(4));
    CHECK(plan.IsRedrawn(3));
    CHECK(PutsEverythingOutside(plan.fit.cascades[4]));
    cadence.Plan(FrameAt(6), zoomed, plan);
    REQUIRE(plan.redrawCount == 1);
    CHECK(plan.redraw[0] == 4);
}

TEST_CASE("SunShadowCadence: measuring from elsewhere keeps every map and where it lies")
{
    SunShadowCadence cadence;
    SunShadowCadencePlan plan;
    cadence.Plan(FrameAt(1), FitOf(3), plan);
    const SunShadowCadencePlan before = plan;

    // A world cell to the side and one down, as the camera crosses into it.
    const glm::vec3 offset(-512.f, 512.f, 0.f);
    cadence.Shift(offset);
    cadence.Plan(FrameAt(2), FitOf(3, offset), plan);
    CHECK(plan.redrawCount == 0);
    CHECK(plan.fit.partialMask == 0u);
    const glm::vec3 place(0.3f, 0.2f, -0.4f);
    for (std::uint32_t i = 0; i < 3; ++i)
    {
        const glm::vec4 was = before.fit.cascades[i].viewProjection * glm::vec4(place, 1.f);
        const glm::vec4 is = plan.fit.cascades[i].viewProjection * glm::vec4(place + offset, 1.f);
        // A quarter of a texel of the test's maps.
        constexpr float kTolerance = 2.4e-4f;
        CHECK(glm::distance(was, is) < kTolerance);
    }

    // A caster is looked for where it now stands.
    const ShadowMover changed[] = {CasterAt(1, offset)};
    cadence.Plan(ChangedAt(3, changed), FitOf(3, offset), plan);
    CHECK(plan.redrawCount == 3);
}
