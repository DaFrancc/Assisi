/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <doctest/doctest.h>

#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/ShadowCascades.hpp>
#include <Assisi/Render/ShadowSettings.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <span>
#include <vector>

using namespace Assisi::Render;

namespace
{
constexpr float kTanHalfFov = 0.5773502692f; // 60 degrees vertical
constexpr float kAspect = 16.f / 9.f;

/// A camera at `position` looking along `forward`. Built the way the runtime
/// builds one (glm::lookAt from a world transform), so the fit sees exactly the
/// matrix it sees in a frame.
glm::mat4 View(const glm::vec3 &position, const glm::vec3 &forward)
{
    return glm::lookAt(position, position + glm::normalize(forward), glm::vec3(0.f, 1.f, 0.f));
}

CascadeFitParams DefaultParams()
{
    CascadeFitParams params;
    params.cameraView = View(glm::vec3(0.f), glm::vec3(0.f, 0.f, -1.f));
    params.tanHalfFovY = kTanHalfFov;
    params.aspectRatio = kAspect;
    params.nearZ = 0.1f;
    params.farZ = 200.f;
    params.lightDirection = glm::normalize(glm::vec3(-0.4f, -1.f, -0.3f));
    return params;
}

/// The world position a cascade's clip space maps back to, for asserting that
/// a point lands where the matrix says it does.
glm::vec3 ToClip(const ShadowCascade &cascade, const glm::vec3 &world)
{
    const glm::vec4 clip = cascade.viewProjection * glm::vec4(world, 1.f);
    return glm::vec3(clip) / clip.w;
}
} // namespace

TEST_CASE("Practical splits bracket the camera range and stay ordered")
{
    constexpr std::uint32_t kCount = 4;
    constexpr float kNear = 0.1f;
    constexpr float kFar = 80.f;

    CHECK(PracticalSplitDistance(kNear, kFar, 0, kCount, 0.75f) == doctest::Approx(kNear));
    CHECK(PracticalSplitDistance(kNear, kFar, kCount, kCount, 0.75f) == doctest::Approx(kFar));

    // Every interior split sits strictly between its neighbours. A scheme that
    // repeats or inverts a distance gives a cascade zero or negative depth, and
    // the sphere fit divides by that length.
    float previous = PracticalSplitDistance(kNear, kFar, 0, kCount, 0.75f);
    for (std::uint32_t i = 1; i <= kCount; ++i)
    {
        const float split = PracticalSplitDistance(kNear, kFar, i, kCount, 0.75f);
        CHECK(split > previous);
        previous = split;
    }
}

TEST_CASE("Lambda weights between the uniform and logarithmic schemes")
{
    constexpr std::uint32_t kCount = 4;
    constexpr float kNear = 1.f;
    constexpr float kFar = 81.f;

    // At the second of four splits: uniform is 1 + 80/2 = 41, logarithmic is
    // 1 * 81^(1/2) = 9. Both endpoints are exact, so lambda's meaning is
    // pinned rather than merely monotone.
    CHECK(PracticalSplitDistance(kNear, kFar, 2, kCount, 0.f) == doctest::Approx(41.f));
    CHECK(PracticalSplitDistance(kNear, kFar, 2, kCount, 1.f) == doctest::Approx(9.f));
    CHECK(PracticalSplitDistance(kNear, kFar, 2, kCount, 0.5f) == doctest::Approx(25.f));

    // A logarithmic weighting pulls every interior split nearer the camera —
    // that is what buys the near cascades their resolution.
    for (std::uint32_t i = 1; i < kCount; ++i)
    {
        CHECK(PracticalSplitDistance(kNear, kFar, i, kCount, 1.f) <
              PracticalSplitDistance(kNear, kFar, i, kCount, 0.f));
    }
}

TEST_CASE("A slice sphere's radius does not depend on where the camera looks")
{
    // The invariant the whole fit rests on: turn the camera and the ortho
    // extent must not move, or every texel changes the world it covers and the
    // shadow edges shimmer at the rate of the turn. A box fitted to the eight
    // frustum corners fails exactly here.
    const glm::vec3 eye(3.f, 2.f, -7.f);
    const float reference =
        FrustumSliceSphere(glm::inverse(View(eye, glm::vec3(0.f, 0.f, -1.f))), kTanHalfFov, kAspect, 4.f, 20.f).radius;

    const std::vector<glm::vec3> directions = {
        {0.f, 0.f, -1.f}, {1.f, 0.f, 0.f},     {0.f, 0.f, 1.f},      {-1.f, 0.f, 0.f},
        {1.f, 0.f, -1.f}, {0.3f, -0.7f, 0.6f}, {-0.2f, 0.9f, -0.4f},
    };
    for (const glm::vec3 &forward : directions)
    {
        const Assisi::Geometry::BoundingSphere sphere =
            FrustumSliceSphere(glm::inverse(View(eye, forward)), kTanHalfFov, kAspect, 4.f, 20.f);
        CHECK(sphere.radius == doctest::Approx(reference));
    }

    // Nor on where it stands: the sphere translates with the camera, radius fixed.
    const Assisi::Geometry::BoundingSphere moved =
        FrustumSliceSphere(glm::inverse(View(eye + glm::vec3(100.f, -30.f, 55.f), glm::vec3(0.f, 0.f, -1.f))),
                           kTanHalfFov, kAspect, 4.f, 20.f);
    CHECK(moved.radius == doctest::Approx(reference));
}

TEST_CASE("A slice sphere encloses every corner of its sub-frustum")
{
    // Conservative or the cascade drops geometry at its own edges. Checked
    // against the corners the sphere is meant to replace, not against itself.
    const glm::mat4 inverseView = glm::inverse(View(glm::vec3(1.f, 5.f, 2.f), glm::vec3(0.4f, -0.2f, -1.f)));

    struct Slice
    {
        float nearView;
        float farView;
    };
    const std::vector<Slice> slices = {{0.1f, 2.f}, {2.f, 12.f}, {12.f, 40.f}, {40.f, 200.f}, {30.f, 31.f}};

    for (const Slice &slice : slices)
    {
        const Assisi::Geometry::BoundingSphere sphere =
            FrustumSliceSphere(inverseView, kTanHalfFov, kAspect, slice.nearView, slice.farView);
        for (const float depth : {slice.nearView, slice.farView})
        {
            const float halfHeight = depth * kTanHalfFov;
            const float halfWidth = halfHeight * kAspect;
            for (const float sx : {-1.f, 1.f})
            {
                for (const float sy : {-1.f, 1.f})
                {
                    const glm::vec3 corner =
                        glm::vec3(inverseView * glm::vec4(sx * halfWidth, sy * halfHeight, -depth, 1.f));
                    CHECK(glm::length(corner - sphere.center) <= sphere.radius + 1e-3f);
                }
            }
        }
    }
}

