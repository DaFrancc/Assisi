/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file GroundMask.hpp
/// @brief The "ground mask" asset kind: a square of greys seen from above, read
///        from an 8-bit greyscale `.png`.
///
/// What a grey means is up to what reads it: which area each spot is in, or how
/// much of a material is painted there. The first row is the north edge and the
/// first column the west edge, as in a heightmap.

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

/// @brief What a ground mask's sidecar writes as its kind.
inline constexpr std::string_view kGroundMaskKindName = "ground mask";

inline constexpr Core::AssetKindId kGroundMaskKind{kGroundMaskKindName};

/// @brief The most greys along a side.
inline constexpr uint32_t kMaxGroundMaskSize = 8192u;

/// @brief The grey of white.
inline constexpr float kGroundMaskWhite = 255.0f;

/// @brief A square of greys.
struct GroundMask
{
    /// Rows from north to south, each from west to east.
    std::vector<uint8_t> greys;
    /// Greys along each side.
    uint32_t size = 0u;

    [[nodiscard]] uint8_t At(uint32_t x, uint32_t z) const
    {
        return greys[static_cast<std::size_t>(z) * size + x];
    }
};

/// @brief A mask of @p greys, @p size along each side.
///
/// @return the mask, or CorruptAsset when @p size is not one a mask may have or
///         there are not size × size greys.
[[nodiscard]] std::expected<GroundMask, Core::AssetError> MakeGroundMask(std::vector<uint8_t> greys, uint32_t size);

/// @brief @p mask as the cook stores it.
[[nodiscard]] std::vector<std::byte> WriteGroundMask(const GroundMask &mask);

/// @brief The mask WriteGroundMask stored in @p payload.
[[nodiscard]] std::expected<GroundMask, Core::AssetError> ReadGroundMask(std::span<const std::byte> payload);

} // namespace Assisi::Geometry
