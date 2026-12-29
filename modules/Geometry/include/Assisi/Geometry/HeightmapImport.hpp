/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file HeightmapImport.hpp
/// @brief A heightmap from the image its author painted or exported, for the
///        cook and the editor. A shipped game reads cooked ones only.

#include <Assisi/Core/Errors.hpp>
#include <Assisi/Geometry/Heightmap.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vector>

namespace Assisi::Geometry
{

/// @brief The size a heightmap made from an image @p imageSize pixels wide
///        has: the nearest it may have, counted in doublings.
[[nodiscard]] uint32_t HeightmapSizeFor(uint32_t imageSize);

/// @brief @p heights, @p from along each side, at @p to along each side.
///
/// The edges stay where they are: the first and last heights of the result are
/// the first and last of the source. Between them a cubic curve through the
/// four nearest is read, which keeps the ground as sharp as it was where the
/// two sizes differ by a pixel; a straight line would flatten it halfway
/// between two heights.
/// @pre Both sizes are at least two.
[[nodiscard]] std::vector<uint16_t> ResampleHeights(std::span<const uint16_t> heights, uint32_t from, uint32_t to);

/// @brief The heightmap in the 16-bit greyscale PNG @p file, resampled to a
///        size a heightmap may have.
///
/// @return the heightmap; UnsupportedEncoding when the image is not square or
///         not 16-bit greyscale; TooLarge when it is far past the largest
///         heightmap; CorruptAsset when it is damaged.
[[nodiscard]] std::expected<Heightmap, Core::AssetError> ImportHeightmap(std::span<const std::byte> file);

} // namespace Assisi::Geometry
