/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file MovieCook.cpp
/// @brief The movie kind's cook step: a file that would not play fails the cook,
///        and one that plays ships exactly as authored, with the sound file that
///        goes with it.

#include <Assisi/Audio/AudioError.hpp>
#include <Assisi/Audio/Clip.hpp>
#include <Assisi/Audio/SoundAsset.hpp>
#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Core/Format.hpp>
#include <Assisi/Movie/Movie.hpp>
#include <Assisi/Movie/MovieReader.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Assisi::Movie
{

namespace
{

/// Raise when the step ships something different for the same source, or
/// refuses other files.
constexpr std::uint32_t kMovieCookVersion = 2;

/// What a sound file beside a movie may be. The first that is there is used.
constexpr std::array<std::string_view, 3> kSoundExtensions{".ogg", ".flac", ".wav"};

/// Where the sound of the movie at @p path would be, the first choice first.
std::vector<std::string> SoundPaths(std::string_view path)
{
    const std::string_view name = path.substr(0, path.size() - Core::ExtensionOf(path).size());
    std::vector<std::string> paths;
    for (const std::string_view extension : kSoundExtensions)
    {
        paths.push_back(std::string{name}.append(extension));
    }
    return paths;
}

/// The sound file that goes with @p movie, or nothing when it has none.
std::expected<std::vector<std::byte>, Core::AssetError> SoundFor(const MovieFile &movie,
                                                                 const Core::AssetCookContext &context)
{
    // A video has a sound of its own, and a single picture takes no time to
    // play one in.
    if (movie.format == MovieFormat::Mpeg || movie.seconds <= 0.0)
    {
        return {};
    }
    for (const std::string &path : SoundPaths(context.Path()))
    {
        std::expected<std::vector<std::byte>, std::string> sound = context.Read(path);
        if (!sound)
        {
            continue;
        }
        if (const std::expected<Audio::PcmClip, Audio::AudioError> clip = Audio::DecodeClip(*sound); !clip)
        {
            context.Report(
                Core::Format("\"{}\" is its sound, and could not be decoded: {}", path, Audio::ToString(clip.error())));
            return std::unexpected(Audio::ToAssetError(clip.error()));
        }
        return std::move(*sound);
    }
    return {};
}

std::expected<std::vector<std::byte>, Core::AssetError> CookMovie(std::span<const std::byte> source,
                                                                  const Core::AssetCookContext &context)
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
    const std::expected<std::vector<std::byte>, Core::AssetError> sound = SoundFor(*movie, context);
    if (!sound)
    {
        return std::unexpected(sound.error());
    }
    return WriteMovie(source, *sound);
}

/// Every place its sound could be, there or not, so that one put there later
/// cooks the movie again.
std::vector<std::string> DependenciesOf(std::span<const std::byte>, const Core::AssetCookContext &context)
{
    return SoundPaths(context.Path());
}

[[maybe_unused]] const bool kRegistered = Core::AssetKindRegistry::Instance().RegisterCookStep(
    Core::MakeContextCookStep(kMovieKind, kMovieCookVersion, CookMovie, DependenciesOf));

} // namespace

} // namespace Assisi::Movie