TEST_CASE("Snapping quantises the centre to whole texels and is idempotent")
{
    const glm::mat4 rotation = LightRotation(glm::normalize(glm::vec3(-0.4f, -1.f, -0.3f)));
    constexpr float kTexel = 0.25f;

    const glm::vec3 point(3.13f, -1.77f, 5.02f);
    const glm::vec3 snapped = SnapToTexelGrid(point, rotation, kTexel);

    // In light space the lattice is what it claims to be: both in-plane axes
    // land on exact multiples of the texel size.
    const glm::vec3 lightSpace = glm::vec3(rotation * glm::vec4(snapped, 1.f));
    CHECK(std::abs(std::remainder(lightSpace.x, kTexel)) < 1e-4f);
    CHECK(std::abs(std::remainder(lightSpace.y, kTexel)) < 1e-4f);

    // The depth axis is untouched — snapping it would move the near plane and
    // gain nothing, since depth is compared, not filtered.
    const glm::vec3 originalLightSpace = glm::vec3(rotation * glm::vec4(point, 1.f));
    CHECK(lightSpace.z == doctest::Approx(originalLightSpace.z));

    // Never further than one texel: the snap is a quantisation, not a drift.
    CHECK(glm::length(snapped - point) <= kTexel * 1.5f);

    const glm::vec3 twice = SnapToTexelGrid(snapped, rotation, kTexel);
    CHECK(glm::length(twice - snapped) < 1e-4f);

    // A degenerate texel size degrades to unsnapped rather than to NaN.
    const glm::vec3 unsnapped = SnapToTexelGrid(point, rotation, 0.f);
    CHECK(unsnapped.x == doctest::Approx(point.x));
    CHECK(unsnapped.y == doctest::Approx(point.y));
    CHECK(unsnapped.z == doctest::Approx(point.z));
}

TEST_CASE("A cascade's texel grid holds still while the camera strafes")
{
    // The crawl test. Slide the camera by fractions of a texel and the fitted
    // centre must move in whole-texel steps only — that is what keeps the
    // shadow map resampling the same lattice frame to frame. Without the snap,
    // the centre follows the camera continuously and every edge crawls.
    CascadeFitParams params = DefaultParams();
    params.settings.cascadeCount = 1;
    params.settings.resolution = 1024;
    params.settings.maxDistance = 40.f;

    const glm::mat4 rotation = LightRotation(params.lightDirection);

    const CascadeFit first = FitCascades(params);
    REQUIRE(first.count == 1);
    const float texel = first.cascades[0].worldUnitsPerTexel;
    REQUIRE(texel > 0.f);

    const glm::vec3 reference = glm::vec3(rotation * glm::vec4(first.cascades[0].center, 1.f));

    for (std::int32_t step = 1; step <= 40; ++step)
    {
        const float distance = static_cast<float>(step) * texel * 0.13f;
        params.cameraView = View(glm::vec3(distance, 0.f, 0.f), glm::vec3(0.f, 0.f, -1.f));

        const CascadeFit fit = FitCascades(params);
        REQUIRE(fit.count == 1);

        // The radius is the camera-independent half of the invariant.
        CHECK(fit.cascades[0].worldUnitsPerTexel == doctest::Approx(texel));

        const glm::vec3 moved = glm::vec3(rotation * glm::vec4(fit.cascades[0].center, 1.f));
        const float dx = (moved.x - reference.x) / texel;
        const float dy = (moved.y - reference.y) / texel;
        CHECK(std::abs(std::remainder(dx, 1.f)) < 1e-2f);
        CHECK(std::abs(std::remainder(dy, 1.f)) < 1e-2f);
    }
}

TEST_CASE("Turning the camera changes nothing about a cascade")
{
    // The reason a cascade is a sphere around the camera: a turn must neither
    // change what a texel covers nor leave the map, so it never costs a redraw.
    CascadeFitParams params = DefaultParams();
    params.settings.cascadeCount = 4;
    params.settings.maxDistance = 60.f;

    const CascadeFit reference = FitCascades(params);
    REQUIRE(reference.count == params.settings.cascadeCount);

    for (std::int32_t degrees = 0; degrees < 360; degrees += 17)
    {
        const float radians = glm::radians(static_cast<float>(degrees));
        params.cameraView = View(glm::vec3(0.f), glm::vec3(std::sin(radians), 0.f, -std::cos(radians)));

        const CascadeFit fit = FitCascades(params);
        REQUIRE(fit.count == reference.count);
        for (std::uint32_t i = 0; i < fit.count; ++i)
        {
            CHECK(fit.cascades[i].radius == doctest::Approx(reference.cascades[i].radius));
            CHECK(fit.cascades[i].worldUnitsPerTexel == doctest::Approx(reference.cascades[i].worldUnitsPerTexel));
            CHECK(glm::distance(fit.cascades[i].center, reference.cascades[i].center) < 1e-3f);
        }
    }
}

TEST_CASE("Each cascade's matrix covers everything it is read for")
{
    // The fit is only worth anything if the matrix it produces actually
    // contains the geometry the cascade is responsible for: every place as near
    // the camera as its far split, whichever way the camera faces.
    CascadeFitParams params = DefaultParams();
    params.cameraView = View(glm::vec3(2.f, 3.f, 1.f), glm::vec3(0.3f, -0.15f, -1.f));
    params.settings.maxDistance = 80.f;

    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count == params.settings.cascadeCount);

    const glm::vec3 camera = glm::vec3(glm::inverse(params.cameraView)[3]);
    for (std::uint32_t i = 0; i < fit.count; ++i)
    {
        const ShadowCascade &cascade = fit.cascades[i];
        for (const float sx : {-1.f, 0.f, 1.f})
        {
            for (const float sy : {-1.f, 0.f, 1.f})
            {
                for (const float sz : {-1.f, 0.5f, 1.f})
                {
                    const glm::vec3 direction = glm::normalize(glm::vec3(sx, sy, sz));
                    const glm::vec3 clip = ToClip(cascade, camera + direction * cascade.splitFarView);
                    CHECK(clip.x >= -1.001f);
                    CHECK(clip.x <= 1.001f);
                    CHECK(clip.y >= -1.001f);
                    CHECK(clip.y <= 1.001f);
                    // Zero-to-one depth (the Vulkan convention GLM is configured for).
                    CHECK(clip.z >= -0.001f);
                    CHECK(clip.z <= 1.001f);
                }
            }
        }
    }

    // Consecutive cascades meet without a gap, or geometry between them is
    // shadowed by neither.
    for (std::uint32_t i = 1; i < fit.count; ++i)
    {
        CHECK(fit.cascades[i].splitNearView == doctest::Approx(fit.cascades[i - 1].splitFarView));
    }
}

TEST_CASE("A cascade's depth range follows its own width, whatever the scene holds")
{
    // Every bias the shader applies is quoted against this range, and a 16-bit
    // map's quantisation step is this range over 65536 — so a range stretched to
    // reach the furthest caster in the scene puts the step above the bias meant
    // to cover it. Casters upstream of the near plane reach the map by being
    // clamped onto it in the depth pass, not by widening this.
    CascadeFitParams params = DefaultParams();
    params.settings.cascadeCount = 1;
    params.settings.maxDistance = 40.f;

    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count == 1);
    CHECK(fit.cascades[0].depthRange == doctest::Approx(2.f * fit.cascades[0].extent * kSunDepthPerWidth));

    // All it has beyond a cube lies toward the sun, where casters stand: the
    // far side is as close to the centre as the edges are.
    const glm::vec3 downstream =
        fit.cascades[0].center + glm::normalize(params.lightDirection) * fit.cascades[0].extent;
    CHECK(ToClip(fit.cascades[0], downstream).z == doctest::Approx(1.f));

    // A caster far upstream projects in front of the near plane, which is what
    // the vertex stage clamps. What matters here is that its existence has not
    // widened the range.
    const glm::vec3 lightDirection = glm::normalize(params.lightDirection);
    const glm::vec3 upstream = fit.cascades[0].center - lightDirection * (fit.cascades[0].depthRange + 30.f);
    CHECK(ToClip(fit.cascades[0], upstream).z < 0.f);
}

