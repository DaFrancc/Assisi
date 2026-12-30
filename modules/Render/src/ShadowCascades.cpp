/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/ShadowCascades.hpp>

#include <Assisi/Core/ContentHash.hpp>
#include <Assisi/Math/Float.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace Assisi::Render
{
namespace
{
/// A near plane of zero would make the logarithmic split term `pow(far/0, t)`,
/// which is inf, and every split after it NaN. Cameras validate their near
/// plane, so this is belt and braces rather than an expected path.
constexpr float kMinNearZ = 1.0e-4f;

/// Below this the slice has no depth and the sphere fit's `t` divides by zero.
constexpr float kMinSliceLength = 1.0e-6f;

/// glm::normalize of a zero vector is NaN, and a zero light direction reaches
/// here straight from a hand-edited level file.
constexpr glm::vec3 kFallbackLightDirection{0.f, -1.f, 0.f};

/// tan(fovY / 2) of a view that is not zoomed in: 60 degrees, a camera's default.
constexpr float kUnzoomedTanHalfFovY = 0.5773503f;

glm::vec3 SafeLightDirection(const glm::vec3 &direction)
{
    const float lengthSq = glm::dot(direction, direction);
    return lengthSq > 0.f && Math::IsFinite(lengthSq) ? direction / std::sqrt(lengthSq) : kFallbackLightDirection;
}

/// CasterReachesShadowedVolume for a @p light direction already of unit length,
/// so a caller testing one caster against several volumes normalises it once.
bool SweepReachesVolume(const Geometry::BoundingSphere &caster, const Geometry::BoundingSphere &volume,
                        const glm::vec3 &light)
{
    // Nothing is fitted, so there is nothing to cast into.
    if (!(volume.radius > 0.f))
    {
        return false;
    }

    const glm::vec3 toVolume = volume.center - caster.center;

    // Where the sweep comes closest. Clamped at zero because the sweep starts at
    // the caster and runs down-light forever: a caster past the volume in the
    // light's own direction casts away from it, not into it.
    const float along = std::max(glm::dot(toVolume, light), 0.f);
    const glm::vec3 offset = toVolume - light * along;
    const float reach = caster.radius + volume.radius;
    return glm::dot(offset, offset) <= reach * reach;
}
} // namespace

std::uint64_t ShadowMoverSignature(const ShadowMover &mover)
{
    const std::array<float, 4> sphere{mover.worldSphere.center.x, mover.worldSphere.center.y,
                                      mover.worldSphere.center.z, mover.worldSphere.radius};
    std::array<std::byte, sizeof(mover.casterId) + sizeof(sphere) + sizeof(mover.poseHash)> bytes{};
    std::memcpy(bytes.data(), &mover.casterId, sizeof(mover.casterId));
    std::memcpy(bytes.data() + sizeof(mover.casterId), sphere.data(), sizeof(sphere));
    std::memcpy(bytes.data() + sizeof(mover.casterId) + sizeof(sphere), &mover.poseHash, sizeof(mover.poseHash));
    return Core::ContentHash64(bytes);
}

std::uint64_t ShadowPoseHash(const glm::mat4 &world)
{
    std::array<std::byte, sizeof(glm::mat4)> bytes{};
    std::memcpy(bytes.data(), &world, sizeof(world));
    return Core::ContentHash64(bytes);
}

std::uint64_t ShadowPoseHash(const glm::mat4 &world, std::uint64_t shapeHash)
{
    std::array<std::byte, sizeof(glm::mat4) + sizeof(shapeHash)> bytes{};
    std::memcpy(bytes.data(), &world, sizeof(world));
    std::memcpy(bytes.data() + sizeof(world), &shapeHash, sizeof(shapeHash));
    return Core::ContentHash64(bytes);
}

float PracticalSplitDistance(float nearZ, float farZ, std::uint32_t index, std::uint32_t count, float lambda)
{
    const float safeNear = std::max(nearZ, kMinNearZ);
    const float safeFar = std::max(farZ, safeNear);
    if (count == 0u || index == 0u)
    {
        return safeNear;
    }
    if (index >= count)
    {
        return safeFar;
    }

    const float t = static_cast<float>(index) / static_cast<float>(count);
    const float uniform = safeNear + (safeFar - safeNear) * t;
    const float logarithmic = safeNear * std::pow(safeFar / safeNear, t);
    const float weight = std::clamp(lambda, kMinSplitLambda, kMaxSplitLambda);
    return weight * logarithmic + (1.f - weight) * uniform;
}

Geometry::BoundingSphere FrustumSliceSphere(const glm::mat4 &inverseCameraView, float tanHalfFovY, float aspectRatio,
                                            float nearView, float farView)
{
    // The camera looks down its own -Z, so the inverse view's third column
    // points backwards; its fourth is the eye.
    const glm::vec3 forward = -glm::vec3(inverseCameraView[2]);
    const glm::vec3 eye = glm::vec3(inverseCameraView[3]);

    // Radius of the disc a frustum cap subtends at distance d: the half-height
    // and half-width are d * tanHalfFovY and that times the aspect, so the
    // corner is d * tanHalfFovY * sqrt(1 + aspect^2) from the axis. Depends on
    // nothing about the camera's orientation, which is the whole invariant.
    const float cornerScale = tanHalfFovY * std::sqrt(1.f + aspectRatio * aspectRatio);
    const float nearRadius = nearView * cornerScale;
    const float farRadius = farView * cornerScale;

    const glm::vec3 nearCenter = eye + forward * nearView;
    const float length = farView - nearView;
    if (length <= kMinSliceLength)
    {
        return Geometry::BoundingSphere{.center = nearCenter, .radius = std::max(nearRadius, farRadius)};
    }

    // The centre sits on the view axis where the two caps' corners are
    // equidistant: t^2 + rn^2 == (L - t)^2 + rf^2.
    float t = (length * length + farRadius * farRadius - nearRadius * nearRadius) / (2.f * length);

    // Outside the slice, one cap's corners enclose the other's and the sphere
    // is that cap's circumscribed one. Clamping rather than solving again keeps
    // the branch to a compare, at the cost of a sphere that is enclosing but no
    // longer minimal — which only widens texels, never drops geometry.
    t = std::clamp(t, 0.f, length);

    const glm::vec3 center = nearCenter + forward * t;
    const float radius = std::sqrt(std::max(t * t + nearRadius * nearRadius,
                                            (length - t) * (length - t) + farRadius * farRadius));
    return Geometry::BoundingSphere{.center = center, .radius = radius};
}

glm::mat4 LightRotation(const glm::vec3 &lightDirection)
{
    const glm::vec3 direction = SafeLightDirection(lightDirection);
    // A sun straight overhead is the common case, and it is exactly where a +Y
    // up axis is parallel to the light and lookAt degenerates.
    const glm::vec3 up = std::abs(direction.y) > 0.99f ? glm::vec3(0.f, 0.f, 1.f) : glm::vec3(0.f, 1.f, 0.f);
    return glm::lookAt(glm::vec3(0.f), direction, up);
}

namespace
{
/// How close to a lattice line counts as being on it, in texels.
///
/// The rotation is exact but the round trip through it is not: a point snapped
/// to a whole texel comes back a few ulps to either side of one. Landing a
/// hair below sends floor() to the texel beneath, so the snap moves a point
/// that was already on the lattice — and the cascade lurches a texel between
/// two frames whose input differed by nothing.
///
/// A thousandth of a texel is far below anything the shadow can resolve and far
/// above the round trip's error over any coordinate a level reaches.
constexpr float kSnapTexelTolerance = 1e-3f;

/// @brief @p quotient rounded down to a whole texel, snapping to the nearest
/// lattice line when it is within tolerance of one.
[[nodiscard]] float FloorTexel(float quotient)
{
    const float nearest = std::round(quotient);
    return std::abs(quotient - nearest) < kSnapTexelTolerance ? nearest : std::floor(quotient);
}
} // namespace

glm::vec3 SnapToTexelGrid(const glm::vec3 &center, const glm::mat4 &lightRotation, float worldUnitsPerTexel)
{
    if (!(worldUnitsPerTexel > 0.f) || !Math::IsFinite(worldUnitsPerTexel))
    {
        return center;
    }

    glm::vec3 lightSpace = glm::vec3(lightRotation * glm::vec4(center, 1.f));
    lightSpace.x = FloorTexel(lightSpace.x / worldUnitsPerTexel) * worldUnitsPerTexel;
    lightSpace.y = FloorTexel(lightSpace.y / worldUnitsPerTexel) * worldUnitsPerTexel;

    // The rotation has no translation, so its inverse is its transpose exactly.
    // What error there is comes from the two multiplies, which is what the
    // tolerance above absorbs.
    return glm::vec3(glm::transpose(lightRotation) * glm::vec4(lightSpace, 1.f));
}

float ZoomReach(float shadowDistance, float tanHalfFovY)
{
    if (!(tanHalfFovY > 0.f))
    {
        return shadowDistance;
    }
    const float zoom = std::max(kUnzoomedTanHalfFovY / tanHalfFovY, 1.f);
    return std::max(shadowDistance, std::min(shadowDistance * zoom, kMaxZoomReach));
}

namespace
{
/// The light's own axes, which every map of a frame is laid out on.
struct LightBasis
{
    glm::mat4 rotation{1.f};
    glm::vec3 direction{0.f};
};

/// The stretch of distance from the camera a map is read over.
struct Stretch
{
    float near = 0.f;
    float far = 0.f;
};

/// A map of @p resolution texels a side over @p sphere and @p padding of its
/// radius around it.
ShadowCascade FitMap(const LightBasis &light, const Geometry::BoundingSphere &sphere, float padding,
                     const Stretch &stretch, std::uint32_t resolution)
{
    // The box is the padded sphere, the same size along the light as across
    // it, so the depth range equals the box's width — the identity the
    // shader's contact-hardening scale rests on.
    const float extent = sphere.radius * (1.f + padding);

    // The box is 2 * extent across and `resolution` texels wide, so this is
    // what one texel covers — the scale every bias in this map is quoted in.
    const float worldUnitsPerTexel = 2.f * extent / static_cast<float>(resolution);
    const glm::vec3 center = SnapToTexelGrid(sphere.center, light.rotation, worldUnitsPerTexel);

    // The box's own extent along the light, and nothing more. A caster
    // upstream of the near plane still reaches the map: the depth pass clamps
    // it onto the plane rather than letting it clip, which costs it
    // an ordering it does not need — nothing upstream of the near plane is a
    // receiver in this view.
    //
    // The range stays the box's because every depth-unit bias is quoted
    // against it. Stretching it to reach the furthest caster in the scene
    // makes the range the scene's extent for every map, which a float
    // map absorbs and a 16-bit one does not: the quantisation step grows
    // with it until it passes the constant bias meant to cover it.
    const float depthRange = 2.f * extent;

    // The eye moves only along the light, so its light-space XY still match
    // the snapped centre's and the texel lattice survives the pull-back.
    const glm::vec3 eye = center - light.direction * extent;
    const glm::mat4 lightView = light.rotation * glm::translate(glm::mat4(1.f), -eye);
    const glm::mat4 lightProjection = glm::ortho(-extent, extent, -extent, extent, 0.f, depthRange);

    return ShadowCascade{.viewProjection = lightProjection * lightView,
                         .center = center,
                         .radius = sphere.radius,
                         .extent = extent,
                         .splitNearView = stretch.near,
                         .splitFarView = stretch.far,
                         .worldUnitsPerTexel = worldUnitsPerTexel,
                         .depthRange = depthRange};
}

/// Adds the zoom maps to @p fit's cascades where they are worth having. They
/// take over from the last kMaxZoomShadowMaps cascades, which are the coarsest,
/// and from there reach as far as the zoom does.
void AddZoomMaps(const CascadeFitParams &params, const SunShadowSettings &settings, const LightBasis &light,
                 CascadeFit &fit)
{
    const glm::mat4 inverseCameraView = glm::inverse(params.cameraView);
    const std::uint32_t cascades = fit.count;
    const ShadowCascade &farthest = fit.cascades[cascades - 1u];
    const Geometry::BoundingSphere ahead = FrustumSliceSphere(inverseCameraView, params.tanHalfFovY, params.aspectRatio,
                                                              farthest.splitNearView, farthest.splitFarView);
    const float gain = farthest.extent / (ahead.radius * (1.f + kZoomPadding));
    if (!(gain >= (params.zoomed ? kZoomGainOff : kZoomGainOn)))
    {
        return;
    }

    const std::uint32_t maps = std::min(kMaxZoomShadowMaps, cascades);
    const float from = fit.cascades[cascades - maps].splitNearView;
    const float reach = std::min(params.farZ, ZoomReach(settings.maxDistance, params.tanHalfFovY));
    for (std::uint32_t i = 0; i < maps; ++i)
    {
        const Stretch stretch{.near = PracticalSplitDistance(from, reach, i, maps, kMaxSplitLambda),
                              .far = PracticalSplitDistance(from, reach, i + 1u, maps, kMaxSplitLambda)};
        const Geometry::BoundingSphere sphere =
            FrustumSliceSphere(inverseCameraView, params.tanHalfFovY, params.aspectRatio, stretch.near, stretch.far);
        fit.cascades[cascades + i] = FitMap(light, sphere, kZoomPadding, stretch, settings.resolution);
    }
    fit.count = cascades + maps;
    fit.zoomCount = maps;
}
} // namespace

CascadeFit FitCascades(const CascadeFitParams &params)
{
    CascadeFit fit;

    const SunShadowSettings settings = Sanitized(params.settings);
    if (!settings.enabled)
    {
        return fit;
    }

    const float nearZ = std::max(params.nearZ, kMinNearZ);
    // The shadow distance caps the camera's far plane rather than replacing it:
    // a camera that sees less than the shadow distance shadows only what it sees.
    const float farZ = std::min(params.farZ, settings.maxDistance);
    if (!(farZ > nearZ))
    {
        return fit;
    }

    const glm::vec3 camera = glm::vec3(glm::inverse(params.cameraView)[3]);
    const LightBasis light{.rotation = LightRotation(params.lightDirection),
                           .direction = SafeLightDirection(params.lightDirection)};

    // The distribution is measured from here rather than from the camera's near
    // plane, so a logarithmic split has a sane ratio to work with instead of one
    // that spends its first two cascades inside arm's reach. Clamped under half
    // the shadow distance so a short one still gets a distribution rather than a
    // single degenerate step.
    const float distributionNear = std::clamp(kSplitDistributionNear, nearZ, farZ * 0.5f);

    for (std::uint32_t i = 0; i < settings.cascadeCount; ++i)
    {
        // Cascade zero covers from the camera, whatever the distribution says:
        // moving where the splits are placed must not leave close geometry with
        // no cascade to be shadowed by.
        const Stretch stretch{
            .near =
                i == 0 ? nearZ
                       : PracticalSplitDistance(distributionNear, farZ, i, settings.cascadeCount, settings.splitLambda),
            .far = PracticalSplitDistance(distributionNear, farZ, i + 1u, settings.cascadeCount, settings.splitLambda)};
        const Geometry::BoundingSphere sphere{.center = camera, .radius = stretch.far};
        fit.cascades[i] = FitMap(light, sphere, kCascadePadding, stretch, settings.resolution);
    }
    fit.count = settings.cascadeCount;

    AddZoomMaps(params, settings, light, fit);
    return fit;
}

namespace
{
/// Half the diagonal of a unit cube: what a cascade's extent becomes when the
/// sphere wanted is the one around its ortho box rather than inside it.
constexpr float kBoxCircumradiusPerHalfExtent = 1.7320508f;
} // namespace

Geometry::BoundingSphere CascadeVolumeBounds(const ShadowCascade &cascade)
{
    // The box the map covers, margin included: a kept map is read over all of
    // it as the camera drifts, so a caster anywhere in it has to be drawn.
    return Geometry::BoundingSphere{.center = cascade.center,
                                    .radius = cascade.extent * kBoxCircumradiusPerHalfExtent};
}

std::uint32_t CascadeVolumeBounds(const CascadeFit &fit, std::span<Geometry::BoundingSphere> out)
{
    const std::uint32_t count =
        std::min({fit.count, static_cast<std::uint32_t>(out.size()), static_cast<std::uint32_t>(kMaxSunShadowMaps)});
    for (std::uint32_t i = 0; i < count; ++i)
    {
        out[i] = CascadeVolumeBounds(fit.cascades[i]);
    }
    return count;
}

std::uint32_t ShadowCasterViewMask(const Geometry::BoundingSphere &caster,
                                   std::span<const Geometry::BoundingSphere> volumes,
                                   const glm::vec3 &lightDirection)
{
    const auto count = static_cast<std::uint32_t>(std::min<std::size_t>(volumes.size(), kShadowViewMaskBits));
    const glm::vec3 light = SafeLightDirection(lightDirection);
    std::uint32_t mask = 0;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        mask |= SweepReachesVolume(caster, volumes[i], light) ? (1u << i) : 0u;
    }
    return mask;
}

