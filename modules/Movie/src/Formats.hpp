/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file Formats.hpp
/// @brief What each format's file gives Movie.cpp to choose between.

#include <Assisi/Image/Image.hpp>
#include <Assisi/Movie/MovieReader.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>

namespace Assisi::Movie
{

using Bytes = std::span<const std::byte>;

/// Everything about the movie in the bytes given but the bytes themselves.
using Described = std::expected<MovieFile, Core::AssetError>;

[[nodiscard]] Described DescribeGif(Bytes bytes);
[[nodiscard]] Described DescribeWebP(Bytes bytes);
[[nodiscard]] Described DescribeMpeg(Bytes bytes);

/// Null when the decoder cannot be made.
[[nodiscard]] std::unique_ptr<MovieReader> OpenGif(const MovieFile &movie);
[[nodiscard]] std::unique_ptr<MovieReader> OpenWebP(const MovieFile &movie);
[[nodiscard]] std::unique_ptr<MovieReader> OpenMpeg(const MovieFile &movie);

/// @p movie's sound from its first sample to its last, whenever that starts.
[[nodiscard]] Audio::PcmClip DecodeMpegSound(const MovieFile &movie);

/// Where a GIF names the colour behind its pictures. ReadMovie sets it to none:
/// stb fills what the first picture leaves uncovered with it, where every
/// browser leaves that see-through.
inline constexpr std::size_t kGifBackgroundAt = 11;

/// How long a GIF or WebP picture given @p written is shown. One of next to no
/// time is shown for a tenth of a second, as every browser does, because files
/// made for browsers rely on it.
[[nodiscard]] inline double ShownFor(std::chrono::milliseconds written)
{
    constexpr std::chrono::milliseconds kLongestIgnored{10};
    constexpr std::chrono::milliseconds kInstead{100};
    return std::chrono::duration<double>(written <= kLongestIgnored ? kInstead : written).count();
}

/// Gives @p image one level of @p width by @p height RGBA texels. They hold
/// display values, which the UI blends as they are, and so are marked linear.
inline void MakeRoom(Image::DecodedImage &image, std::uint32_t width, std::uint32_t height)
{
    image.width = width;
    image.height = height;
    image.format = Image::PixelFormat::Rgba8;
    image.colorSpace = Image::ColorSpace::Linear;
    image.mips.resize(1);
    image.mips.front().resize(Image::LayoutFor(image.format, width, height).byteSize);
}

} // namespace Assisi::Movie