TEST_CASE("Every cascade keeps a range proportional to the world it covers")
{
    // The near cascades are the ones a shared range hurt most: their own extent
    // is metres while the scene's is hundreds, so they carried a range two
    // orders of magnitude wider than the depth they actually resolve.
    CascadeFitParams params = DefaultParams();
    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count > 1);

    for (std::uint32_t i = 0; i < fit.count; ++i)
    {
        CHECK(fit.cascades[i].depthRange == doctest::Approx(2.f * fit.cascades[i].extent * kSunDepthPerWidth));
    }
    CHECK(fit.cascades[0].depthRange < fit.cascades[fit.count - 1].depthRange);
}

TEST_CASE("Biases scale with the cascade they are applied in")
{
    // One setting, quoted in texels, has to mean the same thing in a cascade
    // with centimetre texels and one with metre texels — otherwise the near
    // cascade peter-pans or the far one acnes, whichever the number was tuned for.
    CascadeFitParams params = DefaultParams();
    params.settings.maxDistance = 100.f;
    params.settings.depthBiasTexels = 2.f;
    params.settings.normalOffsetTexels = 3.f;

    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count == params.settings.cascadeCount);

    // Texels grow with the cascade, which is the whole reason for cascades.
    for (std::uint32_t i = 1; i < fit.count; ++i)
    {
        CHECK(fit.cascades[i].worldUnitsPerTexel > fit.cascades[i - 1].worldUnitsPerTexel);
    }

    for (std::uint32_t i = 0; i < fit.count; ++i)
    {
        const ShadowCascade &cascade = fit.cascades[i];
        CHECK(CascadeNormalOffsetWorld(cascade, params.settings) ==
              doctest::Approx(3.f * cascade.worldUnitsPerTexel));

        // The depth bias is quoted in the same [0, 1] the shader compares in,
        // so the world distance it stands for is the texel scale times the setting.
        const float worldBias = CascadeDepthBiasNdc(cascade, params.settings) * cascade.depthRange;
        CHECK(worldBias == doctest::Approx(2.f * cascade.worldUnitsPerTexel));
    }

    // A degenerate cascade biases by nothing rather than dividing by zero.
    CHECK(CascadeDepthBiasNdc(ShadowCascade{}, params.settings) == doctest::Approx(0.f));
}

TEST_CASE("The unconditional bias is small enough not to leak on its own")
{
    // The depth bias applies to every lookup, so its whole magnitude is a gap
    // under every contact, and it grows with the cascade because it is quoted in
    // texels. At a texel and a half the outermost cascade of the defaults lied
    // by 14 cm, which is what the leak was; this pins that it stayed small.
    //
    // The normal offset is deliberately not held to the same bound. It is scaled
    // in the shader by how much of the receiver-plane fit had to be withdrawn,
    // so it is absent exactly where a large offset used to leak and present only
    // on surfaces the fit cannot serve. That gating is not visible from here —
    // what this file can still say is that the bias which is *not* gated stayed
    // where it belongs.
    CascadeFitParams params = DefaultParams();
    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count > 0);

    const ShadowCascade &outermost = fit.cascades[fit.count - 1];
    CHECK(CascadeDepthBiasNdc(outermost, params.settings) * outermost.depthRange < 0.06f);
}

TEST_CASE("The normal offset is a texel, whatever the filter is")
{
    // The offset is the only bias that moves the lookup sideways, and sideways
    // is what carries a receiver out from under the occluder beside it — so at a
    // concave corner the offset is the leak. Sizing it by the kernel made the
    // widest filter the leakiest, which is not a thing a quality setting may do.
    CascadeFitParams params = DefaultParams();
    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count > 0);
    const ShadowCascade &cascade = fit.cascades[0];

    const float expected = params.settings.normalOffsetTexels * cascade.worldUnitsPerTexel;
    for (const ShadowFilter filter : {ShadowFilter::Point, ShadowFilter::Pcf3x3, ShadowFilter::Pcf5x5,
                                      ShadowFilter::Vogel})
    {
        params.settings.filter = filter;
        CHECK(CascadeNormalOffsetWorld(cascade, params.settings) == doctest::Approx(expected));
    }
}

TEST_CASE("Every tier narrows the gap the normal offset can open")
{
    // The tiers are the shipped combinations, and this is the property that
    // makes them a ladder: a player who turns the setting up must not be handed
    // more light inside a closed box than the tier below gave them. It is worth
    // testing across whole tiers rather than one field, because the regression
    // this replaces came from a formula that shrank with the resolution and grew
    // with the filter — each half defensible, the product not monotonic.
    float previous = std::numeric_limits<float>::max();
    for (const ShadowTier tier : {ShadowTier::Low, ShadowTier::Medium, ShadowTier::High, ShadowTier::Ultra})
    {
        CascadeFitParams params = DefaultParams();
        params.settings = Sanitized(TierSettings(tier).sun);

        const CascadeFit fit = FitCascades(params);
        REQUIRE(fit.count > 0);

        // Per texel of the cascade, so the comparison is of the formula rather
        // than of how much world each tier's cascade zero happens to cover.
        const float texels = CascadeNormalOffsetWorld(fit.cascades[0], params.settings) /
                             fit.cascades[0].worldUnitsPerTexel;
        const float uv = texels / static_cast<float>(params.settings.resolution);
        CHECK(uv <= previous);
        previous = uv;
    }
}

TEST_CASE("A tap step is a texel at every resolution")
{
    // The step was once held at a reference resolution so a bigger map would not
    // also narrow the penumbra. That made a tap stride several real texels, and
    // a stride is a distance: once the kernel's reach passed the thickness of a
    // wall, its outer taps landed beyond the caster's silhouette and voted lit,
    // which put daylight inside a closed box at every tier. The two have to be
    // the same number, and this is where that is stated.
    for (const std::uint32_t resolution : {512u, 1024u, 2048u, 4096u})
    {
        SunShadowSettings settings;
        settings.resolution = resolution;
        CHECK(FilterTapStepUv(settings) == doctest::Approx(ShadowTexelSizeUv(settings)));
        CHECK(FilterTapStepUv(settings) == doctest::Approx(1.f / static_cast<float>(resolution)));
    }
}

TEST_CASE("A bigger map narrows what the filter can read through")
{
    // The property the leak fix turns on, and the one a quality setting is for:
    // the kernel's reach is a distance in the world, and the whole of it has to
    // shrink when the map grows. A tier that keeps the reach fixed keeps the
    // leak fixed with it — raising the resolution then buys a sharper silhouette
    // and exactly as much light through the wall as before.
    CascadeFitParams params = DefaultParams();
    params.settings.cascadeCount = 4;
    params.settings.maxDistance = 80.f;
    params.settings.filter = ShadowFilter::Pcf5x5;

    float previous = std::numeric_limits<float>::max();
    for (const std::uint32_t resolution : {1024u, 2048u, 4096u})
    {
        params.settings.resolution = resolution;
        const CascadeFit fit = FitCascades(params);
        REQUIRE(fit.count > 0);

        // In metres, because metres are what a wall is thick in.
        const float reachWorld = CascadePenumbraWorld(fit.cascades[0], params.settings);
        CHECK(reachWorld < previous);
        previous = reachWorld;
    }
}

