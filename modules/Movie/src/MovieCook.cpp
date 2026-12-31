/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file MovieCook.cpp
/// @brief The movie kind's cook step: a file that would not play fails the cook,
///        and one that plays ships as authored. A `.amov` ships as the two files
///        it names and when each of them plays.

#include <Assisi/Audio/AudioError.hpp>
#include <Assisi/Audio/AudioFormat.hpp>
#include <Assisi/Audio/Clip.hpp>
#include <Assisi/Audio/SoundAsset.hpp>
#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Core/Format.hpp>
#include <Assisi/Core/Reflect/AssetDocument.hpp>
#include <Assisi/Movie/Movie.hpp>
#include <Assisi/Movie/MovieReader.hpp>
#include <Assisi/Movie/MovieTracks.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Assisi::Movie
{

namespace
{

/// Raise when the step ships something different for the same source, or
/// refuses other files.
constexpr std::uint32_t kMovieCookVersion = 3;

using CookedMovie = std::expected<MovieFile, Core::AssetError>;

/// Refuses a `.amov`, for the reason @p message gives whoever is cooking.
std::unexpected<Core::AssetError> Refuse(const Core::AssetCookContext &context, std::string message)
{
    context.Report(std::move(message));
    return std::unexpected(Core::AssetError{Core::AssetErrorCode::CorruptAsset, "it does not make a movie"});
}

/// The movie in @p bytes, if its pictures decode.
CookedMovie ReadPlayable(std::span<const std::byte> bytes)
{
    CookedMovie movie = ReadMovie(bytes);
    if (!movie)
    {
        return movie;
    }
    // Reading it has walked the whole file, so one picture shows that the
    // decoder takes it. The editor cooks on every load and would wait for more.
    const std::unique_ptr<MovieReader> reader = OpenMovie(*movie);
    if (reader == nullptr || !reader->Next())
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::CorruptAsset, "its first picture could not be decoded"});
    }
    return movie;
}

std::expected<MovieTracks, Core::Reflect::AssetDocumentError> ParseTracks(std::span<const std::byte> source)
{
    MovieTracks tracks;
    const std::string_view text{reinterpret_cast<const char *>(source.data()), source.size()};
    if (const std::expected<void, Core::Reflect::AssetDocumentError> read =
            Core::Reflect::ApplyAssetDocument(text, tracks);
        !read)
    {
        return std::unexpected(read.error());
    }
    return tracks;
}

bool IsStart(float seconds)
{
    return std::isfinite(seconds) && seconds >= 0.f;
}

double LengthOf(MovieLength length, double videoEnd, double audioEnd)
{
    switch (length)
    {
    case MovieLength::Video:
        return videoEnd;
    case MovieLength::Audio:
        return audioEnd;
    case MovieLength::Longest:
    case MovieLength::Count_:
        break;
    }
    return std::max(videoEnd, audioEnd);
}

/// When a track of @p seconds plays in a movie of @p movieSeconds. One without
/// any length, which a single picture is, cannot be stretched or looped.
TrackTiming Place(TrackFit fit, double start, double seconds, double movieSeconds)
{
    TrackTiming timing{.start = start};
    if (fit == TrackFit::Loop)
    {
        timing.repeatEvery = seconds;
    }
    if (seconds > 0.0 && fit == TrackFit::Stretch)
    {
        timing.stretch = (movieSeconds - start) / seconds;
    }
    return timing;
}

/// The movie the `.amov` file @p source describes.
CookedMovie JoinTracks(std::span<const std::byte> source, const Core::AssetCookContext &context)
{
    const std::expected<MovieTracks, Core::Reflect::AssetDocumentError> tracks = ParseTracks(source);
    if (!tracks)
    {
        return Refuse(context, std::string{Core::Reflect::ToString(tracks.error())});
    }
    if (tracks->video.Empty() || tracks->audio.Empty())
    {
        return Refuse(context, "it has to name both a \"video\" and an \"audio\" file");
    }
    if (!IsStart(tracks->videoStart) || !IsStart(tracks->audioStart))
    {
        return Refuse(context, "\"videoStart\" and \"audioStart\" have to be zero seconds or more");
    }

    const std::expected<std::vector<std::byte>, std::string> video = context.Read(tracks->video.View());
    if (!video)
    {
        return Refuse(context, "its video " + video.error());
    }
    CookedMovie movie = ReadPlayable(*video);
    if (!movie)
    {
        return Refuse(context, Core::Format("its video \"{}\" does not play: {}", tracks->video.View(),
                                            Core::ToString(movie.error())));
    }
    std::expected<std::vector<std::byte>, std::string> audio = context.Read(tracks->audio.View());
    if (!audio)
    {
        return Refuse(context, "its audio " + audio.error());
    }
    const std::expected<Audio::PcmClip, Audio::AudioError> clip = Audio::DecodeClip(*audio);
    if (!clip)
    {
        return Refuse(context, Core::Format("its audio \"{}\" does not play: {}", tracks->audio.View(),
                                            Audio::ToString(clip.error())));
    }

    const double videoSeconds = movie->seconds;
    const double audioSeconds = static_cast<double>(clip->Frames()) / static_cast<double>(Audio::kSampleRate);
    const double videoStart = tracks->videoStart;
    const double audioStart = tracks->audioStart;
    const double seconds = LengthOf(tracks->length, videoStart + videoSeconds, audioStart + audioSeconds);
    if (videoStart >= seconds || audioStart >= seconds)
    {
        return Refuse(context, Core::Format("it lasts {} seconds, and a track would start only after that. A single "
                                            "picture lasts no time, so with one \"length\" has to be \"Audio\"",
                                            seconds));
    }
    movie->sound = std::move(*audio);
    movie->hasSound = true;
    movie->seconds = seconds;
    movie->videoTiming = Place(tracks->videoFit, videoStart, videoSeconds, seconds);
    movie->soundTiming = Place(tracks->audioFit, audioStart, audioSeconds, seconds);
    return movie;
}

bool ListsTracks(const Core::AssetCookContext &context)
{
    return Core::ExtensionOf(context.Path()) == kMovieTracksExtension;
}

std::expected<std::vector<std::byte>, Core::AssetError> CookMovie(std::span<const std::byte> source,
                                                                  const Core::AssetCookContext &context)
{
    const CookedMovie movie = ListsTracks(context) ? JoinTracks(source, context) : ReadPlayable(source);
    if (!movie)
    {
        return std::unexpected(movie.error());
    }
    return WriteMovie(*movie);
}

/// The two files a `.amov` names.
std::vector<std::string> DependenciesOf(std::span<const std::byte> source, const Core::AssetCookContext &context)
{
    if (!ListsTracks(context))
    {
        return {};
    }
    const std::expected<MovieTracks, Core::Reflect::AssetDocumentError> tracks = ParseTracks(source);
    if (!tracks)
    {
        return {};
    }
    return {std::string{tracks->video.View()}, std::string{tracks->audio.View()}};
}

[[maybe_unused]] const bool kRegistered = Core::AssetKindRegistry::Instance().RegisterCookStep(
    Core::MakeContextCookStep(kMovieKind, kMovieCookVersion, CookMovie, DependenciesOf));

} // namespace

} // namespace Assisi::Movie
