/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file MovieKind.cpp
/// @brief Registers the movie kind: its formats, and what the asset store loads
///        a movie as, which is its sound. Its pictures are read with LoadMovie,
///        and decoded while it plays.

#include <Assisi/Audio/Clip.hpp>
#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Movie/Movie.hpp>
#include <Assisi/Movie/MovieReader.hpp>

#include <optional>
#include <string>
#include <utility>

namespace Assisi::Movie
{

namespace
{

/// Loads as a sound file does, so whatever plays a sound plays a movie's too.
std::expected<Audio::PcmClip, Core::AssetError> LoadSound(std::span<const std::byte> payload)
{
    const std::expected<MovieFile, Core::AssetError> movie = ReadCookedMovie(payload);
    if (!movie)
    {
        return std::unexpected(movie.error());
    }
    std::optional<Audio::PcmClip> sound = DecodeSound(*movie);
    if (!sound)
    {
        return std::unexpected(Core::AssetError{Core::AssetErrorCode::WrongType, "the movie has no sound to play"});
    }
    return std::move(*sound);
}

bool Register()
{
    return Core::AssetKindRegistry::Instance().Register(
        Core::MakeAssetKind<Audio::PcmClip>(std::string{kMovieKindName},
                                            {Core::AssetFormat{.extension = ".gif", .preferred = true},
                                             Core::AssetFormat{.extension = ".webp", .preferred = true},
                                             Core::AssetFormat{.extension = ".mpg", .preferred = true}},
                                            LoadSound));
}

[[maybe_unused]] const bool kRegistered = Register();

} // namespace

} // namespace Assisi::Movie
