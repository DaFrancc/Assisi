/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/Movie/Movie.hpp>

#include "Formats.hpp"

#include <Assisi/Audio/AudioError.hpp>
#include <Assisi/Audio/AudioFormat.hpp>
#include <Assisi/Audio/Clip.hpp>
#include <Assisi/Core/AssetProvider.hpp>
#include <Assisi/Core/BitStream.hpp>
#include <Assisi/Core/Logger.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace Assisi::Movie
{

namespace
{

/// What each format's files start with. A WebP's is followed by its size, which
/// libwebp checks with the rest.
constexpr std::string_view kGifStart = "GIF8";
constexpr std::string_view kWebPStart = "RIFF";
constexpr std::string_view kMpegStart{"\x00\x00\x01\xBA", 4};

/// A cooked movie starts with how many bytes its own file has. The sound file is
/// whatever follows those.
constexpr std::size_t kPictureBytesSize = sizeof(std::uint64_t);

bool StartsWith(Bytes bytes, std::string_view start)
{
    const Bytes expected = std::as_bytes(std::span{start});
    return bytes.size() >= expected.size() && std::ranges::equal(bytes.first(expected.size()), expected);
}

Described Describe(Bytes bytes)
{
    if (StartsWith(bytes, kGifStart))
    {
        return DescribeGif(bytes);
    }
    if (StartsWith(bytes, kWebPStart))
    {
        return DescribeWebP(bytes);
    }
    if (StartsWith(bytes, kMpegStart))
    {
        return DescribeMpeg(bytes);
    }
    return std::unexpected(
        Core::AssetError{Core::AssetErrorCode::UnsupportedEncoding, "it is not a GIF, a WebP or an MPEG-1 video"});
}

/// The samples of @p movie's sound, wherever it has it.
Audio::PcmClip DecodeSamples(const MovieFile &movie)
{
    if (movie.sound.empty())
    {
        return DecodeMpegSound(movie);
    }
    std::expected<Audio::PcmClip, Audio::AudioError> clip = Audio::DecodeClip(movie.sound);
    if (!clip)
    {
        Core::Log::Error("Movie: a movie plays without its sound, which could not be decoded ({}).",
                         Audio::ToString(clip.error()));
        return {};
    }
    return std::move(*clip);
}

} // namespace

std::expected<MovieFile, Core::AssetError> ReadMovie(std::span<const std::byte> bytes)
{
    Described movie = Describe(bytes);
    if (!movie)
    {
        return movie;
    }
    if (movie->width == 0 || movie->height == 0)
    {
        return std::unexpected(Core::AssetError{Core::AssetErrorCode::CorruptAsset, "its pictures have no size"});
    }
    if (movie->width > kMaxMovieSide || movie->height > kMaxMovieSide)
    {
        return std::unexpected(Core::AssetError{Core::AssetErrorCode::TooLarge, "a side is over 8192 pixels"});
    }
    movie->bytes.assign(bytes.begin(), bytes.end());
    if (movie->format == MovieFormat::Gif)
    {
        movie->bytes[kGifBackgroundAt] = std::byte{0};
    }
    return movie;
}

std::vector<std::byte> WriteMovie(std::span<const std::byte> pictures, std::span<const std::byte> sound)
{
    Core::BitWriter writer{kPictureBytesSize + pictures.size() + sound.size()};
    writer.WriteUInt64(pictures.size());
    writer.WriteBytes(pictures);
    writer.WriteBytes(sound);
    return {writer.Data().begin(), writer.Data().end()};
}

std::expected<MovieFile, Core::AssetError> ReadCookedMovie(std::span<const std::byte> payload)
{
    Core::BitReader reader{payload};
    const std::uint64_t pictureBytes = reader.ReadUInt64();
    if (reader.Failed() || pictureBytes > payload.size() - kPictureBytesSize)
    {
        return std::unexpected(Core::AssetError{Core::AssetErrorCode::CorruptAsset, "it ends too early"});
    }
    const Bytes files = payload.subspan(kPictureBytesSize);
    std::expected<MovieFile, Core::AssetError> movie = ReadMovie(files.first(pictureBytes));
    const Bytes sound = files.subspan(pictureBytes);
    if (movie && !sound.empty())
    {
        movie->sound.assign(sound.begin(), sound.end());
        movie->hasSound = true;
    }
    return movie;
}

std::expected<std::shared_ptr<const MovieFile>, Core::AssetError> LoadMovie(const Core::AssetProvider &provider,
                                                                            Core::AssetId id)
{
    const std::expected<std::vector<std::byte>, Core::AssetError> blob = provider.Open(id);
    if (!blob)
    {
        return std::unexpected(blob.error());
    }
    Core::BitReader reader{*blob};
    const std::expected<Core::AssetKindId, Core::CookedBlobError> kind = Core::ReadCookedHeader(reader);
    if (!kind)
    {
        return std::unexpected(Core::AssetError{Core::AssetErrorCode::CorruptAsset, Core::ToString(kind.error())});
    }
    if (*kind != kMovieKind)
    {
        return std::unexpected(Core::AssetErrorCode::WrongType);
    }
    std::expected<MovieFile, Core::AssetError> movie = ReadCookedMovie(Bytes{*blob}.subspan(Core::kCookedHeaderBytes));
    if (!movie)
    {
        return std::unexpected(movie.error());
    }
    return std::make_shared<const MovieFile>(std::move(*movie));
}

std::unique_ptr<MovieReader> OpenMovie(const MovieFile &movie)
{
    switch (movie.format)
    {
    case MovieFormat::Gif:
        return OpenGif(movie);
    case MovieFormat::WebP:
        return OpenWebP(movie);
    case MovieFormat::Mpeg:
        return OpenMpeg(movie);
    case MovieFormat::Count_:
        break;
    }
    return nullptr;
}

std::optional<Audio::PcmClip> DecodeSound(const MovieFile &movie)
{
    if (!movie.hasSound)
    {
        return std::nullopt;
    }
    Audio::PcmClip clip = DecodeSamples(movie);

    const std::ptrdiff_t delayFrames =
        static_cast<std::ptrdiff_t>(std::llround(movie.soundDelay * static_cast<double>(Audio::kSampleRate)));
    const std::ptrdiff_t delay = delayFrames * static_cast<std::ptrdiff_t>(Audio::kChannelCount);
    if (delay > 0)
    {
        clip.samples.insert(clip.samples.begin(), static_cast<std::size_t>(delay), 0.f);
    }
    else
    {
        const std::ptrdiff_t early = std::min(-delay, std::ssize(clip.samples));
        clip.samples.erase(clip.samples.begin(), clip.samples.begin() + early);
    }
    const std::size_t frames =
        static_cast<std::size_t>(std::llround(movie.seconds * static_cast<double>(Audio::kSampleRate)));
    clip.samples.resize(frames * Audio::kChannelCount, 0.f);
    return clip;
}

} // namespace Assisi::Movie
