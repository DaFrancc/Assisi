/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file MovieCook.cpp
/// @brief The movie kind's cook step: a file that would not play fails the cook,
///        and one that plays ships exactly as authored.

#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Movie/Movie.hpp>
#include <Assisi/Movie/MovieReader.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <vector>

namespace Assisi::Movie
{

namespace
{

/// Raise when the step ships something different for the same source, or
/// refuses other files.
constexpr std::uint32_t kMovieCookVersion = 1;

std::expected<std::vector<std::byte>, Core::AssetError> CookMovie(std::span<const std::byte> source)
{
    const std::expected<MovieFile, Core::AssetError> movie = ReadMovie(source);
    if (!movie)
    {
        return std::unexpected(movie.error());
    }
    // Reading it has walked the whole file, so one picture shows that the
    // decoder takes it. The editor cooks on every load and would wait for more.
    const std::unique_ptr<MovieReader> reader = OpenMovie(*movie);
    if (reader == nullptr || !reader->Next())
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::CorruptAsset, "its first picture could not be decoded"});
    }
    return std::vector<std::byte>{source.begin(), source.end()};
}

[[maybe_unused]] const bool kRegistered = Core::AssetKindRegistry::Instance().RegisterCookStep(
    Core::MakeAssetCookStep(kMovieKind, kMovieCookVersion, CookMovie));

} // namespace

} // namespace Assisi::Movie