TEST_CASE("No cascade's kernel reaches further into the world than the cap")
{
    // A texel is a different size in every cascade — an order of magnitude
    // across one frame — so a kernel quoted in texels has a reach in metres that
    // grows with the cascade it lands in. The outermost used to reach 172 mm at
    // Ultra, further than ordinary geometry is thick, and its outer taps read
    // past the occluders they were meant to be filtering. That is light inside a
    // closed box, and the blend carried it a third of a cascade inward besides.
    //
    // Every tier, every cascade, because the defect was in the last one of each.
    for (const ShadowTier tier : {ShadowTier::Low, ShadowTier::Medium, ShadowTier::High, ShadowTier::Ultra})
    {
        CascadeFitParams params = DefaultParams();
        params.settings = Sanitized(TierSettings(tier).sun);

        const CascadeFit fit = FitCascades(params);
        REQUIRE(fit.count > 0);

        for (std::uint32_t i = 0; i < fit.count; ++i)
        {
            const ShadowCascade &cascade = fit.cascades[i];
            const float kernelWorld =
                FilterRadiusTaps(params.settings.filter) * CascadeFilterTapStepUv(cascade, params.settings) *
                (2.f * cascade.extent);
            CHECK(kernelWorld <= kMaxPenumbraWorld + 1e-4f);
        }
    }
}

TEST_CASE("The cap only bites where a texel is wider than the penumbra")
{
    // Near cascades must be untouched by it: their texels are millimetres, so a
    // texel-stepped kernel is already far inside the cap, and clamping there
    // would harden exactly the shadows that can afford to be soft.
    CascadeFitParams params = DefaultParams();
    params.settings.filter = ShadowFilter::Pcf5x5;
    params.settings.resolution = 4096;
    params.settings.cascadeCount = 4;
    params.settings.maxDistance = 80.f;

    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count == 4);

    CHECK(CascadeFilterTapStepUv(fit.cascades[0], params.settings) ==
          doctest::Approx(ShadowTexelSizeUv(params.settings)));
    // And the outermost, whose texels are centimetres, must be.
    CHECK(CascadeFilterTapStepUv(fit.cascades[3], params.settings) < ShadowTexelSizeUv(params.settings));
}

TEST_CASE("No filter reads further than its own radius in texels")
{
    // The bound that keeps the reach tied to the map rather than to a constant
    // chosen elsewhere: whatever the resolution, a kernel spans its radius in
    // the map's own texels and the half one each tap's bilinear blend adds. That
    // is what lets the reach be reasoned about against scene geometry at all.
    for (const std::uint32_t resolution : {1024u, 4096u})
    {
        for (const ShadowFilter filter : {ShadowFilter::Point, ShadowFilter::Pcf3x3, ShadowFilter::Pcf5x5,
                                          ShadowFilter::Vogel})
        {
            SunShadowSettings settings;
            settings.resolution = resolution;
            settings.filter = filter;

            const float reachTexels = (FilterRadiusTaps(filter) * FilterTapStepUv(settings) +
                                       0.5f * ShadowTexelSizeUv(settings)) /
                                      ShadowTexelSizeUv(settings);
            CHECK(reachTexels == doctest::Approx(FilterRadiusTaps(filter) + 0.5f));
        }
    }
}

TEST_CASE("The slope bias cannot open a gap wider than a few texels")
{
    // The clamp is a depth, not a multiple of one, so a value picked as a
    // fraction of the depth range is a fixed count of texels at one resolution
    // and twice as many at the next — the caster-side leak then grows with the
    // quality setting instead of shrinking. Quoted in texels it does the
    // opposite, which is the only behaviour a quality setting may have.
    SunShadowSettings coarse;
    coarse.resolution = 1024u;
    SunShadowSettings fine;
    fine.resolution = 4096u;

    CHECK(SlopeBiasClampNdc(fine) < SlopeBiasClampNdc(coarse));

    // Whatever the resolution, the cap is worth the same few texels of depth —
    // and few enough that the gap under a silhouette stays the size of the
    // sampling error it exists to cover, not a visible detachment.
    for (const SunShadowSettings &settings : {coarse, fine})
    {
        const float texelsOfDepth = SlopeBiasClampNdc(settings) * static_cast<float>(settings.resolution);
        CHECK(texelsOfDepth <= 4.f);
        CHECK(texelsOfDepth > 0.f);
    }
}

TEST_CASE("The caster's clamp is the same depth in every cascade")
{
    // A cascade's texel is 2r/resolution and its depth range is 2r, so a texel's
    // worth of depth is 1/resolution wherever it is measured. That identity is
    // what lets one clamp serve every cascade from a single pipeline; if the fit
    // ever stopped tying the two to the same radius, this is what would notice.
    CascadeFitParams params = DefaultParams();
    params.settings.cascadeCount = 4;
    params.settings.resolution = 1024u;

    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count == 4);

    const float clamp = SlopeBiasClampNdc(params.settings);
    for (std::uint32_t i = 0; i < fit.count; ++i)
    {
        const float texelDepthNdc = fit.cascades[i].worldUnitsPerTexel / fit.cascades[i].depthRange;
        CHECK(texelDepthNdc * kSunDepthPerWidth ==
              doctest::Approx(1.f / static_cast<float>(params.settings.resolution)));
        // So the clamp's worth in world units tracks the cascade it lands in,
        // without the pipeline ever being told which cascade that is.
        CHECK(clamp * fit.cascades[i].depthRange ==
              doctest::Approx(2.f * fit.cascades[i].worldUnitsPerTexel));
    }
}

TEST_CASE("Softness comes from the filter, not from the step")
{
    // A wider kernel is still what buys a wider penumbra — that much is
    // unchanged, and it is the axis a filter setting is allowed to move. What no
    // longer buys one is the step between taps, which is pinned to the map's
    // texel: the two knobs used to multiply, and the product was a reach in
    // metres that nothing shrank.
    CascadeFitParams params = DefaultParams();
    params.settings.resolution = 4096;

    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count > 0);

    float widest = 0.f;
    for (const ShadowFilter filter : {ShadowFilter::Point, ShadowFilter::Pcf3x3, ShadowFilter::Pcf5x5,
                                      ShadowFilter::Vogel})
    {
        params.settings.filter = filter;
        const float penumbra = CascadePenumbraWorld(fit.cascades[0], params.settings);
        CHECK(penumbra > widest);
        widest = penumbra;
    }
}

