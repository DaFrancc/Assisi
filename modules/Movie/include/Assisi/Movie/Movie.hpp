/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file Movie.hpp
/// @brief The "movie" asset kind: a `.gif`, `.webp` or `.mpg` file, and what is
///        known of it before a frame is decoded.
///
/// Registered by MovieKind.cpp, cooked by MovieCook.cpp. Both name the kind
/// through these constants, so the cook step cannot name a kind that is not the
/// one registered.
///
/// The asset store loads a movie as its sound, an Audio::PcmClip, so an emitter
/// plays one as it does a sound file.
///
/// A `.gif` or `.webp` holds no sound of its own. One with a sound file of the
/// same name beside it is cooked together with that, and the two are one movie.

#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Core/CookedBlob.hpp>
#include <Assisi/Core/Errors.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace Assisi::Core
{
class AssetProvider;
} // namespace Assisi::Core

namespace Assisi::Movie
{

/// @brief What a movie's sidecar writes as its kind.
inline constexpr std::string_view kMovieKindName = "movie";

inline constexpr Core::AssetKindId kMovieKind{kMovieKindName};

/// @brief The longest side a movie may have, in pixels: the most every graphics
/// card the engine runs on takes as a texture.
inline constexpr std::uint32_t kMaxMovieSide = 8192;

enum class MovieFormat : std::uint8_t
{
    Gif,
    WebP,
    Mpeg, ///< An MPEG-1 program stream, with or without MP2 sound.
    Count_
};

/// @brief A movie as its file has it, still encoded.
struct MovieFile
{
    std::vector<std::byte> bytes;

    /// The sound file that goes with a GIF or WebP, still encoded. Empty for one
    /// without, and for a video, whose sound is among its own bytes.
    std::vector<std::byte> sound;

    /// How long it plays, once through. Zero when it is a single picture.
    double seconds = 0.0;

    /// How long after the first picture its sound starts; less than zero when
    /// the sound starts first.
    double soundDelay = 0.0;

    std::uint32_t width = 0;
    std::uint32_t height = 0;
    MovieFormat format = MovieFormat::Gif;
    bool hasSound = false;
};

/// @brief What the file held in @p bytes is, told by its contents and not by a
/// name.
///
/// @return the movie; UnsupportedEncoding for a video in an encoding this build
///         cannot decode, such as MPEG-2; TooLarge past kMaxMovieSide; and
///         CorruptAsset for a GIF or WebP that is not all there and for a video
///         without pictures.
[[nodiscard]] std::expected<MovieFile, Core::AssetError> ReadMovie(std::span<const std::byte> bytes);

/// @brief What a package carries for a movie: the bytes of its own file, and of
/// the sound file that goes with it, or none.
[[nodiscard]] std::vector<std::byte> WriteMovie(std::span<const std::byte> pictures, std::span<const std::byte> sound);

/// @brief The movie in @p payload, as WriteMovie made it. Fails as ReadMovie does.
[[nodiscard]] std::expected<MovieFile, Core::AssetError> ReadCookedMovie(std::span<const std::byte> payload);

/// @brief The movie @p id names, read through @p provider now rather than in the
/// background. WrongType when it is an asset of another kind.
[[nodiscard]] std::expected<std::shared_ptr<const MovieFile>, Core::AssetError> LoadMovie(
    const Core::AssetProvider &provider, Core::AssetId id);

} // namespace Assisi::Movie
