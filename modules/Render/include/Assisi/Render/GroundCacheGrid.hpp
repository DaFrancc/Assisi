/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file GroundCacheGrid.hpp
/// @brief Which ground is kept painted around the camera, and what to paint
/// next as it moves.
///
/// Ground is kept in square levels centred on the camera, each with texels
/// twice as wide as the one before and so covering twice the width. A level is a
/// texture that wraps around: the texel at any place on the ground always lies
/// at the same place in it, so when the camera moves only what came into reach
/// is painted. Turning paints nothing.

#include <Assisi/Math/GLM.hpp>

#include <array>
#include <cstdint>
#include <vector>

namespace Assisi::Render
{

/// @brief Mirrored by terrain/cache.glsl, as the next two are.
inline constexpr uint32_t kGroundCacheLevels = 10u;
/// @brief Texels along a side of a level. A power of two, for the wrapping.
inline constexpr int32_t kGroundCacheSize = 2048;
/// @brief Metres a texel of the finest level is across.
inline constexpr double kGroundCacheFinest = 0.004;

/// @brief A level follows the camera in steps of this many texels, so that a
/// slow walk paints a strip now and then and not a sliver every frame.
inline constexpr int32_t kGroundCacheStep = 64;
/// @brief Texels from the camera that a level is sure to be drawn to, once
/// painted: half of it, less how far it may lag and the edge a slanted read
/// needs.
inline constexpr double kGroundCacheReach = 976.0;
/// @brief Texels along a side of the blocks a level is compressed in. Only whole
/// ones are painted.
inline constexpr int32_t kGroundCacheBlock = 4;

/// @brief The most texels painted in a frame while the camera moves: more than a
/// run needs at 60 frames a second, and a small part of what drawing the ground
/// costs.
inline constexpr int64_t kGroundCacheMovingTexels = int64_t{1} << 18;
/// @brief The most in a frame while everything is being painted, which is when a
/// level loads or just after the camera is carried far away.
inline constexpr int64_t kGroundCacheFillTexels = int64_t{1} << 23;

/// @brief A rectangle of a level's texels, counted from the ground's north-west
/// corner, up to but not including @c high.
struct GroundTexels
{
    glm::ivec2 low{0};
    glm::ivec2 high{0};

    [[nodiscard]] bool Empty() const { return low.x >= high.x || low.y >= high.y; }
    [[nodiscard]] int64_t Count() const
    {
        return Empty() ? 0 : static_cast<int64_t>(high.x - low.x) * static_cast<int64_t>(high.y - low.y);
    }
    bool operator==(const GroundTexels &) const = default;
};

/// @brief One rectangle to paint.
struct GroundPainting
{
    GroundTexels texels;
    uint32_t level = 0u;
};

/// @brief Metres a texel of @p level is across.
[[nodiscard]] constexpr double GroundCacheTexel(uint32_t level)
{
    return kGroundCacheFinest * static_cast<double>(1u << level);
}

class GroundCacheGrid
{
  public:
    /// @brief Moves every level to @p place, in metres from the ground's corner,
    /// and adds to @p paintings what to paint now, the coarsest levels first.
    /// What is added counts as painted from here on.
    void Follow(glm::dvec2 place, std::vector<GroundPainting> &paintings);

    /// @brief Nothing is painted any more.
    void Forget()
    {
        _painted.fill(GroundTexels{});
        _whole = false;
    }

    /// @brief What of @p level is painted: always one rectangle, and never more
    /// than the level holds.
    [[nodiscard]] const GroundTexels &Painted(uint32_t level) const { return _painted[level]; }

    /// @brief Whether every level was painted as far as it reaches by the last
    /// Follow.
    [[nodiscard]] bool Whole() const { return _whole; }

  private:
    /// @brief Paints more of @p level, toward all of @p reach, with at most
    /// @p most texels. Returns how many it took.
    int64_t Grow(uint32_t level, const GroundTexels &reach, int64_t most, std::vector<GroundPainting> &paintings);

    std::array<GroundTexels, kGroundCacheLevels> _painted{};
    /// From when the coarsest level has nothing until every level has it all.
    bool _filling = false;
    bool _whole = false;
};

} // namespace Assisi::Render
