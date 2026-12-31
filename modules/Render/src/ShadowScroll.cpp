/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/ShadowScroll.hpp>

#include <cmath>
#include <cstdlib>

namespace Assisi::Render
{
namespace
{
/// The share of a map's width, and of its depth, that has to stay for a scroll
/// to be worth more than drawing the map whole.
constexpr float kLeastKept = 0.5f;

/// A map moves along the light in whole steps of the 16-bit depth format.
/// Between two of them every kept depth would be rounded again on each scroll,
/// and the error would add up for as long as the map is kept.
constexpr float kDepthSteps = 65535.f;

/// Clip space is two units across a map.
constexpr float kClipWidth = 2.f;
} // namespace

std::optional<ScrolledCascade> ScrollCascade(const ShadowCascade &kept, const ShadowCascade &wanted)
{
    if (!(kept.extent > 0.f) || kept.extent != wanted.extent || kept.radius != wanted.radius ||
        kept.worldUnitsPerTexel != wanted.worldUnitsPerTexel)
    {
        return std::nullopt;
    }

    // Measured from one centre to the other rather than as two places in clip
    // space: far from the origin those are large and their difference is not.
    const glm::mat3 toClip(kept.viewProjection);
    const glm::vec3 moved = toClip * (wanted.center - kept.center);
    const float clipPerTexel = kept.worldUnitsPerTexel / kept.extent;
    const glm::vec3 clip{std::round(moved.x / clipPerTexel) * clipPerTexel,
                         std::round(moved.y / clipPerTexel) * clipPerTexel,
                         std::round(moved.z * kDepthSteps) / kDepthSteps};
    // Written so that a movement that is not a number is not a scroll either.
    constexpr float kFarthestClip = kClipWidth * (1.f - kLeastKept);
    if (!(std::abs(clip.x) <= kFarthestClip && std::abs(clip.y) <= kFarthestClip &&
          std::abs(clip.z) <= 1.f - kLeastKept))
    {
        return std::nullopt;
    }

    ScrolledCascade scrolled;
    scrolled.cascade = wanted;
    // A place's clip position goes down by what the box moved.
    scrolled.cascade.viewProjection = glm::translate(glm::mat4(1.f), -clip) * kept.viewProjection;
    scrolled.cascade.center = kept.center + glm::inverse(toClip) * clip;
    // The map's first row is at clip y = +1, so up in clip space is back in rows.
    scrolled.scroll = ShadowScroll{.texels = glm::ivec2(static_cast<int>(std::lround(clip.x / clipPerTexel)),
                                                        -static_cast<int>(std::lround(clip.y / clipPerTexel))),
                                   .depth = clip.z};
    return scrolled;
}

ShadowScrollParts UncoveredBy(const ShadowScroll &scroll, std::uint32_t resolution, float depthMargin)
{
    ShadowScrollParts out;
    const std::uint32_t columns = static_cast<std::uint32_t>(std::abs(scroll.texels.x));
    const std::uint32_t rows = static_cast<std::uint32_t>(std::abs(scroll.texels.y));
    // Where the kept depth lies in the moved map: at the end it moved away from.
    const std::uint32_t keptLeft = scroll.texels.x < 0 ? columns : 0u;
    const std::uint32_t keptTop = scroll.texels.y < 0 ? rows : 0u;
    const ShadowViewRect kept{.x = keptLeft, .y = keptTop, .width = resolution - columns, .height = resolution - rows};

    if (columns > 0u)
    {
        out.parts[out.count++].rect =
            ShadowViewRect{.x = scroll.texels.x < 0 ? 0u : kept.width, .y = 0u, .width = columns, .height = resolution};
    }
    if (rows > 0u)
    {
        out.parts[out.count++].rect = ShadowViewRect{
            .x = kept.x, .y = scroll.texels.y < 0 ? 0u : kept.height, .width = kept.width, .height = rows};
    }
    if (scroll.depth > 0.f)
    {
        out.parts[out.count++] = ShadowViewPart{.rect = kept, .from = 1.f - scroll.depth - depthMargin, .to = 1.f};
    }
    else if (scroll.depth < 0.f)
    {
        out.parts[out.count++] = ShadowViewPart{.rect = kept, .from = 0.f, .to = depthMargin - scroll.depth};
    }
    return out;
}

} // namespace Assisi::Render