TEST_CASE("Raising quality narrows what the shadow reads through")
{
    // This case used to assert the opposite, and the reversal is the point.
    //
    // The old contract was that a tier raising the resolution must not also
    // narrow the penumbra, so the tap step was quoted against a fixed reference
    // and a tap came to stride several of the map's real texels. A stride is a
    // distance, and once the kernel's reach in metres passed the thickness of a
    // wall its outer taps landed beyond the caster's silhouette, read the map's
    // cleared far value, and averaged in as light. Every tier leaked into a
    // closed box, and the quality setting could not shrink the one term that
    // mattered.
    //
    // A shadow that hardens as the map grows is a shadow resolving what is
    // there. That is what a quality setting should buy.
    CascadeFitParams params = DefaultParams();
    params.settings.cascadeCount = 4;
    params.settings.maxDistance = 80.f;
    params.settings.filter = ShadowFilter::Pcf5x5;

    SunShadowSettings coarse = params.settings;
    coarse.resolution = 2048;
    SunShadowSettings fine = params.settings;
    fine.resolution = 4096;

    // The reach in UV halves with the map, where it used to hold.
    CHECK(FilterRadiusTaps(fine.filter) * FilterTapStepUv(fine) ==
          doctest::Approx(FilterRadiusTaps(coarse.filter) * FilterTapStepUv(coarse) * 0.5f));

    // And in metres, at every cascade rather than only the nearest — a wall is
    // the same thickness however far away it is.
    CascadeFitParams coarseParams = DefaultParams();
    coarseParams.settings = coarse;
    CascadeFitParams fineParams = DefaultParams();
    fineParams.settings = fine;
    const CascadeFit coarseFit = FitCascades(coarseParams);
    const CascadeFit fineFit = FitCascades(fineParams);
    REQUIRE(coarseFit.count == fineFit.count);
    for (std::uint32_t i = 0; i < coarseFit.count; ++i)
    {
        CHECK(CascadePenumbraWorld(fineFit.cascades[i], fine) <
              CascadePenumbraWorld(coarseFit.cascades[i], coarse));
    }
}

TEST_CASE("Contact hardening softens a blocker's shadow the same in every cascade")
{
    // A penumbra is a width in the world: an occluder a metre above the ground
    // throws the same soft edge whichever cascade happens to be recording it. A
    // coefficient that carried a cascade term would print a step in softness at
    // every seam, and the blend band would smear it rather than hide it.
    constexpr float kBlockerDistance = 1.f;
    for (const ShadowTier tier : {ShadowTier::Low, ShadowTier::Medium, ShadowTier::High, ShadowTier::Ultra})
    {
        CAPTURE(static_cast<std::uint32_t>(tier));
        CascadeFitParams params = DefaultParams();
        params.settings = Sanitized(TierSettings(tier).sun);
        const SunPcssConstants constants = SunPcssFrameConstants(params.settings);

        const CascadeFit fit = FitCascades(params);
        REQUIRE(fit.count > 0);
        for (std::uint32_t i = 0; i < fit.count; ++i)
        {
            CAPTURE(i);
            const ShadowCascade &cascade = fit.cascades[i];
            const float gap = kBlockerDistance / cascade.depthRange;
            REQUIRE(gap <= 1.f);
            const float reachUv = PcssPenumbraUv(constants.penumbraUvPerDepth, gap, constants.maxReachUv);
            REQUIRE(reachUv < constants.maxReachUv);
            CHECK(reachUv * 2.f * cascade.extent == doctest::Approx(kSunPenumbraPerWorldUnit * kBlockerDistance));
        }
    }
}

TEST_CASE("A contact-hardened penumbra is zero at contact and grows with the gap until its cap")
{
    // Growing with the gap is also what lets the shader answer "lit" when its
    // blocker search comes back empty: the search is sized for the widest gap
    // there can be, so no kernel reaches further than it looked.
    const SunPcssConstants constants = SunPcssFrameConstants(TierSettings(ShadowTier::Ultra).sun);

    CHECK(PcssPenumbraUv(constants.penumbraUvPerDepth, 0.f, constants.maxReachUv) == 0.f);
    // A "blocker" behind the receiver is not one, and must not widen anything.
    CHECK(PcssPenumbraUv(constants.penumbraUvPerDepth, -0.25f, constants.maxReachUv) == 0.f);

    float previous = 0.f;
    for (const float gap : {0.001f, 0.01f, 0.1f, 0.5f, 1.f})
    {
        const float reach = PcssPenumbraUv(constants.penumbraUvPerDepth, gap, constants.maxReachUv);
        CHECK(reach >= previous);
        CHECK(reach <= constants.maxReachUv);
        previous = reach;
    }
    CHECK(PcssPenumbraUv(constants.penumbraUvPerDepth, 0.001f, constants.maxReachUv) <
          PcssPenumbraUv(constants.penumbraUvPerDepth, 0.01f, constants.maxReachUv));
    CHECK(PcssPenumbraUv(constants.penumbraUvPerDepth, 1.0e6f, constants.maxReachUv) ==
          doctest::Approx(constants.maxReachUv));
}

TEST_CASE("The sun's contact-hardening constants are quoted in the map's own texels")
{
    for (const std::uint32_t resolution : {1024u, 2048u, 4096u})
    {
        CAPTURE(resolution);
        SunShadowSettings settings;
        settings.resolution = resolution;
        const SunPcssConstants constants = SunPcssFrameConstants(settings);
        CHECK(constants.maxReachUv * static_cast<float>(resolution) == doctest::Approx(kPcssMaxReachTexels));
        CHECK(constants.texelDepth * kSunDepthPerWidth * static_cast<float>(resolution) == doctest::Approx(1.f));
        CHECK(constants.penumbraUvPerDepth == doctest::Approx(kSunPenumbraPerWorldUnit * kSunDepthPerWidth));
    }
}

TEST_CASE("Contact hardening widens past a texel near the camera and never past the world cap")
{
    CascadeFitParams params = DefaultParams();
    params.settings = Sanitized(TierSettings(ShadowTier::Ultra).sun);
    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count > 1);

    // At contact the kernel collapses: the shadow is as sharp as the map.
    CHECK(CascadePcssTapStepUv(fit.cascades[0], params.settings, 0.f) == 0.f);

    // Five metres of clearance is a penumbra of a couple of centimetres, which in
    // the nearest cascade is many texels — the softness the fixed kernel, pinned
    // to a texel, cannot produce at all.
    constexpr float kFarBlocker = 5.f;
    CHECK(CascadePcssTapStepUv(fit.cascades[0], params.settings, kFarBlocker) >
          CascadeFilterTapStepUv(fit.cascades[0], params.settings) * 2.f);

    // Whatever the distance, no cascade's kernel reaches further into the world
    // than the cap that keeps a filter from reading through a wall. The kernel
    // is the Vogel disk whichever filter is selected, so the one-tap filter's
    // settings are held to the same bound.
    for (const ShadowFilter filter : {ShadowFilter::Point, ShadowFilter::Vogel})
    {
        params.settings.filter = filter;
        for (std::uint32_t i = 0; i < fit.count; ++i)
        {
            CAPTURE(i);
            const ShadowCascade &cascade = fit.cascades[i];
            for (const float distance : {0.1f, 1.f, kFarBlocker, 50.f})
            {
                CAPTURE(distance);
                const float step = CascadePcssTapStepUv(cascade, params.settings, distance);
                CHECK(step * kVogelFilterRadiusTaps * 2.f * cascade.extent <= kMaxPenumbraWorld + 1e-4f);
            }
        }
    }
}

namespace
{
// 1080p, the gate resolution. A seam's visibility is a screen-space fact, so
// the figures below are only true against a stated camera.
constexpr float kGateScreenHeight = 1080.f;

/// The coarsest a cascade's texels get at the seam it takes over at, in screen
/// pixels — the incoming, coarser side, which is what decides whether the step
/// shows at all.
float WorstSeamPixels(const CascadeFit &fit)
{
    float worst = 0.f;
    for (std::uint32_t i = 1; i < fit.count; ++i)
    {
        worst = std::max(worst, CascadeTexelScreenPixels(fit.cascades[i], fit.cascades[i - 1].splitFarView,
                                                         kGateScreenHeight, kTanHalfFov));
    }
    return worst;
}
} // namespace