bool CasterReachesShadowedVolume(const Geometry::BoundingSphere &caster, const Geometry::BoundingSphere &volume,
                                 const glm::vec3 &lightDirection)
{
    return SweepReachesVolume(caster, volume, SafeLightDirection(lightDirection));
}

float CascadeDepthBiasNdc(const ShadowCascade &cascade, const SunShadowSettings &settings)
{
    if (!(cascade.depthRange > 0.f))
    {
        return 0.f;
    }
    const float worldBias = settings.depthBiasTexels * cascade.worldUnitsPerTexel;
    return worldBias / cascade.depthRange;
}

float SlopeBiasClampNdc(const SunShadowSettings &settings)
{
    // Two texels. The slope term is there to cover the depth a caster gains
    // across a texel, which is a real effect at moderate incidence and a runaway
    // one past it; capping at two puts the hand-over to the normal offset near
    // 45 degrees for a slope factor of 2, and bounds the caster-side leak at the
    // same order as the offset's own. A larger cap does not buy less acne — the
    // offset already covers the angles above the hand-over — it only widens the
    // gap under every silhouette, at every resolution, since the cap is a depth
    // and does not shrink when the texels do.
    constexpr float kSlopeBiasClampTexels = 2.f;
    const std::uint32_t resolution = std::max(Sanitized(settings).resolution, 1u);
    return kSlopeBiasClampTexels / static_cast<float>(resolution);
}

