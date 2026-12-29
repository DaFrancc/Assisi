/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file Heightmap.hpp
/// @brief The "heightmap" asset kind: a square grid of ground heights, read
///        from a 16-bit greyscale `.png`.
///
/// Heights are stored as shares of a range, from 0, the lowest, to 65535, the
/// highest; whatever places the heightmap says how many metres that spans.
/// The first row is the north edge and the first column the west edge, so an
/// image seen in a viewer is a map of the ground.
///
/// Registered by HeightmapKind.cpp and cooked by HeightmapCook.cpp, which both
/// name the kind through these constants.

#include <Assisi/Core/CookedBlob.hpp>
#include <Assisi/Core/Errors.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vector>

namespace Assisi::Geometry
{

/// @brief What a heightmap's sidecar writes as its kind.
inline constexpr std::string_view kHeightmapKindName = "heightmap";

inline constexpr Core::AssetKindId kHeightmapKind{kHeightmapKindName};

/// @brief Quads along each side of the smallest block a heightmap keeps the
/// lowest and highest point of.
inline constexpr uint32_t kHeightmapBlockQuads = 32u;

/// @brief The fewest and the most heights along a side: one block, and the
/// 8192 quads whose texture every supported graphics card can hold.
inline constexpr uint32_t kMinHeightmapSize = kHeightmapBlockQuads + 1u;
inline constexpr uint32_t kMaxHeightmapSize = 8193u;

/// @brief The height a stored 65535 stands for is the whole range.
inline constexpr float kHeightmapMaxHeight = 65535.0f;

/// @brief The lowest and highest height in a block.
struct HeightBounds
{
    uint16_t low = 0u;
    uint16_t high = 0u;
};

/// @brief A square of heights whose quads halve evenly down to one block.
struct Heightmap
{
    /// Rows from north to south, each from west to east.
    std::vector<uint16_t> heights;
    /// The bounds of every block, in rows as the heights are: first the
    /// smallest blocks, then blocks twice as wide, up to one holding it all.
    std::vector<std::vector<HeightBounds>> bounds;
    /// Heights along each side: a power of two, and one more.
    uint32_t size = 0u;

    [[nodiscard]] uint16_t At(uint32_t x, uint32_t z) const
    {
        return heights[static_cast<std::size_t>(z) * size + x];
    }

    /// @brief The bounds of block (@p x, @p z) among those @p level doublings
    /// wider than the smallest.
    [[nodiscard]] HeightBounds BoundsOf(uint32_t level, uint32_t x, uint32_t z) const
    {
        const uint32_t across = ((size - 1u) / kHeightmapBlockQuads) >> level;
        return bounds[level][static_cast<std::size_t>(z) * across + x];
    }
};

/// @brief Whether a heightmap may have @p size heights along a side.
[[nodiscard]] bool IsHeightmapSize(uint32_t size);

/// @brief A heightmap of @p heights, @p size along each side, with its bounds
///        worked out.
///
/// @return the heightmap, or CorruptAsset when @p size is not one a heightmap
///         may have or there are not size × size heights.
[[nodiscard]] std::expected<Heightmap, Core::AssetError> MakeHeightmap(std::vector<uint16_t> heights, uint32_t size);

/// @brief @p heightmap as the cook stores it.
[[nodiscard]] std::vector<std::byte> WriteHeightmap(const Heightmap &heightmap);

/// @brief The heightmap WriteHeightmap stored in @p payload.
[[nodiscard]] std::expected<Heightmap, Core::AssetError> ReadHeightmap(std::span<const std::byte> payload);

} // namespace Assisi::Geometry