TEST_CASE("Adding cascades makes the seams smaller")
{
    // The property the split distribution exists for. Spacing the splits from
    // the camera's near plane leaves the near ones almost uniformly placed, so
    // their ratios do not shrink as cascades are added and the worst seam sits
    // where it is however many are paid for — eight cascades measured within a
    // few percent of four. Measured from kSplitDistributionNear the ratio is
    // constant and falls with the count, which is what makes the knob worth
    // having.
    CascadeFitParams params = DefaultParams();
    params.settings.resolution = 2048;
    params.settings.maxDistance = 80.f;

    params.settings.cascadeCount = 4;
    const float four = WorstSeamPixels(FitCascades(params));
    params.settings.cascadeCount = 8;
    const float eight = WorstSeamPixels(FitCascades(params));

    CHECK(four > 0.f);
    CHECK(eight < four * 0.75f);

    // And monotonically in between, so every cascade paid for buys something.
    float previous = four;
    for (std::uint32_t count = 5; count <= 8; ++count)
    {
        params.settings.cascadeCount = count;
        const float seam = WorstSeamPixels(FitCascades(params));
        CHECK(seam < previous);
        previous = seam;
    }
}

TEST_CASE("Cascade zero still covers the camera's near plane")
{
    // Moving where the splits are distributed must not leave close geometry
    // with no cascade to be shadowed by — the distribution starts at
    // kSplitDistributionNear, the coverage does not.
    CascadeFitParams params = DefaultParams();
    params.nearZ = 0.05f;
    REQUIRE(params.nearZ < kSplitDistributionNear);

    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count > 0);
    CHECK(fit.cascades[0].splitNearView == doctest::Approx(params.nearZ));

    // A point just past the near plane, dead ahead, projects inside cascade
    // zero's clip volume rather than in front of it.
    const glm::vec3 justInFront =
        glm::vec3(glm::inverse(params.cameraView) * glm::vec4(0.f, 0.f, -params.nearZ * 1.5f, 1.f));
    const glm::vec3 clip = ToClip(fit.cascades[0], justInFront);
    CHECK(std::abs(clip.x) <= 1.001f);
    CHECK(std::abs(clip.y) <= 1.001f);
    CHECK(clip.z >= -0.001f);
    CHECK(clip.z <= 1.001f);
}

TEST_CASE("Every tier's seams stay inside what a blend band can hide")
{
    // No tier may ship a seam so coarse that no amount of blending reads as a
    // gradient. Ultra is held to the stricter bar it exists for: a seam at the
    // limit of what the gate resolution can resolve, around a pixel, rather
    // than one that is merely small.
    //
    // The bounds carry the keep margin (kCascadePadding): a padded map's texels
    // are that much larger, and the margin is what lets a moving camera keep a
    // cascade instead of redrawing all of them every frame.
    constexpr float kSeamBound = 3.0f * (1.f + kCascadePadding);
    constexpr float kLowSeamBound = 6.5f * (1.f + kCascadePadding);
    constexpr float kUltraSeamBound = 1.15f * (1.f + kCascadePadding);
    CascadeFitParams params = DefaultParams();
    for (std::uint32_t i = 0; i < kShadowTierCount; ++i)
    {
        const auto tier = static_cast<ShadowTier>(i);
        params.settings = TierSettings(tier).sun;
        const float seam = WorstSeamPixels(FitCascades(params));
        CHECK(seam <= (tier == ShadowTier::Low ? kLowSeamBound : kSeamBound));
        if (tier == ShadowTier::Ultra)
        {
            CHECK(seam <= kUltraSeamBound);
        }
    }

    // The band crossing it is a real distance, not a token one — and the
    // ceiling reaches a whole cascade, which is the cheap way to trade filter
    // cost for smoothness instead of buying another cascade.
    CHECK(SunShadowSettings{}.cascadeBlend >= 0.25f);
    CHECK(kMaxCascadeBlend >= 1.0f);
}

TEST_CASE("A vertical sun still produces a usable basis")
{
    // Straight down is both the most likely sun angle and the one where the
    // conventional up axis is parallel to the light.
    for (const glm::vec3 direction : {glm::vec3(0.f, -1.f, 0.f), glm::vec3(0.f, 1.f, 0.f)})
    {
        const glm::mat4 rotation = LightRotation(direction);
        for (std::int32_t row = 0; row < 4; ++row)
        {
            for (std::int32_t column = 0; column < 4; ++column)
            {
                CHECK(std::isfinite(rotation[column][row]));
            }
        }
        // The light travels along light space's -Z, which is what lets an
        // ordinary ortho projection be built against it.
        const glm::vec3 mapped = glm::vec3(rotation * glm::vec4(glm::normalize(direction), 0.f));
        CHECK(mapped.z == doctest::Approx(-1.f));
    }

    // A zero direction comes straight from a hand-edited level file.
    CascadeFitParams params = DefaultParams();
    params.lightDirection = glm::vec3(0.f);
    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count == params.settings.cascadeCount);
    for (std::uint32_t i = 0; i < fit.count; ++i)
    {
        CHECK(std::isfinite(fit.cascades[i].radius));
        CHECK(std::isfinite(fit.cascades[i].depthRange));
        CHECK(std::isfinite(fit.cascades[i].viewProjection[3][3]));
    }
}

TEST_CASE("A degenerate camera range fits nothing rather than something wrong")
{
    CascadeFitParams params = DefaultParams();

    params.settings.enabled = false;
    CHECK(FitCascades(params).count == 0);

    params.settings.enabled = true;
    params.nearZ = 50.f;
    params.farZ = 50.f;
    CHECK(FitCascades(params).count == 0);

    // A shadow distance inside the near plane leaves nothing to cover.
    params.nearZ = 30.f;
    params.farZ = 200.f;
    params.settings.maxDistance = kMinShadowDistance;
    CHECK(FitCascades(params).count == 0);
}

TEST_CASE("A cascade's volume contains its own ortho box")
{
    const CascadeFitParams params = DefaultParams();
    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count == params.settings.cascadeCount);

    // Light space's axes, back in world. A cascade's ortho box is a cube of
    // half-extent `radius` on these, centred on `center` — the corners are what
    // the depth pass rasterizes into, and a bound that cut them would drop
    // casters the draw list still keeps.
    const glm::mat4 toWorld = glm::transpose(LightRotation(params.lightDirection));
    const glm::vec3 axes[3] = {glm::vec3(toWorld * glm::vec4(1.f, 0.f, 0.f, 0.f)),
                               glm::vec3(toWorld * glm::vec4(0.f, 1.f, 0.f, 0.f)),
                               glm::vec3(toWorld * glm::vec4(0.f, 0.f, 1.f, 0.f))};

    for (std::uint32_t i = 0; i < fit.count; ++i)
    {
        CAPTURE(i);
        const ShadowCascade &cascade = fit.cascades[i];
        const Assisi::Geometry::BoundingSphere bounds = CascadeVolumeBounds(cascade);
        REQUIRE(bounds.radius > 0.f);

        for (int32_t corner = 0; corner < 8; ++corner)
        {
            const glm::vec3 offset = ((corner & 1) != 0 ? axes[0] : -axes[0]) +
                                     ((corner & 2) != 0 ? axes[1] : -axes[1]) +
                                     ((corner & 4) != 0 ? axes[2] : -axes[2]);
            const glm::vec3 point = cascade.center + offset * cascade.radius;
            CHECK(glm::length(point - bounds.center) <= bounds.radius + 1e-3f);
        }
    }
}