float FilterRadiusTaps(ShadowFilter filter)
{
    switch (filter)
    {
    case ShadowFilter::Point:
        // No taps of its own — the bilinear tap's four texels are the whole of
        // the footprint, and CascadePenumbraWorld adds that separately.
        return kPointFilterRadiusTaps;
    case ShadowFilter::Pcf5x5:
        return kPcf5FilterRadiusTaps;
    case ShadowFilter::Vogel:
        return kVogelFilterRadiusTaps;
    case ShadowFilter::Pcf3x3:
    default:
        return kPcf3FilterRadiusTaps;
    }
}

float FilterTapStepUv(const SunShadowSettings &settings)
{
    // The map's own texel. The kernel walks the grid the map actually has, so
    // its world footprint halves every time the resolution doubles.
    return ShadowTexelSizeUv(settings);
}

float ShadowTexelSizeUv(const SunShadowSettings &settings)
{
    return 1.f / static_cast<float>(std::max(Sanitized(settings).resolution, 1u));
}

float CascadeTexelScreenPixels(const ShadowCascade &cascade, float viewDistance, float screenHeight,
                               float tanHalfFovY)
{
    // A world length L at distance d spans L / (2 d tan(fov/2)) of the screen's
    // height, so one texel covers that fraction times the height in pixels.
    const float denominator = 2.f * viewDistance * tanHalfFovY;
    if (!(denominator > 0.f))
    {
        return 0.f;
    }
    return cascade.worldUnitsPerTexel * screenHeight / denominator;
}

