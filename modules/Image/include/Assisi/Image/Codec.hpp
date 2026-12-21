/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file Image/Codec.hpp
/// @brief Image files in memory to RGBA8 pixels, and pixels back to image files.
///
/// What a game may use while it runs: a picture a player received, drew or
/// exported. Every function is pure CPU and safe to call from any thread.
/// Decode.hpp is the import side, which reads source assets and never ships.

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <vector>

#include <Assisi/Core/Errors.hpp>
#include <Assisi/Image/Image.hpp>

namespace Assisi::Image
{

/// @brief The image file formats Decode reads and Encode writes.
enum class ImageFormat : std::uint8_t
{
    Png,
    Count_,
};

/// @brief An image's size in pixels.
struct ImageExtent
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

/// @brief The largest image Decode accepts unless told otherwise: 64 MiB of pixels.
inline constexpr ImageExtent kDefaultDecodeLimit{.width = 4096, .height = 4096};

/// @brief Decode the image file held in @p bytes into a single RGBA8 level in sRGB.
///
/// The format is recognised from the bytes themselves. Safe on bytes from an
/// untrusted source: an image wider or taller than @p limit is refused from its
/// header, before any pixel is decoded, and one whose data unpacks to far more
/// than its header's size needs is refused as corrupt.
///
/// @return the image; UnsupportedEncoding when the bytes are in no format this
///         build reads; TooLarge past @p limit; CorruptAsset when the file is
///         damaged or cut short.
[[nodiscard]] std::expected<DecodedImage, Core::AssetError> Decode(std::span<const std::byte> bytes,
                                                                   ImageExtent limit = kDefaultDecodeLimit) noexcept;

/// @brief Encode @p rgba, 8-bit RGBA pixels in rows from top to bottom, as an
///        image file in memory.
///
/// @return the file's bytes; CorruptAsset when @p extent is empty or @p rgba is
///         not exactly the size it needs; TooLarge when the encoder cannot hold
///         an image that size.
[[nodiscard]] std::expected<std::vector<std::byte>, Core::AssetError>
Encode(ImageFormat format, std::span<const std::uint8_t> rgba, ImageExtent extent) noexcept;

/// @brief Encode @p rgba and write it to @p path, a path on disk, replacing any
///        file there. The folder must exist.
///
/// @return FileWriteFailed when the file cannot be written, or Encode's error.
[[nodiscard]] std::expected<void, Core::AssetError> WriteFile(const std::filesystem::path &path, ImageFormat format,
                                                              std::span<const std::uint8_t> rgba,
                                                              ImageExtent extent) noexcept;

} // namespace Assisi::Image