TEST_CASE("Every cascade gets a volume, in its own order")
{
    const CascadeFitParams params = DefaultParams();
    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count == params.settings.cascadeCount);

    std::array<Assisi::Geometry::BoundingSphere, kMaxShadowCascades> volumes{};
    const std::uint32_t count = CascadeVolumeBounds(fit, volumes);
    REQUIRE(count == fit.count);

    // The order is the meaning: a caster's mask names its cascade by index.
    for (std::uint32_t i = 0; i < count; ++i)
    {
        CAPTURE(i);
        CHECK(volumes[i].center == fit.cascades[i].center);
        CHECK(volumes[i].radius == doctest::Approx(CascadeVolumeBounds(fit.cascades[i]).radius));
    }

    // A span shorter than the fit takes what fits rather than writing past it.
    CHECK(CascadeVolumeBounds(fit, std::span<Assisi::Geometry::BoundingSphere>(volumes.data(), 1)) == 1u);
    CHECK(CascadeVolumeBounds(fit, std::span<Assisi::Geometry::BoundingSphere>{}) == 0u);
}

TEST_CASE("A caster past the shadow distance cannot reach the volume")
{
    const CascadeFitParams params = DefaultParams();
    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count > 0);
    // The last cascade is the furthest-reaching one, so a caster that cannot
    // reach this reaches none of them.
    const Assisi::Geometry::BoundingSphere bounds = CascadeVolumeBounds(fit.cascades[fit.count - 1u]);
    REQUIRE(bounds.radius > 0.f);

    // Kilometres out, in the plane across the light. This is the whole of what
    // maxDistance is supposed to buy and what the gather never spent.
    const Assisi::Geometry::BoundingSphere far{.center = glm::vec3(5000.f, 0.f, -5000.f), .radius = 1.f};
    CHECK_FALSE(CasterReachesShadowedVolume(far, bounds, params.lightDirection));

    // Down-light of the volume: the sweep runs the other way, so nothing here
    // casts back into it however close it is.
    const Assisi::Geometry::BoundingSphere behind{
        .center = bounds.center + glm::normalize(params.lightDirection) * (bounds.radius * 4.f), .radius = 1.f};
    CHECK_FALSE(CasterReachesShadowedVolume(behind, bounds, params.lightDirection));
}

TEST_CASE("A caster up-light of the volume reaches it, wherever the camera looks")
{
    const CascadeFitParams params = DefaultParams();
    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count > 0);
    const Assisi::Geometry::BoundingSphere bounds = CascadeVolumeBounds(fit.cascades[fit.count - 1u]);
    REQUIRE(bounds.radius > 0.f);

    const glm::vec3 light = glm::normalize(params.lightDirection);

    // Far enough up-light that the caster's own sphere is nowhere near the
    // volume — the sweep is the only thing that keeps it, which is the case
    // WithoutNearPlane() and the cascade pipeline's depth clamp exist for.
    const glm::vec3 upLight = bounds.center - light * (bounds.radius * 4.f);
    const Assisi::Geometry::BoundingSphere overhead{.center = upLight, .radius = 1.f};
    REQUIRE(glm::length(overhead.center - bounds.center) > bounds.radius + overhead.radius);
    CHECK(CasterReachesShadowedVolume(overhead, bounds, params.lightDirection));

    // The camera looks down -Z from the origin, so this one is behind it. A
    // caster the camera cannot see still casts into what it can.
    CHECK(upLight.z > 0.f);

    // Inside the volume, which no direction may reject.
    const Assisi::Geometry::BoundingSphere inside{.center = bounds.center, .radius = 1.f};
    CHECK(CasterReachesShadowedVolume(inside, bounds, params.lightDirection));
}

TEST_CASE("An unfitted cascade set bounds nothing, and nothing reaches it")
{
    std::array<Assisi::Geometry::BoundingSphere, kMaxShadowCascades> volumes{};
    CHECK(CascadeVolumeBounds(CascadeFit{}, volumes) == 0u);

    const Assisi::Geometry::BoundingSphere bounds = CascadeVolumeBounds(ShadowCascade{});
    CHECK(bounds.radius == 0.f);

    const Assisi::Geometry::BoundingSphere caster{.center = glm::vec3(0.f), .radius = 1.f};
    CHECK_FALSE(CasterReachesShadowedVolume(caster, bounds, glm::vec3(0.f, -1.f, 0.f)));

    // And a caster classified against nothing is a member of nothing, which is
    // what the gather drops rather than hands to a view.
    CHECK(ShadowCasterViewMask(caster, std::span<const Assisi::Geometry::BoundingSphere>{},
                               glm::vec3(0.f, -1.f, 0.f)) == 0u);
}

TEST_CASE("A caster is classified into the volumes it reaches and no others")
{
    // Two volumes far apart across the light, so a caster over one is nowhere
    // near the other and the answer is unambiguous.
    const glm::vec3 light = glm::normalize(glm::vec3(0.f, -1.f, 0.f));
    const Assisi::Geometry::BoundingSphere volumes[] = {
        {.center = glm::vec3(0.f), .radius = 10.f},
        {.center = glm::vec3(1000.f, 0.f, 0.f), .radius = 10.f},
    };

    // Up-light of the second, which the sweep is what keeps: the caster's own
    // sphere is a hundred radii away from it.
    const Assisi::Geometry::BoundingSphere overhead{.center = glm::vec3(1000.f, 500.f, 0.f), .radius = 1.f};
    CHECK(ShadowCasterViewMask(overhead, volumes, light) == 0b10u);

    const Assisi::Geometry::BoundingSphere inside{.center = glm::vec3(0.f), .radius = 1.f};
    CHECK(ShadowCasterViewMask(inside, volumes, light) == 0b01u);

    // Between them and reaching neither.
    const Assisi::Geometry::BoundingSphere between{.center = glm::vec3(500.f, 500.f, 0.f), .radius = 1.f};
    CHECK(ShadowCasterViewMask(between, volumes, light) == 0u);

    // A caster large enough to cover both is in both: the mask is a membership,
    // not a choice of one.
    const Assisi::Geometry::BoundingSphere wide{.center = glm::vec3(500.f, 500.f, 0.f), .radius = 600.f};
    CHECK(ShadowCasterViewMask(wide, volumes, light) == 0b11u);
}

