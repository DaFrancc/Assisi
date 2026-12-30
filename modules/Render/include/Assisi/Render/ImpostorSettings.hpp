/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file ImpostorSettings.hpp
/// @brief How sharp the player's machine draws models far off.

#include <algorithm>
#include <bit>
#include <cstdint>

namespace Assisi::Render
{

/// @brief Texels across one photo of an impostor (see Impostor.hpp).
///
/// The least is as many as the pixels a model covers where its impostor takes
/// over on a screen 1080 pixels high. Twice that suits 1440 pixels and more, and
/// takes four times the memory.
inline constexpr uint32_t kMinImpostorPhotoSize = 128;
inline constexpr uint32_t kMaxImpostorPhotoSize = 256;

struct ImpostorSettings
{
    uint32_t photoSize = kMinImpostorPhotoSize;

    bool operator==(const ImpostorSettings &) const = default;
};

/// @brief @p settings in range, with the photo's size rounded down to a power of
/// two, so each smaller copy is exactly half the last.
[[nodiscard]] inline ImpostorSettings Sanitized(ImpostorSettings settings)
{
    settings.photoSize = std::bit_floor(std::clamp(settings.photoSize, kMinImpostorPhotoSize, kMaxImpostorPhotoSize));
    return settings;
}

} // namespace Assisi::Render