float CascadeFilterTapStepUv(const ShadowCascade &cascade, const SunShadowSettings &settings)
{
    const SunShadowSettings safe = Sanitized(settings);
    const float texelUv = ShadowTexelSizeUv(safe);
    const float radiusTaps = FilterRadiusTaps(safe.filter);
    const float boxWidth = 2.f * cascade.extent;
    if (!(radiusTaps > 0.f) || !(boxWidth > 0.f))
    {
        return texelUv;
    }

    // A step of one texel is the ordinary case and the one every near cascade
    // takes. It stops being ordinary in a far cascade, where a texel is tens of
    // centimetres: the kernel then reaches further into the world than the
    // things it is filtering are thick, and its outer taps read past them.
    const float cappedUv = kMaxPenumbraWorld / (radiusTaps * boxWidth);
    return std::min(texelUv, cappedUv);
}

float CascadePenumbraWorld(const ShadowCascade &cascade, const SunShadowSettings &settings)
{
    const SunShadowSettings safe = Sanitized(settings);
    const float boxWidth = 2.f * cascade.extent;
    const float kernelUv = FilterRadiusTaps(safe.filter) * CascadeFilterTapStepUv(cascade, safe);
    // Every tap compares four texels and blends them, so every filter — the
    // one-tap one included — is soft to half a texel before its own kernel adds
    // anything.
    const float bilinearUv = 0.5f / static_cast<float>(std::max(safe.resolution, 1u));
    return (kernelUv + bilinearUv) * boxWidth;
}