TEST_CASE("A caster's classification agrees with the sweep it stands for")
{
    // The mask is exactly the per-volume test, run once — a mask that said
    // anything else would be a second cull with its own answer.
    const CascadeFitParams params = DefaultParams();
    const CascadeFit fit = FitCascades(params);
    REQUIRE(fit.count > 1);

    std::array<Assisi::Geometry::BoundingSphere, kMaxShadowCascades> volumes{};
    const std::uint32_t count = CascadeVolumeBounds(fit, volumes);
    const std::span<const Assisi::Geometry::BoundingSphere> span(volumes.data(), count);

    for (const glm::vec3 center : {glm::vec3(0.f, 2.f, -5.f), glm::vec3(0.f, 40.f, -60.f),
                                   glm::vec3(0.f, 0.f, 30.f), glm::vec3(4000.f, 0.f, -4000.f)})
    {
        CAPTURE(center.x);
        CAPTURE(center.z);
        const Assisi::Geometry::BoundingSphere caster{.center = center, .radius = 1.f};
        const std::uint32_t mask = ShadowCasterViewMask(caster, span, params.lightDirection);
        for (std::uint32_t i = 0; i < count; ++i)
        {
            CAPTURE(i);
            CHECK(((mask >> i) & 1u) ==
                  (CasterReachesShadowedVolume(caster, volumes[i], params.lightDirection) ? 1u : 0u));
        }
    }
}

TEST_CASE("A caster that changes shape where it stands changes its shadow's signature")
{
    // A skinned mesh posing in place keeps its matrix and, often, its sphere; a
    // signature that missed its shape would keep a layer that shows the old pose.
    const glm::mat4 world = glm::translate(glm::mat4(1.f), glm::vec3(1.f, 2.f, 3.f));
    constexpr std::uint64_t kOnePose = 11;
    constexpr std::uint64_t kAnotherPose = 12;
    ShadowMover before{.casterId = 7, .worldSphere = {.center = glm::vec3(1.f), .radius = 1.f}};
    ShadowMover after = before;
    before.poseHash = ShadowPoseHash(world, kOnePose);
    after.poseHash = ShadowPoseHash(world, kAnotherPose);

    CHECK(ShadowMoverSignature(before) != ShadowMoverSignature(after));
    CHECK(ShadowPoseHash(world, kOnePose) == ShadowPoseHash(world, kOnePose));
}

namespace
{
CascadeFitParams ZoomedParams(float fovDegrees)
{
    CascadeFitParams params = DefaultParams();
    params.tanHalfFovY = std::tan(glm::radians(fovDegrees) * 0.5f);
    params.farZ = 2000.f;
    return params;
}
} // namespace

TEST_CASE("Only a narrow view has zoom maps, and it does not flicker between")
{
    CHECK(FitCascades(ZoomedParams(60.f)).zoomCount == 0u);
    CHECK(FitCascades(ZoomedParams(40.f)).zoomCount == 0u);
    CHECK(FitCascades(ZoomedParams(25.f)).zoomCount == kMaxZoomShadowMaps);
    CHECK(FitCascades(ZoomedParams(8.f)).zoomCount == kMaxZoomShadowMaps);

    // Narrowing and widening again: having them keeps them a little longer, so
    // somewhere in between the answer depends on which it was.
    bool sticky = false;
    for (float fov = 25.f; fov < 40.f; fov += 0.25f)
    {
        CascadeFitParams params = ZoomedParams(fov);
        const std::uint32_t fresh = FitCascades(params).zoomCount;
        params.zoomed = true;
        const std::uint32_t kept = FitCascades(params).zoomCount;
        CHECK(kept >= fresh);
        sticky |= kept > fresh;
    }
    CHECK(sticky);
}

TEST_CASE("Zoom maps take over from the last cascades, sharper, and leave them as they were")
{
    const CascadeFit plain = FitCascades(ZoomedParams(60.f));
    for (const float fov : {8.f, 15.f, 25.f})
    {
        CAPTURE(fov);
        const CascadeFit fit = FitCascades(ZoomedParams(fov));
        REQUIRE(fit.CascadeCount() == plain.count);
        for (std::uint32_t i = 0; i < plain.count; ++i)
        {
            CHECK(fit.cascades[i].viewProjection == plain.cascades[i].viewProjection);
        }

        const std::uint32_t replaced = plain.count - kMaxZoomShadowMaps;
        const ShadowCascade &first = fit.cascades[plain.count];
        CHECK(first.splitNearView == doctest::Approx(fit.cascades[replaced].splitNearView));
        CHECK(first.splitFarView == doctest::Approx(fit.cascades[plain.count + 1].splitNearView));
        CHECK(first.worldUnitsPerTexel < fit.cascades[plain.count - 1].worldUnitsPerTexel);
    }
}

TEST_CASE("A zoom map holds its stretch of the view, and room to swing")
{
    const float fov = 8.f;
    CascadeFitParams params = ZoomedParams(fov);
    const CascadeFit drawn = FitCascades(params);
    REQUIRE(drawn.zoomCount == kMaxZoomShadowMaps);

    // Five degrees to the side is most of what the scope shows.
    for (const float turn : {0.f, 5.f, -5.f})
    {
        CAPTURE(turn);
        const float radians = glm::radians(turn);
        const glm::mat4 inverseView =
            glm::inverse(View(glm::vec3(0.f), glm::vec3(std::sin(radians), 0.f, -std::cos(radians))));
        for (std::uint32_t i = drawn.CascadeCount(); i < drawn.count; ++i)
        {
            for (const float depth : {drawn.cascades[i].splitNearView, drawn.cascades[i].splitFarView})
            {
                const float up = depth * params.tanHalfFovY;
                for (const float side : {-1.f, 1.f})
                {
                    const glm::vec3 corner = glm::vec3(inverseView * glm::vec4(side * up * kAspect, up, -depth, 1.f));
                    const glm::vec3 clip = ToClip(drawn.cascades[i], corner);
                    CHECK(std::abs(clip.x) <= 1.f);
                    CHECK(std::abs(clip.y) <= 1.f);
                    CHECK(clip.z >= 0.f);
                    CHECK(clip.z <= 1.f);
                }
            }
        }
    }
}

TEST_CASE("Zooming in carries the shadows further, up to a limit")
{
    const float ordinary = kTanHalfFov;
    CHECK(ZoomReach(80.f, ordinary) == doctest::Approx(80.f));
    CHECK(ZoomReach(80.f, ordinary * 2.f) == doctest::Approx(80.f));
    CHECK(ZoomReach(80.f, ordinary / 2.f) == doctest::Approx(160.f));
    CHECK(ZoomReach(80.f, ordinary / 20.f) == doctest::Approx(kMaxZoomReach));
    // A shadow distance past the limit is the player's, and is kept.
    CHECK(ZoomReach(450.f, ordinary / 20.f) == doctest::Approx(450.f));
    CHECK(ZoomReach(80.f, 0.f) == doctest::Approx(80.f));

    CascadeFitParams params = ZoomedParams(8.f);
    CascadeFit fit = FitCascades(params);
    CHECK(fit.cascades[fit.count - 1].splitFarView == doctest::Approx(kMaxZoomReach));
    // And never past what the camera draws.
    params.farZ = 120.f;
    fit = FitCascades(params);
    CHECK(fit.cascades[fit.count - 1].splitFarView == doctest::Approx(120.f));
}

TEST_CASE("Zoom maps fit a view with fewer cascades than there are of them")
{
    CascadeFitParams params = ZoomedParams(8.f);
    params.settings.cascadeCount = 1;
    const CascadeFit fit = FitCascades(params);
    CHECK(fit.CascadeCount() == 1u);
    CHECK(fit.zoomCount == 1u);
    params.settings.cascadeCount = kMaxShadowCascades;
    CHECK(FitCascades(params).count == kMaxSunShadowMaps);
}
