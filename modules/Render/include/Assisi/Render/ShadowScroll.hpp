/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file ShadowScroll.hpp
/// @brief Sliding a sun map over to where the camera has gone, instead of
/// drawing it again.
///
/// A map is due once the camera has used up its margin, which is about a
/// twentieth of its width. The rest of it is still right. So its depth is moved
/// over, and casters are drawn only where the map holds nothing yet: a strip
/// along one or two of its edges, and the depth that came into its range.
///
/// Two things keep the moved depth and the new strip one picture:
///
///   * The map moves by **whole texels**, so a texel keeps the piece of world it
///     covers.
///   * It keeps the **axes it was drawn on**. The sun may have turned a little
///     since, by less than the drift that has a map drawn again, and a strip
///     drawn on the new axes would not line up.
///
/// The box also moves along the light, which adds the same amount to every depth
/// in it. Depth the box takes in at either end holds casters the map knows
/// nothing about. Far from the sun they are only missing. Near it they were
/// flattened onto the near side, and a texel that holds zero has a caster whose
/// depth is unknown: it is emptied, and everything that reaches past the old
/// near side is drawn again.

#include <array>
#include <cstdint>
#include <optional>

#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/ShadowCascades.hpp>
#include <Assisi/Render/ShadowView.hpp>

namespace Assisi::Render
{

/// @brief How far a map moved over the world, in its own units.
struct ShadowScroll
{
    /// In texels, right and down: a texel of the moved map holds what the texel
    /// this far on from it held before.
    glm::ivec2 texels{0};
    /// Along the light, in the map's [0, 1] depth: what the depth of a thing
    /// that stayed where it is went down by.
    float depth = 0.f;
};

/// @brief A map after it moved, and by how much.
struct ScrolledCascade
{
    ShadowCascade cascade;
    ShadowScroll scroll;
};

/// @brief @p kept moved to where @p wanted lies, keeping its axes and its texels.
///
/// Nothing when the two are not the same size, or so far apart that less than
/// half of the map would be kept and drawing it whole is as good.
[[nodiscard]] std::optional<ScrolledCascade> ScrollCascade(const ShadowCascade &kept, const ShadowCascade &wanted);

/// @brief The most parts a scroll leaves to draw: a strip along each axis, and
/// the depth that came into range.
inline constexpr std::uint32_t kMaxScrollParts = 3;

/// @brief The parts of a map to draw casters into after it scrolled.
struct ShadowScrollParts
{
    std::array<ShadowViewPart, kMaxScrollParts> parts{};
    std::uint32_t count = 0;
};

/// @brief What @p scroll uncovers in a map of @p resolution texels a side.
///
/// The parts share no texel. @p depthMargin widens the slab of depth, for the
/// bias a caster is drawn with: it moves a caster's depth away from the light,
/// so one just inside the old far side was recorded as past it.
[[nodiscard]] ShadowScrollParts UncoveredBy(const ShadowScroll &scroll, std::uint32_t resolution, float depthMargin);

} // namespace Assisi::Render
