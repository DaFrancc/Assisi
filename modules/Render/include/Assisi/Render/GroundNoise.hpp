/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file GroundNoise.hpp
/// @brief The smooth noise that bends the borders between ground's materials
/// and shades them, worked out once into a small texture.
///
/// Ground reads it four times a pixel, and one read costs a slow graphics card
/// far less than working out the same value.

#include <Assisi/Math/GLM.hpp>

#include <nvrhi/nvrhi.h>

#include <cstdint>
#include <vector>

namespace Assisi::Render
{

/// @brief How many hills or hollows the noise has along a side before it
/// repeats: at its shortest in the shades, that is every six hundred metres.
/// Mirrored by terrain/cover.glsl.
inline constexpr uint32_t kGroundNoiseCells = 32u;
/// @brief Enough texels to a cell that the straight lines between them pass for
/// a curve.
inline constexpr uint32_t kGroundNoiseTexelsPerCell = 8u;
inline constexpr uint32_t kGroundNoiseSize = kGroundNoiseCells * kGroundNoiseTexelsPerCell;

/// @brief Two unrelated fields from -1 to 1, in rows of kGroundNoiseSize, whose
/// opposite edges meet.
[[nodiscard]] std::vector<glm::vec2> MakeGroundNoise();

/// @brief MakeGroundNoise as a texture, or null if it failed to allocate.
[[nodiscard]] nvrhi::TextureHandle CreateGroundNoise(nvrhi::IDevice *device);

} // namespace Assisi::Render