float PcssPenumbraUv(float penumbraUvPerDepth, float gapDepth, float maxReachUv)
{
    return std::clamp(penumbraUvPerDepth * gapDepth, 0.f, maxReachUv);
}

SunPcssConstants SunPcssFrameConstants(const SunShadowSettings &settings)
{
    // A texel of the map is 1 / resolution of UV, and — because a cascade's
    // depth range is its box width — the same 1 / resolution of depth.
    const float texelUv = ShadowTexelSizeUv(settings);
    return SunPcssConstants{.penumbraUvPerDepth = kSunPenumbraPerWorldUnit,
                            .maxReachUv = kPcssMaxReachTexels * texelUv,
                            .texelDepth = texelUv};
}

float CascadePcssTapStepUv(const ShadowCascade &cascade, const SunShadowSettings &settings, float blockerDistance)
{
    if (!(cascade.depthRange > 0.f))
    {
        return 0.f;
    }
    const SunPcssConstants constants = SunPcssFrameConstants(Sanitized(settings));
    const float reachUv =
        PcssPenumbraUv(constants.penumbraUvPerDepth, blockerDistance / cascade.depthRange, constants.maxReachUv);
    const float worldCapUv = kMaxPenumbraWorld / (kVogelFilterRadiusTaps * cascade.depthRange);
    return std::min(reachUv / kVogelFilterRadiusTaps, worldCapUv);
}

float CascadeNormalOffsetWorld(const ShadowCascade &cascade, const SunShadowSettings &settings)
{
    // Texels of the cascade's own map, and nothing else. In particular not the
    // filter's reach: a wider kernel is a wider penumbra, and a penumbra is
    // supposed to soften a shadow's edge rather than pull it off its contact.
    // Scaling the offset by the kernel does the second, and does it worst at a
    // concave corner, where the lookup is pushed out of the corner and past the
    // very occluder that shades it — so the tier with the widest filter leaks
    // the most light into the inside of a box. The kernel's own taps are the
    // depth biases' problem; they push along the light and leave the corner
    // where it is.
    const SunShadowSettings safe = Sanitized(settings);
    return safe.normalOffsetTexels * cascade.worldUnitsPerTexel;
}

} // namespace Assisi::Render
