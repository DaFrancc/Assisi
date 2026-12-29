/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file GroundMaskImport.hpp
/// @brief A ground mask from the image its author painted, for the cook and the
///        editor. A shipped game reads cooked ones only.

#include <Assisi/Core/Errors.hpp>
#include <Assisi/Geometry/GroundMask.hpp>

#include <cstddef>
#include <expected>
#include <span>

namespace Assisi::Geometry
{

/// @brief The ground mask in the 8-bit greyscale PNG @p file, every grey as
///        painted.
///
/// @return the mask; UnsupportedEncoding when the image is not square or not
///         8-bit greyscale; TooLarge past kMaxGroundMaskSize; CorruptAsset when
///         it is damaged.
[[nodiscard]] std::expected<GroundMask, Core::AssetError> ImportGroundMask(std::span<const std::byte> file);

} // namespace Assisi::Geometry
